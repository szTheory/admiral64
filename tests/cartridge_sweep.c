/* Sweep cartridges through a libretro core, one process each.
 *
 * usage: cartridge_sweep CORE SYSTEM_DIR OUT_DIR [--timeout SECONDS]
 *          [--frames N] CRT...
 *        cartridge_sweep --self-test CORE
 *
 * OUT_DIR/results.tsv gets one row per cartridge. Stdout carries counts only,
 * so file names appear nowhere but in that file. The rungs say what was
 * observed; none of them says that a cartridge works. */
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L

#include "integrations/libretro/libretro.h"
#include "tests/fixtures/cartridge_kernal.h"

#include <admiral64/machine.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_TIMEOUT_SECONDS 300UL
#define DEFAULT_FRAMES 1800UL
#define MAX_CARTRIDGE_BYTES ((size_t)4U * 1024U * 1024U)
#define NEUTRAL_FRAMES 140UL
#define STEP_FRAMES 16UL
#define PATH_BYTES 4096U
#define FAULT_BYTES 256U
#define HASH_SEED UINT64_C(1469598103934665603)
#define HASH_PRIME UINT64_C(1099511628211)
#define CRT_CHIP_HEADER_BYTES 16U
#define CRT_BYTES (64U + CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES)
#define SECOND_CHIP_OFFSET (64U + CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES)
#define CRT_16K_BYTES \
  (64U + 2U * (CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES))
#define CRT_16K_SINGLE_BYTES \
  (64U + CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES)
#define CRT_MAGIC_DESK_BYTES \
  (64U + 3U * (CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES))
#define ARRAY_LENGTH(array) (sizeof(array) / sizeof((array)[0]))

#define PAD(id) (1U << RETRO_DEVICE_ID_JOYPAD_##id)

static const char *const rung_names[] = {"refused",     "admitted", "video",
                                         "non-uniform", "audio",    "input"};

/* Written by the child, read by the parent, so it survives a killed child. */
typedef struct outcome {
  int admitted;
  int video;
  int nonuniform;
  int audio;
  int input;
  uint64_t video_hash;
  uint64_t audio_hash;
  char layout[24];
  char fault[FAULT_BYTES];
} outcome;

typedef struct core_api {
  void (*set_environment)(retro_environment_t);
  void (*set_video_refresh)(retro_video_refresh_t);
  void (*set_audio_sample)(retro_audio_sample_t);
  void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
  void (*set_input_poll)(retro_input_poll_t);
  void (*set_input_state)(retro_input_state_t);
  void (*init)(void);
  void (*deinit)(void);
  void (*run)(void);
  bool (*load_game)(const struct retro_game_info *);
  void (*unload_game)(void);
} core_api;

typedef struct sweep_options {
  const char *core_path;
  const char *system_directory;
  const char *out_directory;
  unsigned long timeout;
  unsigned long frames;
  char *const *cartridges;
  size_t count;
} sweep_options;

/* Child process state. */
static core_api api;
static const char *system_directory;
static outcome *live;
static unsigned pad_state;
static char last_error[FAULT_BYTES];
static int scheduled;

/* Set only by the self-test: cartridges whose child must end abnormally. */
static const char *planted_signal;
static const char *planted_status;
/* Cartridges whose child must end during the control pass, after that pass
 * has observed sound. */
static const char *planted_control[2];
static int planted_in_control;
/* Set only by the self-test: a cartridge whose classified layout is
 * deliberately wrong, proving the layout assertion reads the classifier. */
static const char *planted_layout_name;
static const char *planted_layout;

static void log_callback(enum retro_log_level level, const char *format, ...) {
  if (level == RETRO_LOG_ERROR) {
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(last_error, sizeof(last_error), format, arguments);
    va_end(arguments);
    last_error[strcspn(last_error, "\t\n")] = '\0';
  }
}

static bool environment_callback(unsigned command, void *data) {
  switch (command) {
  case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    *(const char **)data = system_directory;
    return true;
  case RETRO_ENVIRONMENT_SET_MESSAGE:
    return true;
  case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
    return *(const enum retro_pixel_format *)data ==
           RETRO_PIXEL_FORMAT_XRGB8888;
  case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
    ((struct retro_log_callback *)data)->log = log_callback;
    return true;
  default:
    return false;
  }
}

/* The core reports a halt once, as an error that names opcode and address. */
static void record_halt(void) {
  const char *halt = strstr(last_error, "undocumented opcode $");
  unsigned opcode = 0U;
  unsigned address = 0U;
  if (halt != NULL && strcmp(live->fault, "none") == 0 &&
      sscanf(halt, "undocumented opcode $%2X at $%4X", &opcode, &address) ==
          2) {
    (void)snprintf(live->fault, sizeof(live->fault), "halted $%02X@$%04X",
                   opcode, address);
  }
}

static void record_refusal(void) {
  const char *reason = last_error;
  static const char *const prefixes[] = {"admiral64: ", "CRT refused: "};
  for (size_t i = 0U; i < ARRAY_LENGTH(prefixes); ++i) {
    const size_t length = strlen(prefixes[i]);
    if (strncmp(reason, prefixes[i], length) == 0) {
      reason += length;
    }
  }
  (void)snprintf(live->fault, sizeof(live->fault), "refused: %.200s",
                 *reason != '\0' ? reason : "no reason given");
}

static void video_callback(const void *data, unsigned width, unsigned height,
                           size_t pitch) {
  uint64_t hash = live->video_hash;
  uint32_t first = 0U;
  if (data == NULL) {
    return;
  }
  for (unsigned y = 0U; y < height; ++y) {
    const uint8_t *row = (const uint8_t *)data + (size_t)y * pitch;
    for (unsigned x = 0U; x < width; ++x) {
      uint32_t pixel;
      memcpy(&pixel, row + (size_t)x * sizeof(pixel), sizeof(pixel));
      if (x == 0U && y == 0U) {
        first = pixel;
      } else if (pixel != first) {
        live->nonuniform = 1;
      }
      hash = (hash ^ pixel) * HASH_PRIME;
    }
  }
  live->video = 1;
  live->video_hash = hash;
}

static void audio_frame(int16_t left, int16_t right) {
  if (left != 0 || right != 0) {
    live->audio = 1;
  }
  live->audio_hash = (live->audio_hash ^ (uint16_t)left) * HASH_PRIME;
  live->audio_hash = (live->audio_hash ^ (uint16_t)right) * HASH_PRIME;
}

static size_t audio_batch_callback(const int16_t *data, size_t frames) {
  for (size_t index = 0U; index < frames; ++index) {
    audio_frame(data[index * 2U], data[index * 2U + 1U]);
  }
  return frames;
}

static void input_poll_callback(void) {}

static int16_t input_state_callback(unsigned port, unsigned device,
                                    unsigned index, unsigned id) {
  if (port != 0U || device != RETRO_DEVICE_JOYPAD || index != 0U || id >= 16U) {
    return 0;
  }
  return (int16_t)((pad_state >> id) & 1U);
}

/* The fixed schedule for frontend pad index 0. */
static unsigned scheduled_pad(unsigned long frame) {
  static const unsigned lead[] = {
      PAD(B), 0U, PAD(RIGHT), PAD(LEFT), PAD(UP), PAD(DOWN),
      PAD(B) | PAD(RIGHT), 0U};
  static const unsigned tail[] = {0U,        PAD(B),    0U,     PAD(RIGHT),
                                  PAD(B),    PAD(LEFT), PAD(UP), PAD(B),
                                  PAD(DOWN)};
  if (frame < NEUTRAL_FRAMES) {
    return 0U;
  }
  const unsigned long step = (frame - NEUTRAL_FRAMES) / STEP_FRAMES;
  if (step < ARRAY_LENGTH(lead)) {
    return lead[step];
  }
  return tail[(step - ARRAY_LENGTH(lead)) % ARRAY_LENGTH(tail)];
}

static int load_symbol(void *handle, void *destination, const char *name) {
  void *symbol = dlsym(handle, name);
  if (symbol == NULL) {
    return 0;
  }
  memcpy(destination, &symbol, sizeof(symbol));
  return 1;
}

static int load_api(const char *path) {
  void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  return handle != NULL &&
         load_symbol(handle, &api.set_environment, "retro_set_environment") &&
         load_symbol(handle, &api.set_video_refresh,
                     "retro_set_video_refresh") &&
         load_symbol(handle, &api.set_audio_sample, "retro_set_audio_sample") &&
         load_symbol(handle, &api.set_audio_sample_batch,
                     "retro_set_audio_sample_batch") &&
         load_symbol(handle, &api.set_input_poll, "retro_set_input_poll") &&
         load_symbol(handle, &api.set_input_state, "retro_set_input_state") &&
         load_symbol(handle, &api.init, "retro_init") &&
         load_symbol(handle, &api.deinit, "retro_deinit") &&
         load_symbol(handle, &api.run, "retro_run") &&
         load_symbol(handle, &api.load_game, "retro_load_game") &&
         load_symbol(handle, &api.unload_game, "retro_unload_game");
}

static uint8_t *read_cartridge(const char *path, size_t *size) {
  FILE *file = fopen(path, "rb");
  uint8_t *bytes = (uint8_t *)malloc(MAX_CARTRIDGE_BYTES + 1U);
  if (file == NULL || bytes == NULL) {
    if (file != NULL) {
      (void)fclose(file);
    }
    free(bytes);
    return NULL;
  }
  *size = fread(bytes, 1U, MAX_CARTRIDGE_BYTES + 1U, file);
  const int failed = ferror(file);
  if (fclose(file) != 0 || failed != 0 || *size > MAX_CARTRIDGE_BYTES) {
    free(bytes);
    return NULL;
  }
  return bytes;
}

static uint16_t read_be16(const uint8_t *bytes) {
  return (uint16_t)(((uint16_t)bytes[0] << 8U) | (uint16_t)bytes[1]);
}

static uint32_t read_be32(const uint8_t *bytes) {
  return ((uint32_t)bytes[0] << 24U) | ((uint32_t)bytes[1] << 16U) |
         ((uint32_t)bytes[2] << 8U) | (uint32_t)bytes[3];
}

/* One CHIP packet header at OFFSET matches the authored shape and loads at
 * LOAD. Every field is checked against the file length before it is read. */
static int chip_matches(const uint8_t *bytes, size_t size, size_t offset,
                        uint16_t load) {
  const uint8_t *chip;
  if (size < offset + CRT_CHIP_HEADER_BYTES) {
    return 0;
  }
  chip = bytes + offset;
  return memcmp(chip, "CHIP", 4U) == 0 &&
         read_be32(chip + 4U) ==
             (uint32_t)(CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES) &&
         read_be16(chip + 8U) == 0U && read_be16(chip + 10U) == 0U &&
         read_be16(chip + 12U) == load &&
         read_be16(chip + 14U) == (uint16_t)A64_ROML_ROM_BYTES;
}

/* One 16 KiB ROM CHIP packet at OFFSET: it declares 16 + 16384 bytes, uses
 * ROM type 0 and bank 0, loads at $8000 and holds both 8192-byte halves. */
static int chip_matches_16k_single(const uint8_t *bytes, size_t size) {
  const uint8_t *chip;
  if (size < 64U + CRT_CHIP_HEADER_BYTES) {
    return 0;
  }
  chip = bytes + 64U;
  return memcmp(chip, "CHIP", 4U) == 0 &&
         read_be32(chip + 4U) ==
             (uint32_t)(CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES) &&
         read_be16(chip + 8U) == 0U && read_be16(chip + 10U) == 0U &&
         read_be16(chip + 12U) == UINT16_C(0x8000) &&
         read_be16(chip + 14U) == (uint16_t)(2U * A64_ROML_ROM_BYTES);
}

/* True when every one of the COUNT bytes at BYTES is zero. */
static int bytes_are_zero(const uint8_t *bytes, size_t count) {
  for (size_t i = 0U; i < count; ++i) {
    if (bytes[i] != 0U) {
      return 0;
    }
  }
  return 1;
}

/* The exact accepted Ultimax shape: 16480 bytes with one CHIP at $8000 and a
 * second at $E000. A single 16 KiB CHIP or any other layout is not Ultimax. */
static int chip_matches_ultimax(const uint8_t *bytes, size_t size) {
  return size == CRT_16K_BYTES &&
         chip_matches(bytes, size, 64U, UINT16_C(0x8000)) &&
         chip_matches(bytes, size, SECOND_CHIP_OFFSET, UINT16_C(0xE000));
}

/* Mirror the decoder's acceptance: hardware type 19 selects Magic Desk and the
 * EXROM/GAME pair is ignored, matching VICE. Zero reserved header bytes and a
 * contiguous run of distinct 8208-byte ROM CHIP packets declaring banks 0..N-1
 * for 2 <= N <= 64, in any packet order and at any load address, are required.
 * Keeping this in step with a64_parse_crt_magic_desk is what lets the sweep
 * name the layout the core actually plays; an exact-shape-only match would
 * report a playable 2-bank or 4-bank cartridge as `refused-chip`. */
static int magic_desk_shape_matches(const uint8_t *bytes, size_t size) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t chip = CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  unsigned seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset = 64U;
  size_t highest = 0U;
  unsigned count = 0U;
  if (read_be16(bytes + 0x16U) != UINT16_C(19) ||
      !bytes_are_zero(bytes + 0x1AU, 6U)) {
    return 0;
  }
  memset(seen, 0, sizeof(seen));
  while (offset + chip <= size) {
    const uint16_t bank = read_be16(bytes + offset + 10U);
    if (memcmp(bytes + offset, chip_signature, sizeof(chip_signature)) != 0 ||
        read_be32(bytes + offset + 4U) !=
            (uint32_t)(CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES) ||
        read_be16(bytes + offset + 8U) != 0U ||
        (size_t)bank >= A64_CARTRIDGE_MAX_BANKS || seen[bank] != 0U ||
        read_be16(bytes + offset + 14U) != (uint16_t)A64_ROML_ROM_BYTES) {
      return 0;
    }
    seen[bank] = 1U;
    count += 1U;
    if ((size_t)bank > highest) {
      highest = (size_t)bank;
    }
    offset += chip;
  }
  if (offset != size || count < 2U) {
    return 0;
  }
  for (size_t index = 0U; index <= highest; ++index) {
    if (seen[index] == 0U) {
      return 0;
    }
  }
  return 1;
}

/* Classify a cartridge from its raw header in the parent, never from the core
 * log or the child, so a killed child cannot erase or forge the layout. The
 * order matches the decoder's precedence. */
static void classify_file(const char *path, char *out, size_t capacity) {
  static const char signature[] = "C64 CARTRIDGE   ";
  const char *name = strrchr(path, '/');
  const char *tag = "refused-header";
  size_t size = 0U;
  uint8_t *bytes = read_cartridge(path, &size);
  name = name == NULL ? path : name + 1;
  if (bytes != NULL && size >= 64U && memcmp(bytes, signature, 16U) == 0 &&
      read_be32(bytes + 0x10U) == 64U) {
    const uint8_t exrom = bytes[0x18U];
    const uint8_t game = bytes[0x19U];
    if (read_be16(bytes + 0x14U) != UINT16_C(0x0100)) {
      tag = "refused-version";
    } else if (read_be16(bytes + 0x16U) == UINT16_C(19)) {
      tag = magic_desk_shape_matches(bytes, size) ? "magic-desk"
                                                  : "refused-chip";
    } else if (exrom == 1U && game == 0U) {
      if (read_be16(bytes + 0x16U) != 0U) {
        tag = "bank-switched";
      } else {
        tag = size == CRT_16K_BYTES && bytes_are_zero(bytes + 0x1AU, 6U) &&
                      chip_matches_ultimax(bytes, size)
                  ? "ultimax"
                  : "refused-chip";
      }
    } else if (!((exrom == 0U && game == 1U) || (exrom == 0U && game == 0U))) {
      tag = "refused-mode";
    } else if (read_be16(bytes + 0x16U) != 0U) {
      tag = "bank-switched";
    } else if (exrom == 0U && game == 1U) {
      tag = size == CRT_BYTES && bytes_are_zero(bytes + 0x1AU, 6U) &&
                    chip_matches(bytes, size, 64U, UINT16_C(0x8000))
                ? "roml-8k"
                : "refused-chip";
    } else {
      tag = bytes_are_zero(bytes + 0x1AU, 6U) &&
                    ((size == CRT_16K_BYTES &&
                      chip_matches(bytes, size, 64U, UINT16_C(0x8000)) &&
                      chip_matches(bytes, size, SECOND_CHIP_OFFSET,
                                   UINT16_C(0xA000))) ||
                     (size == CRT_16K_SINGLE_BYTES &&
                      chip_matches_16k_single(bytes, size)))
                ? "roml-romh-16k"
                : "refused-chip";
    }
  }
  free(bytes);
  if (planted_layout_name != NULL && planted_layout != NULL &&
      strcmp(name, planted_layout_name) == 0) {
    tag = planted_layout;
  }
  (void)snprintf(out, capacity, "%s", tag);
}

/* Cold-load the cartridge and run every frame, either following the schedule
 * or with the pad always released. */
static int run_pass(const struct retro_game_info *game, unsigned long frames) {
  last_error[0] = '\0';
  live->video_hash = HASH_SEED;
  live->audio_hash = HASH_SEED;
  if (!api.load_game(game)) {
    return 0;
  }
  live->admitted = 1;
  for (unsigned long frame = 0U; frame < frames; ++frame) {
    pad_state = scheduled != 0 ? scheduled_pad(frame) : 0U;
    api.run();
    if (scheduled == 0 && planted_in_control != 0) {
      audio_frame(1, 1);
      (void)raise(SIGKILL);
    }
    if (scheduled != 0) {
      record_halt();
    }
  }
  api.unload_game();
  return 1;
}

static void run_cartridge(const sweep_options *options, const char *path) {
  const char *name = strrchr(path, '/');
  size_t size = 0U;
  uint8_t *bytes = read_cartridge(path, &size);
  name = name == NULL ? path : name + 1;
  if (planted_signal != NULL && strcmp(name, planted_signal) == 0) {
    (void)raise(SIGKILL);
  }
  if (planted_status != NULL && strcmp(name, planted_status) == 0) {
    _exit(3);
  }
  for (size_t i = 0U; i < ARRAY_LENGTH(planted_control); ++i) {
    if (planted_control[i] != NULL && strcmp(name, planted_control[i]) == 0) {
      planted_in_control = 1;
    }
  }
  if (bytes == NULL || !load_api(options->core_path)) {
    (void)snprintf(live->fault, sizeof(live->fault), "refused: unreadable");
    free(bytes);
    return;
  }
  const struct retro_game_info game = {
      .path = "sweep.crt", .data = bytes, .size = size, .meta = NULL};
  system_directory = options->system_directory;
  api.set_environment(environment_callback);
  api.set_video_refresh(video_callback);
  api.set_audio_sample(audio_frame);
  api.set_audio_sample_batch(audio_batch_callback);
  api.set_input_poll(input_poll_callback);
  api.set_input_state(input_state_callback);
  api.init();
  scheduled = 1;
  if (run_pass(&game, options->frames)) {
    /* The control decides "input": the same run with the pad released must
     * give another picture. It writes to a private record, so the shared row
     * holds the scheduled run even if this child dies during the control. */
    static outcome control_outcome;
    outcome *shared = live;
    control_outcome = *shared;
    live = &control_outcome;
    scheduled = 0;
    const int control = run_pass(&game, options->frames);
    live = shared;
    live->input =
        control != 0 && control_outcome.video_hash != live->video_hash;
  } else {
    record_refusal();
  }
  api.deinit();
  free(bytes);
}

static unsigned highest_rung(const outcome *result) {
  const int flags[] = {result->admitted, result->video, result->nonuniform,
                       result->audio, result->input};
  unsigned rung = 0U;
  for (unsigned i = 0U; i < ARRAY_LENGTH(flags); ++i) {
    if (flags[i] != 0) {
      rung = i + 1U;
    }
  }
  return rung;
}

/* Wait for the child, and kill it when the deadline passes. The parent holds
 * the deadline, so a signal disposition or mask inherited from the caller, or
 * changed by the core, cannot lift it. */
static int wait_child(pid_t child, unsigned long timeout, int *status,
                      int *expired) {
  const struct timespec pause = {.tv_sec = 0, .tv_nsec = 10000000L};
  struct timespec start;
  struct timespec now;
  pid_t waited = 0;
  *expired = 0;
  if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
    (void)kill(child, SIGKILL);
    (void)waitpid(child, status, 0);
    return 0;
  }
  while ((waited = waitpid(child, status, WNOHANG)) == 0) {
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
        (unsigned long)(now.tv_sec - start.tv_sec) > timeout ||
        ((unsigned long)(now.tv_sec - start.tv_sec) == timeout &&
         now.tv_nsec >= start.tv_nsec)) {
      (void)kill(child, SIGKILL);
      *expired = 1;
      return waitpid(child, status, 0) == child;
    }
    (void)nanosleep(&pause, NULL);
  }
  return waited == child;
}

static void sweep_one(const sweep_options *options, const char *path,
                      outcome *result) {
  int status = 0;
  memset(result, 0, sizeof(*result));
  result->video_hash = HASH_SEED;
  result->audio_hash = HASH_SEED;
  (void)snprintf(result->fault, sizeof(result->fault), "none");
  (void)fflush(NULL);
  const pid_t child = fork();
  if (child == 0) {
    live = result;
    run_cartridge(options, path);
    _exit(0);
  }
  int expired = 0;
  const int waited =
      child > 0 && wait_child(child, options->timeout, &status, &expired);
  if (waited && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
    return;
  }
  /* A halt the child recorded before it ended stays the first fault. */
  if (strcmp(result->fault, "none") == 0) {
    (void)snprintf(result->fault, sizeof(result->fault), "%s",
                   waited && expired && WIFSIGNALED(status) ? "timeout" : "crash");
  }
  /* How far a killed child got depends on the host, so keep no hash. */
  result->video_hash = 0U;
  result->audio_hash = 0U;
}

static void write_row(FILE *results, const char *path, const outcome *result) {
  const char *name = strrchr(path, '/');
  for (name = name == NULL ? path : name + 1; *name != '\0'; ++name) {
    (void)fputc(*name == '\t' || *name == '\n' ? ' ' : *name, results);
  }
  (void)fprintf(results, "\t%s\t%s\t%s\t%016llx\t%016llx\t%d\t%d\t%d\t%d\t%d\n",
                result->layout, rung_names[highest_rung(result)],
                result->fault, (unsigned long long)result->video_hash,
                (unsigned long long)result->audio_hash, result->admitted,
                result->video, result->nonuniform, result->audio,
                result->input);
}

/* Each (layout, first fault) group in first-seen order. This is the only
 * output that names a first-fault group by layout (CART-06). */
static void print_cross_tab(FILE *out, const outcome *outcomes, size_t count) {
  for (size_t i = 0U; i < count; ++i) {
    size_t first = i;
    for (size_t j = 0U; j < i; ++j) {
      if (strcmp(outcomes[j].layout, outcomes[i].layout) == 0 &&
          strcmp(outcomes[j].fault, outcomes[i].fault) == 0) {
        first = j;
        break;
      }
    }
    if (first != i) {
      continue;
    }
    size_t total = 0U;
    for (size_t j = i; j < count; ++j) {
      total += strcmp(outcomes[j].layout, outcomes[i].layout) == 0 &&
               strcmp(outcomes[j].fault, outcomes[i].fault) == 0;
    }
    (void)fprintf(out, "layout %s fault %s: %zu\n", outcomes[i].layout,
                  outcomes[i].fault, total);
  }
}

static void print_counts(const outcome *outcomes, size_t count) {
  (void)printf("cartridges: %zu\n", count);
  for (unsigned rung = 0U; rung < ARRAY_LENGTH(rung_names); ++rung) {
    size_t total = 0U;
    for (size_t i = 0U; i < count; ++i) {
      total += highest_rung(&outcomes[i]) == rung;
    }
    (void)printf("rung %s: %zu\n", rung_names[rung], total);
  }
  for (size_t i = 0U; i < count; ++i) {
    size_t first = 0U;
    size_t total = 0U;
    while (strcmp(outcomes[first].fault, outcomes[i].fault) != 0) {
      ++first;
    }
    if (first != i) {
      continue;
    }
    for (size_t j = i; j < count; ++j) {
      total += strcmp(outcomes[j].fault, outcomes[i].fault) == 0;
    }
    (void)printf("fault %s: %zu\n", outcomes[i].fault, total);
  }
  for (size_t i = 0U; i < count; ++i) {
    size_t first = i;
    for (size_t j = 0U; j < i; ++j) {
      if (strcmp(outcomes[j].layout, outcomes[i].layout) == 0) {
        first = j;
        break;
      }
    }
    if (first != i) {
      continue;
    }
    size_t total = 0U;
    for (size_t j = i; j < count; ++j) {
      total += strcmp(outcomes[j].layout, outcomes[i].layout) == 0;
    }
    (void)printf("layout %s: %zu\n", outcomes[i].layout, total);
  }
  print_cross_tab(stdout, outcomes, count);
}

static int sweep(const sweep_options *options) {
  char path[PATH_BYTES];
  if (options->count == 0U) {
    (void)fprintf(stderr, "cartridge_sweep: no cartridge was given\n");
    return 2;
  }
  if (dlopen(options->core_path, RTLD_NOW | RTLD_LOCAL) == NULL) {
    (void)fprintf(stderr, "cartridge_sweep: cannot load the core\n");
    return 2;
  }
  const int length = snprintf(path, sizeof(path), "%s/results.tsv",
                              options->out_directory);
  FILE *results = length > 0 && (size_t)length < sizeof(path)
                      ? fopen(path, "w")
                      : NULL;
  outcome *shared = (outcome *)mmap(NULL, sizeof(*shared),
                                    PROT_READ | PROT_WRITE,
                                    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  outcome *outcomes = (outcome *)calloc(options->count, sizeof(*outcomes));
  if (results == NULL || shared == MAP_FAILED || outcomes == NULL) {
    (void)fprintf(stderr, "cartridge_sweep: cannot start the results\n");
    return 2;
  }
  (void)fprintf(results, "name\tlayout\trung\tfault\tvideo_hash\taudio_hash\t"
                         "admitted\tvideo\tnonuniform\taudio\tinput\n");
  for (size_t i = 0U; i < options->count; ++i) {
    sweep_one(options, options->cartridges[i], shared);
    classify_file(options->cartridges[i], shared->layout,
                  sizeof(shared->layout));
    outcomes[i] = *shared;
    write_row(results, options->cartridges[i], shared);
    (void)fflush(results);
  }
  /* A failed flush can drop rows and still let fclose succeed. */
  const int failed = ferror(results);
  const int closed = fclose(results);
  print_counts(outcomes, options->count);
  free(outcomes);
  (void)munmap(shared, sizeof(*shared));
  if (failed != 0 || closed != 0) {
    (void)fprintf(stderr, "cartridge_sweep: could not write the results\n");
    return 2;
  }
  return 0;
}

/* --- self-test, with authored cartridges and authored firmware only ------ */

static void build_cartridge(uint8_t cartridge[CRT_BYTES],
                            const uint8_t *program, size_t size) {
  static const uint8_t header[] = {
      'C',   '6',   '4',   ' ',   'C',   'A',   'R',   'T',
      'R',   'I',   'D',   'G',   'E',   ' ',   ' ',   ' ',
      0x00U, 0x00U, 0x00U, 0x40U, 0x01U, 0x00U, 0x00U, 0x00U,
      0x00U, 0x01U};
  static const uint8_t chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                 0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                 0x80U, 0x00U, 0x20U, 0x00U};
  /* $8000: cold and warm vectors to $8009, then CBM80. */
  static const uint8_t vectors[] = {0x09U, 0x80U, 0x09U, 0x80U, 0xC3U,
                                    0xC2U, 0xCDU, 0x38U, 0x30U};
  memset(cartridge, 0, CRT_BYTES);
  memcpy(cartridge, header, sizeof(header));
  memcpy(cartridge + 64U, chip, sizeof(chip));
  memcpy(cartridge + 80U, vectors, sizeof(vectors));
  memcpy(cartridge + 80U + sizeof(vectors), program, size);
}

static int write_file(const char *directory, const char *name,
                      const uint8_t *bytes, size_t size) {
  char path[PATH_BYTES];
  (void)snprintf(path, sizeof(path), "%s/%s", directory, name);
  FILE *file = fopen(path, "wb");
  if (file == NULL) {
    return 0;
  }
  const size_t written = fwrite(bytes, 1U, size, file);
  return fclose(file) == 0 && written == size;
}

/* One results.tsv line that starts with "name<TAB>", without its newline. */
static int read_row(const char *directory, const char *name, char *row,
                    size_t capacity) {
  char path[PATH_BYTES];
  const size_t length = strlen(name);
  int found = 0;
  (void)snprintf(path, sizeof(path), "%s/results.tsv", directory);
  FILE *file = fopen(path, "r");
  if (file == NULL) {
    return 0;
  }
  while (!found && fgets(row, (int)capacity, file) != NULL) {
    found = strncmp(row, name, length) == 0 && row[length] == '\t';
  }
  (void)fclose(file);
  if (found) {
    row[strcspn(row, "\n")] = '\0';
  }
  return found;
}

static int expect(int condition, const char *description) {
  (void)printf("%s: %s\n", condition ? "PASS" : "FAIL", description);
  return condition;
}

static int row_has(const char *directory, const char *name,
                   const char *layout, const char *rung, const char *fault,
                   const char *flags) {
  char row[1024];
  char start[FAULT_BYTES + 128U];
  if (!read_row(directory, name, row, sizeof(row))) {
    return 0;
  }
  (void)snprintf(start, sizeof(start), "%s\t%s\t%s\t%s\t", name, layout, rung,
                 fault);
  const size_t length = strlen(row);
  const size_t flag_length = strlen(flags);
  return strncmp(row, start, strlen(start)) == 0 && length > flag_length &&
         strcmp(row + length - flag_length, flags) == 0;
}

static int row_has_layout(const char *directory, const char *name,
                          const char *layout) {
  char row[1024];
  char start[FAULT_BYTES + 128U];
  if (!read_row(directory, name, row, sizeof(row))) {
    return 0;
  }
  (void)snprintf(start, sizeof(start), "%s\t%s\t", name, layout);
  return strncmp(row, start, strlen(start)) == 0;
}

/* A row whose rung column is anything but "refused". */
static int row_is_not_refused(const char *directory, const char *name) {
  char row[1024];
  const char *first;
  const char *second;
  if (!read_row(directory, name, row, sizeof(row))) {
    return 0;
  }
  first = strchr(row, '\t');
  second = first == NULL ? NULL : strchr(first + 1, '\t');
  return second != NULL && strncmp(second + 1, "refused\t", 8U) != 0;
}

static int same_file(const char *first, const char *second) {
  FILE *a = fopen(first, "rb");
  FILE *b = fopen(second, "rb");
  int same = a != NULL && b != NULL;
  while (same) {
    const int left = fgetc(a);
    same = left == fgetc(b);
    if (left == EOF) {
      break;
    }
  }
  if (a != NULL) {
    (void)fclose(a);
  }
  if (b != NULL) {
    (void)fclose(b);
  }
  return same;
}

enum {
  STICK,
  ANIMATES,
  HALTS,
  BAD_SIGNATURE,
  SIGNALS,
  EXITS,
  CONTROL_CRASH,
  HALT_CRASH,
  CASE_COUNT,
  FIXTURE_CASES = 5
};

static const char *const case_names[CASE_COUNT] = {
    "stick.crt",      "animates.crt",     "halts.crt",
    "bad-header.crt", "crash-signal.crt", "crash-status.crt",
    "crash-control.crt", "crash-halted.crt"};

static int write_cases(const char *directory) {
  /* LDA #$1B, STA $D011, LDA #6, STA $D021: screen on, blue background.
   * Then copy port 2 into the border colour forever. */
  static const uint8_t reads_stick[] = {
      0xA9U, 0x1BU, 0x8DU, 0x11U, 0xD0U, 0xA9U, 0x06U, 0x8DU, 0x21U, 0xD0U,
      0xADU, 0x00U, 0xDCU, 0x8DU, 0x20U, 0xD0U, 0x4CU, 0x13U, 0x80U};
  /* The same screen, with a border that counts and never reads input. */
  static const uint8_t animates[] = {
      0xA9U, 0x1BU, 0x8DU, 0x11U, 0xD0U, 0xA9U, 0x06U, 0x8DU,
      0x21U, 0xD0U, 0xEEU, 0x20U, 0xD0U, 0x4CU, 0x13U, 0x80U};
  /* Sound a held note, wait for fire on port 2 and raster line $80, turn
   * the border red and execute $02 at $8035. */
  static const uint8_t halts[] = {
      0xA9U, 0x0FU, 0x8DU, 0x18U, 0xD4U, 0xA9U, 0x20U, 0x8DU, 0x01U, 0xD4U,
      0xA9U, 0x00U, 0x8DU, 0x05U, 0xD4U, 0xA9U, 0xF0U, 0x8DU, 0x06U, 0xD4U,
      0xA9U, 0x11U, 0x8DU, 0x04U, 0xD4U, 0xADU, 0x00U, 0xDCU, 0x29U, 0x10U,
      0xD0U, 0xF9U, 0xADU, 0x12U, 0xD0U, 0xC9U, 0x80U, 0xD0U, 0xF9U, 0xA9U,
      0x02U, 0x8DU, 0x20U, 0xD0U, 0x02U};
  static const struct {
    const uint8_t *program;
    size_t size;
  } programs[CASE_COUNT] = {
      {reads_stick, sizeof(reads_stick)}, {animates, sizeof(animates)},
      {halts, sizeof(halts)},             {reads_stick, sizeof(reads_stick)},
      {reads_stick, sizeof(reads_stick)}, {reads_stick, sizeof(reads_stick)},
      {reads_stick, sizeof(reads_stick)}, {halts, sizeof(halts)}};
  uint8_t cartridge[CRT_BYTES];
  for (size_t i = 0U; i < CASE_COUNT; ++i) {
    build_cartridge(cartridge, programs[i].program, programs[i].size);
    if (i == BAD_SIGNATURE) {
      cartridge[0] = 'X';
    }
    if (!write_file(directory, case_names[i], cartridge, sizeof(cartridge))) {
      return 0;
    }
  }
  return 1;
}

/* The status of a sweep whose results file cannot grow past a few rows. It
 * runs in its own process, which alone carries the file size limit. */
static int sweep_with_full_results(const sweep_options *options) {
  int status = 0;
  (void)fflush(NULL);
  const pid_t child = fork();
  if (child == 0) {
    const struct rlimit limit = {.rlim_cur = 100U, .rlim_max = 100U};
    const int sink = open("/dev/null", O_WRONLY);
    if (sink < 0 || dup2(sink, STDOUT_FILENO) < 0 ||
        dup2(sink, STDERR_FILENO) < 0 ||
        signal(SIGXFSZ, SIG_IGN) == SIG_ERR ||
        setrlimit(RLIMIT_FSIZE, &limit) != 0) {
      _exit(1);
    }
    _exit(sweep(options));
  }
  return child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
             ? WEXITSTATUS(status)
             : -1;
}

/* Run the committed fixture builder through /bin/sh. No shell string is built,
 * so a caller directory with spaces stays a single argv element. */
static int run_fixture_script(const char *script, const char *directory) {
  int status = 0;
  (void)fflush(NULL);
  const pid_t child = fork();
  if (child == 0) {
    (void)execl("/bin/sh", "sh", script, directory, (char *)NULL);
    _exit(127);
  }
  return child > 0 && waitpid(child, &status, 0) == child &&
         WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int self_test_cases(const char *core_path, const char *directory) {
  static const char *const fixture_names[FIXTURE_CASES] = {
      "normal-8k.crt", "normal-16k.crt", "normal-16k-single.crt",
      "normal-magic-desk.crt", "normal-ultimax.crt"};
  char paths[CASE_COUNT][PATH_BYTES];
  char *cartridges[CASE_COUNT + FIXTURE_CASES];
  char fixtures[PATH_BYTES];
  char fixtures_again[PATH_BYTES];
  char fixture_files[FIXTURE_CASES][PATH_BYTES];
  char fixture_again_files[FIXTURE_CASES][PATH_BYTES];
  char planted[PATH_BYTES];
  char planted_ultimax[PATH_BYTES];
  char planted_magic[PATH_BYTES];
  char again[PATH_BYTES];
  char first_results[PATH_BYTES + 16U];
  char second_results[PATH_BYTES + 16U];
  int passed = 1;
#ifdef A64_CARTRIDGE_FIXTURES_SCRIPT
  const char *const script = A64_CARTRIDGE_FIXTURES_SCRIPT;
#else
  const char *const script = "tools/make-cartridge-fixtures.sh";
#endif
  if (!write_cases(directory)) {
    return expect(0, "authored cartridges are written");
  }
  (void)snprintf(fixtures, sizeof(fixtures), "%s/fixtures", directory);
  (void)snprintf(fixtures_again, sizeof(fixtures_again), "%s/fixtures-again",
                 directory);
  if (!expect(mkdir(fixtures, 0700) == 0 && mkdir(fixtures_again, 0700) == 0 &&
                  run_fixture_script(script, fixtures) &&
                  run_fixture_script(script, fixtures_again),
              "the fixture script writes all five cartridges twice")) {
    return 0;
  }
  for (size_t i = 0U; i < FIXTURE_CASES; ++i) {
    (void)snprintf(fixture_files[i], sizeof(fixture_files[i]), "%s/%s",
                   fixtures, fixture_names[i]);
    (void)snprintf(fixture_again_files[i], sizeof(fixture_again_files[i]),
                   "%s/%s", fixtures_again, fixture_names[i]);
  }
  {
    int identical = 1;
    for (size_t i = 0U; i < FIXTURE_CASES; ++i) {
      identical &= same_file(fixture_files[i], fixture_again_files[i]);
    }
    passed &= expect(identical,
                     "two runs of the fixture script are byte-identical");
  }
  /* The classifier must accept only the exact two-CHIP shape. A broken CHIP
   * signature is refused, and a type-19 image whose packets both declare bank
   * 0 is refused as Magic Desk rather than tagged bank-switched, both proven
   * directly rather than through a child process. */
  {
    size_t ultimax_size = 0U;
    uint8_t *ultimax =
        read_cartridge(fixture_files[FIXTURE_CASES - 1U], &ultimax_size);
    uint8_t *copy = ultimax == NULL ? NULL : malloc(ultimax_size);
    char tag[24];
    char path[PATH_BYTES];
    int ok = ultimax != NULL && copy != NULL;
    if (ok) {
      memcpy(copy, ultimax, ultimax_size);
      copy[64] = 'X';
      (void)snprintf(path, sizeof(path), "%s/ultimax-malformed.crt", fixtures);
      ok = write_file(fixtures, "ultimax-malformed.crt", copy, ultimax_size);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "refused-chip") == 0;
    }
    if (ok) {
      copy[64] = ultimax[64];
      copy[0x17U] = 19U;
      (void)snprintf(path, sizeof(path), "%s/ultimax-type19.crt", fixtures);
      ok = write_file(fixtures, "ultimax-type19.crt", copy, ultimax_size);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "refused-chip") == 0;
    }
    passed &= expect(ok, "a malformed Ultimax shape is refused and a type-19 "
                         "image with two bank-0 packets is refused-chip");
    free(copy);
    free(ultimax);
  }
  /* The legacy bank-switched string must stay reachable: a genuine type-5
   * image is still tagged bank-switched, not routed to a layout parser. */
  {
    size_t eight_size = 0U;
    uint8_t *eight = read_cartridge(fixture_files[0], &eight_size);
    uint8_t *copy = eight == NULL ? NULL : malloc(eight_size);
    char tag[24];
    char path[PATH_BYTES];
    int ok = eight != NULL && copy != NULL;
    if (ok) {
      memcpy(copy, eight, eight_size);
      copy[0x17U] = 5U;
      (void)snprintf(path, sizeof(path), "%s/normal-type5.crt", fixtures);
      ok = write_file(fixtures, "normal-type5.crt", copy, eight_size);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "bank-switched") == 0;
    }
    passed &= expect(ok, "a genuine type-5 image stays bank-switched");
    free(copy);
    free(eight);
  }
  /* W-1: the decoder refuses a non-zero reserved header byte on every plain
   * arm, so the classifier must not tag such an image as a layout. */
  {
    static const char *const reserved_names[] = {
        "reserved-8k.crt", "reserved-16k.crt", "reserved-16k-single.crt"};
    char tag[24];
    char path[PATH_BYTES];
    int ok = 1;
    for (size_t i = 0U; i < ARRAY_LENGTH(reserved_names); ++i) {
      size_t size = 0U;
      uint8_t *image = read_cartridge(fixture_files[i], &size);
      uint8_t *copy = image == NULL ? NULL : malloc(size);
      ok = ok && image != NULL && copy != NULL;
      if (ok) {
        memcpy(copy, image, size);
        copy[0x1AU] = 1U;
        (void)snprintf(path, sizeof(path), "%s/%s", fixtures,
                       reserved_names[i]);
        ok = write_file(fixtures, reserved_names[i], copy, size);
        classify_file(path, tag, sizeof(tag));
        ok = ok && strcmp(tag, "refused-chip") == 0;
      }
      free(copy);
      free(image);
    }
    passed &= expect(ok, "a non-zero reserved header byte is refused on the "
                         "8 KiB, 16 KiB and single-CHIP 16 KiB arms");
  }
  /* The magic-desk tag follows the decoder's acceptance, not the authored
   * shape: a broken CHIP signature, a repeated declared bank and a bank gap
   * are each refused, while a contiguous two-bank image is admitted. All are
   * proven directly rather than through a child process. */
  {
    const size_t chip = CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
    size_t magic_size = 0U;
    uint8_t *magic = read_cartridge(fixture_files[3], &magic_size);
    uint8_t *copy = magic == NULL ? NULL : malloc(magic_size);
    char tag[24];
    char path[PATH_BYTES];
    int ok =
        magic != NULL && copy != NULL && magic_size == CRT_MAGIC_DESK_BYTES;
    if (ok) {
      memcpy(copy, magic, magic_size);
      copy[64] = 'X';
      (void)snprintf(path, sizeof(path), "%s/magic-desk-malformed.crt",
                     fixtures);
      ok = write_file(fixtures, "magic-desk-malformed.crt", copy, magic_size);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "refused-chip") == 0;
    }
    if (ok) {
      memcpy(copy, magic, magic_size);
      copy[16480U + 11U] = 1U;
      (void)snprintf(path, sizeof(path), "%s/magic-desk-duplicate-bank.crt",
                     fixtures);
      ok = write_file(fixtures, "magic-desk-duplicate-bank.crt", copy,
                      magic_size);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "refused-chip") == 0;
    }
    /* The authored fixture declares banks 1, 0, 2. Keeping its first two
     * packets leaves banks 0 and 1, which is a valid two-bank cartridge, so
     * the classifier must admit it — an exact-shape-only match would wrongly
     * report it as refused. */
    if (ok) {
      memcpy(copy, magic, 64U);
      memcpy(copy + 64U, magic + 64U, 2U * chip);
      (void)snprintf(path, sizeof(path), "%s/magic-desk-two-bank.crt",
                     fixtures);
      ok = write_file(fixtures, "magic-desk-two-bank.crt", copy, 64U + 2U * chip);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "magic-desk") == 0;
    }
    /* Dropping the middle packet leaves banks 0 and 2: a gap the decoder
     * refuses, so the classifier must refuse it too. */
    if (ok) {
      memcpy(copy, magic, 64U);
      memcpy(copy + 64U, magic + 64U + chip, chip);
      memcpy(copy + 64U + chip, magic + 64U + 2U * chip, chip);
      (void)snprintf(path, sizeof(path), "%s/magic-desk-bank-gap.crt",
                     fixtures);
      ok = write_file(fixtures, "magic-desk-bank-gap.crt", copy, 64U + 2U * chip);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "refused-chip") == 0;
    }
    /* Retail Magic Desk images declare EXROM 0 / GAME 1. Hardware type 19
     * selects the layout and the pair is ignored, so the same packets must
     * still classify as magic-desk rather than as an 8 KiB refusal. */
    if (ok) {
      memcpy(copy, magic, magic_size);
      copy[0x19U] = 1U;
      (void)snprintf(path, sizeof(path), "%s/magic-desk-game-high.crt",
                     fixtures);
      ok = write_file(fixtures, "magic-desk-game-high.crt", copy, magic_size);
      classify_file(path, tag, sizeof(tag));
      ok = ok && strcmp(tag, "magic-desk") == 0;
    }
    passed &= expect(ok, "a broken CHIP signature, a repeated declared bank "
                         "and a bank gap are refused, and contiguous type-19 "
                         "images with either EXROM/GAME pair are admitted");
    free(copy);
    free(magic);
  }
  for (size_t i = 0U; i < CASE_COUNT; ++i) {
    (void)snprintf(paths[i], sizeof(paths[i]), "%s/%s", directory,
                   case_names[i]);
    cartridges[i] = paths[i];
  }
  for (size_t i = 0U; i < FIXTURE_CASES; ++i) {
    cartridges[CASE_COUNT + i] = fixture_files[i];
  }
  sweep_options options = {.core_path = core_path,
                           .system_directory = directory,
                           .out_directory = directory,
                           .timeout = 60UL,
                           .frames = 300UL,
                           .cartridges = cartridges,
                           .count = CASE_COUNT + FIXTURE_CASES};
  planted_signal = case_names[SIGNALS];
  planted_status = case_names[EXITS];
  planted_control[0] = case_names[CONTROL_CRASH];
  planted_control[1] = case_names[HALT_CRASH];
  passed &= expect(sweep(&options) == 0, "the authored set is swept");
  passed &= expect(row_has_layout(directory, "normal-8k.crt", "roml-8k") &&
                       row_is_not_refused(directory, "normal-8k.crt"),
                   "the 8 KiB fixture is admitted as roml-8k");
  passed &= expect(row_has_layout(directory, "normal-16k.crt",
                                  "roml-romh-16k") &&
                       row_is_not_refused(directory, "normal-16k.crt"),
                   "the 16 KiB fixture is admitted as roml-romh-16k");
  passed &= expect(row_has_layout(directory, "normal-16k-single.crt",
                                  "roml-romh-16k") &&
                       row_is_not_refused(directory, "normal-16k-single.crt"),
                   "the single-CHIP 16 KiB fixture is admitted as "
                   "roml-romh-16k");
  passed &= expect(row_has_layout(directory, "normal-ultimax.crt", "ultimax") &&
                       row_is_not_refused(directory, "normal-ultimax.crt"),
                   "the Ultimax fixture is admitted as ultimax");
  passed &= expect(
      row_has_layout(directory, "normal-magic-desk.crt", "magic-desk") &&
          row_is_not_refused(directory, "normal-magic-desk.crt"),
      "the Magic Desk fixture is admitted as magic-desk");
  passed &= expect(row_has(directory, "stick.crt", "roml-8k", "input", "none",
                           "\t1\t1\t1\t0\t1"),
                   "a cartridge that reads the joystick reaches input");
  passed &= expect(row_has(directory, "animates.crt", "roml-8k", "non-uniform",
                           "none", "\t1\t1\t1\t0\t0"),
                   "a cartridge that only animates does not reach input");
  passed &= expect(row_has(directory, "halts.crt", "roml-8k", "input",
                           "halted $02@$8035", "\t1\t1\t1\t1\t1"),
                   "a planted halt is reported with opcode and address");
  passed &= expect(
      row_has(directory, "bad-header.crt", "refused-header", "refused",
              "refused: header signature is invalid", "\t0\t0\t0\t0\t0"),
      "a refused file is reported with the core's reason");
  passed &= expect(row_has(directory, "crash-signal.crt", "roml-8k", "refused",
                           "crash", "\t0\t0\t0\t0\t0"),
                   "a child ended by a signal is a crash");
  passed &= expect(row_has(directory, "crash-status.crt", "roml-8k", "refused",
                           "crash", "\t0\t0\t0\t0\t0"),
                   "a child with a non-zero status is a crash");

  passed &= expect(row_has(directory, "crash-control.crt", "roml-8k",
                           "non-uniform", "crash", "\t1\t1\t1\t0\t0"),
                   "the control pass adds nothing to the row");
  passed &= expect(row_has(directory, "crash-halted.crt", "roml-8k", "audio",
                           "halted $02@$8035", "\t1\t1\t1\t1\t0"),
                   "a halt stays the fault when the child is then killed");

  (void)snprintf(again, sizeof(again), "%s/again", directory);
  options.out_directory = again;
  (void)snprintf(first_results, sizeof(first_results), "%s/results.tsv",
                 directory);
  (void)snprintf(second_results, sizeof(second_results), "%s/results.tsv",
                 again);
  passed &= expect(mkdir(again, 0700) == 0 && sweep(&options) == 0 &&
                       same_file(first_results, second_results),
                   "two runs of one set give identical results");

  /* A planted wrong label must appear in the row and make the true-layout
   * assertion false, proving the classifier output is load-bearing. */
  planted_layout_name = "normal-16k.crt";
  planted_layout = "roml-8k";
  (void)snprintf(planted, sizeof(planted), "%s/planted", directory);
  options.out_directory = planted;
  passed &= expect(mkdir(planted, 0700) == 0 && sweep(&options) == 0 &&
                       row_has_layout(planted, "normal-16k.crt", "roml-8k") &&
                       !row_has_layout(planted, "normal-16k.crt",
                                       "roml-romh-16k"),
                   "a planted wrong layout is visible and fails the assertion");
  planted_layout_name = NULL;
  planted_layout = NULL;
  options.out_directory = again;

  /* The same proof for the Ultimax fixture: a planted wrong label must appear
   * in the row and make the true-layout assertion false, so the ultimax tag is
   * computed from the shape rather than assumed from the EXROM/GAME pair. */
  planted_layout_name = "normal-ultimax.crt";
  planted_layout = "refused-chip";
  (void)snprintf(planted_ultimax, sizeof(planted_ultimax), "%s/planted-ultimax",
                 directory);
  options.out_directory = planted_ultimax;
  passed &= expect(mkdir(planted_ultimax, 0700) == 0 && sweep(&options) == 0 &&
                       row_has_layout(planted_ultimax, "normal-ultimax.crt",
                                      "refused-chip") &&
                       !row_has_layout(planted_ultimax, "normal-ultimax.crt",
                                       "ultimax"),
                   "a planted wrong Ultimax layout is visible and fails the "
                   "assertion");
  planted_layout_name = NULL;
  planted_layout = NULL;
  options.out_directory = again;

  /* The same proof for the Magic Desk fixture: the tag must be computed from
   * the exact shape rather than assumed from the hardware type. */
  planted_layout_name = "normal-magic-desk.crt";
  planted_layout = "refused-chip";
  (void)snprintf(planted_magic, sizeof(planted_magic), "%s/planted-magic-desk",
                 directory);
  options.out_directory = planted_magic;
  passed &= expect(
      mkdir(planted_magic, 0700) == 0 && sweep(&options) == 0 &&
          row_has_layout(planted_magic, "normal-magic-desk.crt",
                         "refused-chip") &&
          !row_has_layout(planted_magic, "normal-magic-desk.crt", "magic-desk"),
      "a planted wrong Magic Desk layout is visible and fails the assertion");
  planted_layout_name = NULL;
  planted_layout = NULL;
  options.out_directory = again;

  /* The cross-tab groups by (layout, fault), not by layout alone, and keeps
   * first-seen order. A four-row synthetic set spans two layouts and two
   * faults, with one pair repeated so a counting or grouping regression fails. */
  {
    static const outcome cross[] = {
        {0, 0, 0, 0, 0, 0U, 0U, "roml-8k", "none"},
        {0, 0, 0, 0, 0, 0U, 0U, "ultimax", "none"},
        {0, 0, 0, 0, 0, 0U, 0U, "roml-8k", "none"},
        {0, 0, 0, 0, 0, 0U, 0U, "roml-8k",
         "refused: 16 KiB mode requires exactly two ROM CHIP packets"},
    };
    static const char expected[] =
        "layout roml-8k fault none: 2\n"
        "layout ultimax fault none: 1\n"
        "layout roml-8k fault refused: 16 KiB mode requires exactly two ROM "
        "CHIP packets: 1\n";
    char captured[sizeof(expected) + 64U];
    FILE *stream = tmpfile();
    int ok = stream != NULL;
    if (ok) {
      print_cross_tab(stream, cross, ARRAY_LENGTH(cross));
      ok = fflush(stream) == 0 && fseek(stream, 0L, SEEK_SET) == 0;
    }
    if (ok) {
      const size_t bytes = fread(captured, 1U, sizeof(captured), stream);
      ok = bytes == sizeof(expected) - 1U &&
           memcmp(captured, expected, sizeof(expected) - 1U) == 0;
    }
    if (stream != NULL) {
      ok &= fclose(stream) == 0;
    }
    passed &= expect(ok, "the cross-tab prints each layout and fault group in "
                         "first-seen order");
  }

  char *const slow[] = {cartridges[STICK], cartridges[BAD_SIGNATURE]};
  options.cartridges = slow;
  options.count = ARRAY_LENGTH(slow);
  options.timeout = 1UL;
  options.frames = 1000000000UL;
  char row[1024];
  passed &= expect(sweep(&options) == 0 &&
                       read_row(again, "stick.crt", row, sizeof(row)) &&
                       strstr(row, "\ttimeout\t") != NULL,
                   "a planted timeout is reported as a timeout");
  passed &= expect(read_row(again, "bad-header.crt", row, sizeof(row)) &&
                       strstr(row, "\trefused: ") != NULL,
                   "the sweep goes on after a timeout");

  /* A caller can hand down an ignored and blocked SIGALRM. The frame count
   * is far past the deadline but finite, so a lost deadline fails the test
   * instead of hanging it. */
  sigset_t alarm_set;
  sigset_t previous_set;
  (void)sigemptyset(&alarm_set);
  (void)sigaddset(&alarm_set, SIGALRM);
  void (*const previous)(int) = signal(SIGALRM, SIG_IGN);
  (void)sigprocmask(SIG_BLOCK, &alarm_set, &previous_set);
  options.count = 1U;
  options.frames = 20000UL;
  passed &= expect(sweep(&options) == 0 &&
                       read_row(again, "stick.crt", row, sizeof(row)) &&
                       strstr(row, "\ttimeout\t") != NULL,
                   "the timeout holds when SIGALRM is ignored and blocked");
  (void)sigprocmask(SIG_SETMASK, &previous_set, NULL);
  (void)signal(SIGALRM, previous);

  options.count = ARRAY_LENGTH(slow);
  options.timeout = 60UL;
  options.frames = 300UL;
  passed &= expect(sweep_with_full_results(&options) == 2,
                   "a results file that cannot be written is an error");

  options.count = 0U;
  passed &= expect(sweep(&options) == 2, "a run with no cartridge is an error");
  return passed;
}

static int self_test(const char *core_path) {
  static const char *const created[] = {"c64gs/390852-01.u4",
                                        "c64gs/901225-01.u5",
                                        "c64gs",
                                        "fixtures/normal-8k.crt",
                                        "fixtures/normal-16k.crt",
                                        "fixtures/normal-16k-single.crt",
                                        "fixtures/normal-magic-desk.crt",
                                        "fixtures/normal-ultimax.crt",
                                        "fixtures/ultimax-malformed.crt",
                                        "fixtures/ultimax-type19.crt",
                                        "fixtures/normal-type5.crt",
                                        "fixtures/magic-desk-malformed.crt",
                                        "fixtures/magic-desk-duplicate-bank.crt",
                                        "fixtures/magic-desk-two-bank.crt",
                                        "fixtures/magic-desk-bank-gap.crt",
                                        "fixtures/magic-desk-game-high.crt",
                                        "fixtures/reserved-8k.crt",
                                        "fixtures/reserved-16k.crt",
                                        "fixtures/reserved-16k-single.crt",
                                        "fixtures-again/normal-8k.crt",
                                        "fixtures-again/normal-16k.crt",
                                        "fixtures-again/normal-16k-single.crt",
                                        "fixtures-again/normal-magic-desk.crt",
                                        "fixtures-again/normal-ultimax.crt",
                                        "fixtures",
                                        "fixtures-again",
                                        "planted/results.tsv",
                                        "planted",
                                        "planted-ultimax/results.tsv",
                                        "planted-ultimax",
                                        "planted-magic-desk/results.tsv",
                                        "planted-magic-desk",
                                        "again/results.tsv",
                                        "again",
                                        "results.tsv"};
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const char *temporary = getenv("TMPDIR");
  char directory[1024];
  char path[PATH_BYTES];
  const int length = snprintf(
      directory, sizeof(directory), "%s/a64-sweep.XXXXXX",
      temporary != NULL && temporary[0] != '\0' ? temporary : "/tmp");
  if (length <= 0 || (size_t)length >= sizeof(directory) ||
      mkdtemp(directory) == NULL) {
    (void)fprintf(stderr, "cartridge_sweep: no scratch directory\n");
    return 1;
  }
  (void)snprintf(path, sizeof(path), "%s/c64gs", directory);
  a64_cartridge_firmware_initialize_text(system, character);
  const int passed =
      mkdir(path, 0700) == 0 &&
      write_file(path, "390852-01.u4", system, sizeof(system)) &&
      write_file(path, "901225-01.u5", character, sizeof(character)) &&
      self_test_cases(core_path, directory);
  for (size_t i = 0U; i < ARRAY_LENGTH(case_names); ++i) {
    (void)snprintf(path, sizeof(path), "%s/%s", directory, case_names[i]);
    (void)remove(path);
  }
  for (size_t i = 0U; i < ARRAY_LENGTH(created); ++i) {
    (void)snprintf(path, sizeof(path), "%s/%s", directory, created[i]);
    (void)remove(path);
  }
  (void)remove(directory);
  (void)printf("cartridge_sweep self-test: %s\n", passed ? "passed" : "failed");
  return passed ? 0 : 1;
}

static int parse_positive(const char *text, unsigned long *value) {
  char *end = NULL;
  *value = strtoul(text, &end, 10);
  return text[0] >= '0' && text[0] <= '9' && *end == '\0' && *value > 0UL &&
         *value <= 1000000000UL;
}

int main(int argc, char **argv) {
  sweep_options options = {.timeout = DEFAULT_TIMEOUT_SECONDS,
                           .frames = DEFAULT_FRAMES};
  int next = 4;
  if (argc == 3 && strcmp(argv[1], "--self-test") == 0) {
    return self_test(argv[2]);
  }
  if (argc >= 4) {
    options.core_path = argv[1];
    options.system_directory = argv[2];
    options.out_directory = argv[3];
    while (next + 1 < argc &&
           ((strcmp(argv[next], "--timeout") == 0 &&
             parse_positive(argv[next + 1], &options.timeout)) ||
            (strcmp(argv[next], "--frames") == 0 &&
             parse_positive(argv[next + 1], &options.frames)))) {
      next += 2;
    }
  }
  if (argc < 4 || (next < argc && strncmp(argv[next], "--", 2) == 0)) {
    (void)fprintf(stderr,
                  "usage: cartridge_sweep CORE SYSTEM_DIR OUT_DIR "
                  "[--timeout SECONDS] [--frames N] CRT...\n"
                  "       cartridge_sweep --self-test CORE\n");
    return 2;
  }
  options.cartridges = argv + next;
  options.count = (size_t)(argc - next);
  return sweep(&options);
}
