#define _POSIX_C_SOURCE 200809L

#include "integrations/libretro/libretro.h"
#include "tests/fixtures/cartridge_kernal.h"
#include "tests/fixtures/relay_game.h"

#include <admiral64/machine.h>

#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FRAME_WIDTH 384U
#define FRAME_HEIGHT 272U
#define FRAME_PIXELS ((size_t)FRAME_WIDTH * FRAME_HEIGHT)
#define DISPLAY_X 32U
#define DISPLAY_Y 36U
#define MAX_RELAY_BYTES 512U
#define KEY_CAPACITY 512U
#define BEACON_CRT_BYTES (80U + A64_ROML_ROM_BYTES)
#define CRT_16K_BYTES (64U + 2U * (16U + A64_ROML_ROM_BYTES))
#define SECOND_CHIP_OFFSET (64U + 16U + A64_ROML_ROM_BYTES)
#define CRT_16K_SINGLE_BYTES (64U + 16U + 2U * A64_ROML_ROM_BYTES)
#define CRT_MAGIC_DESK_BYTES (64U + 3U * (16U + A64_ROML_ROM_BYTES))
#define CRT_OCEAN_BYTES (64U + 4U * (16U + A64_ROML_ROM_BYTES))
#define CRT_GS3_BYTES (64U + 64U * (16U + A64_ROML_ROM_BYTES))
/* Dinamic: 16 contiguous 8 KiB CHIP packets. Zaxxon: one 4 KiB ROML packet plus
 * two 8 KiB ROMH packets. Both sizes are the authored fixtures' exact lengths. */
#define CRT_DINAMIC_BYTES (64U + 16U * (16U + A64_ROML_ROM_BYTES))
#define CRT_ZAXXON_BYTES (64U + (16U + 4096U) + 2U * (16U + A64_ROML_ROM_BYTES))
#define NO_OFFSET SIZE_MAX

typedef struct abi_api {
  unsigned (*api_version)(void);
  void (*set_environment)(retro_environment_t);
  void (*set_video_refresh)(retro_video_refresh_t);
  void (*set_audio_sample)(retro_audio_sample_t);
  void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
  void (*set_input_poll)(retro_input_poll_t);
  void (*set_input_state)(retro_input_state_t);
  void (*init)(void);
  void (*deinit)(void);
  void (*get_system_info)(struct retro_system_info *);
  void (*get_system_av_info)(struct retro_system_av_info *);
  void (*set_controller_port_device)(unsigned, unsigned);
  void (*reset)(void);
  void (*run)(void);
  size_t (*serialize_size)(void);
  bool (*serialize)(void *, size_t);
  bool (*unserialize)(const void *, size_t);
  void (*cheat_reset)(void);
  void (*cheat_set)(unsigned, bool, const char *);
  bool (*load_game)(const struct retro_game_info *);
  bool (*load_game_special)(unsigned, const struct retro_game_info *, size_t);
  void (*unload_game)(void);
  unsigned (*get_region)(void);
  void *(*get_memory_data)(unsigned);
  size_t (*get_memory_size)(unsigned);
  uint64_t (*audio_dropped_frames)(void);
} abi_api;

static abi_api api;
static void *core_handle;
static const char *system_directory;
static int accept_pixel_format = 1;
static int pixel_format_set;
static int poll_count;
static int video_count;
static int batch_count;
static int scalar_count;
static int callback_error;
static size_t last_audio_frames;
static uint64_t total_audio_frames;
static uint64_t total_scalar_audio_frames;
static uint64_t nonzero_audio_samples;
static int batch_audio_active = 1;
static int16_t keyboard[KEY_CAPACITY];
static unsigned keyboard_queries;
static int16_t joypad[2][16];
static uint32_t last_frame[FRAME_PIXELS];
static uint8_t character_rom[A64_CHARACTER_ROM_BYTES];
static size_t assertions;
static char scratch_directory[4096];
static char last_core_error[256];
static unsigned halt_log_count;
static char halt_log[256];
static unsigned message_count;
static unsigned message_frames;
static char last_message[256];
#define DESCRIPTOR_CAPACITY 16U
static struct retro_input_descriptor descriptors[DESCRIPTOR_CAPACITY];
static unsigned descriptor_count;
static int descriptors_terminated;
/* A frontend that hands each press to the core one retro_run late. */
static int input_delay;
static int16_t polled_joypad[2][16];
static int16_t delivered_joypad[2][16];

static int check(int condition, const char *description) {
  ++assertions;
  if (condition == 0) {
    (void)fprintf(stderr, "FAIL: %s\n", description);
    return 0;
  }
  (void)fprintf(stdout, "PASS: %s\n", description);
  return 1;
}

#define CHECK(condition, description) \
  do {                                  \
    if (!check((condition), (description))) { \
      return 0;                         \
    }                                   \
  } while (0)

static void log_callback(enum retro_log_level level, const char *format, ...) {
  if (level == RETRO_LOG_ERROR) {
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(last_core_error, sizeof(last_core_error), format, arguments);
    va_end(arguments);
    if (strstr(last_core_error, "CPU halted on") != NULL) {
      ++halt_log_count;
      (void)snprintf(halt_log, sizeof(halt_log), "%s", last_core_error);
    }
  }
}

static bool environment_callback(unsigned command, void *data) {
  switch (command) {
  case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    *(const char **)data = system_directory;
    return true;
  case RETRO_ENVIRONMENT_SET_MESSAGE: {
    const struct retro_message *message = (const struct retro_message *)data;
    ++message_count;
    message_frames = message->frames;
    (void)snprintf(last_message, sizeof(last_message), "%s", message->msg);
    return true;
  }
  case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: {
    const struct retro_input_descriptor *entry =
        (const struct retro_input_descriptor *)data;
    descriptor_count = 0U;
    while (descriptor_count < DESCRIPTOR_CAPACITY &&
           entry[descriptor_count].description != NULL) {
      descriptors[descriptor_count] = entry[descriptor_count];
      ++descriptor_count;
    }
    descriptors_terminated = descriptor_count < DESCRIPTOR_CAPACITY;
    return true;
  }
  case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
    pixel_format_set =
        *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    return accept_pixel_format != 0 && pixel_format_set != 0;
  case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
    ((struct retro_log_callback *)data)->log = log_callback;
    return true;
  default:
    return false;
  }
}

static void video_callback(const void *data, unsigned width, unsigned height,
                           size_t pitch) {
  const uint8_t *bytes = (const uint8_t *)data;
  size_t y;
  if (data == NULL || width != FRAME_WIDTH || height != FRAME_HEIGHT ||
      pitch != (size_t)FRAME_WIDTH * sizeof(uint32_t)) {
    callback_error = 1;
    ++video_count;
    return;
  }
  for (y = 0U; y < FRAME_HEIGHT; ++y) {
    memcpy(last_frame + y * FRAME_WIDTH, bytes + y * pitch, pitch);
  }
  ++video_count;
}

static void audio_callback(int16_t left, int16_t right) {
  if (left != right) {
    callback_error = 1;
  }
  if (left != 0 || right != 0) {
    ++nonzero_audio_samples;
  }
  ++scalar_count;
  ++total_scalar_audio_frames;
}

static size_t audio_batch_callback(const int16_t *data, size_t frames) {
  size_t index;
  if (data == NULL || frames < 957U || frames > 958U) {
    callback_error = 1;
  } else {
    for (index = 0U; index < frames; ++index) {
      if (data[index * 2U] != data[index * 2U + 1U]) {
        callback_error = 1;
        break;
      }
      if (data[index * 2U] != 0) {
        ++nonzero_audio_samples;
      }
    }
  }
  ++batch_count;
  last_audio_frames = frames;
  total_audio_frames += frames;
  return frames;
}

/* Audio-delivery mode: a fake frontend that accepts part of a batch, none of
 * it, or a hostile count, and records what it actually consumed. */
#define AUDIO_STREAM_FRAMES 20000U
#define AUDIO_BASELINE_RUNS 12U
#define AUDIO_QUEUE_CAPACITY 4096U

static int16_t audio_delivered[AUDIO_STREAM_FRAMES * 2U];
static size_t audio_delivered_frames;
static int16_t audio_baseline[AUDIO_STREAM_FRAMES * 2U];
static size_t audio_baseline_frames;
static int16_t audio_snapshot[AUDIO_STREAM_FRAMES * 2U];
static size_t audio_snapshot_frames;
static int16_t audio_overflow_baseline[AUDIO_STREAM_FRAMES * 2U];
static size_t audio_overflow_baseline_frames;
static int16_t audio_overflow[AUDIO_STREAM_FRAMES * 2U];
static size_t audio_overflow_frames;
static int16_t audio_scalar[AUDIO_STREAM_FRAMES * 2U];
static size_t audio_scalar_frames;
static uint64_t audio_produced_total;
static unsigned audio_zero_calls;
static int audio_hostile_armed;
static size_t audio_hostile_offered;
static size_t audio_hostile_returned;
static unsigned audio_overflow_remaining;
static int audio_overflow_accepted_any;
static size_t audio_offered_calls[32];
static unsigned audio_offered_call_count;
static int audio_track_offered;
static int audio_strict_pacing;

static int audio_stream_append(int16_t *buffer, size_t *used,
                               const int16_t *data, size_t frames) {
  size_t index;
  if (frames > AUDIO_STREAM_FRAMES - *used) {
    return 0;
  }
  for (index = 0U; index < frames; ++index) {
    if (data[index * 2U] != data[index * 2U + 1U]) {
      return 0;
    }
  }
  if (frames != 0U) {
    memcpy(buffer + *used * 2U, data, frames * 2U * sizeof(int16_t));
  }
  *used += frames;
  return 1;
}

static size_t audio_batch_record_full(const int16_t *data, size_t frames) {
  if (!audio_stream_append(audio_delivered, &audio_delivered_frames, data,
                           frames)) {
    callback_error = 1;
    return frames;
  }
  ++batch_count;
  audio_produced_total += frames;
  if (audio_strict_pacing != 0 && (frames < 957U || frames > 958U)) {
    callback_error = 1;
  }
  if (audio_track_offered != 0 && audio_offered_call_count < 32U) {
    audio_offered_calls[audio_offered_call_count++] = frames;
  }
  return frames;
}

static size_t audio_batch_partial(const int16_t *data, size_t frames) {
  const size_t accepted = frames > 3U ? frames - 3U : 0U;
  if (!audio_stream_append(audio_delivered, &audio_delivered_frames, data,
                           accepted)) {
    callback_error = 1;
  }
  ++batch_count;
  return accepted;
}

static size_t audio_batch_zero_then_full(const int16_t *data, size_t frames) {
  ++batch_count;
  if (audio_zero_calls > 0U) {
    --audio_zero_calls;
    audio_snapshot_frames = 0U;
    if (!audio_stream_append(audio_snapshot, &audio_snapshot_frames, data,
                             frames)) {
      callback_error = 1;
    }
    return 0U;
  }
  if (!audio_stream_append(audio_delivered, &audio_delivered_frames, data,
                           frames)) {
    callback_error = 1;
  }
  return frames;
}

static size_t audio_batch_hostile_once(const int16_t *data, size_t frames) {
  if (audio_hostile_armed != 0) {
    audio_hostile_armed = 0;
    audio_hostile_offered = frames;
    audio_hostile_returned = frames + 1U;
    if (!audio_stream_append(audio_delivered, &audio_delivered_frames, data,
                             frames)) {
      callback_error = 1;
    }
    ++batch_count;
    return frames + 1U;
  }
  if (!audio_stream_append(audio_delivered, &audio_delivered_frames, data,
                           frames)) {
    callback_error = 1;
  }
  ++batch_count;
  if (audio_strict_pacing != 0 && (frames < 957U || frames > 958U)) {
    callback_error = 1;
  }
  return frames;
}

static size_t audio_batch_overflow(const int16_t *data, size_t frames) {
  ++batch_count;
  if (audio_overflow_remaining > 0U) {
    --audio_overflow_remaining;
    return 0U;
  }
  if (audio_overflow_accepted_any == 0) {
    audio_overflow_accepted_any = 1;
    audio_overflow_frames = 0U;
    if (!audio_stream_append(audio_overflow, &audio_overflow_frames, data,
                             frames)) {
      callback_error = 1;
    }
  }
  return frames;
}

static void audio_scalar_record(int16_t left, int16_t right) {
  if (left != right) {
    callback_error = 1;
  }
  if (audio_scalar_frames >= AUDIO_STREAM_FRAMES) {
    callback_error = 1;
    return;
  }
  audio_scalar[audio_scalar_frames * 2U] = left;
  audio_scalar[audio_scalar_frames * 2U + 1U] = right;
  ++audio_scalar_frames;
}

static void reset_audio_streams(void) {
  audio_delivered_frames = 0U;
  audio_snapshot_frames = 0U;
  audio_overflow_frames = 0U;
  audio_scalar_frames = 0U;
  audio_produced_total = 0U;
  audio_zero_calls = 0U;
  audio_hostile_armed = 0;
  audio_hostile_offered = 0U;
  audio_hostile_returned = 0U;
  audio_overflow_remaining = 0U;
  audio_overflow_accepted_any = 0;
  audio_offered_call_count = 0U;
  audio_track_offered = 0;
  audio_strict_pacing = 0;
  callback_error = 0;
}

static int audio_reload(const struct retro_game_info *game) {
  api.unload_game();
  if (!api.load_game(game)) {
    return 0;
  }
  reset_audio_streams();
  return 1;
}

static void input_poll_callback(void) {
  ++poll_count;
  memcpy(delivered_joypad, polled_joypad, sizeof(delivered_joypad));
  memcpy(polled_joypad, joypad, sizeof(polled_joypad));
}

static int16_t input_state_callback(unsigned port, unsigned device,
                                    unsigned index, unsigned id) {
  if (device == RETRO_DEVICE_KEYBOARD) {
    ++keyboard_queries;
  }
  if (device == RETRO_DEVICE_KEYBOARD && port == 0U && index == 0U &&
      id < KEY_CAPACITY) {
    return keyboard[id];
  }
  if (device == RETRO_DEVICE_JOYPAD && port < 2U && index == 0U && id < 16U) {
    return input_delay != 0 ? delivered_joypad[port][id] : joypad[port][id];
  }
  return 0;
}

static int load_function(void *destination, size_t destination_size,
                         const char *symbol_name) {
  void *symbol = dlsym(core_handle, symbol_name);
  if (symbol == NULL || destination_size != sizeof(symbol)) {
    (void)fprintf(stderr, "FAIL: required ABI symbol %s is absent\n",
                  symbol_name);
    return 0;
  }
  memcpy(destination, &symbol, sizeof(symbol));
  return 1;
}

#define LOAD_FUNCTION(field, name) \
  do {                              \
    if (!load_function(&api.field, sizeof(api.field), name)) { \
      goto missing_symbol;          \
    }                               \
  } while (0)

static int load_api(const char *path) {
  core_handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
  if (core_handle == NULL) {
    (void)fprintf(stderr, "FAIL: dlopen: %s\n", dlerror());
    return 0;
  }
  LOAD_FUNCTION(api_version, "retro_api_version");
  LOAD_FUNCTION(set_environment, "retro_set_environment");
  LOAD_FUNCTION(set_video_refresh, "retro_set_video_refresh");
  LOAD_FUNCTION(set_audio_sample, "retro_set_audio_sample");
  LOAD_FUNCTION(set_audio_sample_batch, "retro_set_audio_sample_batch");
  LOAD_FUNCTION(set_input_poll, "retro_set_input_poll");
  LOAD_FUNCTION(set_input_state, "retro_set_input_state");
  LOAD_FUNCTION(init, "retro_init");
  LOAD_FUNCTION(deinit, "retro_deinit");
  LOAD_FUNCTION(get_system_info, "retro_get_system_info");
  LOAD_FUNCTION(get_system_av_info, "retro_get_system_av_info");
  LOAD_FUNCTION(set_controller_port_device, "retro_set_controller_port_device");
  LOAD_FUNCTION(reset, "retro_reset");
  LOAD_FUNCTION(run, "retro_run");
  LOAD_FUNCTION(serialize_size, "retro_serialize_size");
  LOAD_FUNCTION(serialize, "retro_serialize");
  LOAD_FUNCTION(unserialize, "retro_unserialize");
  LOAD_FUNCTION(cheat_reset, "retro_cheat_reset");
  LOAD_FUNCTION(cheat_set, "retro_cheat_set");
  LOAD_FUNCTION(load_game, "retro_load_game");
  LOAD_FUNCTION(load_game_special, "retro_load_game_special");
  LOAD_FUNCTION(unload_game, "retro_unload_game");
  LOAD_FUNCTION(get_region, "retro_get_region");
  LOAD_FUNCTION(get_memory_data, "retro_get_memory_data");
  LOAD_FUNCTION(get_memory_size, "retro_get_memory_size");
  LOAD_FUNCTION(audio_dropped_frames, "a64_libretro_audio_dropped_frames");
  {
    struct retro_system_info info = {0};
    api.get_system_info(&info);
    if (info.library_version == NULL ||
        strcmp(info.library_version, A64_VERSION) != 0) {
      (void)fprintf(stderr, "FAIL: the core does not report version %s\n",
                    A64_VERSION);
      goto missing_symbol;
    }
  }
  return 1;

missing_symbol:
  (void)dlclose(core_handle);
  core_handle = NULL;
  return 0;
}

static int initialize_frontend(const char *rom_directory) {
  system_directory = rom_directory;
  api.set_environment(environment_callback);
  api.set_video_refresh(video_callback);
  api.set_audio_sample(audio_callback);
  api.set_audio_sample_batch(audio_batch_callback);
  api.set_input_poll(input_poll_callback);
  api.set_input_state(input_state_callback);
  api.init();
  return 1;
}

static int read_character_rom(const char *rom_directory) {
  char path[4096];
  FILE *file;
  size_t count;
  int extra;
  const int path_size =
      snprintf(path, sizeof(path), "%s/chargen_openroms.rom", rom_directory);
  if (path_size < 0 || (size_t)path_size >= sizeof(path)) {
    return 0;
  }
  file = fopen(path, "rb");
  if (file == NULL) {
    return 0;
  }
  count = fread(character_rom, 1U, sizeof(character_rom), file);
  extra = fgetc(file);
  if (fclose(file) != 0) {
    return 0;
  }
  return count == sizeof(character_rom) && extra == EOF;
}

static int cell_has_glyph(unsigned row, unsigned column, uint8_t code) {
  unsigned scroll;
  if (row >= 25U || column >= 40U) {
    return 0;
  }
  if (code == UINT8_C(32)) {
    for (scroll = 0U; scroll < 8U; ++scroll) {
      uint32_t background = UINT32_MAX;
      unsigned glyph_y;
      int blank = 1;
      for (glyph_y = 0U; glyph_y < 8U && blank != 0; ++glyph_y) {
        unsigned glyph_x;
        for (glyph_x = 0U; glyph_x < 8U; ++glyph_x) {
          const size_t pixel =
              ((size_t)DISPLAY_Y + (size_t)row * 8U + scroll + glyph_y) *
                  FRAME_WIDTH +
              DISPLAY_X + (size_t)column * 8U + glyph_x;
          const uint32_t value = last_frame[pixel] & UINT32_C(0x00FFFFFF);
          if (background == UINT32_MAX) {
            background = value;
          } else if (background != value) {
            blank = 0;
            break;
          }
        }
      }
      if (blank != 0 && background != UINT32_MAX) {
        return 1;
      }
    }
    return 0;
  }
  for (scroll = 0U; scroll < 8U; ++scroll) {
    uint32_t foreground = UINT32_MAX;
    uint32_t background = UINT32_MAX;
    unsigned glyph_y;
    int matches = 1;
    for (glyph_y = 0U; glyph_y < 8U && matches != 0; ++glyph_y) {
      const uint8_t bits = character_rom[(size_t)code * 8U + glyph_y];
      unsigned glyph_x;
      for (glyph_x = 0U; glyph_x < 8U; ++glyph_x) {
        const size_t pixel =
            ((size_t)DISPLAY_Y + (size_t)row * 8U + scroll + glyph_y) *
                FRAME_WIDTH +
            DISPLAY_X + (size_t)column * 8U + glyph_x;
        const uint32_t value = last_frame[pixel] & UINT32_C(0x00FFFFFF);
        const int expected_foreground =
            (bits & (uint8_t)(UINT8_C(0x80) >> glyph_x)) != 0U;
        uint32_t *expected =
            expected_foreground != 0 ? &foreground : &background;
        if (*expected == UINT32_MAX) {
          *expected = value;
        } else if (*expected != value) {
          matches = 0;
          break;
        }
      }
    }
    if (matches != 0 && foreground != UINT32_MAX &&
        background != UINT32_MAX && foreground != background) {
      return 1;
    }
  }
  return 0;
}

static int frame_has_text_at(unsigned row, unsigned column,
                             const uint8_t *codes, size_t length) {
  size_t index;
  if (codes == NULL || length == 0U || column + length > 40U) {
    return 0;
  }
  for (index = 0U; index < length; ++index) {
    if (!cell_has_glyph(row, column + (unsigned)index, codes[index])) {
      return 0;
    }
  }
  return 1;
}

static int frame_has_text(const uint8_t *codes, size_t length) {
  unsigned row;
  unsigned column;
  for (row = 0U; row < 25U; ++row) {
    for (column = 0U; column + length <= 40U; ++column) {
      if (frame_has_text_at(row, column, codes, length)) {
        return 1;
      }
    }
  }
  return 0;
}

static int frame_has_text_on_row(unsigned row, const uint8_t *codes,
                                 size_t length) {
  unsigned column;
  if (row >= 25U || length == 0U || length > 40U) {
    return 0;
  }
  for (column = 0U; column + length <= 40U; ++column) {
    if (frame_has_text_at(row, column, codes, length)) {
      return 1;
    }
  }
  return 0;
}

static void dump_rendered_row(unsigned row) {
  unsigned column;
  (void)fprintf(stderr, "rendered row %u:", row);
  for (column = 0U; column < 40U; ++column) {
    unsigned code;
    int found = 0;
    for (code = 0U; code < 256U; ++code) {
      if (cell_has_glyph(row, column, (uint8_t)code)) {
        (void)fprintf(stderr, " %02X", code);
        found = 1;
        break;
      }
    }
    if (found == 0) {
      (void)fprintf(stderr, " ??");
    }
  }
  (void)fputc('\n', stderr);
}

static int run_frames(unsigned count) {
  unsigned frame;
  for (frame = 0U; frame < count; ++frame) {
    const int before_poll = poll_count;
    const int before_video = video_count;
    const int before_batch = batch_count;
    const int before_scalar = scalar_count;
    api.run();
    if (poll_count != before_poll + 1 || video_count != before_video + 1 ||
        (batch_audio_active != 0 && batch_count != before_batch + 1) ||
        (batch_audio_active == 0 &&
         (scalar_count - before_scalar < 957 ||
          scalar_count - before_scalar > 958))) {
      return 0;
    }
  }
  return callback_error == 0;
}

static int wait_for_text(const uint8_t *codes, size_t length,
                         unsigned maximum_frames) {
  unsigned frame;
  if (frame_has_text(codes, length)) {
    return 1;
  }
  for (frame = 0U; frame < maximum_frames; ++frame) {
    if (!run_frames(1U)) {
      return 0;
    }
    if (frame_has_text(codes, length)) {
      return 1;
    }
  }
  dump_rendered_row(0U);
  dump_rendered_row(1U);
  dump_rendered_row(10U);
  return 0;
}

static int load_relay(uint8_t relay[MAX_RELAY_BYTES], size_t *relay_size) {
  uint16_t entry = 0U;
  if (!a64_relay_game_generate(relay, MAX_RELAY_BYTES, relay_size, &entry) ||
      entry != A64_RELAY_GAME_ENTRY) {
    return 0;
  }
  {
    const struct retro_game_info game = {
        .path = NULL, .data = relay, .size = *relay_size, .meta = NULL};
    return api.load_game(&game);
  }
}

static int copy_file(const char *source_path, const char *destination_path) {
  uint8_t buffer[8192];
  FILE *source = fopen(source_path, "rb");
  FILE *destination;
  size_t count;
  if (source == NULL) {
    return 0;
  }
  destination = fopen(destination_path, "wb");
  if (destination == NULL) {
    (void)fclose(source);
    return 0;
  }
  while ((count = fread(buffer, 1U, sizeof(buffer), source)) != 0U) {
    if (fwrite(buffer, 1U, count, destination) != count) {
      (void)fclose(source);
      (void)fclose(destination);
      return 0;
    }
  }
  if (ferror(source) != 0) {
    (void)fclose(source);
    (void)fclose(destination);
    return 0;
  }
  {
    const int source_close = fclose(source);
    const int destination_close = fclose(destination);
    return source_close == 0 && destination_close == 0;
  }
}

static void cleanup_scratch(void);

static int prepare_scratch_directory(const char *source_directory) {
  static const char *files[] = {"basic_generic.rom", "kernal_generic.rom",
                                "chargen_openroms.rom", "snake.prg"};
  char template_path[] = "/tmp/admiral64-libretro-abi.XXXXXX";
  char *created = mkdtemp(template_path);
  size_t index;
  if (created == NULL || strlen(created) >= sizeof(scratch_directory)) {
    return 0;
  }
  strcpy(scratch_directory, created);
  if (atexit(cleanup_scratch) != 0) {
    cleanup_scratch();
    return 0;
  }
  for (index = 0U; index < sizeof(files) / sizeof(files[0]); ++index) {
    char source_path[4096];
    char destination_path[4096];
    const int source_size = snprintf(source_path, sizeof(source_path), "%s/%s",
                                     source_directory, files[index]);
    const int destination_size = snprintf(destination_path,
                                          sizeof(destination_path), "%s/%s",
                                          scratch_directory, files[index]);
    if (source_size < 0 || (size_t)source_size >= sizeof(source_path) ||
        destination_size < 0 ||
        (size_t)destination_size >= sizeof(destination_path) ||
        !copy_file(source_path, destination_path)) {
      return 0;
    }
  }
  return 1;
}

static void cleanup_scratch(void) {
  static const char *files[] = {"basic_generic.rom", "kernal_generic.rom",
                                "chargen_openroms.rom", "snake.prg"};
  size_t index;
  if (scratch_directory[0] == '\0') {
    return;
  }
  for (index = 0U; index < sizeof(files) / sizeof(files[0]); ++index) {
    char path[4096];
    const int path_size = snprintf(path, sizeof(path), "%s/%s",
                                   scratch_directory, files[index]);
    if (path_size > 0 && (size_t)path_size < sizeof(path)) {
      (void)unlink(path);
    }
  }
  (void)rmdir(scratch_directory);
  scratch_directory[0] = '\0';
}

static int write_asset(const char *name, const uint8_t *bytes, size_t size) {
  char path[4096];
  FILE *file;
  const int path_size = snprintf(path, sizeof(path), "%s/%s", scratch_directory,
                                 name);
  if (path_size < 0 || (size_t)path_size >= sizeof(path)) {
    return 0;
  }
  file = fopen(path, "wb");
  if (file == NULL) {
    return 0;
  }
  if (size != 0U && fwrite(bytes, 1U, size, file) != size) {
    (void)fclose(file);
    return 0;
  }
  return fclose(file) == 0;
}

static int read_exact_asset(const char *directory, const char *name,
                            uint8_t *destination, size_t expected_size) {
  char path[4096];
  FILE *file;
  size_t count;
  int extra;
  const int path_size = snprintf(path, sizeof(path), "%s/%s", directory, name);
  if (path_size < 0 || (size_t)path_size >= sizeof(path)) {
    return 0;
  }
  file = fopen(path, "rb");
  if (file == NULL) {
    return 0;
  }
  count = fread(destination, 1U, expected_size, file);
  extra = fgetc(file);
  if (fclose(file) != 0) {
    return 0;
  }
  return count == expected_size && extra == EOF;
}

/* Same bounded read as read_exact_asset, for a caller-supplied absolute path. */
static int read_exact_path(const char *path, uint8_t *destination,
                           size_t expected_size) {
  FILE *file = fopen(path, "rb");
  size_t count;
  int extra;
  if (file == NULL) {
    return 0;
  }
  count = fread(destination, 1U, expected_size, file);
  extra = fgetc(file);
  if (fclose(file) != 0) {
    return 0;
  }
  return count == expected_size && extra == EOF;
}

static uint64_t frame_hash(void) {
  uint64_t hash = UINT64_C(1469598103934665603);
  size_t pixel;
  for (pixel = 0U; pixel < FRAME_PIXELS; ++pixel) {
    unsigned byte;
    for (byte = 0U; byte < sizeof(last_frame[pixel]); ++byte) {
      hash ^= (uint8_t)(last_frame[pixel] >> (byte * 8U));
      hash *= UINT64_C(1099511628211);
    }
  }
  return hash;
}

static int load_game_bytes(const uint8_t *bytes, size_t size) {
  const struct retro_game_info game = {
      .path = NULL, .data = bytes, .size = size, .meta = NULL};
  return api.load_game(&game);
}

static int start_relay(void) {
  static const uint8_t playing[] = {16U, 12U, 1U, 25U};
  memset(keyboard, 0, sizeof(keyboard));
  memset(joypad, 0, sizeof(joypad));
  keyboard[RETROK_RETURN] = 1;
  if (!run_frames(2U)) {
    return 0;
  }
  memset(keyboard, 0, sizeof(keyboard));
  return run_frames(1U) && wait_for_text(playing, sizeof(playing), 10U);
}

static int failed_replacement_preserves_frame(const uint8_t *bytes,
                                              size_t size) {
  const uint64_t before = frame_hash();
  if (load_game_bytes(bytes, size) != 0 || !run_frames(1U)) {
    return 0;
  }
  return frame_hash() == before;
}

static int frame_has_snake_menu(void) {
  static const uint8_t joystick_hint[] = {
      10U, 15U, 25U, 19U, 20U, 9U, 3U, 11U, 32U, 15U,
      14U, 32U, 16U, 15U, 18U, 20U, 32U, (uint8_t)'2'};
  static const uint8_t keyboard_hint[] = {
      11U, 5U, 25U, 2U, 15U, 1U, 18U, 4U, 32U, 32U, 23U, 1U, 19U, 4U};
  static const uint8_t pause_hint[] = {
      16U, 1U, 21U, 19U, 5U, 32U, (uint8_t)'-', 32U, 6U, 9U, 18U, 5U,
      32U, 2U, 21U, 20U, 20U, 15U, 14U, 32U, 15U, 18U, 32U, 19U, 16U,
      1U, 3U, 5U, 32U, 2U, 1U, 18U};
  return frame_has_text_on_row(18U, joystick_hint, sizeof(joystick_hint)) &&
         frame_has_text_on_row(20U, keyboard_hint, sizeof(keyboard_hint)) &&
         frame_has_text_on_row(22U, pause_hint, sizeof(pause_hint));
}

static int wait_for_snake_menu(unsigned maximum_frames) {
  unsigned frame;
  for (frame = 0U; frame <= maximum_frames; ++frame) {
    if (frame_has_snake_menu()) {
      return 1;
    }
    if (frame == maximum_frames || !run_frames(1U)) {
      break;
    }
  }
  dump_rendered_row(18U);
  dump_rendered_row(20U);
  dump_rendered_row(22U);
  return 0;
}

static int frame_has_snake_initial_head(void) {
  return cell_has_glyph(13U, 20U, UINT8_C(81));
}

static int wait_for_snake_initial_head(unsigned maximum_frames) {
  unsigned frame;
  for (frame = 0U; frame <= maximum_frames; ++frame) {
    if (frame_has_snake_initial_head()) {
      return 1;
    }
    if (frame == maximum_frames || !run_frames(1U)) {
      break;
    }
  }
  dump_rendered_row(1U);
  dump_rendered_row(10U);
  dump_rendered_row(13U);
  return 0;
}

static int snake_replay(const uint8_t *snake, size_t snake_size,
                        unsigned controller_mode, int turn_up,
                        uint64_t *out_frame_hash) {
  static const unsigned aligned_tail_frames = 18U;
  api.unload_game();
  memset(keyboard, 0, sizeof(keyboard));
  memset(joypad, 0, sizeof(joypad));
  CHECK(load_game_bytes(snake, snake_size),
        "Snake content transactionally replaces the active game");
  CHECK(wait_for_snake_menu(300U),
        "pinned Snake visibly reaches its keyboard and controller menu");
  if (controller_mode == 0U) {
    keyboard[RETROK_SPACE] = 1;
  } else {
    api.set_controller_port_device(1U, RETRO_DEVICE_JOYPAD);
    joypad[1][RETRO_DEVICE_ID_JOYPAD_B] = 1;
  }
  CHECK(run_frames(2U),
        "Space or port 2 B selects the matching Snake control mode");
  memset(keyboard, 0, sizeof(keyboard));
  memset(joypad, 0, sizeof(joypad));
  CHECK(run_frames(1U), "control selection releases all host inputs");
  CHECK(!frame_has_snake_menu(),
        "Snake leaves its control menu after the selected input");
  CHECK(wait_for_snake_initial_head(40U),
        "Snake renders its initial head and fruit within the play bound");
  if (turn_up != 0) {
    if (controller_mode == 0U) {
      keyboard[RETROK_w] = 1;
    } else {
      joypad[1][RETRO_DEVICE_ID_JOYPAD_UP] = 1;
    }
  }
  CHECK(run_frames(2U), "W or port 2 up is sampled as a complete input snapshot");
  memset(keyboard, 0, sizeof(keyboard));
  memset(joypad, 0, sizeof(joypad));
  CHECK(run_frames(aligned_tail_frames),
        "released controls continue through a fixed neutral tail");
  *out_frame_hash = frame_hash();
  return 1;
}

static int verify_av_contract(void) {
  struct retro_system_info system_info = {0};
  struct retro_system_av_info av_info = {0};
  api.get_system_info(&system_info);
  api.get_system_av_info(&av_info);
  CHECK(api.api_version() == RETRO_API_VERSION,
        "standard libretro API version is available");
  CHECK(system_info.valid_extensions != NULL &&
            strcmp(system_info.valid_extensions, "prg|crt") == 0 &&
            system_info.need_fullpath == false,
        "core requests bounded frontend bytes and advertises PRG and CRT");
  CHECK(system_info.block_extract == true,
        "archive extraction is not part of the PRG contract");
  CHECK(av_info.geometry.base_width == FRAME_WIDTH &&
            av_info.geometry.base_height == FRAME_HEIGHT &&
            av_info.geometry.max_width == FRAME_WIDTH &&
            av_info.geometry.max_height == FRAME_HEIGHT,
        "system AV contract reports 384 by 272 software frames");
  CHECK(fabs(av_info.timing.fps -
             (double)A64_GUEST_CLOCK_HZ /
                 (double)A64_PAL_CYCLES_PER_FRAME) < 0.000001 &&
            av_info.timing.sample_rate == 48000.0,
        "system AV contract reports exact PAL cadence and 48 kHz audio");
  CHECK(api.get_region() == RETRO_REGION_PAL,
        "system region reports PAL");
  CHECK(api.serialize_size() == 0U &&
            !api.serialize(NULL, 0U) && !api.unserialize(NULL, 0U) &&
            api.get_memory_data(RETRO_MEMORY_SYSTEM_RAM) == NULL &&
            api.get_memory_size(RETRO_MEMORY_SYSTEM_RAM) == 0U,
        "unsupported save state and memory operations report no support");
  return 1;
}

static int test_tracer(const char *core_path, const char *rom_directory,
                       const char *emit_path) {
  static const uint8_t waiting[] = {23U, 1U, 9U, 20U};
  static const uint8_t playing[] = {16U, 12U, 1U, 25U};
  uint8_t relay[MAX_RELAY_BYTES] = {0};
  size_t relay_size = 0U;
  CHECK(read_character_rom(rom_directory),
        "pinned character ROM is available for independent video decoding");
  CHECK(load_api(core_path), "Linux process dynamically loads the core ABI");
  CHECK(verify_av_contract(), "public API and AV contract are consistent");
  CHECK(initialize_frontend(rom_directory), "fake frontend callbacks initialize");
  CHECK(!api.load_game(NULL), "no-content load is refused");
  CHECK(load_relay(relay, &relay_size),
        "authored Relay PRG loads from the frontend data span");
  if (emit_path != NULL) {
    FILE *output = fopen(emit_path, "wb");
    if (output == NULL) {
      (void)fprintf(stderr, "FAIL: could not emit authored Relay PRG\n");
      return 0;
    }
    if (fwrite(relay, 1U, relay_size, output) != relay_size) {
      (void)fclose(output);
      (void)fprintf(stderr, "FAIL: could not emit authored Relay PRG\n");
      return 0;
    }
    if (fclose(output) != 0) {
      (void)fprintf(stderr, "FAIL: could not close authored Relay PRG\n");
      return 0;
    }
  }
  CHECK(wait_for_text(waiting, sizeof(waiting), 300U),
        "authored Relay reaches rendered WAIT through scheduled BASIC RUN");
  CHECK(batch_count > 0 && last_audio_frames >= 957U &&
            last_audio_frames <= 958U,
        "each PAL frame emits paced interleaved stereo samples");
  {
    const size_t frame_count = (size_t)batch_count;
    const uint64_t expected =
        (uint64_t)frame_count * A64_AUDIO_SAMPLE_RATE_HZ *
        A64_PAL_CYCLES_PER_FRAME / A64_GUEST_CLOCK_HZ;
    uint64_t difference = total_audio_frames > expected
                              ? total_audio_frames - expected
                              : expected - total_audio_frames;
    CHECK(difference <= 1U,
          "cumulative audio sample pacing stays within one sample");
  }
  memset(keyboard, 0, sizeof(keyboard));
  keyboard[RETROK_RETURN] = 1;
  CHECK(run_frames(2U), "frontend keyboard RETURN is held across two PAL frames");
  memset(keyboard, 0, sizeof(keyboard));
  CHECK(run_frames(1U), "frontend keyboard release is polled once");
  CHECK(wait_for_text(playing, sizeof(playing), 10U),
        "frontend RETURN changes the rendered Relay state to PLAY");
  CHECK(callback_error == 0 && pixel_format_set != 0,
        "frontend negotiated XRGB8888 and received valid video and audio");
  {
    size_t pixel;
    int high_byte_clear = 1;
    for (pixel = 0U; pixel < FRAME_PIXELS; ++pixel) {
      if ((last_frame[pixel] & UINT32_C(0xFF000000)) != 0U) {
        high_byte_clear = 0;
        break;
      }
    }
    CHECK(high_byte_clear,
          "XRGB8888 frame keeps the unused high byte clear");
  }
  api.unload_game();
  {
    const int polls_before = poll_count;
    const int videos_before = video_count;
    const int batches_before = batch_count;
    const int scalars_before = scalar_count;
    api.run();
    CHECK(poll_count == polls_before && video_count == videos_before &&
              batch_count == batches_before && scalar_count == scalars_before,
          "unloaded retro_run returns without guest callbacks");
  }
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "core unloads cleanly after deinit");
  core_handle = NULL;
  (void)fprintf(stdout, "libretro ABI tracer assertions=%zu frames=%d samples=%llu\n",
                assertions, video_count,
                (unsigned long long)total_audio_frames);
  return 1;
}

static int test_lifecycle(const char *core_path, const char *input_directory) {
  static const uint8_t waiting[] = {23U, 1U, 9U, 20U};
  static const uint8_t winning[] = {23U, 9U, 14U};
  uint8_t relay[MAX_RELAY_BYTES] = {0};
  uint8_t invalid_prg[32] = {0};
  uint8_t oversized_prg[40000] = {0};
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t snake[4512];
  size_t relay_size = 0U;
  uint16_t entry = 0U;
  uint64_t keyboard_turn = 0U;
  uint64_t keyboard_neutral = 0U;
  uint64_t joystick_turn = 0U;
  uint64_t joystick_neutral = 0U;
  char missing_path[4096];
  CHECK(read_character_rom(input_directory),
        "lifecycle process loads the pinned charset reference");
  CHECK(prepare_scratch_directory(input_directory),
        "lifecycle process makes an isolated firmware and Snake copy");
  system_directory = scratch_directory;
  CHECK(read_exact_asset(scratch_directory, "basic_generic.rom", basic,
                         sizeof(basic)) &&
            read_exact_asset(scratch_directory, "kernal_generic.rom", kernal,
                             sizeof(kernal)) &&
            read_exact_asset(scratch_directory, "chargen_openroms.rom",
                             character, sizeof(character)) &&
            read_exact_asset(scratch_directory, "snake.prg", snake,
                             sizeof(snake)),
        "lifecycle inputs match their pinned role sizes");
  CHECK(load_api(core_path), "lifecycle process dynamically loads the exact core");
  CHECK(initialize_frontend(scratch_directory),
        "lifecycle fake frontend installs all public callbacks");
  CHECK(a64_relay_game_generate(relay, sizeof(relay), &relay_size, &entry) &&
            entry == A64_RELAY_GAME_ENTRY,
        "lifecycle process generates authored Relay PRG bytes");
  CHECK(load_game_bytes(relay, relay_size),
        "initial Relay session loads through the standard ABI");
  CHECK(wait_for_text(waiting, sizeof(waiting), 300U),
        "initial Relay session reaches rendered WAIT");
  CHECK(failed_replacement_preserves_frame(invalid_prg, sizeof(invalid_prg)),
        "unsupported media refusal leaves the active Relay frame unchanged");
  CHECK(failed_replacement_preserves_frame(oversized_prg,
                                            sizeof(oversized_prg)),
        "oversized PRG refusal leaves the active Relay frame unchanged");
  {
    const char *old_system = system_directory;
    system_directory = NULL;
    CHECK(load_game_bytes(relay, relay_size) == 0,
          "missing system directory refuses a replacement");
    system_directory = old_system;
    CHECK(run_frames(1U) && frame_has_text(waiting, sizeof(waiting)),
          "system directory refusal leaves the active session playable");
  }
  accept_pixel_format = 0;
  CHECK(load_game_bytes(relay, relay_size) == 0,
        "frontend pixel negotiation refusal rejects replacement");
  accept_pixel_format = 1;
  CHECK(run_frames(1U) && frame_has_text(waiting, sizeof(waiting)),
        "pixel negotiation refusal leaves the active session playable");
  {
    const int path_size = snprintf(missing_path, sizeof(missing_path),
                                   "%s/kernal_generic.rom", scratch_directory);
    CHECK(path_size > 0 && (size_t)path_size < sizeof(missing_path) &&
              unlink(missing_path) == 0,
          "test removes a firmware role from its isolated input copy");
    CHECK(load_game_bytes(relay, relay_size) == 0,
          "missing KERNAL role refuses a replacement");
    CHECK(write_asset("kernal_generic.rom", kernal, sizeof(kernal)) &&
              run_frames(1U) && frame_has_text(waiting, sizeof(waiting)),
          "missing firmware role does not disturb the running Relay");
  }
  CHECK(write_asset("basic_generic.rom", basic, 1U),
        "test writes a short BASIC image in the isolated directory");
  CHECK(load_game_bytes(relay, relay_size) == 0,
        "short BASIC role refuses a replacement");
  CHECK(write_asset("basic_generic.rom", basic, sizeof(basic)) &&
            run_frames(1U) && frame_has_text(waiting, sizeof(waiting)),
        "short BASIC role does not disturb the running Relay");
  {
    uint8_t extra_character[A64_CHARACTER_ROM_BYTES + 1U];
    memcpy(extra_character, character, sizeof(character));
    extra_character[sizeof(character)] = 0U;
    CHECK(write_asset("chargen_openroms.rom", extra_character,
                      sizeof(extra_character)),
          "test writes a character ROM with an extra byte");
    CHECK(load_game_bytes(relay, relay_size) == 0,
          "extra character ROM data refuses a replacement");
    CHECK(write_asset("chargen_openroms.rom", character, sizeof(character)) &&
              run_frames(1U) && frame_has_text(waiting, sizeof(waiting)),
          "extra character ROM data does not disturb the running Relay");
  }
  CHECK(start_relay(), "fresh frontend Return starts Relay play");
  memset(relay, 0xA5, relay_size);
  CHECK(write_asset("basic_generic.rom", basic, 1U) &&
            write_asset("kernal_generic.rom", kernal, 1U) &&
            write_asset("chargen_openroms.rom", character, 1U),
        "caller overwrites its PRG buffer and all frontend firmware files");
  api.reset();
  CHECK(wait_for_text(waiting, sizeof(waiting), 300U),
        "reset restages owned PRG and firmware as a fresh Relay session");
  CHECK(write_asset("basic_generic.rom", basic, sizeof(basic)) &&
            write_asset("kernal_generic.rom", kernal, sizeof(kernal)) &&
            write_asset("chargen_openroms.rom", character, sizeof(character)),
        "lifecycle verifier restores its private firmware copy");
  {
    const int before_scalar = scalar_count;
    api.set_audio_sample_batch(NULL);
    batch_audio_active = 0;
    CHECK(run_frames(1U),
          "scalar audio fallback advances one fully presented PAL frame");
    CHECK(scalar_count - before_scalar >= 957 &&
              scalar_count - before_scalar <= 958,
          "scalar audio fallback emits the paced sample count");
    api.set_audio_sample_batch(audio_batch_callback);
    batch_audio_active = 1;
  }
  CHECK(start_relay(), "reset title accepts a fresh frontend Return");
  {
    const uint64_t neutral_frame = frame_hash();
    api.set_controller_port_device(0U, RETRO_DEVICE_NONE);
    joypad[0][RETRO_DEVICE_ID_JOYPAD_RIGHT] = 1;
    CHECK(run_frames(1U), "disabled port 0 still advances one neutral frame");
    CHECK(frame_hash() == neutral_frame,
          "RETRO_DEVICE_NONE contributes neutral joystick state");
    api.set_controller_port_device(0U, 99U);
    CHECK(run_frames(1U), "unsupported port 0 still advances one neutral frame");
    CHECK(frame_hash() == neutral_frame,
          "unsupported controller device contributes neutral joystick state");
    memset(joypad, 0, sizeof(joypad));
  }
  api.set_controller_port_device(0U, RETRO_DEVICE_JOYPAD);
  joypad[0][RETRO_DEVICE_ID_JOYPAD_RIGHT] = 1;
  CHECK(run_frames(1U), "RetroPad port 0 right input advances the game");
  memset(joypad, 0, sizeof(joypad));
  CHECK(run_frames(1U) && wait_for_text(winning, sizeof(winning), 3U),
        "port 0 right input reaches Relay WIN after release");
  CHECK(nonzero_audio_samples > 0U,
        "Relay WIN emits nonzero signed audio in both channels");
  api.reset();
  CHECK(wait_for_text(waiting, sizeof(waiting), 300U) && start_relay(),
        "second joystick-port replay starts from a fresh title");
  api.set_controller_port_device(1U, RETRO_DEVICE_JOYPAD);
  joypad[1][RETRO_DEVICE_ID_JOYPAD_RIGHT] = 1;
  CHECK(run_frames(1U), "RetroPad port 1 right input advances the game");
  memset(joypad, 0, sizeof(joypad));
  CHECK(run_frames(1U) && wait_for_text(winning, sizeof(winning), 3U),
        "port 1 maps independently to the C64 second joystick");
  CHECK(snake_replay(snake, sizeof(snake), 0U, 1, &keyboard_turn),
        "keyboard Space and W reach the published Snake control path");
  CHECK(snake_replay(snake, sizeof(snake), 0U, 0, &keyboard_neutral),
        "keyboard-neutral Snake replay is aligned to the same frame count");
  CHECK(keyboard_turn != keyboard_neutral,
        "released keyboard W leaves a different visible Snake path");
  CHECK(snake_replay(snake, sizeof(snake), 1U, 1, &joystick_turn),
        "port 2 B and up reach the published Snake control path");
  CHECK(snake_replay(snake, sizeof(snake), 1U, 0, &joystick_neutral),
        "port 2 neutral Snake replay is aligned to the same frame count");
  CHECK(joystick_turn != joystick_neutral,
        "released port 2 up leaves a different visible Snake path");
  api.unload_game();
  api.unload_game();
  {
    const int before_poll = poll_count;
    const int before_video = video_count;
    const int before_audio = batch_count;
    api.run();
    CHECK(poll_count == before_poll && video_count == before_video &&
              batch_count == before_audio,
          "repeated unload makes subsequent run calls inert");
  }
  api.deinit();
  api.init();
  CHECK(load_game_bytes(snake, sizeof(snake)) &&
            wait_for_snake_menu(300U),
        "load and run reach the Snake menu after deinit and reinitialization");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0,
        "lifecycle process closes the exact core after teardown");
  core_handle = NULL;
  (void)fprintf(stdout,
                "libretro ABI lifecycle assertions=%zu runs=%d audio=%llu\n",
                assertions, poll_count,
                (unsigned long long)(total_audio_frames +
                                     total_scalar_audio_frames));
  return 1;
}

static int write_new_file(const char *path, const uint8_t *bytes, size_t size) {
  FILE *file = fopen(path, "wbx");
  if (file == NULL) {
    return 0;
  }
  const size_t written = fwrite(bytes, 1U, size, file);
  const int closed = fclose(file);
  if (written != size || closed != 0) {
    (void)unlink(path);
    return 0;
  }
  return 1;
}

static int write_cartridge_firmware_with(
    void (*initialize)(uint8_t *, uint8_t *), const char *directory) {
  char subdir[4096];
  char system_path[4096];
  char character_path[4096];
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const int subdir_length = snprintf(subdir, sizeof(subdir), "%s/c64gs", directory);
  const int system_length =
      snprintf(system_path, sizeof(system_path), "%s/390852-01.u4", subdir);
  const int character_length =
      snprintf(character_path, sizeof(character_path), "%s/901225-01.u5", subdir);
  if (subdir_length <= 0 || (size_t)subdir_length >= sizeof(subdir) ||
      system_length <= 0 || (size_t)system_length >= sizeof(system_path) ||
      character_length <= 0 || (size_t)character_length >= sizeof(character_path) ||
      mkdir(subdir, 0700) != 0) {
    return 0;
  }
  initialize(system, character);
  if (write_new_file(system_path, system, sizeof(system)) &&
      write_new_file(character_path, character, sizeof(character))) {
    return 1;
  }
  (void)unlink(system_path);
  (void)unlink(character_path);
  (void)rmdir(subdir);
  return 0;
}

static int write_cartridge_firmware(const char *directory) {
  return write_cartridge_firmware_with(a64_cartridge_firmware_initialize,
                                       directory);
}

/* The text-output ABI is additive: the reset witness above stays byte-identical,
 * so the Beacon golden frames and every existing ABI mode keep their bytes. */
static int write_cartridge_firmware_text(const char *directory) {
  return write_cartridge_firmware_with(a64_cartridge_firmware_initialize_text,
                                       directory);
}

static uint32_t beacon_pixel(unsigned row, unsigned column,
                             unsigned glyph_x, unsigned glyph_y) {
  /* Beacon scrolls by three, which puts row 0 at the top of the window. */
  const unsigned y = DISPLAY_Y + row * 8U + glyph_y;
  const unsigned x = DISPLAY_X + column * 8U + glyph_x;
  return last_frame[(size_t)y * FRAME_WIDTH + x] & UINT32_C(0xFFFFFF);
}

static int cartridge_refuses(const struct retro_game_info *game,
                             const char *message) {
  const uint64_t before = frame_hash();
  last_core_error[0] = '\0';
  return !api.load_game(game) && strstr(last_core_error, message) != NULL &&
         run_frames(2U) && before == frame_hash();
}

static int test_cartridge(const char *core_path, const char *rom_directory,
                          const char *crt_path) {
  static const struct {
    size_t offset;
    uint8_t value;
    const char *error;
  } invalid[] = {
      {0U, 'X', "header signature"},
      {0x13U, 0x3FU, "header size"},
      {0x15U, 1U, "version 1.0"},
      {0x17U, 17U, "Dinamic requires exactly 16 ROM CHIP banks"},
      /* Keep a witness for the 8 KiB type refusal: a type the new arms do not
       * intercept still reaches the normal 8 KiB parser. */
      {0x16U, 1U, "type 0"},
      {0x19U, 0U, "exactly two ROM CHIP packets"},
      {64U, 'X', "ROM CHIP"},
      {0x4BU, 1U, "bank 0"},
      {0x4CU, 0xA0U, "load at"},
      {84U, 0U, "autostart signature"},
  };
  static const struct {
    unsigned direction;
    unsigned row;
    unsigned column;
  } path[] = {
      {RETRO_DEVICE_ID_JOYPAD_LEFT, 11U, 14U},
      {RETRO_DEVICE_ID_JOYPAD_DOWN, 12U, 14U},
      {RETRO_DEVICE_ID_JOYPAD_UP, 11U, 14U},
      {RETRO_DEVICE_ID_JOYPAD_RIGHT, 11U, 15U},
      {RETRO_DEVICE_ID_JOYPAD_RIGHT, 11U, 16U},
      {RETRO_DEVICE_ID_JOYPAD_RIGHT, 11U, 17U},
      {RETRO_DEVICE_ID_JOYPAD_RIGHT, 11U, 18U},
      {RETRO_DEVICE_ID_JOYPAD_UP, 10U, 18U},
      {RETRO_DEVICE_ID_JOYPAD_UP, 9U, 18U},
      {RETRO_DEVICE_ID_JOYPAD_UP, 8U, 18U},
  };
  uint8_t cartridge[BEACON_CRT_BYTES];
  uint8_t mutated[BEACON_CRT_BYTES + 1U];
  const struct retro_game_info game = {
      .data = cartridge, .size = sizeof(cartridge)};
  struct retro_game_info bad = {
      .path = "beacon.CRT", .data = mutated, .size = sizeof(cartridge)};
  const uint32_t yellow = UINT32_C(0xCACD5A);
  const uint32_t white = UINT32_C(0xFFFFFF);
  FILE *crt = fopen(crt_path, "rb");
  CHECK(crt != NULL, "authored cartridge file is readable");
  const size_t size = fread(cartridge, 1U, sizeof(cartridge), crt);
  const int extra = fgetc(crt);
  const int good_read = !ferror(crt);
  const int closed = fclose(crt);
  CHECK(size == sizeof(cartridge) && extra == EOF && good_read && closed == 0,
        "Beacon is a bounded normal 8 KiB CRT");
  CHECK(load_api(core_path) && verify_av_contract() &&
            initialize_frontend(rom_directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game) && pixel_format_set && run_frames(6U) &&
            beacon_pixel(2U, 17U, 2U, 0U) == yellow,
        "raw CRT span boots through firmware to the visible title");
  const uint64_t title = frame_hash();
  memcpy(mutated, cartridge, sizeof(cartridge));
  for (size_t i = 0U; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    mutated[invalid[i].offset] = invalid[i].value;
    CHECK(cartridge_refuses(&bad, invalid[i].error), invalid[i].error);
    mutated[invalid[i].offset] = cartridge[invalid[i].offset];
  }
  bad.size = 40U;
  CHECK(cartridge_refuses(&bad, "header is truncated"),
        "truncated CRT is diagnosed and the session continues");
  mutated[sizeof(cartridge)] = 0U;
  bad.size = sizeof(mutated);
  CHECK(cartridge_refuses(&bad, "no trailing data"),
        "extra CRT data is diagnosed and the session continues");
  system_directory = NULL;
  CHECK(cartridge_refuses(&game, "system directory"),
        "unavailable firmware is diagnosed and the session continues");
  system_directory = rom_directory;

  joypad[1][RETRO_DEVICE_ID_JOYPAD_B] = 1;
  keyboard[RETROK_RETURN] = 1;
  CHECK(run_frames(3U) && frame_hash() == title && keyboard_queries == 0U,
        "keyboard input cannot start the cartridge and Beacon ignores port 1");
  joypad[1][RETRO_DEVICE_ID_JOYPAD_B] = 0;
  keyboard[RETROK_RETURN] = 0;
  joypad[0][RETRO_DEVICE_ID_JOYPAD_B] = 1;
  CHECK(run_frames(4U) && beacon_pixel(11U, 14U, 3U, 2U) == white &&
            beacon_pixel(8U, 18U, 3U, 2U) == yellow,
        "RetroPad player 1 B reaches cartridge fire on guest port 2");
  joypad[0][RETRO_DEVICE_ID_JOYPAD_B] = 0;
  joypad[0][RETRO_DEVICE_ID_JOYPAD_RIGHT] = 1;
  CHECK(run_frames(4U) && beacon_pixel(11U, 15U, 3U, 2U) == white,
        "held right moves exactly one cell");
  const uint64_t moved = frame_hash();
  joypad[0][RETRO_DEVICE_ID_JOYPAD_RIGHT] = 0;
  CHECK(run_frames(4U) && frame_hash() == moved && nonzero_audio_samples == 0U,
        "released directions leave the player stationary and the cue silent");
  for (size_t i = 0U; i < sizeof(path) / sizeof(path[0]); ++i) {
    joypad[0][path[i].direction] = 1;
    CHECK(run_frames(3U) &&
              beacon_pixel(path[i].row, path[i].column, 3U, 2U) == white,
          "controller direction moves the spark to the expected cell");
    joypad[0][path[i].direction] = 0;
    CHECK(run_frames(3U), "controller direction delivers release");
  }
  CHECK(beacon_pixel(17U, 17U, 1U, 0U) == yellow &&
            nonzero_audio_samples > 0U && keyboard_queries == 0U,
        "controller alone reaches a visible win with nonzero stereo PCM");
  api.reset();
  CHECK(run_frames(6U) && frame_hash() == title,
        "core reset retains the cartridge and restores the title");
  api.unload_game();
  const int before_unloaded = video_count;
  api.run();
  CHECK(video_count == before_unloaded && api.load_game(&game) &&
            run_frames(6U) && frame_hash() == title,
        "unload stops output and reloading cold-boots the same title");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* Normal 8 KiB cartridge that sounds a held note, waits for fire on port 2
 * and raster line $80, turns the border red and then executes $02. */
static void build_halting_cartridge(uint8_t cartridge[BEACON_CRT_BYTES]) {
  static const uint8_t header[] = {
      'C',   '6',   '4',   ' ',   'C',   'A',   'R',   'T',
      'R',   'I',   'D',   'G',   'E',   ' ',   ' ',   ' ',
      0x00U, 0x00U, 0x00U, 0x40U, 0x01U, 0x00U, 0x00U, 0x00U,
      0x00U, 0x01U};
  static const uint8_t chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                 0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                 0x80U, 0x00U, 0x20U, 0x00U};
  static const uint8_t roml[] = {
      /* $8000: cold and warm vectors, CBM80 */
      0x09U, 0x80U, 0x09U, 0x80U, 0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U,
      /* $8009: volume, frequency, envelope, triangle with gate */
      0xA9U, 0x0FU, 0x8DU, 0x18U, 0xD4U, 0xA9U, 0x20U, 0x8DU, 0x01U, 0xD4U,
      0xA9U, 0x00U, 0x8DU, 0x05U, 0xD4U, 0xA9U, 0xF0U, 0x8DU, 0x06U, 0xD4U,
      0xA9U, 0x11U, 0x8DU, 0x04U, 0xD4U,
      /* $8022: wait for fire */
      0xADU, 0x00U, 0xDCU, 0x29U, 0x10U, 0xD0U, 0xF9U,
      /* $8029: wait for raster line $80 */
      0xADU, 0x12U, 0xD0U, 0xC9U, 0x80U, 0xD0U, 0xF9U,
      /* $8030: red border, then an undocumented opcode at $8035 */
      0xA9U, 0x02U, 0x8DU, 0x20U, 0xD0U, 0x02U};
  memset(cartridge, 0, BEACON_CRT_BYTES);
  memcpy(cartridge, header, sizeof(header));
  memcpy(cartridge + 64U, chip, sizeof(chip));
  memcpy(cartridge + 80U, roml, sizeof(roml));
}

/* The normal 16 KiB header and ROML payload, shared by both encodings: the
 * two-CHIP form and the single-CHIP form the retail corpus uses. */
static const uint8_t normal_16k_header[] = {
    'C',   '6',   '4',   ' ',   'C',   'A',   'R',   'T',
    'R',   'I',   'D',   'G',   'E',   ' ',   ' ',   ' ',
    0x00U, 0x00U, 0x00U, 0x40U, 0x01U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U};
static const uint8_t normal_16k_roml[] = {
    /* $8000: cold and warm vectors, CBM80 */
    0x09U, 0x80U, 0x09U, 0x80U, 0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U,
    /* $8009: screen on, blue background */
    0xA9U, 0x1BU, 0x8DU, 0x11U, 0xD0U, 0xA9U, 0x06U, 0x8DU, 0x21U, 0xD0U,
    /* $8013: mirror $A000 into the border forever */
    0xADU, 0x00U, 0xA0U, 0x8DU, 0x20U, 0xD0U, 0x4CU, 0x13U, 0x80U};

/* Normal 16 KiB cartridge, EXROM low / GAME low: two 8 KiB ROM CHIP packets
 * at $8000 and $A000. Screen on, then a loop mirroring $A000 into the border. */
static void build_normal_16k_cartridge(uint8_t cartridge[CRT_16K_BYTES]) {
  static const uint8_t low_chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                     0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                     0x80U, 0x00U, 0x20U, 0x00U};
  static const uint8_t high_chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                      0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                      0xA0U, 0x00U, 0x20U, 0x00U};
  memset(cartridge, 0, CRT_16K_BYTES);
  memcpy(cartridge, normal_16k_header, sizeof(normal_16k_header));
  memcpy(cartridge + 64U, low_chip, sizeof(low_chip));
  memcpy(cartridge + 80U, normal_16k_roml, sizeof(normal_16k_roml));
  memcpy(cartridge + SECOND_CHIP_OFFSET, high_chip, sizeof(high_chip));
  cartridge[SECOND_CHIP_OFFSET + 16U] = 0x02U;
}

/* The same layout in one 16400-byte ROM CHIP at $8000: the first half is
 * ROML and the second half is ROMH. */
static void build_normal_16k_single_cartridge(
    uint8_t cartridge[CRT_16K_SINGLE_BYTES]) {
  static const uint8_t chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                 0x40U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                 0x80U, 0x00U, 0x40U, 0x00U};
  memset(cartridge, 0, CRT_16K_SINGLE_BYTES);
  memcpy(cartridge, normal_16k_header, sizeof(normal_16k_header));
  memcpy(cartridge + 64U, chip, sizeof(chip));
  memcpy(cartridge + 80U, normal_16k_roml, sizeof(normal_16k_roml));
  cartridge[80U + A64_ROML_ROM_BYTES] = 0x02U;
}

/* Ultimax, EXROM high / GAME low: a ROML CHIP at $8000 and a ROMH CHIP at
 * $E000. ROMH[0] is SEI and the reset vector points back at it, so the shape
 * parses and would boot. */
static void build_ultimax_cartridge(uint8_t cartridge[CRT_16K_BYTES]) {
  static const uint8_t low_chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                     0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                     0x80U, 0x00U, 0x20U, 0x00U};
  static const uint8_t high_chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                      0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                      0xE0U, 0x00U, 0x20U, 0x00U};
  static const uint8_t romh_program[] = {0x78U, 0x4CU, 0x01U, 0xE0U};
  memset(cartridge, 0, CRT_16K_BYTES);
  memcpy(cartridge, normal_16k_header, sizeof(normal_16k_header));
  cartridge[0x18U] = 1U;
  cartridge[0x19U] = 0U;
  memcpy(cartridge + 64U, low_chip, sizeof(low_chip));
  cartridge[80U] = 0x09U;
  memcpy(cartridge + SECOND_CHIP_OFFSET, high_chip, sizeof(high_chip));
  memcpy(cartridge + SECOND_CHIP_OFFSET + 16U, romh_program,
         sizeof(romh_program));
  cartridge[SECOND_CHIP_OFFSET + 16U + 0x1FFCU] = 0x00U;
  cartridge[SECOND_CHIP_OFFSET + 16U + 0x1FFCU + 1U] = 0xE0U;
}

/* Magic Desk, EXROM low / GAME low with hardware type 19: three 8 KiB ROM CHIP
 * packets declaring banks 1, 0 and 2, deliberately out of packet order. Bank 0
 * carries the normal 16 KiB ROML payload so a valid image would boot; the other
 * two banks carry distinct marker bytes at $8000 and $8200. */
static void build_magic_desk_cartridge(uint8_t cartridge[CRT_MAGIC_DESK_BYTES]) {
  static const uint8_t chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                 0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                 0x80U, 0x00U, 0x20U, 0x00U};
  const size_t bank_1 = 64U;
  const size_t bank_0 = bank_1 + 16U + A64_ROML_ROM_BYTES;
  const size_t bank_2 = bank_0 + 16U + A64_ROML_ROM_BYTES;
  memset(cartridge, 0, CRT_MAGIC_DESK_BYTES);
  memcpy(cartridge, normal_16k_header, sizeof(normal_16k_header));
  cartridge[0x17U] = 0x13U;
  memcpy(cartridge + bank_1, chip, sizeof(chip));
  cartridge[bank_1 + 11U] = 1U;
  cartridge[bank_1 + 16U] = 0x11U;
  cartridge[bank_1 + 16U + 0x200U] = 0x20U;
  memcpy(cartridge + bank_0, chip, sizeof(chip));
  cartridge[bank_0 + 11U] = 0U;
  memcpy(cartridge + bank_0 + 16U, normal_16k_roml, sizeof(normal_16k_roml));
  memcpy(cartridge + bank_2, chip, sizeof(chip));
  cartridge[bank_2 + 11U] = 2U;
  cartridge[bank_2 + 16U] = 0x12U;
  cartridge[bank_2 + 16U + 0x200U] = 0x36U;
}

/* A contiguous Magic Desk image whose packets declare banks 0..bank_count-1.
 * Bank 0 carries the normal 16 KiB ROML payload so a 64-bank image is bootable;
 * the other banks are zero. Heap-allocated because the boundary images are far
 * too large for the stack. */
static uint8_t *build_banked_magic_desk(size_t bank_count, size_t *out_size) {
  static const uint8_t chip[] = {'C',   'H',   'I',   'P',   0x00U, 0x00U,
                                 0x20U, 0x10U, 0x00U, 0x00U, 0x00U, 0x00U,
                                 0x80U, 0x00U, 0x20U, 0x00U};
  const size_t packet = 16U + A64_ROML_ROM_BYTES;
  const size_t size = 64U + bank_count * packet;
  uint8_t *image = (uint8_t *)malloc(size);
  size_t bank;
  if (image == NULL) {
    return NULL;
  }
  memset(image, 0, size);
  memcpy(image, normal_16k_header, sizeof(normal_16k_header));
  image[0x17U] = 0x13U;
  for (bank = 0U; bank < bank_count; ++bank) {
    const size_t offset = 64U + bank * packet;
    memcpy(image + offset, chip, sizeof(chip));
    image[offset + 10U] = (uint8_t)((bank >> 8U) & 0xFFU);
    image[offset + 11U] = (uint8_t)(bank & 0xFFU);
  }
  memcpy(image + 64U + 16U, normal_16k_roml, sizeof(normal_16k_roml));
  *out_size = size;
  return image;
}

static int fire_until_halt(unsigned expected_messages) {
  unsigned frame;
  joypad[0][RETRO_DEVICE_ID_JOYPAD_B] = 1;
  for (frame = 0U; frame < 10U && message_count < expected_messages; ++frame) {
    if (!run_frames(1U)) {
      return 0;
    }
  }
  joypad[0][RETRO_DEVICE_ID_JOYPAD_B] = 0;
  return message_count == expected_messages &&
         halt_log_count == expected_messages;
}

static int sounds_before_fire(unsigned expected_messages) {
  const uint64_t before = nonzero_audio_samples;
  return run_frames(6U) && nonzero_audio_samples > before &&
         message_count == expected_messages &&
         halt_log_count == expected_messages;
}

static int test_halt(const char *core_path, const char *directory) {
  uint8_t cartridge[BEACON_CRT_BYTES];
  const struct retro_game_info game = {.data = cartridge,
                                       .size = sizeof(cartridge)};
  build_halting_cartridge(cartridge);
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the core");
  CHECK(api.load_game(&game), "halting cartridge boots");
  CHECK(sounds_before_fire(0U), "running cartridge sounds and reports nothing");
  CHECK(fire_until_halt(1U), "halt gives one notice and one error log");
  CHECK(message_frames > 0U && strstr(last_message, "$02") != NULL &&
            strstr(last_message, "$8035") != NULL &&
            strstr(halt_log, "$02") != NULL &&
            strstr(halt_log, "$8035") != NULL,
        "notice and log name the opcode and address");
  const uint32_t top = last_frame[0];
  const uint64_t halted_frame = frame_hash();
  const uint64_t sounded = nonzero_audio_samples;
  CHECK(last_frame[(size_t)(FRAME_HEIGHT - 1U) * FRAME_WIDTH] != top,
        "halting frame differs between top and bottom border");
  for (unsigned frame = 0U; frame < 10U; ++frame) {
    CHECK(run_frames(1U) && last_frame[0] == top,
          "halted picture keeps the halting frame top-left pixel");
    CHECK(frame_hash() == halted_frame, "halted picture stays frozen");
  }
  CHECK(nonzero_audio_samples == sounded && message_count == 1U &&
            halt_log_count == 1U && callback_error == 0,
        "halted session is silent and reports once");
  api.reset();
  CHECK(sounds_before_fire(1U), "reset returns the audio");
  CHECK(fire_until_halt(2U), "a halt after reset is reported again");
  api.unload_game();
  CHECK(api.load_game(&game) && sounds_before_fire(2U),
        "reloading returns the audio");
  CHECK(fire_until_halt(3U), "a halt after reload is reported again");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

static int test_crt_layout(const char *core_path, const char *directory) {
  /* One single- or double-field mutation per unsupported layout, each named
   * by its own refusal. The legacy mode string stays reachable for its real
   * cause. `base` selects the image each row mutates: 0 the 16 KiB two-CHIP
   * form, 1 the 16 KiB single-CHIP form, 2 the Ultimax two-CHIP form, 3 the
   * three-bank Magic Desk form.
   */
  static const struct {
    int base;
    size_t offset;
    uint8_t value;
    size_t second_offset;
    uint8_t second_value;
    size_t size;
    const char *error;
  } invalid[] = {
      {0, 0x19U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "16 KiB mode requires EXROM low and GAME low"},
      {0, NO_OFFSET, 0U, NO_OFFSET, 0U, 64U + 16U + A64_ROML_ROM_BYTES,
       "16 KiB mode requires exactly two ROM CHIP packets"},
      {0, SECOND_CHIP_OFFSET + 13U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "16 KiB mode requires the high ROM CHIP at $A000"},
      {0, SECOND_CHIP_OFFSET + 11U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "16 KiB mode requires ROM bank 0 on both ROM CHIP packets"},
      {0, 0x18U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax high ROM CHIP packet must load at $E000"},
      {0, 0x17U, 5U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ocean requires 4, 8 or 16 ROM CHIP banks"},
      /* The 16 KiB base has two 8 KiB CHIP packets, so hardware type 17 reaches
       * the Dinamic parser's exact-16 count refusal and type 18 reaches the
       * Zaxxon 8 KiB-ROML-variant refusal by name. */
      {0, 0x17U, 17U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Dinamic requires exactly 16 ROM CHIP banks"},
      {0, 0x17U, 18U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Zaxxon 8 KiB ROML variant is not supported"},
      {0, 0x18U, 1U, 0x19U, 1U, CRT_16K_BYTES,
       "normal 8 KiB mode requires EXROM low and GAME high"},
      {0, NO_OFFSET, 0U, NO_OFFSET, 0U, CRT_16K_BYTES + 1U,
       "expected two ROM CHIP packets and no trailing data"},
      {1, 64U + 12U, 0xA0U, NO_OFFSET, 0U, CRT_16K_SINGLE_BYTES,
       "16 KiB mode requires the single ROM CHIP at $8000"},
      {1, 64U + 14U, 0x20U, NO_OFFSET, 0U, CRT_16K_SINGLE_BYTES,
       "16 KiB mode requires the single ROM CHIP to hold 16384 bytes"},
      {1, NO_OFFSET, 0U, NO_OFFSET, 0U, 64U + 16U + A64_ROML_ROM_BYTES,
       "16 KiB single ROM CHIP packet is truncated"},
      {1, NO_OFFSET, 0U, NO_OFFSET, 0U, CRT_16K_SINGLE_BYTES + 1U,
       "expected one 16 KiB ROM CHIP packet and no trailing data"},
      {2, 0x1AU, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax reserved header bytes must be zero"},
      {2, NO_OFFSET, 0U, NO_OFFSET, 0U, 79U,
       "Ultimax cartridge is truncated"},
      {2, 64U, 'X', NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax ROM CHIP packet is missing"},
      {2, 64U + 4U, 0x20U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax ROM CHIP packet must contain exactly 8192 bytes"},
      {2, 64U + 9U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax ROM CHIP packet must use ROM type"},
      {2, 64U + 11U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax ROM CHIP packets must use bank 0"},
      {2, 64U + 13U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax ROM CHIP packet must load at $8000"},
      {2, SECOND_CHIP_OFFSET, 'X', NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax high ROM CHIP packet is missing or wrong-sized"},
      {2, SECOND_CHIP_OFFSET + 9U, 1U, NO_OFFSET, 0U, CRT_16K_BYTES,
       "Ultimax high ROM CHIP packet must use ROM type"},
      {2, NO_OFFSET, 0U, NO_OFFSET, 0U, CRT_16K_BYTES + 1U,
       "expected two Ultimax ROM CHIP packets and no trailing data"},
      {2, 64U + 6U, 0x40U, 64U + 7U, 0x10U, CRT_16K_BYTES,
       "Ultimax requires two 8 KiB ROM CHIP packets, not one 16 KiB CHIP"},
      /* Magic Desk rows: base 3 declares banks 1, 0, 2 out of packet order, so
       * the second CHIP is bank 0 and the third is bank 2. Every refusal string
       * appears exactly once inside this table. */
      {3, 0x1AU, 1U, NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES,
       "Magic Desk reserved header bytes must be zero"},
      {3, NO_OFFSET, 0U, NO_OFFSET, 0U, 64U,
       "Magic Desk cartridge is truncated"},
      {3, 64U, 'X', NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES,
       "Magic Desk ROM CHIP packet is missing"},
      {3, 64U + 7U, 0x11U, NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES,
       "Magic Desk ROM CHIP packet must declare 8192 bytes"},
      {3, 64U + 9U, 1U, NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES,
       "Magic Desk ROM CHIP packet must use ROM type"},
      {3, 64U + 11U, 64U, NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES,
       "Magic Desk ROM CHIP bank must be below 64"},
      {3, 64U + 15U, 1U, NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES,
       "Magic Desk ROM CHIP packet must hold 8192 bytes"},
      {3, 64U + 16U + A64_ROML_ROM_BYTES + 11U, 1U, NO_OFFSET, 0U,
       CRT_MAGIC_DESK_BYTES, "Magic Desk ROM CHIP bank appears more than once"},
      {3, 64U + 2U * (16U + A64_ROML_ROM_BYTES) + 11U, 3U, NO_OFFSET, 0U,
       CRT_MAGIC_DESK_BYTES, "Magic Desk ROM CHIP bank sequence has a gap"},
      {3, 64U + 11U, 0U, NO_OFFSET, 0U,
       64U + 16U + A64_ROML_ROM_BYTES,
       "Magic Desk requires at least two ROM CHIP banks"},
      {3, NO_OFFSET, 0U, NO_OFFSET, 0U, CRT_MAGIC_DESK_BYTES + 1U,
       "expected Magic Desk ROM CHIP packets and no trailing data"},
  };
  const size_t case_count = sizeof(invalid) / sizeof(invalid[0]);
  uint8_t cartridge[CRT_16K_BYTES];
  uint8_t mutated[CRT_16K_BYTES + 1U];
  uint8_t single_cartridge[CRT_16K_SINGLE_BYTES];
  uint8_t single_mutated[CRT_16K_SINGLE_BYTES + 1U];
  uint8_t ultimax_cartridge[CRT_16K_BYTES];
  uint8_t ultimax_mutated[CRT_16K_BYTES + 1U];
  uint8_t magic_cartridge[CRT_MAGIC_DESK_BYTES];
  uint8_t magic_mutated[CRT_MAGIC_DESK_BYTES + 1U];
  char messages[sizeof(invalid) / sizeof(invalid[0])][256];
  struct retro_game_info bad = {
      .path = "layout.crt", .data = mutated, .size = CRT_16K_BYTES};
  const struct retro_game_info game = {.path = "normal-16k.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t live;
  build_normal_16k_cartridge(cartridge);
  build_normal_16k_single_cartridge(single_cartridge);
  build_ultimax_cartridge(ultimax_cartridge);
  build_magic_desk_cartridge(magic_cartridge);
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the core");
  CHECK(api.load_game(&game), "plain 16 KiB normal cartridge boots");
  CHECK(run_frames(2U), "the 16 KiB session advances two PAL frames");
  live = frame_hash();
  CHECK(run_frames(1U) && frame_hash() == live,
        "the 16 KiB border loop presents a stable frame");
  for (size_t i = 0U; i < case_count; ++i) {
    uint8_t *const base = invalid[i].base == 1   ? single_cartridge
                          : invalid[i].base == 2 ? ultimax_cartridge
                          : invalid[i].base == 3 ? magic_cartridge
                                                 : cartridge;
    uint8_t *const target = invalid[i].base == 1   ? single_mutated
                            : invalid[i].base == 2 ? ultimax_mutated
                            : invalid[i].base == 3 ? magic_mutated
                                                   : mutated;
    const size_t base_size =
        invalid[i].base == 1 ? CRT_16K_SINGLE_BYTES
        : invalid[i].base == 3 ? CRT_MAGIC_DESK_BYTES
                               : CRT_16K_BYTES;
    memcpy(target, base, base_size);
    target[base_size] = 0U;
    if (invalid[i].offset != NO_OFFSET) {
      target[invalid[i].offset] = invalid[i].value;
    }
    if (invalid[i].second_offset != NO_OFFSET) {
      target[invalid[i].second_offset] = invalid[i].second_value;
    }
    bad.data = target;
    bad.size = invalid[i].size;
    CHECK(cartridge_refuses(&bad, invalid[i].error), invalid[i].error);
    (void)snprintf(messages[i], sizeof(messages[i]), "%s", last_core_error);
  }
  {
    int distinct = 1;
    for (size_t i = 0U; i < case_count; ++i) {
      if (messages[i][0] == '\0') {
        distinct = 0;
      }
      for (size_t j = i + 1U; j < case_count; ++j) {
        if (strcmp(messages[i], messages[j]) == 0) {
          distinct = 0;
        }
      }
    }
    CHECK(distinct, "every refusal names a distinct, non-empty cause");
  }
  /* The Ultimax base mutated to hardware type 5 also reaches the Ocean parser
   * and is refused by the same count reason as the 16 KiB type-5 row above. It
   * stays outside the table because the distinctness check cannot hold two
   * identical literals; the table row already witnesses the reachable string. */
  memcpy(ultimax_mutated, ultimax_cartridge, CRT_16K_BYTES);
  ultimax_mutated[0x17U] = 5U;
  bad.data = ultimax_mutated;
  bad.size = CRT_16K_BYTES;
  CHECK(cartridge_refuses(&bad, "Ocean requires 4, 8 or 16 ROM CHIP banks"),
        "an Ultimax base mutated to type 5 reaches the Ocean count refusal");
  /* The 16 KiB pair routes to Magic Desk once its hardware type is 19. Its two
   * CHIPs both declare bank 0, so the type-19 dispatch is witnessed outside the
   * table without sharing a row with the base-3 duplicate. */
  memcpy(mutated, cartridge, CRT_16K_BYTES);
  mutated[0x17U] = 19U;
  bad.data = mutated;
  bad.size = CRT_16K_BYTES;
  CHECK(cartridge_refuses(&bad, "Magic Desk ROM CHIP bank appears more than once"),
        "a type-19 16 KiB image routes to the Magic Desk duplicate-bank refusal");
  /* Two faults at once on the Magic Desk base: the fixed check order names the
   * first CHIP's packet size before the second CHIP's type. */
  memcpy(magic_mutated, magic_cartridge, CRT_MAGIC_DESK_BYTES);
  magic_mutated[64U + 7U] = 0x11U;
  magic_mutated[64U + 16U + A64_ROML_ROM_BYTES + 9U] = 1U;
  bad.data = magic_mutated;
  bad.size = CRT_MAGIC_DESK_BYTES;
  CHECK(cartridge_refuses(&bad,
                          "Magic Desk ROM CHIP packet must declare 8192 bytes"),
        "the fixed check order names the packet size before the next CHIP's "
        "type");
  /* A zero-byte game is refused by the core's bounded-data guard, not by a
   * layout parser. */
  bad.data = magic_mutated;
  bad.size = 0U;
  CHECK(cartridge_refuses(&bad, "bounded game data is required"),
        "a zero-byte game is refused by the bounded-data guard");
  /* One byte short of three full packets: the third payload cannot fit. */
  memcpy(magic_mutated, magic_cartridge, CRT_MAGIC_DESK_BYTES);
  bad.data = magic_mutated;
  bad.size = CRT_MAGIC_DESK_BYTES - 1U;
  CHECK(cartridge_refuses(&bad,
                          "Magic Desk ROM CHIP packet must hold 8192 bytes"),
        "a one-byte-short Magic Desk image names the payload size");
  /* The high bank shares the low bank's reason, so it is proven outside the
   * table where the distinctness check cannot see a duplicate. */
  memcpy(ultimax_mutated, ultimax_cartridge, CRT_16K_BYTES);
  ultimax_mutated[SECOND_CHIP_OFFSET + 11U] = 1U;
  bad.data = ultimax_mutated;
  bad.size = CRT_16K_BYTES;
  CHECK(cartridge_refuses(&bad, "Ultimax ROM CHIP packets must use bank 0"),
        "the high ROM CHIP bank is refused by the shared bank reason");
  /* Two faults at once: the fixed check order names the low packet size
   * before the high load. */
  memcpy(ultimax_mutated, ultimax_cartridge, CRT_16K_BYTES);
  ultimax_mutated[64U + 4U] = 0x20U;
  ultimax_mutated[SECOND_CHIP_OFFSET + 13U] = 0xA0U;
  bad.data = ultimax_mutated;
  bad.size = CRT_16K_BYTES;
  CHECK(cartridge_refuses(&bad,
                          "Ultimax ROM CHIP packet must contain exactly 8192 bytes"),
        "the fixed check order names the low packet-size fault before the "
        "high load");
  /* A ROMH reset vector into RAM ($0400) is refused by name at the adapter
   * boundary, so the new issue never logs as "unknown". This row stays
   * outside messages[] because its reason is not one of the malformed-shape
   * strings the distinctness check compares. */
  memcpy(ultimax_mutated, ultimax_cartridge, CRT_16K_BYTES);
  ultimax_mutated[SECOND_CHIP_OFFSET + 16U + 0x1FFCU] = 0x00U;
  ultimax_mutated[SECOND_CHIP_OFFSET + 16U + 0x1FFDU] = 0x04U;
  bad.data = ultimax_mutated;
  bad.size = CRT_16K_BYTES;
  CHECK(cartridge_refuses(&bad,
                          "Ultimax reset vector is outside cartridge ROM"),
        "the adapter names an out-of-range Ultimax reset vector");
  /* The 64-bank cap is proven on both sides. The 65th CHIP declares bank 64,
   * which the adapter refuses before indexing the fixed arrays. */
  {
    size_t sixty_five_size = 0U;
    uint8_t *const sixty_five = build_banked_magic_desk(65U, &sixty_five_size);
    CHECK(sixty_five != NULL, "the 65-bank image is allocated");
    if (sixty_five != NULL) {
      bad.data = sixty_five;
      bad.size = sixty_five_size;
      CHECK(cartridge_refuses(&bad,
                              "Magic Desk ROM CHIP bank must be below 64"),
            "a 65-bank image is refused by the below-64 reason");
      free(sixty_five);
    }
  }
  CHECK(run_frames(1U) && frame_hash() == live,
        "the refused loads leave the 16 KiB session playable");
  /* An accepted load replaces the live machine, so the 64-bank image is loaded
   * only after the 16 KiB frame-hash assertion above. */
  {
    size_t sixty_four_size = 0U;
    uint8_t *const sixty_four = build_banked_magic_desk(64U, &sixty_four_size);
    const struct retro_game_info wide = {.path = "wide-magic-desk.crt",
                                         .data = sixty_four,
                                         .size = sixty_four_size};
    CHECK(sixty_four != NULL, "the 64-bank image is allocated");
    if (sixty_four != NULL) {
      CHECK(api.load_game(&wide),
            "a 64-bank Magic Desk image is accepted and boots");
      free(sixty_four);
    }
  }
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored 16 KiB fixture is a KERNAL text boot: it requires $A000 == $02
 * and prints "16K OK". The three sampled cells distinguish the success line
 * from the failure line "16K NO" at the same origin. */
static int test_cartridge_16k(const char *core_path, const char *directory,
                              const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  uint8_t cartridge[CRT_16K_BYTES];
  const struct retro_game_info game = {.path = "normal-16k.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored 16 KiB fixture is exactly 16480 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored 16 KiB normal cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the 16 KiB text boot advances six PAL frames");
  CHECK(beacon_pixel(0U, 0U, 3U, 2U) == white,
        "the 16K OK line's leading 1 is rendered white");
  CHECK(beacon_pixel(0U, 3U, 3U, 2U) != white,
        "the space between 16K and OK stays blank");
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) == white,
        "the success O at column 4 is rendered white");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored single-CHIP 16 KiB fixture is the same KERNAL text boot in the
 * corpus encoding: one 16400-byte CHIP at $8000. It must reach the same
 * "16K OK" first screen and produce PCM. */
static int test_cartridge_16k_single(const char *core_path,
                                     const char *directory,
                                     const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  uint8_t cartridge[CRT_16K_SINGLE_BYTES];
  const struct retro_game_info game = {.path = "normal-16k-single.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored single-CHIP 16 KiB fixture is exactly 16464 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game),
        "authored single-CHIP 16 KiB normal cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U),
        "the single-CHIP 16 KiB text boot advances six PAL frames");
  CHECK(beacon_pixel(0U, 0U, 3U, 2U) == white,
        "the 16K OK line's leading 1 is rendered white");
  CHECK(beacon_pixel(0U, 3U, 3U, 2U) != white,
        "the space between 16K and OK stays blank");
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) == white,
        "the success O at column 4 is rendered white");
  CHECK(nonzero_audio_samples > before_audio,
        "the single-CHIP fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored Ultimax fixture boots from its ROMH vector and paints the same
 * "16K OK" first screen, because it reuses the authored text firmware's
 * glyphs. It must also produce PCM through the core. */
static int test_cartridge_ultimax(const char *core_path, const char *directory,
                                  const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  uint8_t cartridge[CRT_16K_BYTES];
  const struct retro_game_info game = {.path = "normal-ultimax.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored Ultimax fixture is exactly 16480 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored Ultimax cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the Ultimax boot advances six PAL frames");
  CHECK(beacon_pixel(0U, 0U, 3U, 2U) == white,
        "the 16K OK line's leading 1 is rendered white");
  CHECK(beacon_pixel(0U, 3U, 3U, 2U) != white,
        "the space between 16K and OK stays blank");
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) == white,
        "the success O at column 4 is rendered white");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored Ultimax fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored Magic Desk fixture boots through the $DE00 latch and paints
 * three bank codes at $0400-$0402: 0x31, 0x20 and 0x36. The text firmware
 * renders 0x31 and 0x36 white and 0x20 as a blank cell, so the three sampled
 * columns identify which bank is live. */
static int test_cartridge_magic_desk(const char *core_path,
                                     const char *directory,
                                     const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  uint8_t cartridge[CRT_MAGIC_DESK_BYTES];
  const struct retro_game_info game = {.path = "normal-magic-desk.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored Magic Desk fixture is exactly 24688 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored Magic Desk cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the Magic Desk boot advances six PAL frames");
  CHECK(beacon_pixel(0U, 0U, 3U, 2U) == white,
        "bank 0's 0x31 renders white at column 0");
  CHECK(beacon_pixel(0U, 1U, 3U, 2U) != white,
        "bank 1's 0x20 renders blank at column 1");
  CHECK(beacon_pixel(0U, 2U, 3U, 2U) == white,
        "bank 2's 0x36 renders white at column 2");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored Magic Desk fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  /* Packet order is irrelevant: reorder the same three packets into declared
   * order 0, 1, 2 while each keeps its declared bank byte, and require the same
   * first screen. The authored fixture declares 1, 0, 2, so this proves the
   * independence rather than assuming it. */
  api.unload_game();
  {
    const size_t packet = 16U + A64_ROML_ROM_BYTES;
    const size_t bank_1 = 64U;
    const size_t bank_0 = bank_1 + packet;
    const size_t bank_2 = bank_0 + packet;
    uint8_t reordered[CRT_MAGIC_DESK_BYTES];
    const struct retro_game_info ordered = {.path = "ordered-magic-desk.crt",
                                            .data = reordered,
                                            .size = sizeof(reordered)};
    memcpy(reordered, cartridge, 64U);
    memcpy(reordered + 64U, cartridge + bank_0, packet);
    memcpy(reordered + 64U + packet, cartridge + bank_1, packet);
    memcpy(reordered + 64U + 2U * packet, cartridge + bank_2, packet);
    before_audio = nonzero_audio_samples;
    CHECK(api.load_game(&ordered),
          "the declared-order Magic Desk image boots");
    CHECK(run_frames(6U), "the declared-order boot advances six PAL frames");
    CHECK(beacon_pixel(0U, 0U, 3U, 2U) == white,
          "the declared-order image paints bank 0's 0x31 at column 0");
    CHECK(beacon_pixel(0U, 1U, 3U, 2U) != white,
          "the declared-order image paints bank 1's 0x20 at column 1");
    CHECK(beacon_pixel(0U, 2U, 3U, 2U) == white,
          "the declared-order image paints bank 2's 0x36 at column 2");
    CHECK(nonzero_audio_samples > before_audio,
          "the declared-order image produces nonzero PCM through the core");
  }
  api.unload_game();
  /* Retail Magic Desk images declare EXROM low / GAME high. Hardware type 19
   * selects the layout before the pair, so the same three banks must paint the
   * same first screen rather than being refused as an 8 KiB image. */
  {
    uint8_t game_high[CRT_MAGIC_DESK_BYTES];
    const struct retro_game_info pair = {.path = "magic-desk-game-high.crt",
                                         .data = game_high,
                                         .size = sizeof(game_high)};
    memcpy(game_high, cartridge, sizeof(game_high));
    game_high[0x19U] = 1U;
    before_audio = nonzero_audio_samples;
    CHECK(api.load_game(&pair),
          "the EXROM-low GAME-high type-19 image boots");
    CHECK(run_frames(6U),
          "the EXROM-low GAME-high boot advances six PAL frames");
    CHECK(beacon_pixel(0U, 0U, 3U, 2U) == white,
          "the EXROM-low GAME-high image paints bank 0's 0x31 at column 0");
    CHECK(beacon_pixel(0U, 1U, 3U, 2U) != white,
          "the EXROM-low GAME-high image paints bank 1's 0x20 at column 1");
    CHECK(beacon_pixel(0U, 2U, 3U, 2U) == white,
          "the EXROM-low GAME-high image paints bank 2's 0x36 at column 2");
    CHECK(nonzero_audio_samples > before_audio,
          "the EXROM-low GAME-high image produces nonzero PCM through the core");
  }
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored Ocean fixture paints glyphs[bank % 4] into $0400-$0403 through
 * a $DE00 write-value latch: 0x31, 0x36, 0x0B and 0x0F. The text firmware
 * renders those four glyphs white at pixel (3, 2) and the cleared cell 0x20
 * blank, so the four sampled columns identify the painted banks and column 4
 * stays cleared. The raw 0x40 + bank marker at $8200 is the native witness and
 * is not sampled here. */
static int test_cartridge_ocean(const char *core_path, const char *directory,
                                const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  uint8_t cartridge[CRT_OCEAN_BYTES];
  const struct retro_game_info game = {.path = "normal-ocean.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  char message[96];
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored Ocean fixture is exactly 32896 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored Ocean cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the Ocean boot advances six PAL frames");
  for (unsigned column = 0U; column < 4U; ++column) {
    (void)snprintf(message, sizeof(message),
                   "the Ocean fixture paints column %u white", column);
    CHECK(beacon_pixel(0U, column, 3U, 2U) == white, message);
  }
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) != white,
        "the Ocean fixture leaves column 4 cleared");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored Ocean fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored GS3 fixture paints glyphs[bank % 4] for banks 0, 5, 63 and the
 * post-read-reset bank 0 at $0400-$0403: 0x31, 0x36, 0x0F and 0x31, all white
 * at pixel (3, 2). Column 4 stays cleared. The 512 KiB fixture is a static
 * block, never a stack local. */
static int test_cartridge_gs3(const char *core_path, const char *directory,
                              const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  static uint8_t cartridge[CRT_GS3_BYTES];
  const struct retro_game_info game = {.path = "normal-gs3.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  char message[96];
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored GS3 fixture is exactly 525376 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored GS3 cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the GS3 boot advances six PAL frames");
  for (unsigned column = 0U; column < 4U; ++column) {
    (void)snprintf(message, sizeof(message),
                   "the GS3 fixture paints column %u white", column);
    CHECK(beacon_pixel(0U, column, 3U, 2U) == white, message);
  }
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) != white,
        "the GS3 fixture leaves column 4 cleared");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored GS3 fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored Dinamic fixture paints glyphs for banks 0, 1, 15 and the
 * reselected bank 0 at $0400-$0403: 0x31, 0x36, 0x0F and 0x31, all white at
 * pixel (3, 2). Column 4 stays cleared. The 131392-byte fixture is a static
 * block, never a stack local. The core boots through the read latch over
 * $DE00-$DE0F, so a wrong latch or bank view fails this row. */
static int test_cartridge_dinamic(const char *core_path, const char *directory,
                                  const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  static uint8_t cartridge[CRT_DINAMIC_BYTES];
  const struct retro_game_info game = {.path = "normal-dinamic.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  char message[96];
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored Dinamic fixture is exactly 131392 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored Dinamic cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the Dinamic boot advances six PAL frames");
  for (unsigned column = 0U; column < 4U; ++column) {
    (void)snprintf(message, sizeof(message),
                   "the Dinamic fixture paints column %u white", column);
    CHECK(beacon_pixel(0U, column, 3U, 2U) == white, message);
  }
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) != white,
        "the Dinamic fixture leaves column 4 cleared");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored Dinamic fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* The authored Zaxxon fixture paints ROMH banks 0, 1, 0 and 1 at $0400-$0403:
 * 0x31, 0x36, 0x31 and 0x36, all white at pixel (3, 2). Column 4 stays cleared.
 * The 20592-byte fixture is a static block. The core boots only when the
 * adapter builds the ROML view with descriptor.roml_size_bytes (4096); a
 * hardcoded 8192 view is refused BAD_DESCRIPTOR, so this row is the end-to-end
 * witness of the descriptor-sized view. */
static int test_cartridge_zaxxon(const char *core_path, const char *directory,
                                 const char *crt_path) {
  const uint32_t white = UINT32_C(0xFFFFFF);
  static uint8_t cartridge[CRT_ZAXXON_BYTES];
  const struct retro_game_info game = {.path = "normal-zaxxon.crt",
                                       .data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t before_audio;
  char message[96];
  CHECK(read_exact_path(crt_path, cartridge, sizeof(cartridge)),
        "authored Zaxxon fixture is exactly 20592 bytes");
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the exact staged core and PAL AV");
  CHECK(api.load_game(&game), "authored Zaxxon cartridge boots");
  before_audio = nonzero_audio_samples;
  CHECK(run_frames(6U), "the Zaxxon boot advances six PAL frames");
  for (unsigned column = 0U; column < 4U; ++column) {
    (void)snprintf(message, sizeof(message),
                   "the Zaxxon fixture paints column %u white", column);
    CHECK(beacon_pixel(0U, column, 3U, 2U) == white, message);
  }
  CHECK(beacon_pixel(0U, 4U, 3U, 2U) != white,
        "the Zaxxon fixture leaves column 4 cleared");
  CHECK(nonzero_audio_samples > before_audio,
        "the authored Zaxxon fixture produces nonzero PCM through the core");
  CHECK(callback_error == 0, "the core reports no callback error");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

/* Fake frontend that proves partial, zero, overflow and scalar audio delivery. */
static int test_audio(const char *core_path, const char *directory) {
  uint8_t cartridge[BEACON_CRT_BYTES];
  const struct retro_game_info game = {.data = cartridge,
                                       .size = sizeof(cartridge)};
  uint64_t baseline_produced;
  build_halting_cartridge(cartridge);
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the core for audio delivery");
  CHECK(api.load_game(&game), "halting cartridge boots for audio delivery");
  reset_audio_streams();
  api.set_audio_sample_batch(audio_batch_record_full);
  audio_strict_pacing = 1;
  audio_track_offered = 1;
  CHECK(run_frames(AUDIO_BASELINE_RUNS),
        "full acceptance advances twelve PAL frames");
  {
    unsigned call;
    int paced = audio_offered_call_count == AUDIO_BASELINE_RUNS;
    for (call = 0U; call < audio_offered_call_count; ++call) {
      if (audio_offered_calls[call] < 957U || audio_offered_calls[call] > 958U) {
        paced = 0;
      }
    }
    CHECK(paced, "every clean batch offers 957 or 958 PAL frames");
  }
  {
    const uint64_t expected =
        (uint64_t)AUDIO_BASELINE_RUNS * A64_AUDIO_SAMPLE_RATE_HZ *
        A64_PAL_CYCLES_PER_FRAME / A64_GUEST_CLOCK_HZ;
    uint64_t difference = audio_produced_total > expected
                              ? audio_produced_total - expected
                              : expected - audio_produced_total;
    CHECK(difference <= 1U,
          "baseline cumulative audio pacing stays within one sample");
  }
  baseline_produced = audio_produced_total;
  audio_baseline_frames = audio_delivered_frames;
  memcpy(audio_baseline, audio_delivered,
         audio_delivered_frames * 2U * sizeof(int16_t));
  CHECK(audio_baseline_frames == (size_t)baseline_produced &&
            audio_baseline_frames >= 957U * AUDIO_BASELINE_RUNS,
        "baseline records the whole twelve-frame stereo stream");

  CHECK(audio_reload(&game), "reload restages before the partial phase");
  api.set_audio_sample_batch(audio_batch_partial);
  CHECK(run_frames(6U), "partial acceptance returns every retro_run");
  api.set_audio_sample_batch(audio_batch_record_full);
  CHECK(run_frames(6U), "full acceptance drains the partial remainder");
  {
    const size_t shorter = audio_delivered_frames < audio_baseline_frames
                               ? audio_delivered_frames
                               : audio_baseline_frames;
    const size_t difference = audio_delivered_frames > audio_baseline_frames
                                  ? audio_delivered_frames - audio_baseline_frames
                                  : audio_baseline_frames - audio_delivered_frames;
    CHECK(difference <= 1U,
          "partial acceptance delivers the baseline frame total within one");
    CHECK(memcmp(audio_delivered, audio_baseline,
                 shorter * 2U * sizeof(int16_t)) == 0,
          "partial acceptance delivers every frame once in baseline order");
  }

  CHECK(audio_reload(&game), "reload restages before the zero-accept phase");
  audio_zero_calls = 3U;
  api.set_audio_sample_batch(audio_batch_zero_then_full);
  {
    const int batches_before = batch_count;
    CHECK(run_frames(8U),
          "zero acceptance returns every retro_run and retries next call");
    CHECK(batch_count - batches_before == 8,
          "zero acceptance makes exactly one batch call per retro_run");
  }
  CHECK(audio_snapshot_frames > 0U,
        "the zero-accept runs leave a non-empty frame snapshot");
  CHECK(audio_delivered_frames >= 8U * 957U - 1U &&
            audio_delivered_frames <= 8U * 958U + 1U &&
            audio_delivered_frames <= audio_baseline_frames &&
            memcmp(audio_delivered, audio_baseline,
                   audio_delivered_frames * 2U * sizeof(int16_t)) == 0,
        "zero acceptance delivers the baseline prefix with no skipped frame");

  CHECK(audio_reload(&game),
        "reload restages before the overflow baseline");
  api.set_audio_sample_batch(audio_batch_record_full);
  CHECK(run_frames(9U), "nine-frame full acceptance records the overflow baseline");
  baseline_produced = audio_produced_total;
  audio_overflow_baseline_frames = audio_delivered_frames;
  memcpy(audio_overflow_baseline, audio_delivered,
         audio_delivered_frames * 2U * sizeof(int16_t));
  CHECK(baseline_produced > AUDIO_QUEUE_CAPACITY,
        "nine PAL frames produce more than the queue capacity");

  CHECK(audio_reload(&game), "reload restages before the overflow phase");
  CHECK(api.audio_dropped_frames() == 0U,
        "a reload clears the observed drop counter");
  audio_overflow_remaining = 8U;
  api.set_audio_sample_batch(audio_batch_overflow);
  CHECK(run_frames(9U), "overflowing acceptance returns every retro_run");
  CHECK(api.audio_dropped_frames() > 0U,
        "overflow counts the oldest frames it drops");
  CHECK(audio_overflow_frames > 0U &&
            audio_overflow_frames <= AUDIO_QUEUE_CAPACITY,
        "the first accepted overflow batch is bounded by the queue capacity");
  {
    const size_t start = (size_t)baseline_produced - audio_overflow_frames;
    CHECK(start + audio_overflow_frames <= audio_overflow_baseline_frames &&
              memcmp(audio_overflow, audio_overflow_baseline + start * 2U,
                     audio_overflow_frames * 2U * sizeof(int16_t)) == 0,
          "overflow delivers the newest baseline suffix, proving drop-oldest");
  }

  CHECK(audio_reload(&game), "reload restages before the hostile-return phase");
  audio_strict_pacing = 1;
  audio_hostile_armed = 1;
  api.set_audio_sample_batch(audio_batch_hostile_once);
  CHECK(run_frames(AUDIO_BASELINE_RUNS),
        "a hostile accepted count still returns every retro_run");
  CHECK(audio_hostile_returned == audio_hostile_offered + 1U,
        "the hostile callback really returned one frame more than offered");
  {
    const size_t shorter = audio_delivered_frames < audio_baseline_frames
                               ? audio_delivered_frames
                               : audio_baseline_frames;
    const size_t difference = audio_delivered_frames > audio_baseline_frames
                                  ? audio_delivered_frames - audio_baseline_frames
                                  : audio_baseline_frames - audio_delivered_frames;
    CHECK(difference <= 1U &&
              memcmp(audio_delivered, audio_baseline,
                     shorter * 2U * sizeof(int16_t)) == 0,
          "the accepted clamp keeps the baseline stream byte for byte");
  }

  CHECK(audio_reload(&game), "reload restages before the scalar-drain phase");
  audio_zero_calls = 3U;
  api.set_audio_sample_batch(audio_batch_zero_then_full);
  CHECK(run_frames(1U), "one zero-accept frame queues the offered frames");
  CHECK(audio_snapshot_frames > 0U,
        "the scalar phase has a queued remainder to compare");
  api.set_audio_sample_batch(NULL);
  api.set_audio_sample(audio_scalar_record);
  api.run();
  CHECK(audio_scalar_frames >= audio_snapshot_frames &&
            memcmp(audio_scalar, audio_snapshot,
                   audio_snapshot_frames * 2U * sizeof(int16_t)) == 0,
        "the scalar path drains the queue before the new frame");
  api.set_audio_sample(audio_callback);
  api.set_audio_sample_batch(audio_batch_callback);
  CHECK(callback_error == 0,
        "every audio callback saw matched stereo channels");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

static void build_pads_cartridge(uint8_t cartridge[BEACON_CRT_BYTES]) {
  static const uint8_t roml[] = {
      /* $8000: cold and warm vectors, CBM80 */
      0x09U, 0x80U, 0x09U, 0x80U, 0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U,
      /* $8009: SEI */
      0x78U,
      /* $800A: line $40, $DC01 low nibble */
      0xADU, 0x12U, 0xD0U, 0xC9U, 0x40U, 0xD0U, 0xF9U,
      0xADU, 0x01U, 0xDCU, 0x29U, 0x0FU, 0x8DU, 0x20U, 0xD0U,
      /* line $70, $DC01 bit 4 */
      0xADU, 0x12U, 0xD0U, 0xC9U, 0x70U, 0xD0U, 0xF9U,
      0xADU, 0x01U, 0xDCU, 0x4AU, 0x4AU, 0x4AU, 0x4AU, 0x29U, 0x01U,
      0x8DU, 0x20U, 0xD0U,
      /* line $A0, $DC00 low nibble */
      0xADU, 0x12U, 0xD0U, 0xC9U, 0xA0U, 0xD0U, 0xF9U,
      0xADU, 0x00U, 0xDCU, 0x29U, 0x0FU, 0x8DU, 0x20U, 0xD0U,
      /* line $D0, $DC00 bit 4 */
      0xADU, 0x12U, 0xD0U, 0xC9U, 0xD0U, 0xD0U, 0xF9U,
      0xADU, 0x00U, 0xDCU, 0x4AU, 0x4AU, 0x4AU, 0x4AU, 0x29U, 0x01U,
      0x8DU, 0x20U, 0xD0U,
      /* JMP $800A */
      0x4CU, 0x0AU, 0x80U};
  /* The halting cartridge has the same header and CHIP bytes. */
  build_halting_cartridge(cartridge);
  memset(cartridge + 80U, 0, A64_ROML_ROM_BYTES);
  memcpy(cartridge + 80U, roml, sizeof(roml));
}

#define PAD_BANDS 4U

/* Border colors for the nibble a port reads, then for its fire bit. */
#define BAND_IDLE UINT32_C(0x9F9F9F)
#define BAND_UP UINT32_C(0x6C6ADD)
#define BAND_DOWN UINT32_C(0x8FE386)
#define BAND_LEFT UINT32_C(0x505050)
#define BAND_RIGHT UINT32_C(0xCACD5A)
#define BAND_RELEASED UINT32_C(0xFFFFFF)
#define BAND_FIRE UINT32_C(0x000000)
#define BAND_UP_LEFT UINT32_C(0xB8666B)

static int compare_bands(uint32_t port1, uint32_t port1_fire, uint32_t port2,
                         uint32_t port2_fire, int report) {
  /* Left border, in the middle of each band. */
  static const unsigned rows[PAD_BANDS] = {73U, 121U, 169U, 217U};
  const uint32_t expected[PAD_BANDS] = {port1, port1_fire, port2, port2_fire};
  for (unsigned band = 0U; band < PAD_BANDS; ++band) {
    const uint32_t seen =
        last_frame[(size_t)rows[band] * FRAME_WIDTH + 4U] &
        UINT32_C(0xFFFFFF);
    if (seen != expected[band]) {
      if (report != 0) {
        (void)fprintf(stderr, "band %u: 0x%06X, expected 0x%06X\n", band,
                      (unsigned)seen, (unsigned)expected[band]);
      }
      return 0;
    }
  }
  return 1;
}

static int bands_are(uint32_t port1, uint32_t port1_fire, uint32_t port2,
                     uint32_t port2_fire) {
  return compare_bands(port1, port1_fire, port2, port2_fire, 1);
}

static int bands_match(uint32_t port1, uint32_t port1_fire, uint32_t port2,
                       uint32_t port2_fire) {
  return compare_bands(port1, port1_fire, port2, port2_fire, 0);
}

static int bands_neutral(void) {
  return bands_are(BAND_IDLE, BAND_RELEASED, BAND_IDLE, BAND_RELEASED);
}

static void hold_every_control(unsigned port) {
  static const unsigned ids[] = {
      RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_LEFT,
      RETRO_DEVICE_ID_JOYPAD_B};
  for (size_t i = 0U; i < sizeof(ids) / sizeof(ids[0]); ++i) {
    joypad[port][ids[i]] = 1;
  }
}

static int descriptors_name_both_pads(void) {
  static const unsigned ids[] = {
      RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN,
      RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT,
      RETRO_DEVICE_ID_JOYPAD_B};
  const size_t per_port = sizeof(ids) / sizeof(ids[0]);
  if (!descriptors_terminated || descriptor_count != 2U * per_port) {
    return 0;
  }
  for (unsigned port = 0U; port < 2U; ++port) {
    for (size_t i = 0U; i < per_port; ++i) {
      unsigned found = 0U;
      for (unsigned entry = 0U; entry < descriptor_count; ++entry) {
        const struct retro_input_descriptor *d = &descriptors[entry];
        found += d->port == port && d->device == RETRO_DEVICE_JOYPAD &&
                 d->index == 0U && d->id == ids[i] && d->description[0] != '\0';
      }
      if (found != 1U) {
        return 0;
      }
    }
  }
  return 1;
}

/* Primes a neutral frame, presses fire, runs one call and reports whether the
 * pressed pad's band changed in that call's frame. */
static int press_shows_in_same_call(unsigned port, int delayed, int *changed) {
  const uint32_t port1_fire = port == 1U ? BAND_FIRE : BAND_RELEASED;
  const uint32_t port2_fire = port == 0U ? BAND_FIRE : BAND_RELEASED;
  memset(joypad, 0, sizeof(joypad));
  input_delay = delayed;
  if (!run_frames(2U) || !bands_neutral()) {
    return 0;
  }
  joypad[port][RETRO_DEVICE_ID_JOYPAD_B] = 1;
  const int polls_before = poll_count;
  if (!run_frames(1U) || poll_count != polls_before + 1) {
    return 0;
  }
  /* The bands were neutral before the press; compare only their pixels, since
   * where a color change lands within its line varies from frame to frame. */
  *changed = bands_match(BAND_IDLE, port1_fire, BAND_IDLE, port2_fire);
  if (!*changed && !bands_match(BAND_IDLE, BAND_RELEASED, BAND_IDLE,
                                BAND_RELEASED)) {
    return 0;
  }
  joypad[port][RETRO_DEVICE_ID_JOYPAD_B] = 0;
  input_delay = 0;
  return 1;
}

static int test_pads(const char *core_path, const char *directory) {
  static const struct {
    unsigned id;
    uint32_t directions;
    uint32_t fire;
    const char *name;
  } inputs[] = {
      {RETRO_DEVICE_ID_JOYPAD_UP, BAND_UP, BAND_RELEASED, "up"},
      {RETRO_DEVICE_ID_JOYPAD_DOWN, BAND_DOWN, BAND_RELEASED, "down"},
      {RETRO_DEVICE_ID_JOYPAD_LEFT, BAND_LEFT, BAND_RELEASED, "left"},
      {RETRO_DEVICE_ID_JOYPAD_RIGHT, BAND_RIGHT, BAND_RELEASED, "right"},
      {RETRO_DEVICE_ID_JOYPAD_B, BAND_IDLE, BAND_FIRE, "B"},
  };
  static const unsigned not_joypads[] = {RETRO_DEVICE_NONE,
                                         RETRO_DEVICE_ANALOG, 0xABCDU};
  uint8_t cartridge[BEACON_CRT_BYTES];
  const struct retro_game_info game = {.data = cartridge,
                                       .size = sizeof(cartridge)};
  build_pads_cartridge(cartridge);
  CHECK(load_api(core_path) && initialize_frontend(directory),
        "frontend initializes the core");
  CHECK(api.load_game(&game) && run_frames(6U) && bands_neutral(),
        "two-port cartridge shows both ports neutral");
  CHECK(descriptors_name_both_pads(),
        "both pads are described with Up, Down, Left, Right and Fire");
  for (size_t i = 0U; i < sizeof(inputs) / sizeof(inputs[0]); ++i) {
    (void)fprintf(stdout, "input %s\n", inputs[i].name);
    joypad[1][inputs[i].id] = 1;
    CHECK(run_frames(2U) && bands_are(inputs[i].directions, inputs[i].fire,
                                      BAND_IDLE, BAND_RELEASED),
          "pad 2 changes only guest port 1");
    joypad[1][inputs[i].id] = 0;
    joypad[0][inputs[i].id] = 1;
    CHECK(run_frames(2U) && bands_are(BAND_IDLE, BAND_RELEASED,
                                      inputs[i].directions, inputs[i].fire),
          "pad 1 changes only guest port 2");
    joypad[0][inputs[i].id] = 0;
    CHECK(run_frames(2U) && bands_neutral(), "release reads neutral");
  }
  joypad[1][RETRO_DEVICE_ID_JOYPAD_UP] = 1;
  joypad[1][RETRO_DEVICE_ID_JOYPAD_B] = 1;
  joypad[0][RETRO_DEVICE_ID_JOYPAD_RIGHT] = 1;
  CHECK(run_frames(2U) &&
            bands_are(BAND_UP, BAND_FIRE, BAND_RIGHT, BAND_RELEASED),
        "different masks held on both pads both show");
  memset(joypad, 0, sizeof(joypad));
  for (size_t i = 0U; i < sizeof(not_joypads) / sizeof(not_joypads[0]); ++i) {
    api.set_controller_port_device(1U, not_joypads[i]);
    hold_every_control(1U);
    CHECK(run_frames(2U) && bands_neutral(),
          "pad 2 set to a non-joypad device reads neutral on port 1");
    api.set_controller_port_device(1U, RETRO_DEVICE_JOYPAD);
    CHECK(run_frames(2U) && bands_are(BAND_UP_LEFT, BAND_FIRE, BAND_IDLE,
                                      BAND_RELEASED),
          "setting the joypad device again restores pad 2");
    memset(joypad, 0, sizeof(joypad));
    CHECK(run_frames(2U) && bands_neutral(), "release reads neutral");
  }
  keyboard[RETROK_RETURN] = 1;
  keyboard[RETROK_w] = 1;
  CHECK(run_frames(2U) && bands_neutral() && keyboard_queries == 0U,
        "the keyboard is never read for a cartridge");
  keyboard[RETROK_RETURN] = 0;
  keyboard[RETROK_w] = 0;
  for (unsigned port = 0U; port < 2U; ++port) {
    int changed = 0;
    CHECK(press_shows_in_same_call(port, 0, &changed) && changed,
          "a press changes the frame of the same retro_run call");
    CHECK(press_shows_in_same_call(port, 1, &changed) && !changed,
          "control: a press delivered one call late is caught");
  }
  CHECK(run_frames(2U) && bands_neutral(), "release reads neutral");
  CHECK(callback_error == 0, "frontend received valid video and audio");
  api.unload_game();
  api.deinit();
  CHECK(dlclose(core_handle) == 0, "frontend closes the tested core");
  core_handle = NULL;
  return 1;
}

static int run_with_firmware(int (*test)(const char *, const char *),
                             const char *core_path) {
  static const char *const created[] = {"c64gs/390852-01.u4",
                                        "c64gs/901225-01.u5", "c64gs", ""};
  const char *temporary = getenv("TMPDIR");
  char directory[1024];
  char path[1100];
  const int length = snprintf(
      directory, sizeof(directory), "%s/a64-abi.XXXXXX",
      temporary != NULL && temporary[0] != '\0' ? temporary : "/tmp");
  if (length <= 0 || (size_t)length >= sizeof(directory) ||
      mkdtemp(directory) == NULL) {
    (void)fprintf(stderr, "FAIL: scratch directory\n");
    return 0;
  }
  const int result = write_cartridge_firmware(directory) &&
                     test(core_path, directory);
  if (core_handle != NULL) {
    api.deinit();
    (void)dlclose(core_handle);
    core_handle = NULL;
  }
  for (size_t i = 0U; i < sizeof(created) / sizeof(created[0]); ++i) {
    (void)snprintf(path, sizeof(path), "%s/%s", directory, created[i]);
    (void)remove(path);
  }
  return result;
}

/* Same staged scratch firmware, but the test also takes the fixture path. */
static int run_with_firmware_path(
    int (*test)(const char *, const char *, const char *), const char *core_path,
    const char *crt_path) {
  static const char *const created[] = {"c64gs/390852-01.u4",
                                        "c64gs/901225-01.u5", "c64gs", ""};
  const char *temporary = getenv("TMPDIR");
  char directory[1024];
  char path[1100];
  const int length = snprintf(
      directory, sizeof(directory), "%s/a64-abi.XXXXXX",
      temporary != NULL && temporary[0] != '\0' ? temporary : "/tmp");
  if (length <= 0 || (size_t)length >= sizeof(directory) ||
      mkdtemp(directory) == NULL) {
    (void)fprintf(stderr, "FAIL: scratch directory\n");
    return 0;
  }
  const int result = write_cartridge_firmware_text(directory) &&
                     test(core_path, directory, crt_path);
  if (core_handle != NULL) {
    api.deinit();
    (void)dlclose(core_handle);
    core_handle = NULL;
  }
  for (size_t i = 0U; i < sizeof(created) / sizeof(created[0]); ++i) {
    (void)snprintf(path, sizeof(path), "%s/%s", directory, created[i]);
    (void)remove(path);
  }
  return result;
}

int main(int argc, char **argv) {
  const char *emit_path = NULL;
  if (argc == 3 && strcmp(argv[1], "emit-cartridge-firmware") == 0) {
    if (!write_cartridge_firmware(argv[2])) {
      (void)fprintf(stderr, "FAIL: emit firmware into a fresh c64gs subdirectory\n");
      return 1;
    }
    return 0;
  }
  if (argc == 3 && strcmp(argv[1], "emit-cartridge-firmware-text") == 0) {
    if (!write_cartridge_firmware_text(argv[2])) {
      (void)fprintf(stderr,
                    "FAIL: emit text firmware into a fresh c64gs subdirectory\n");
      return 1;
    }
    return 0;
  }
  if (argc == 3 && strcmp(argv[1], "emit-halting-cartridge") == 0) {
    uint8_t cartridge[BEACON_CRT_BYTES];
    build_halting_cartridge(cartridge);
    if (!write_new_file(argv[2], cartridge, sizeof(cartridge))) {
      (void)fprintf(stderr, "FAIL: emit the halting cartridge into a new file\n");
      return 1;
    }
    return 0;
  }
  if (argc == 3 && strcmp(argv[1], "halt") == 0) {
    return run_with_firmware(test_halt, argv[2]) != 0 ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "pads") == 0) {
    return run_with_firmware(test_pads, argv[2]) != 0 ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "audio") == 0) {
    return run_with_firmware(test_audio, argv[2]) != 0 ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "crt-layout") == 0) {
    return run_with_firmware(test_crt_layout, argv[2]) != 0 ? 0 : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-16k") == 0) {
    return run_with_firmware_path(test_cartridge_16k, argv[2], argv[3]) != 0 ? 0
                                                                            : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-16k-single") == 0) {
    return run_with_firmware_path(test_cartridge_16k_single, argv[2], argv[3]) !=
                   0
               ? 0
               : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-ultimax") == 0) {
    return run_with_firmware_path(test_cartridge_ultimax, argv[2], argv[3]) !=
                   0
               ? 0
               : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-magic-desk") == 0) {
    return run_with_firmware_path(test_cartridge_magic_desk, argv[2], argv[3]) !=
                   0
               ? 0
               : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-ocean") == 0) {
    return run_with_firmware_path(test_cartridge_ocean, argv[2], argv[3]) != 0
               ? 0
               : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-gs3") == 0) {
    return run_with_firmware_path(test_cartridge_gs3, argv[2], argv[3]) != 0
               ? 0
               : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-dinamic") == 0) {
    return run_with_firmware_path(test_cartridge_dinamic, argv[2], argv[3]) != 0
               ? 0
               : 1;
  }
  if (argc == 4 && strcmp(argv[1], "cartridge-zaxxon") == 0) {
    return run_with_firmware_path(test_cartridge_zaxxon, argv[2], argv[3]) != 0
               ? 0
               : 1;
  }
  if (argc == 5 && strcmp(argv[1], "cartridge") == 0) {
    const int result = test_cartridge(argv[2], argv[3], argv[4]);
    if (core_handle != NULL) {
      api.deinit();
      (void)dlclose(core_handle);
    }
    return result != 0 ? 0 : 1;
  }
  if (argc == 6 && strcmp(argv[1], "tracer") == 0 &&
      strcmp(argv[4], "--emit-relay") == 0) {
    emit_path = argv[5];
  } else if (argc == 4 && strcmp(argv[1], "tracer") == 0) {
    emit_path = NULL;
  } else if (argc == 4 && strcmp(argv[1], "lifecycle") == 0) {
    const int result = test_lifecycle(argv[2], argv[3]);
    cleanup_scratch();
    if (core_handle != NULL) {
      api.deinit();
      (void)dlclose(core_handle);
    }
    return result != 0 ? 0 : 1;
  } else {
    (void)fprintf(stderr,
                  "usage: libretro_abi_test tracer CORE ROM_DIR [--emit-relay FILE]\n"
                  "       libretro_abi_test lifecycle CORE ROM_DIR\n"
                  "       libretro_abi_test cartridge CORE SYSTEM_DIR CRT\n"
                  "       libretro_abi_test cartridge-16k CORE CRT\n"
                  "       libretro_abi_test cartridge-16k-single CORE CRT\n"
                  "       libretro_abi_test cartridge-ultimax CORE CRT\n"
                  "       libretro_abi_test cartridge-magic-desk CORE CRT\n"
                  "       libretro_abi_test cartridge-ocean CORE CRT\n"
                  "       libretro_abi_test cartridge-gs3 CORE CRT\n"
                  "       libretro_abi_test cartridge-dinamic CORE CRT\n"
                  "       libretro_abi_test cartridge-zaxxon CORE CRT\n"
                  "       libretro_abi_test halt CORE\n"
                  "       libretro_abi_test pads CORE\n"
                  "       libretro_abi_test audio CORE\n"
                  "       libretro_abi_test crt-layout CORE\n"
                  "       libretro_abi_test emit-cartridge-firmware SYSTEM_DIR\n"
                  "       libretro_abi_test emit-cartridge-firmware-text SYSTEM_DIR\n"
                  "       libretro_abi_test emit-halting-cartridge FILE\n");
    return 2;
  }
  return test_tracer(argv[2], argv[3], emit_path) != 0 ? 0 : 1;
}
