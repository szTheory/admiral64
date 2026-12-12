#define _POSIX_C_SOURCE 200809L

#include "integrations/libretro/libretro.h"
#include "tests/fixtures/relay_game.h"

#include <admiral64/machine.h>

#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_WIDTH 384U
#define FRAME_HEIGHT 272U
#define FRAME_PIXELS ((size_t)FRAME_WIDTH * FRAME_HEIGHT)
#define DISPLAY_X 32U
#define DISPLAY_Y 36U
#define MAX_RELAY_BYTES 512U
#define KEY_CAPACITY 512U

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
static int16_t keyboard[KEY_CAPACITY];
static int16_t joypad[2][16];
static uint32_t last_frame[FRAME_PIXELS];
static uint8_t character_rom[A64_CHARACTER_ROM_BYTES];
static size_t assertions;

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
  (void)level;
  (void)format;
}

static bool environment_callback(unsigned command, void *data) {
  switch (command) {
  case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    *(const char **)data = system_directory;
    return true;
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
  ++scalar_count;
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
    }
  }
  ++batch_count;
  last_audio_frames = frames;
  total_audio_frames += frames;
  return frames;
}

static void input_poll_callback(void) { ++poll_count; }

static int16_t input_state_callback(unsigned port, unsigned device,
                                    unsigned index, unsigned id) {
  if (device == RETRO_DEVICE_KEYBOARD && port == 0U && index == 0U &&
      id < KEY_CAPACITY) {
    return keyboard[id];
  }
  if (device == RETRO_DEVICE_JOYPAD && port < 2U && index == 0U && id < 16U) {
    return joypad[port][id];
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
      return 0;                     \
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
  return 1;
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
    api.run();
    if (poll_count != before_poll + 1 || video_count != before_video + 1 ||
        batch_count != before_batch + 1) {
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

static int verify_av_contract(void) {
  struct retro_system_info system_info = {0};
  struct retro_system_av_info av_info = {0};
  api.get_system_info(&system_info);
  api.get_system_av_info(&av_info);
  CHECK(api.api_version() == RETRO_API_VERSION,
        "standard libretro API version is available");
  CHECK(system_info.valid_extensions != NULL &&
            strcmp(system_info.valid_extensions, "prg") == 0 &&
            system_info.need_fullpath == false,
        "core requests bounded frontend PRG bytes and advertises prg only");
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

int main(int argc, char **argv) {
  const char *emit_path = NULL;
  if (argc == 5 && strcmp(argv[1], "tracer") == 0 &&
      strcmp(argv[3], "--emit-relay") == 0) {
    emit_path = argv[4];
  } else if (argc != 4 || strcmp(argv[1], "tracer") != 0) {
    (void)fprintf(stderr,
                  "usage: libretro_abi_test tracer CORE ROM_DIR [--emit-relay FILE]\n");
    return 2;
  }
  return test_tracer(argv[2], argv[argc == 5 ? 4 : 3], emit_path) != 0 ? 0 : 1;
}
