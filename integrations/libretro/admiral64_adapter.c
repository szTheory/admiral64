#include "libretro.h"

#include <admiral64/machine.h>

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define A64_LIBRETRO_FRAME_CYCLES UINT64_C(19656)
/* The KERNAL drives its jiffy clock and keyboard scan from CIA1 at 60 Hz
 * (timer-A latch $4025 = 16421 cycles), independently of the PAL video frame.
 * A RETURN hold shorter than one scan period is phase-dependent: if it starts
 * just after a scan and ends before the next, the guest never reads it and the
 * scheduled RUN is lost. Holding for exactly one scan period guarantees a scan
 * falls inside the window from any boot phase, so the RETURN is never lost.
 * The release still lands before the authored game first polls the matrix, so
 * the game shows WAIT instead of starting immediately. */
#define A64_LIBRETRO_KERNAL_SCAN_HZ UINT64_C(60)
#define A64_LIBRETRO_RETURN_HOLD_CYCLES \
  (((uint64_t)A64_GUEST_CLOCK_HZ + A64_LIBRETRO_KERNAL_SCAN_HZ - 1U) / \
   A64_LIBRETRO_KERNAL_SCAN_HZ)
#define A64_LIBRETRO_RUN_KEYS 4U
#define A64_LIBRETRO_STARTUP_RUNS (A64_LIBRETRO_RUN_KEYS * 3U)
#define A64_LIBRETRO_MAX_PRG_BYTES \
  ((size_t)(A64_BASIC_PRG_RAM_END - A64_BASIC_PRG_LOAD_ADDRESS) + 2U)
#define A64_LIBRETRO_SYSTEM_PATH_BYTES 4096U
#define A64_LIBRETRO_MAX_FIRMWARE_BYTES 8192U
#define A64_LIBRETRO_CRT_HEADER_BYTES 64U
#define A64_LIBRETRO_CRT_CHIP_HEADER_BYTES 16U
#define A64_LIBRETRO_CRT_8K_BYTES \
  (A64_LIBRETRO_CRT_HEADER_BYTES + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + \
   A64_ROML_ROM_BYTES)
#define A64_LIBRETRO_CRT_16K_BYTES                          \
  (A64_LIBRETRO_CRT_HEADER_BYTES +                          \
   2U * (A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES))
#define A64_LIBRETRO_CRT_16K_SINGLE_BYTES                  \
  (A64_LIBRETRO_CRT_HEADER_BYTES +                         \
   A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES)
#define A64_LIBRETRO_AUDIO_QUEUE_FRAMES 4096U

/* a64_machine_advance_av returns A64_LIMIT_EXCEEDED when a frame's exact sample
 * count exceeds the destination, so a successful advance can never report more
 * samples than `mono` holds. Pin the scratch bound to one PAL frame at compile
 * time so a timing or sample-rate change cannot quietly overflow it. */
_Static_assert(((uint64_t)A64_PAL_CYCLES_PER_FRAME * A64_AUDIO_SAMPLE_RATE_HZ) /
                       A64_GUEST_CLOCK_HZ + 1U <=
                   (A64_LIBRETRO_MAX_FIRMWARE_BYTES / 8U),
               "libretro audio scratch must hold one PAL frame of samples");

/* The ABI test observes the drop counter through dlsym, so the accessor must
 * stay in the dynamic symbol table despite the hidden visibility preset. */
#if defined(__GNUC__) || defined(__clang__)
#define A64_LIBRETRO_TEST_EXPORT __attribute__((visibility("default")))
#else
#define A64_LIBRETRO_TEST_EXPORT
#endif

typedef enum a64_libretro_media_kind {
  A64_LIBRETRO_MEDIA_NONE = 0,
  A64_LIBRETRO_MEDIA_PRG,
  A64_LIBRETRO_MEDIA_CRT
} a64_libretro_media_kind;

struct a64_firmware_storage {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
};

struct a64_libretro_state {
  a64_machine *machine;
  uint8_t *prg;
  size_t prg_size;
  struct a64_firmware_storage firmware_storage;
  a64_firmware_set firmware;
  unsigned startup_runs;
  unsigned port_device[2];
  a64_libretro_media_kind media_kind;
  uint8_t cpu_halt_reported;
  int16_t audio_queue[A64_LIBRETRO_AUDIO_QUEUE_FRAMES * 2U];
  size_t audio_queue_count;
  uint64_t audio_dropped_frames;
};

static struct a64_libretro_state a64_state;
static retro_environment_t a64_environment;
static retro_video_refresh_t a64_video_refresh;
static retro_audio_sample_t a64_audio_sample;
static retro_audio_sample_batch_t a64_audio_sample_batch;
static retro_input_poll_t a64_input_poll;
static retro_input_state_t a64_input_state_callback;
static retro_log_printf_t a64_log;
static uint8_t a64_rgb24[A64_FRAME_WIDTH * A64_FRAME_HEIGHT * 3U];
static uint32_t a64_xrgb8888[A64_FRAME_WIDTH * A64_FRAME_HEIGHT];

static char a64_halt_message[96];

/* Test-only diagnostic: how many frames the bounded queue had to drop. */
A64_LIBRETRO_TEST_EXPORT uint64_t a64_libretro_audio_dropped_frames(void) {
  return a64_state.audio_dropped_frames;
}

static void a64_audio_queue_reset(void) {
  a64_state.audio_queue_count = 0U;
  a64_state.audio_dropped_frames = 0U;
}

/* Append interleaved stereo frames, dropping the oldest on overflow. */
static void a64_audio_queue_append(const int16_t *frames, size_t count) {
  size_t excess;
  if (count == 0U) {
    return;
  }
  if (count >= (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES) {
    a64_state.audio_dropped_frames +=
        (uint64_t)(a64_state.audio_queue_count + count -
                   (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES);
    memcpy(a64_state.audio_queue,
           frames + (count - (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES) * 2U,
           (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES * 2U * sizeof(int16_t));
    a64_state.audio_queue_count = (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES;
    return;
  }
  if (a64_state.audio_queue_count + count >
      (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES) {
    excess = a64_state.audio_queue_count + count -
             (size_t)A64_LIBRETRO_AUDIO_QUEUE_FRAMES;
    memmove(a64_state.audio_queue, a64_state.audio_queue + excess * 2U,
            (a64_state.audio_queue_count - excess) * 2U * sizeof(int16_t));
    a64_state.audio_queue_count -= excess;
    a64_state.audio_dropped_frames += (uint64_t)excess;
  }
  memcpy(a64_state.audio_queue + a64_state.audio_queue_count * 2U, frames,
         count * 2U * sizeof(int16_t));
  a64_state.audio_queue_count += count;
}

/* Drop the accepted prefix so the remainder is retried on the next call. */
static void a64_audio_queue_consume(size_t accepted) {
  if (accepted == 0U || a64_state.audio_queue_count == 0U) {
    return;
  }
  if (accepted < a64_state.audio_queue_count) {
    memmove(a64_state.audio_queue, a64_state.audio_queue + accepted * 2U,
            (a64_state.audio_queue_count - accepted) * 2U * sizeof(int16_t));
    a64_state.audio_queue_count -= accepted;
    return;
  }
  a64_state.audio_queue_count = 0U;
}

static void a64_report(enum retro_log_level level, const char *format, ...) {
  va_list arguments;
  char message[512];
  va_start(arguments, format);
  (void)vsnprintf(message, sizeof(message), format, arguments);
  va_end(arguments);
  if (a64_log != NULL) {
    a64_log(level, "%s", message);
  } else {
    (void)fputs(message, stderr);
  }
}

/* Tell the player once that the guest CPU has stopped. */
static void a64_report_halt(void) {
  a64_cpu_halt halt;
  struct retro_message message = {a64_halt_message, 600U};
  if (a64_state.cpu_halt_reported != 0U ||
      a64_machine_cpu_halt(a64_state.machine, &halt) != A64_OK ||
      halt.halted == 0U) {
    return;
  }
  a64_state.cpu_halt_reported = 1U;
  a64_report(RETRO_LOG_ERROR,
             "admiral64: CPU halted on undocumented opcode $%02X at $%04X, "
             "guest cycle %llu\n",
             (unsigned)halt.opcode, (unsigned)halt.address,
             (unsigned long long)halt.guest_cycle);
  (void)snprintf(a64_halt_message, sizeof(a64_halt_message),
                 "admiral64: stopped on undocumented instruction $%02X at "
                 "$%04X. Quit to leave.",
                 (unsigned)halt.opcode, (unsigned)halt.address);
  if (a64_environment != NULL) {
    (void)a64_environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
  }
}

static const char *a64_firmware_role_name(a64_firmware_role role) {
  switch (role) {
  case A64_FIRMWARE_ROLE_BASIC:
    return "BASIC";
  case A64_FIRMWARE_ROLE_KERNAL:
    return "KERNAL";
  case A64_FIRMWARE_ROLE_CHARACTER:
    return "character";
  case A64_FIRMWARE_ROLE_NONE:
  default:
    return "unknown";
  }
}

static const char *a64_firmware_issue_name(a64_firmware_issue issue) {
  switch (issue) {
  case A64_FIRMWARE_ISSUE_MISSING:
    return "missing";
  case A64_FIRMWARE_ISSUE_BAD_SIZE:
    return "wrong size";
  case A64_FIRMWARE_ISSUE_ALLOCATION:
    return "allocation failed";
  case A64_FIRMWARE_ISSUE_HALTED:
    return "CPU halted during boot";
  case A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE:
    return "READY screen was not visible";
  case A64_FIRMWARE_ISSUE_READY_TIMEOUT:
    return "READY screen timed out";
  case A64_FIRMWARE_ISSUE_BAD_CARTRIDGE:
    return "malformed cartridge ROM";
  case A64_FIRMWARE_ISSUE_CARTRIDGE_ENTRY_TIMEOUT:
    return "cartridge cold-start entry timed out";
  case A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR:
    return "Ultimax reset vector is outside cartridge ROM";
  case A64_FIRMWARE_ISSUE_NONE:
  default:
    return "unknown";
  }
}

static const char *a64_media_issue_name(a64_media_issue issue) {
  switch (issue) {
  case A64_MEDIA_ISSUE_MISSING_INPUT:
    return "missing input";
  case A64_MEDIA_ISSUE_SESSION_NOT_READY:
    return "machine is not at a fresh BASIC READY prompt";
  case A64_MEDIA_ISSUE_TRUNCATED:
    return "truncated BASIC PRG";
  case A64_MEDIA_ISSUE_UNSUPPORTED_LOAD_ADDRESS:
    return "unsupported load address";
  case A64_MEDIA_ISSUE_MALFORMED_LINK:
    return "malformed BASIC line link";
  case A64_MEDIA_ISSUE_UNSUPPORTED_TOKEN:
    return "BASIC program must use SYS";
  case A64_MEDIA_ISSUE_UNSUPPORTED_FORMAT:
    return "unsupported BASIC PRG format";
  case A64_MEDIA_ISSUE_MALFORMED_TERMINATOR:
    return "malformed BASIC line terminator";
  case A64_MEDIA_ISSUE_MALFORMED_END_MARKER:
    return "malformed BASIC end marker";
  case A64_MEDIA_ISSUE_DECIMAL_OVERFLOW:
    return "SYS address overflow";
  case A64_MEDIA_ISSUE_ENTRY_OUTSIDE_PAYLOAD:
    return "SYS address is outside executable payload";
  case A64_MEDIA_ISSUE_PAYLOAD_TOO_LARGE:
    return "PRG exceeds the supported RAM range";
  case A64_MEDIA_ISSUE_NONE:
  default:
    return "unknown";
  }
}

static void a64_bind_firmware(const struct a64_firmware_storage *storage,
                              a64_firmware_set *firmware) {
  firmware->basic = (a64_firmware_view){storage->basic, sizeof(storage->basic)};
  firmware->kernal =
      (a64_firmware_view){storage->kernal, sizeof(storage->kernal)};
  firmware->character =
      (a64_firmware_view){storage->character, sizeof(storage->character)};
}

static int a64_make_path(char *path, size_t path_capacity,
                         const char *directory, const char *file_name,
                         const char *role_name) {
  const int path_size =
      snprintf(path, path_capacity, "%s/%s", directory, file_name);
  if (path_size < 0 || (size_t)path_size >= path_capacity) {
    a64_report(RETRO_LOG_ERROR, "admiral64: %s firmware path is too long\n",
               role_name);
    return 0;
  }
  return 1;
}

static int a64_read_file_exact(const char *path, size_t expected_size,
                               uint8_t *destination,
                               const char *description) {
  int descriptor;
  struct stat file_status;
  size_t read_size = 0U;
  uint8_t extra_byte;
  ssize_t result;
  int close_error;
  const int open_flags = O_RDONLY | O_NONBLOCK;

  if (stat(path, &file_status) != 0 || !S_ISREG(file_status.st_mode)) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: %s must be a regular file\n", description);
    return 0;
  }
  descriptor = open(path, open_flags);
  if (descriptor < 0) {
    a64_report(RETRO_LOG_ERROR, "admiral64: %s file is missing or unreadable\n",
               description);
    return 0;
  }
  if (fstat(descriptor, &file_status) != 0 || !S_ISREG(file_status.st_mode)) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: %s must be a regular file\n", description);
    (void)close(descriptor);
    return 0;
  }
  if (file_status.st_size < 0 ||
      (uintmax_t)file_status.st_size != (uintmax_t)expected_size) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: %s has the wrong size (expected %zu bytes)\n",
               description, expected_size);
    (void)close(descriptor);
    return 0;
  }
  while (read_size < expected_size) {
    result = read(descriptor, destination + read_size, expected_size - read_size);
    if (result < 0 && errno == EINTR) {
      continue;
    }
    if (result <= 0) {
      a64_report(RETRO_LOG_ERROR, "admiral64: could not read %s\n",
                 description);
      (void)close(descriptor);
      return 0;
    }
    read_size += (size_t)result;
  }
  do {
    result = read(descriptor, &extra_byte, 1U);
  } while (result < 0 && errno == EINTR);
  close_error = close(descriptor);
  if (result != 0 || close_error != 0) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: %s changed or could not be closed during read\n",
               description);
    return 0;
  }
  return 1;
}

static int a64_read_role(const char *directory, const char *file_name,
                         size_t expected_size, uint8_t *destination,
                         const char *role_name) {
  char path[A64_LIBRETRO_SYSTEM_PATH_BYTES];
  char description[64];
  if (!a64_make_path(path, sizeof(path), directory, file_name, role_name)) {
    return 0;
  }
  (void)snprintf(description, sizeof(description), "%s firmware", role_name);
  return a64_read_file_exact(path, expected_size, destination, description);
}

static int a64_get_system_directory(const char **out_directory) {
  const char *directory = NULL;
  if (a64_environment == NULL ||
      !a64_environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &directory) ||
      directory == NULL || directory[0] == '\0') {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: the frontend system directory is unavailable\n");
    return 0;
  }
  *out_directory = directory;
  return 1;
}

static int a64_load_firmware(struct a64_firmware_storage *storage,
                             a64_firmware_set *firmware) {
  const char *directory = NULL;
  if (!a64_get_system_directory(&directory)) {
    return 0;
  }
  if (!a64_read_role(directory, "basic_generic.rom", A64_BASIC_ROM_BYTES,
                     storage->basic, "BASIC") ||
      !a64_read_role(directory, "kernal_generic.rom", A64_KERNAL_ROM_BYTES,
                     storage->kernal, "KERNAL") ||
      !a64_read_role(directory, "chargen_openroms.rom",
                     A64_CHARACTER_ROM_BYTES, storage->character,
                     "character")) {
    return 0;
  }
  a64_bind_firmware(storage, firmware);
  return 1;
}

static int a64_load_cartridge_firmware(
    struct a64_firmware_storage *storage, a64_firmware_set *firmware) {
  const char *directory = NULL;
  char c64gs_directory[A64_LIBRETRO_SYSTEM_PATH_BYTES];
  char path[A64_LIBRETRO_SYSTEM_PATH_BYTES];
  uint8_t system_rom[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  if (!a64_get_system_directory(&directory)) {
    return 0;
  }
  if (!a64_make_path(c64gs_directory, sizeof(c64gs_directory), directory,
                     "c64gs", "C64GS") ||
      !a64_make_path(path, sizeof(path), c64gs_directory, "390852-01.u4",
                     "C64GS system ROM")) {
    return 0;
  }
  if (!a64_read_file_exact(path, sizeof(system_rom), system_rom,
                           "C64GS system ROM")) {
    return 0;
  }
  if (!a64_make_path(path, sizeof(path), c64gs_directory, "901225-01.u5",
                     "C64GS character ROM") ||
      !a64_read_file_exact(path, A64_CHARACTER_ROM_BYTES,
                           storage->character, "C64GS character ROM")) {
    return 0;
  }
  memcpy(storage->basic, system_rom, sizeof(storage->basic));
  memcpy(storage->kernal, system_rom + sizeof(storage->basic),
         sizeof(storage->kernal));
  a64_bind_firmware(storage, firmware);
  return 1;
}

static uint16_t a64_read_be16(const uint8_t *bytes) {
  return (uint16_t)(((uint16_t)bytes[0] << 8U) | (uint16_t)bytes[1]);
}

static uint32_t a64_read_be32(const uint8_t *bytes) {
  return ((uint32_t)bytes[0] << 24U) | ((uint32_t)bytes[1] << 16U) |
         ((uint32_t)bytes[2] << 8U) | (uint32_t)bytes[3];
}

static int a64_bytes_are_zero(const uint8_t *bytes, size_t size) {
  size_t index;
  for (index = 0U; index < size; ++index) {
    if (bytes[index] != 0U) {
      return 0;
    }
  }
  return 1;
}

/* The decoder resolves the layout and the ROM spans the machine will borrow
 * for the boot call; the spans stay file-local to the adapter. */
typedef struct a64_crt_spans {
  const uint8_t *roml;
  const uint8_t *romh;
  a64_cartridge_layout layout;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  size_t bank_count;
} a64_crt_spans;

/* EXROM low / GAME high: one 8 KiB ROML packet at $8000 in bank 0. */
static const char *a64_parse_crt_8k(const uint8_t *data, size_t size,
                                    a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t second_chip = A64_LIBRETRO_CRT_HEADER_BYTES +
                             A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                             A64_ROML_ROM_BYTES;
  uint32_t chip_packet_size;
  uint16_t rom_size;
  if (a64_read_be16(data + 0x16U) != 0U) {
    return "only normal hardware type 0 is supported";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "reserved header bytes must be zero";
  }
  if (size < A64_LIBRETRO_CRT_HEADER_BYTES +
                 A64_LIBRETRO_CRT_CHIP_HEADER_BYTES) {
    return "ROM CHIP header is truncated";
  }
  if (memcmp(data + A64_LIBRETRO_CRT_HEADER_BYTES, chip_signature,
             sizeof(chip_signature)) != 0) {
    return "single ROM CHIP packet is missing";
  }
  chip_packet_size =
      a64_read_be32(data + A64_LIBRETRO_CRT_HEADER_BYTES + 4U);
  if (chip_packet_size != A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                              A64_ROML_ROM_BYTES) {
    return "ROM CHIP packet must contain exactly 8192 bytes";
  }
  if (a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 8U) != 0U) {
    return "ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 10U) != 0U) {
    return "only ROM bank 0 is supported";
  }
  if (a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 12U) !=
      UINT16_C(0x8000)) {
    return "ROM CHIP packet must load at $8000";
  }
  rom_size = a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 14U);
  if ((size_t)rom_size != A64_ROML_ROM_BYTES) {
    return "ROM CHIP image size must be 8192 bytes";
  }
  /* A second CHIP header in the high slot means the file is a 16 KiB image:
   * report the GAME-high cause rather than the trailing-data string. */
  if (size >= second_chip + sizeof(chip_signature) &&
      memcmp(data + second_chip, chip_signature, sizeof(chip_signature)) == 0) {
    return "16 KiB mode requires EXROM low and GAME low";
  }
  if (size != A64_LIBRETRO_CRT_8K_BYTES) {
    return "expected one ROM CHIP packet and no trailing data";
  }
  out->roml = data + A64_LIBRETRO_CRT_HEADER_BYTES +
              A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_ROML_8K;
  return NULL;
}

/* EXROM low / GAME low: one 16 KiB ROM CHIP packet at $8000. The first half
 * is ROML and the second half is ROMH. The declared packet size, never the
 * packet count, is what selects this shape: an 8 KiB GAME-low image declares
 * 8208 bytes and stays refused by the two-packet branch. */
static const char *a64_parse_crt_16k_single(const uint8_t *data, size_t size,
                                            a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t chip = A64_LIBRETRO_CRT_HEADER_BYTES;
  const uint32_t packet_size =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES;
  if (size < A64_LIBRETRO_CRT_16K_SINGLE_BYTES) {
    return "16 KiB single ROM CHIP packet is truncated";
  }
  if (memcmp(data + chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + chip + 4U) != packet_size) {
    return "16 KiB single ROM CHIP packet is truncated";
  }
  if (a64_read_be16(data + chip + 8U) != 0U) {
    return "ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + chip + 10U) != 0U) {
    return "only ROM bank 0 is supported";
  }
  if (a64_read_be16(data + chip + 12U) != UINT16_C(0x8000)) {
    return "16 KiB mode requires the single ROM CHIP at $8000";
  }
  if ((size_t)a64_read_be16(data + chip + 14U) !=
      2U * A64_ROML_ROM_BYTES) {
    return "16 KiB mode requires the single ROM CHIP to hold 16384 bytes";
  }
  if (size != A64_LIBRETRO_CRT_16K_SINGLE_BYTES) {
    return "expected one 16 KiB ROM CHIP packet and no trailing data";
  }
  out->roml = data + chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh = out->roml + A64_ROML_ROM_BYTES;
  out->layout = A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K;
  return NULL;
}

/* Magic Desk: hardware type 19 selects this layout and the EXROM/GAME pair is
 * ignored, matching VICE. The ROM CHIP packets are assembled into an ordered
 * bank array indexed by the declared bank number, never by packet order. Every bound is checked before the fixed
 * banks[] and seen[] arrays are touched: the machine's 64-bank cap runs only
 * after the image exists, so this parser's own check is the load-bearing one.
 * A declared bank of 63 is the highest accepted; 64 and above are refused. */
static const char *a64_parse_crt_magic_desk(const uint8_t *data, size_t size,
                                            a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t header = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t chip_header = A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  const uint32_t packet_bytes =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  uint8_t seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset = header;
  size_t highest = 0U;
  size_t bank_count;
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Magic Desk reserved header bytes must be zero";
  }
  if (size < header + chip_header) {
    return "Magic Desk cartridge is truncated";
  }
  memset(seen, 0, sizeof(seen));
  while (offset + chip_header <= size) {
    uint16_t bank;
    if (memcmp(data + offset, chip_signature, sizeof(chip_signature)) != 0) {
      return "Magic Desk ROM CHIP packet is missing";
    }
    if (a64_read_be32(data + offset + 4U) != packet_bytes) {
      return "Magic Desk ROM CHIP packet must declare 8192 bytes";
    }
    if (a64_read_be16(data + offset + 8U) != 0U) {
      return "Magic Desk ROM CHIP packet must use ROM type";
    }
    bank = a64_read_be16(data + offset + 10U);
    /* Check the declared bank before indexing the fixed arrays: a file could
     * otherwise select seen[65535] or banks[65535]. */
    if ((size_t)bank >= A64_CARTRIDGE_MAX_BANKS) {
      return "Magic Desk ROM CHIP bank must be below 64";
    }
    if (seen[bank] != 0U) {
      return "Magic Desk ROM CHIP bank appears more than once";
    }
    if ((size_t)a64_read_be16(data + offset + 14U) != A64_ROML_ROM_BYTES ||
        offset + chip_header + A64_ROML_ROM_BYTES > size) {
      return "Magic Desk ROM CHIP packet must hold 8192 bytes";
    }
    banks[bank].data = data + offset + chip_header;
    banks[bank].size_bytes = A64_ROML_ROM_BYTES;
    seen[bank] = 1U;
    if ((size_t)bank > highest) {
      highest = (size_t)bank;
    }
    offset += chip_header + A64_ROML_ROM_BYTES;
  }
  if (offset != size) {
    return "expected Magic Desk ROM CHIP packets and no trailing data";
  }
  bank_count = highest + 1U;
  if (bank_count < 2U) {
    return "Magic Desk requires at least two ROM CHIP banks";
  }
  {
    size_t index;
    for (index = 0U; index < bank_count; ++index) {
      if (seen[index] == 0U) {
        return "Magic Desk ROM CHIP bank sequence has a gap";
      }
    }
  }
  out->roml = banks[0].data;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_MAGIC_DESK;
  out->bank_count = bank_count;
  {
    size_t index;
    for (index = 0U; index < bank_count; ++index) {
      out->banks[index] = banks[index];
    }
  }
  return NULL;
}

/* EXROM low / GAME low: two 8 KiB ROM CHIP packets at $8000 and $A000. */
static const char *a64_parse_crt_16k(const uint8_t *data, size_t size,
                                     a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t low_chip = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t high_chip = A64_LIBRETRO_CRT_HEADER_BYTES +
                           A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                           A64_ROML_ROM_BYTES;
  const char *const two_packets =
      "16 KiB mode requires exactly two ROM CHIP packets";
  if (a64_read_be16(data + 0x16U) != 0U) {
    return "bank-switched cartridge hardware types are not supported";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "reserved header bytes must be zero";
  }
  /* The declared packet size decides, and it is read only after the length
   * check, so a short file never supplies it. The two-packet path below is
   * untouched: an 8208-byte GAME-low image still reaches its refusal. */
  if (size >= low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES &&
      memcmp(data + low_chip, chip_signature, sizeof(chip_signature)) == 0 &&
      a64_read_be32(data + low_chip + 4U) ==
          A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES) {
    return a64_parse_crt_16k_single(data, size, out);
  }
  if (size < low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES ||
      memcmp(data + low_chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + low_chip + 4U) !=
          A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES ||
      a64_read_be16(data + low_chip + 8U) != 0U) {
    return two_packets;
  }
  if (a64_read_be16(data + low_chip + 10U) != 0U) {
    return "16 KiB mode requires ROM bank 0 on both ROM CHIP packets";
  }
  if (a64_read_be16(data + low_chip + 12U) != UINT16_C(0x8000)) {
    return "16 KiB mode requires the low ROM CHIP at $8000";
  }
  if ((size_t)a64_read_be16(data + low_chip + 14U) != A64_ROML_ROM_BYTES) {
    return two_packets;
  }
  if (size < high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES ||
      memcmp(data + high_chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + high_chip + 4U) !=
          A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES ||
      a64_read_be16(data + high_chip + 8U) != 0U) {
    return two_packets;
  }
  if (a64_read_be16(data + high_chip + 10U) != 0U) {
    return "16 KiB mode requires ROM bank 0 on both ROM CHIP packets";
  }
  if (a64_read_be16(data + high_chip + 12U) != UINT16_C(0xA000)) {
    return "16 KiB mode requires the high ROM CHIP at $A000";
  }
  if ((size_t)a64_read_be16(data + high_chip + 14U) != A64_ROML_ROM_BYTES) {
    return two_packets;
  }
  if (size != A64_LIBRETRO_CRT_16K_BYTES) {
    return "expected two ROM CHIP packets and no trailing data";
  }
  out->roml =
      data + low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh =
      data + high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->layout = A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K;
  return NULL;
}

/* EXROM high / GAME low: two 8 KiB ROM CHIP packets at $8000 (ROML) and
 * $E000 (ROMH), the shape VICE's -cartultimax writes. A single 16 KiB CHIP
 * encoding is refused by name. Every read is guarded by the length check that
 * precedes it, and the total is a fixed constant, never a product of the
 * file's declared sizes. */
static const char *a64_parse_crt_ultimax(const uint8_t *data, size_t size,
                                         a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t low_chip = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t high_chip = A64_LIBRETRO_CRT_HEADER_BYTES +
                           A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                           A64_ROML_ROM_BYTES;
  const uint32_t rom_packet =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  if (a64_read_be16(data + 0x16U) != 0U) {
    return "Ultimax mode requires hardware type 0";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Ultimax reserved header bytes must be zero";
  }
  if (size < low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES) {
    return "Ultimax cartridge is truncated";
  }
  if (memcmp(data + low_chip, chip_signature, sizeof(chip_signature)) != 0) {
    return "Ultimax ROM CHIP packet is missing";
  }
  if (a64_read_be32(data + low_chip + 4U) ==
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES) {
    return "Ultimax requires two 8 KiB ROM CHIP packets, not one 16 KiB CHIP";
  }
  if (a64_read_be32(data + low_chip + 4U) != rom_packet) {
    return "Ultimax ROM CHIP packet must contain exactly 8192 bytes";
  }
  if (a64_read_be16(data + low_chip + 8U) != 0U) {
    return "Ultimax ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + low_chip + 10U) != 0U) {
    return "Ultimax ROM CHIP packets must use bank 0";
  }
  if (a64_read_be16(data + low_chip + 12U) != UINT16_C(0x8000)) {
    return "Ultimax ROM CHIP packet must load at $8000";
  }
  if ((size_t)a64_read_be16(data + low_chip + 14U) != A64_ROML_ROM_BYTES) {
    return "Ultimax ROM CHIP packet must contain exactly 8192 bytes";
  }
  if (size < high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES ||
      memcmp(data + high_chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + high_chip + 4U) != rom_packet) {
    return "Ultimax high ROM CHIP packet is missing or wrong-sized";
  }
  if (a64_read_be16(data + high_chip + 8U) != 0U) {
    return "Ultimax high ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + high_chip + 10U) != 0U) {
    return "Ultimax ROM CHIP packets must use bank 0";
  }
  if (a64_read_be16(data + high_chip + 12U) != UINT16_C(0xE000)) {
    return "Ultimax high ROM CHIP packet must load at $E000";
  }
  if ((size_t)a64_read_be16(data + high_chip + 14U) != A64_ROML_ROM_BYTES) {
    return "Ultimax high ROM CHIP packet is missing or wrong-sized";
  }
  if (size != A64_LIBRETRO_CRT_HEADER_BYTES +
                  2U * (A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                        A64_ROML_ROM_BYTES)) {
    return "expected two Ultimax ROM CHIP packets and no trailing data";
  }
  out->roml = data + low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh = data + high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->layout = A64_CARTRIDGE_LAYOUT_ULTIMAX;
  return NULL;
}

/* Every refusal names its own cause; hardware type 19 is resolved before the
 * EXROM/GAME pair, and the remaining pair order keeps each existing 8 KiB
 * string reachable. */
static const char *a64_parse_crt(const uint8_t *data, size_t size,
                                 a64_crt_spans *out) {
  static const uint8_t signature[A64_LIBRETRO_CRT_HEADER_BYTES / 4U] = {
      'C', '6', '4', ' ', 'C', 'A', 'R', 'T', 'R', 'I', 'D', 'G', 'E', ' ',
      ' ', ' '};
  uint8_t exrom;
  uint8_t game;
  *out = (a64_crt_spans){0};
  if (data == NULL || size < A64_LIBRETRO_CRT_HEADER_BYTES) {
    return "header is truncated";
  }
  if (memcmp(data, signature, sizeof(signature)) != 0) {
    return "header signature is invalid";
  }
  if (a64_read_be32(data + 0x10U) != A64_LIBRETRO_CRT_HEADER_BYTES) {
    return "header size must be 64 bytes";
  }
  if (a64_read_be16(data + 0x14U) != UINT16_C(0x0100)) {
    return "only CRT version 1.0 is supported";
  }
  /* Retail Magic Desk images declare (0,1), and VICE ignores the pair for
   * hardware type 19, so the type must select the layout before the pair. */
  if (a64_read_be16(data + 0x16U) == 19U) {
    return a64_parse_crt_magic_desk(data, size, out);
  }
  exrom = data[0x18U];
  game = data[0x19U];
  if (exrom == 0U && game == 1U) {
    return a64_parse_crt_8k(data, size, out);
  }
  if (exrom == 0U && game == 0U) {
    return a64_parse_crt_16k(data, size, out);
  }
  if (exrom == 1U && game == 0U) {
    return a64_parse_crt_ultimax(data, size, out);
  }
  return "normal 8 KiB mode requires EXROM low and GAME high";
}

static int a64_game_is_crt(const struct retro_game_info *game) {
  static const char signature[] = "C64 CARTRIDGE   ";
  const char *extension;
  size_t path_size;
  if (game == NULL) {
    return 0;
  }
  if (game->data != NULL && game->size >= sizeof(signature) - 1U &&
      memcmp(game->data, signature, sizeof(signature) - 1U) == 0) {
    return 1;
  }
  if (game->path == NULL) {
    return 0;
  }
  path_size = strlen(game->path);
  if (path_size < 4U) {
    return 0;
  }
  extension = game->path + path_size - 4U;
  return extension[0] == '.' &&
         (extension[1] == 'c' || extension[1] == 'C') &&
         (extension[2] == 'r' || extension[2] == 'R') &&
         (extension[3] == 't' || extension[3] == 'T');
}

static void a64_run_schedule(a64_input_state *input, unsigned key_index) {
  static const uint8_t run_keys[A64_LIBRETRO_RUN_KEYS][2] = {
      {2U, UINT8_C(0x02)}, /* R */
      {3U, UINT8_C(0x40)}, /* U */
      {4U, UINT8_C(0x80)}, /* N */
      {0U, UINT8_C(0x02)}, /* RETURN */
  };
  *input = (a64_input_state){0};
  input->keyboard_rows[run_keys[key_index][0]] = run_keys[key_index][1];
}

static int a64_schedule_run(a64_machine *machine) {
  const a64_input_state neutral = {0};
  uint64_t next_cycle = a64_machine_guest_cycles(machine) + 1U;
  unsigned key_index;
  for (key_index = 0U; key_index < A64_LIBRETRO_RUN_KEYS; ++key_index) {
    a64_input_state pressed;
    uint64_t release_cycle;
    const uint64_t hold_cycles = key_index + 1U == A64_LIBRETRO_RUN_KEYS
                                     ? A64_LIBRETRO_RETURN_HOLD_CYCLES
                                     : A64_LIBRETRO_FRAME_CYCLES * 2U;
    a64_run_schedule(&pressed, key_index);
    release_cycle = next_cycle + hold_cycles;
    if (a64_machine_schedule_input(machine, next_cycle, &pressed) != A64_OK ||
        a64_machine_schedule_input(machine, release_cycle, &neutral) != A64_OK) {
      return 0;
    }
    next_cycle += A64_LIBRETRO_FRAME_CYCLES * 3U;
  }
  return 1;
}

static a64_machine *a64_create_session(const a64_firmware_set *firmware,
                                       const uint8_t *prg, size_t prg_size) {
  a64_machine *candidate = NULL;
  a64_firmware_diagnostic firmware_diagnostic = {
      A64_FIRMWARE_ROLE_NONE, A64_FIRMWARE_ISSUE_NONE};
  a64_media_diagnostic media_diagnostic = {A64_MEDIA_ISSUE_NONE};
  const a64_status boot_status =
      a64_machine_boot_firmware(&candidate, firmware, &firmware_diagnostic);
  if (boot_status != A64_OK) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: %s firmware boot failed: %s\n",
               a64_firmware_role_name(firmware_diagnostic.role),
               a64_firmware_issue_name(firmware_diagnostic.issue));
    a64_machine_destroy(&candidate);
    return NULL;
  }
  if (a64_machine_load_prg(candidate, prg, prg_size, &media_diagnostic) !=
          A64_OK ||
      media_diagnostic.issue != A64_MEDIA_ISSUE_NONE) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: PRG refused: %s\n",
               a64_media_issue_name(media_diagnostic.issue));
    a64_machine_destroy(&candidate);
    return NULL;
  }
  if (!a64_schedule_run(candidate)) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: BASIC RUN input scheduling failed\n");
    a64_machine_destroy(&candidate);
    return NULL;
  }
  return candidate;
}

static void a64_commit_session(a64_machine *machine, uint8_t *prg,
                               size_t prg_size,
                               const struct a64_firmware_storage *storage,
                               a64_libretro_media_kind media_kind) {
  a64_machine_destroy(&a64_state.machine);
  free(a64_state.prg);
  a64_state.machine = machine;
  a64_state.prg = prg;
  a64_state.prg_size = prg_size;
  a64_state.firmware_storage = *storage;
  a64_bind_firmware(&a64_state.firmware_storage, &a64_state.firmware);
  a64_state.startup_runs = media_kind == A64_LIBRETRO_MEDIA_PRG
                               ? A64_LIBRETRO_STARTUP_RUNS
                               : 0U;
  a64_state.media_kind = media_kind;
  a64_state.cpu_halt_reported = 0U;
  a64_audio_queue_reset();
}

static int16_t a64_key(unsigned key) {
  if (a64_input_state_callback == NULL) {
    return 0;
  }
  return a64_input_state_callback(0U, RETRO_DEVICE_KEYBOARD, 0U, key);
}

static void a64_add_key(a64_input_state *input, unsigned key, unsigned row,
                        uint8_t bit) {
  if (a64_key(key) != 0) {
    input->keyboard_rows[row] |= bit;
  }
}

static uint8_t a64_joypad(unsigned port, unsigned id) {
  return a64_input_state_callback != NULL &&
                 a64_input_state_callback(port, RETRO_DEVICE_JOYPAD, 0U, id) != 0
             ? UINT8_C(1)
             : UINT8_C(0);
}

static uint8_t a64_joypad_snapshot(unsigned port) {
  uint8_t joystick = 0U;
  joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_UP) << 0U);
  joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_DOWN) << 1U);
  joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_LEFT) << 2U);
  joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_RIGHT) << 3U);
  joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_B) << 4U);
  return joystick;
}

static a64_input_state a64_poll_snapshot(void) {
  a64_input_state input = {0};
  unsigned port;
  if (a64_state.media_kind == A64_LIBRETRO_MEDIA_CRT) {
    if (a64_state.port_device[0] == RETRO_DEVICE_JOYPAD) {
      input.joystick_port2 = a64_joypad_snapshot(0U);
    }
    if (a64_state.port_device[1] == RETRO_DEVICE_JOYPAD) {
      input.joystick_port1 = a64_joypad_snapshot(1U);
    }
    return input;
  }
  for (port = 0U; port < 2U; ++port) {
    uint8_t *joystick = port == 0U ? &input.joystick_port1
                                   : &input.joystick_port2;
    if (a64_state.port_device[port] != RETRO_DEVICE_JOYPAD) {
      continue;
    }
    *joystick |= a64_joypad_snapshot(port);
  }
  a64_add_key(&input, RETROK_RETURN, 0U, UINT8_C(0x02));
  a64_add_key(&input, RETROK_SPACE, 7U, UINT8_C(0x10));
  a64_add_key(&input, RETROK_w, 1U, UINT8_C(0x02));
  a64_add_key(&input, RETROK_a, 1U, UINT8_C(0x04));
  a64_add_key(&input, RETROK_s, 1U, UINT8_C(0x20));
  a64_add_key(&input, RETROK_d, 2U, UINT8_C(0x04));
  return input;
}

/* Labels name the control only: cartridges and PRG media map ports
 * differently, so no label claims a guest port. */
static void a64_describe_input(void) {
#define A64_PAD(port, id, label) {port, RETRO_DEVICE_JOYPAD, 0U, id, label}
#define A64_PAD_CONTROLS(port)                              \
  A64_PAD(port, RETRO_DEVICE_ID_JOYPAD_UP, "Up"),           \
      A64_PAD(port, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down"),   \
      A64_PAD(port, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left"),   \
      A64_PAD(port, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right"), \
      A64_PAD(port, RETRO_DEVICE_ID_JOYPAD_B, "Fire")
  static struct retro_input_descriptor descriptors[] = {
      A64_PAD_CONTROLS(0U), A64_PAD_CONTROLS(1U), {0U, 0U, 0U, 0U, NULL}};
#undef A64_PAD_CONTROLS
#undef A64_PAD
  if (a64_environment != NULL) {
    (void)a64_environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS,
                          descriptors);
  }
}

static int a64_negotiate_pixel_format(void) {
  enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
  if (a64_environment != NULL &&
      a64_environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &a64_log)) {
    /* The optional logger is cached for actionable frontend diagnostics. */
  }
  if (a64_environment == NULL ||
      !a64_environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: frontend refused XRGB8888 pixel format\n");
    return 0;
  }
  return 1;
}

unsigned retro_api_version(void) { return RETRO_API_VERSION; }

void retro_set_environment(retro_environment_t callback) {
  a64_environment = callback;
}

void retro_set_video_refresh(retro_video_refresh_t callback) {
  a64_video_refresh = callback;
}

void retro_set_audio_sample(retro_audio_sample_t callback) {
  a64_audio_sample = callback;
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) {
  a64_audio_sample_batch = callback;
}

void retro_set_input_poll(retro_input_poll_t callback) {
  a64_input_poll = callback;
}

void retro_set_input_state(retro_input_state_t callback) {
  a64_input_state_callback = callback;
}

void retro_init(void) {
  a64_state.port_device[0] = RETRO_DEVICE_JOYPAD;
  a64_state.port_device[1] = RETRO_DEVICE_JOYPAD;
  a64_log = NULL;
  a64_audio_queue_reset();
  if (a64_environment != NULL) {
    (void)a64_environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &a64_log);
  }
}

void retro_deinit(void) {
  a64_machine_destroy(&a64_state.machine);
  free(a64_state.prg);
  a64_state.prg = NULL;
  a64_state.prg_size = 0U;
  a64_state.firmware = (a64_firmware_set){0};
  a64_state.firmware_storage = (struct a64_firmware_storage){0};
  a64_state.startup_runs = 0U;
  a64_state.media_kind = A64_LIBRETRO_MEDIA_NONE;
  a64_state.cpu_halt_reported = 0U;
  a64_log = NULL;
  a64_audio_queue_reset();
}

void retro_get_system_info(struct retro_system_info *info) {
  if (info == NULL) {
    return;
  }
  info->library_name = "admiral64";
  info->library_version = A64_VERSION;
  info->valid_extensions = "prg|crt";
  info->need_fullpath = false;
  info->block_extract = true;
}

void retro_get_system_av_info(struct retro_system_av_info *info) {
  if (info == NULL) {
    return;
  }
  info->geometry.base_width = A64_FRAME_WIDTH;
  info->geometry.base_height = A64_FRAME_HEIGHT;
  info->geometry.max_width = A64_FRAME_WIDTH;
  info->geometry.max_height = A64_FRAME_HEIGHT;
  info->geometry.aspect_ratio = 0.0F;
  info->timing.fps = (double)A64_GUEST_CLOCK_HZ /
                     (double)A64_PAL_CYCLES_PER_FRAME;
  info->timing.sample_rate = (double)A64_AUDIO_SAMPLE_RATE_HZ;
}

void retro_set_controller_port_device(unsigned port, unsigned device) {
  if (port < 2U) {
    a64_state.port_device[port] =
        device == RETRO_DEVICE_JOYPAD ? RETRO_DEVICE_JOYPAD : RETRO_DEVICE_NONE;
  }
}

void retro_reset(void) {
  a64_machine *candidate;
  uint8_t *prg_copy;
  a64_audio_queue_reset();
  if (a64_state.machine == NULL) {
    return;
  }
  if (a64_state.media_kind == A64_LIBRETRO_MEDIA_CRT) {
    if (a64_machine_reset(a64_state.machine) != A64_OK) {
      a64_report(RETRO_LOG_ERROR,
                 "admiral64: retained C64GS cartridge reset failed\n");
    }
    a64_state.startup_runs = 0U;
    a64_state.cpu_halt_reported = 0U;
    return;
  }
  if (a64_state.media_kind != A64_LIBRETRO_MEDIA_PRG ||
      a64_state.prg == NULL ||
      a64_state.prg_size == 0U) {
    return;
  }
  prg_copy = (uint8_t *)malloc(a64_state.prg_size);
  if (prg_copy == NULL) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: reset could not allocate owned PRG bytes\n");
    return;
  }
  memcpy(prg_copy, a64_state.prg, a64_state.prg_size);
  candidate = a64_create_session(&a64_state.firmware, prg_copy,
                                 a64_state.prg_size);
  if (candidate == NULL) {
    free(prg_copy);
    return;
  }
  a64_commit_session(candidate, prg_copy, a64_state.prg_size,
                     &a64_state.firmware_storage, A64_LIBRETRO_MEDIA_PRG);
}

void retro_run(void) {
  int16_t mono[A64_LIBRETRO_MAX_FIRMWARE_BYTES / 8U];
  int16_t stereo[(A64_LIBRETRO_MAX_FIRMWARE_BYTES / 8U) * 2U];
  a64_advance_result result = {0U, 0U, 0U};
  size_t sample;
  int frozen;
  if (a64_state.machine == NULL) {
    return;
  }
  if (a64_input_poll != NULL) {
    a64_input_poll();
  }
  if (a64_state.startup_runs != 0U) {
    --a64_state.startup_runs;
  } else {
    const a64_input_state snapshot = a64_poll_snapshot();
    const uint64_t event_cycle =
        a64_machine_guest_cycles(a64_state.machine) + 1U;
    if (a64_machine_schedule_input(a64_state.machine, event_cycle, &snapshot) !=
        A64_OK) {
      a64_report(RETRO_LOG_ERROR,
                 "admiral64: frontend input snapshot could not be scheduled\n");
      return;
    }
  }
  /* The halting frame is still presented; later frames keep it and are silent. */
  frozen = a64_state.cpu_halt_reported != 0U;
  /* A successful advance guarantees produced <= capacity (see the static
   * assert above), so only the failure and frame-validity cases are checked. */
  if (a64_machine_advance_av(a64_state.machine, A64_LIBRETRO_FRAME_CYCLES,
                             mono, sizeof(mono) / sizeof(mono[0]),
                             &result) != A64_OK ||
      result.frame_valid == 0U) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: bounded PAL frame advance failed\n");
    return;
  }
  a64_report_halt();
  for (sample = 0U; sample < result.audio_samples_produced; ++sample) {
    stereo[sample * 2U] = frozen ? 0 : mono[sample];
    stereo[sample * 2U + 1U] = stereo[sample * 2U];
  }
  if (a64_audio_sample_batch != NULL) {
    if (a64_state.audio_queue_count == 0U) {
      size_t accepted =
          a64_audio_sample_batch(stereo, result.audio_samples_produced);
      if (accepted > result.audio_samples_produced) {
        accepted = result.audio_samples_produced;
      }
      a64_audio_queue_append(stereo + accepted * 2U,
                             result.audio_samples_produced - accepted);
    } else {
      size_t accepted;
      a64_audio_queue_append(stereo, result.audio_samples_produced);
      accepted = a64_audio_sample_batch(a64_state.audio_queue,
                                        a64_state.audio_queue_count);
      if (accepted > a64_state.audio_queue_count) {
        accepted = a64_state.audio_queue_count;
      }
      a64_audio_queue_consume(accepted);
    }
  } else if (a64_audio_sample != NULL) {
    /* The single-sample path drains the queue before the new frame. */
    while (a64_state.audio_queue_count != 0U) {
      a64_audio_sample(a64_state.audio_queue[0], a64_state.audio_queue[1]);
      a64_audio_queue_consume(1U);
    }
    for (sample = 0U; sample < result.audio_samples_produced; ++sample) {
      a64_audio_sample(stereo[sample * 2U], stereo[sample * 2U + 1U]);
    }
  }
  if (a64_video_refresh == NULL) {
    return;
  }
  if (!frozen) {
    const size_t pixels = (size_t)A64_FRAME_WIDTH * A64_FRAME_HEIGHT;
    if (a64_machine_copy_frame_rgb24(a64_state.machine, a64_rgb24,
                                     sizeof(a64_rgb24),
                                     A64_FRAME_WIDTH * 3U) != A64_OK) {
      return;
    }
    for (sample = 0U; sample < pixels; ++sample) {
      const size_t offset = sample * 3U;
      a64_xrgb8888[sample] = ((uint32_t)a64_rgb24[offset] << 16U) |
                             ((uint32_t)a64_rgb24[offset + 1U] << 8U) |
                             (uint32_t)a64_rgb24[offset + 2U];
    }
  }
  a64_video_refresh(a64_xrgb8888, A64_FRAME_WIDTH, A64_FRAME_HEIGHT,
                    A64_FRAME_WIDTH * sizeof(a64_xrgb8888[0]));
}

size_t retro_serialize_size(void) { return 0U; }
bool retro_serialize(void *data, size_t size) {
  (void)data;
  (void)size;
  return false;
}
bool retro_unserialize(const void *data, size_t size) {
  (void)data;
  (void)size;
  return false;
}
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char *code) {
  (void)index;
  (void)enabled;
  (void)code;
}

bool retro_load_game(const struct retro_game_info *game) {
  struct a64_firmware_storage storage = {0};
  a64_firmware_set firmware = {0};
  a64_machine *candidate = NULL;
  uint8_t *prg_copy;
  a64_crt_spans spans = {0};
  const int is_crt = a64_game_is_crt(game);
  if (game == NULL || game->data == NULL || game->size == 0U) {
    a64_report(RETRO_LOG_ERROR, "admiral64: bounded game data is required\n");
    return false;
  }
  if (is_crt) {
    const char *parse_error = a64_parse_crt((const uint8_t *)game->data,
                                            game->size, &spans);
    if (parse_error != NULL) {
      a64_report(RETRO_LOG_ERROR, "admiral64: CRT refused: %s\n", parse_error);
      return false;
    }
  } else if (game->size > A64_LIBRETRO_MAX_PRG_BYTES) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: PRG is missing, truncated, or exceeds the bounded limit\n");
    return false;
  }
  if (!a64_negotiate_pixel_format()) {
    return false;
  }
  if (is_crt) {
    a64_firmware_diagnostic diagnostic = {
        A64_FIRMWARE_ROLE_NONE, A64_FIRMWARE_ISSUE_NONE};
    /* The bank views are passed only when the route assembled them: the 8 KiB,
     * 16 KiB and Ultimax shape checks refuse a non-NULL banks pointer. */
    const a64_rom_view *banks =
        spans.bank_count != 0U ? spans.banks : NULL;
    const a64_cartridge_image image = a64_cartridge_image_initialize(
        spans.layout, (a64_rom_view){spans.roml, A64_ROML_ROM_BYTES},
        (a64_rom_view){spans.romh,
                       spans.romh != NULL ? A64_ROMH_ROM_BYTES : 0U},
        banks, spans.bank_count);
    const a64_status status =
        a64_load_cartridge_firmware(&storage, &firmware)
            ? a64_machine_boot_cartridge_image(&candidate, &firmware, &image,
                                               &diagnostic)
            : A64_INVALID_ARGUMENT;
    if (status != A64_OK) {
      if (diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_CARTRIDGE) {
        a64_report(RETRO_LOG_ERROR,
                   "admiral64: CRT refused: machine rejected ROML vector or autostart signature\n");
      } else if (diagnostic.issue != A64_FIRMWARE_ISSUE_NONE) {
        a64_report(RETRO_LOG_ERROR,
                   "admiral64: CRT boot failed: %s firmware: %s\n",
                   a64_firmware_role_name(diagnostic.role),
                   a64_firmware_issue_name(diagnostic.issue));
      }
      a64_machine_destroy(&candidate);
      return false;
    }
    a64_commit_session(candidate, NULL, 0U, &storage,
                       A64_LIBRETRO_MEDIA_CRT);
    a64_describe_input();
    return true;
  }
  if (!a64_load_firmware(&storage, &firmware)) {
    return false;
  }
  prg_copy = (uint8_t *)malloc(game->size);
  if (prg_copy == NULL) {
    a64_report(RETRO_LOG_ERROR, "admiral64: PRG copy allocation failed\n");
    return false;
  }
  memcpy(prg_copy, game->data, game->size);
  candidate = a64_create_session(&firmware, prg_copy, game->size);
  if (candidate == NULL) {
    free(prg_copy);
    return false;
  }
  a64_commit_session(candidate, prg_copy, game->size, &storage,
                     A64_LIBRETRO_MEDIA_PRG);
  a64_describe_input();
  return true;
}

bool retro_load_game_special(unsigned game_type,
                             const struct retro_game_info *info,
                             size_t num_info) {
  (void)game_type;
  (void)info;
  (void)num_info;
  return false;
}

void retro_unload_game(void) {
  a64_machine_destroy(&a64_state.machine);
  free(a64_state.prg);
  a64_state.prg = NULL;
  a64_state.prg_size = 0U;
  a64_state.firmware = (a64_firmware_set){0};
  a64_state.firmware_storage = (struct a64_firmware_storage){0};
  a64_state.startup_runs = 0U;
  a64_state.media_kind = A64_LIBRETRO_MEDIA_NONE;
  a64_state.cpu_halt_reported = 0U;
  a64_audio_queue_reset();
}

unsigned retro_get_region(void) { return RETRO_REGION_PAL; }
void *retro_get_memory_data(unsigned id) {
  (void)id;
  return NULL;
}
size_t retro_get_memory_size(unsigned id) {
  (void)id;
  return 0U;
}
