#include "libretro.h"

#include <admiral64/machine.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_LIBRETRO_FRAME_CYCLES UINT64_C(19656)
#define A64_LIBRETRO_RETURN_HOLD_CYCLES UINT64_C(10000)
#define A64_LIBRETRO_RUN_KEYS 4U
#define A64_LIBRETRO_STARTUP_RUNS (A64_LIBRETRO_RUN_KEYS * 3U)
#define A64_LIBRETRO_MAX_PRG_BYTES \
  ((size_t)(A64_BASIC_PRG_RAM_END - A64_BASIC_PRG_LOAD_ADDRESS) + 2U)
#define A64_LIBRETRO_SYSTEM_PATH_BYTES 4096U
#define A64_LIBRETRO_MAX_FIRMWARE_BYTES 8192U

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

static int a64_read_role(const char *directory, const char *file_name,
                         size_t expected_size, uint8_t *destination,
                         const char *role_name) {
  char path[A64_LIBRETRO_SYSTEM_PATH_BYTES];
  uint8_t probe[A64_LIBRETRO_MAX_FIRMWARE_BYTES + 1U];
  FILE *file;
  size_t read_size;
  int io_error;
  int close_error;
  const int path_size =
      snprintf(path, sizeof(path), "%s/%s", directory, file_name);
  if (path_size < 0 || (size_t)path_size >= sizeof(path)) {
    a64_report(RETRO_LOG_ERROR, "admiral64: %s firmware path is too long\n",
               role_name);
    return 0;
  }
  file = fopen(path, "rb");
  if (file == NULL) {
    a64_report(RETRO_LOG_ERROR, "admiral64: %s firmware file is missing\n",
               role_name);
    return 0;
  }
  read_size = fread(probe, 1U, expected_size + 1U, file);
  io_error = ferror(file);
  close_error = fclose(file);
  if (io_error != 0 || close_error != 0) {
    a64_report(RETRO_LOG_ERROR, "admiral64: could not read %s firmware\n",
               role_name);
    return 0;
  }
  if (read_size != expected_size) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: %s firmware has %s bytes (expected %zu)\n",
               role_name, read_size < expected_size ? "too few" : "too many",
               expected_size);
    return 0;
  }
  memcpy(destination, probe, expected_size);
  return 1;
}

static int a64_load_firmware(const struct retro_game_info *game,
                             struct a64_firmware_storage *storage,
                             a64_firmware_set *firmware) {
  const char *directory = NULL;
  if (game == NULL || game->data == NULL || game->size == 0U) {
    a64_report(RETRO_LOG_ERROR, "admiral64: a bounded PRG data span is required\n");
    return 0;
  }
  if (a64_environment == NULL ||
      !a64_environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &directory) ||
      directory == NULL || directory[0] == '\0') {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: the frontend system directory is unavailable\n");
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
                               const struct a64_firmware_storage *storage) {
  a64_machine_destroy(&a64_state.machine);
  free(a64_state.prg);
  a64_state.machine = machine;
  a64_state.prg = prg;
  a64_state.prg_size = prg_size;
  a64_state.firmware_storage = *storage;
  a64_bind_firmware(&a64_state.firmware_storage, &a64_state.firmware);
  a64_state.startup_runs = A64_LIBRETRO_STARTUP_RUNS;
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

static a64_input_state a64_poll_snapshot(void) {
  a64_input_state input = {0};
  unsigned port;
  for (port = 0U; port < 2U; ++port) {
    uint8_t *joystick = port == 0U ? &input.joystick_port1
                                   : &input.joystick_port2;
    if (a64_state.port_device[port] != RETRO_DEVICE_JOYPAD) {
      continue;
    }
    *joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_UP) << 0U);
    *joystick |=
        (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_DOWN) << 1U);
    *joystick |=
        (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_LEFT) << 2U);
    *joystick |=
        (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_RIGHT) << 3U);
    *joystick |= (uint8_t)(a64_joypad(port, RETRO_DEVICE_ID_JOYPAD_B) << 4U);
  }
  a64_add_key(&input, RETROK_RETURN, 0U, UINT8_C(0x02));
  a64_add_key(&input, RETROK_SPACE, 7U, UINT8_C(0x10));
  a64_add_key(&input, RETROK_w, 1U, UINT8_C(0x02));
  a64_add_key(&input, RETROK_a, 1U, UINT8_C(0x04));
  a64_add_key(&input, RETROK_s, 1U, UINT8_C(0x20));
  a64_add_key(&input, RETROK_d, 2U, UINT8_C(0x04));
  return input;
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
  a64_log = NULL;
}

void retro_get_system_info(struct retro_system_info *info) {
  if (info == NULL) {
    return;
  }
  info->library_name = "admiral64";
  info->library_version = "0.1.0";
  info->valid_extensions = "prg";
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
  if (a64_state.machine == NULL || a64_state.prg == NULL ||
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
                     &a64_state.firmware_storage);
}

void retro_run(void) {
  int16_t mono[A64_LIBRETRO_MAX_FIRMWARE_BYTES / 8U];
  int16_t stereo[(A64_LIBRETRO_MAX_FIRMWARE_BYTES / 8U) * 2U];
  a64_advance_result result = {0U, 0U, 0U};
  size_t sample;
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
  if (a64_machine_advance_av(a64_state.machine, A64_LIBRETRO_FRAME_CYCLES,
                             mono, sizeof(mono) / sizeof(mono[0]),
                             &result) != A64_OK ||
      result.frame_valid == 0U || result.audio_samples_produced >
                                      sizeof(mono) / sizeof(mono[0])) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: bounded PAL frame advance failed\n");
    return;
  }
  for (sample = 0U; sample < result.audio_samples_produced; ++sample) {
    stereo[sample * 2U] = mono[sample];
    stereo[sample * 2U + 1U] = mono[sample];
  }
  if (a64_audio_sample_batch != NULL) {
    (void)a64_audio_sample_batch(stereo, result.audio_samples_produced);
  } else if (a64_audio_sample != NULL) {
    for (sample = 0U; sample < result.audio_samples_produced; ++sample) {
      a64_audio_sample(stereo[sample * 2U], stereo[sample * 2U + 1U]);
    }
  }
  if (a64_video_refresh != NULL &&
      a64_machine_copy_frame_rgb24(a64_state.machine, a64_rgb24,
                                   sizeof(a64_rgb24), A64_FRAME_WIDTH * 3U) ==
          A64_OK) {
    const size_t pixels = (size_t)A64_FRAME_WIDTH * A64_FRAME_HEIGHT;
    for (sample = 0U; sample < pixels; ++sample) {
      const size_t offset = sample * 3U;
      a64_xrgb8888[sample] = ((uint32_t)a64_rgb24[offset] << 16U) |
                             ((uint32_t)a64_rgb24[offset + 1U] << 8U) |
                             (uint32_t)a64_rgb24[offset + 2U];
    }
    a64_video_refresh(a64_xrgb8888, A64_FRAME_WIDTH, A64_FRAME_HEIGHT,
                      A64_FRAME_WIDTH * sizeof(a64_xrgb8888[0]));
  }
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
  a64_machine *candidate;
  uint8_t *prg_copy;
  if (game == NULL || game->data == NULL || game->size == 0U ||
      game->size > A64_LIBRETRO_MAX_PRG_BYTES) {
    a64_report(RETRO_LOG_ERROR,
               "admiral64: PRG is missing, truncated, or exceeds the bounded limit\n");
    return false;
  }
  if (!a64_negotiate_pixel_format()) {
    return false;
  }
  if (!a64_load_firmware(game, &storage, &firmware)) {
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
  a64_commit_session(candidate, prg_copy, game->size, &storage);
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
