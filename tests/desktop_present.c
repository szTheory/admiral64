/* What the SDL3 player presents under its real-time pacing, which advances in
 * pieces much shorter than a frame. Authored firmware and cartridge only. */
#include "frontend.h"

#include "fixtures/cartridge_kernal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_TEST_CHUNK UINT64_C(1000)

static uint8_t expected_frame[A64_SDL3_FRAME_BYTES];

static int require(bool condition, const char *description) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s (%s)\n", description, SDL_GetError());
  }
  return condition;
}

/* The parts of an opened player that a64_sdl3_app_advance uses, around a
 * cartridge that paints the border red. On port 2 fire it paints it green and
 * halts on a JAM opcode. */
static int open_player(a64_sdl3_app *app) {
  static uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  static uint8_t character[A64_CHARACTER_ROM_BYTES];
  static uint8_t roml[A64_ROML_ROM_BYTES] = {
      0x09U, 0x80U, 0x09U, 0x80U, 0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U,
      0xA9U, 0x02U, 0x8DU, 0x20U, 0xD0U, /* LDA #2; STA $D020 */
      0xADU, 0x00U, 0xDCU,               /* LDA $DC00 */
      0x29U, 0x10U, 0xD0U, 0xF9U,        /* AND #$10; BNE back */
      0xA9U, 0x05U, 0x8DU, 0x20U, 0xD0U, /* LDA #5; STA $D020 */
      0x02U,                             /* JAM */
  };
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  const SDL_AudioSpec audio = {
      .format = SDL_AUDIO_S16,
      .channels = 1,
      .freq = (int)A64_AUDIO_SAMPLE_RATE_HZ,
  };
  a64_cartridge_firmware_initialize(system, character);
  memset(app, 0, sizeof(*app));
  if (!require(a64_machine_boot_cartridge(&app->machine, &firmware, roml,
                                          sizeof(roml), NULL) == A64_OK,
               "synthetic cartridge boots")) {
    return 0;
  }
  app->sdl_initialized = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
  if (!require(app->sdl_initialized, "SDL initializes") ||
      !require(SDL_CreateWindowAndRenderer(
                   "admiral64 test", (int)A64_FRAME_WIDTH * 2,
                   (int)A64_FRAME_HEIGHT * 2, SDL_WINDOW_HIDDEN, &app->window,
                   &app->renderer),
               "SDL window and renderer open")) {
    return 0;
  }
  app->texture = SDL_CreateTexture(app->renderer, SDL_PIXELFORMAT_RGB24,
                                   SDL_TEXTUREACCESS_STREAMING,
                                   (int)A64_FRAME_WIDTH, (int)A64_FRAME_HEIGHT);
  app->audio_stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio, NULL, NULL);
  app->capture_rendered_pixels = true;
  return require(app->texture != NULL && app->audio_stream != NULL,
                 "SDL texture and audio stream open");
}

/* Advance in short pieces until the player has presented one more frame. */
static int present_one(a64_sdl3_app *app) {
  const uint64_t before = app->frames_rendered;
  char error[256] = {0};
  unsigned pieces = 0U;
  while (app->frames_rendered == before && pieces < 40U) {
    if (!a64_sdl3_app_advance(app, A64_TEST_CHUNK, error, sizeof(error))) {
      (void)fprintf(stderr, "FAIL: advance: %s\n", error);
      return 0;
    }
    ++pieces;
  }
  return require(app->frames_rendered == before + 1U,
                 "short advances present one frame at a time");
}

static int test_present(a64_sdl3_app *app) {
  char error[256] = {0};
  uint64_t expected_hash;
  unsigned frame;
  /* Two whole-frame advances: the second is a settled red screen. */
  for (frame = 0U; frame < 2U; ++frame) {
    if (!require(a64_sdl3_app_advance(app, A64_PAL_CYCLES_PER_FRAME, error,
                                      sizeof(error)),
                 "whole-frame advance")) {
      return 0;
    }
  }
  expected_hash = app->rendered_pixel_hash;
  memcpy(expected_frame, app->frame_rgb24, sizeof(expected_frame));
  if (!require(expected_frame[0] != 0U &&
                   expected_frame[sizeof(expected_frame) - 3U] != 0U,
               "the reference frame is not black")) {
    return 0;
  }
  for (frame = 0U; frame < 5U; ++frame) {
    if (!present_one(app) ||
        !require(memcmp(app->frame_rgb24, expected_frame,
                        sizeof(expected_frame)) == 0 &&
                     app->rendered_pixel_hash == expected_hash,
                 "short advances present the complete frame")) {
      return 0;
    }
  }
  return 1;
}

/* A halt in a piece that does not finish its frame: that frame is presented
 * once complete, and the ones after keep it. */
static int test_halt(a64_sdl3_app *app) {
  const a64_input_state fire = {.joystick_port2 = 0x10U};
  const size_t last_row =
      (size_t)(A64_FRAME_HEIGHT - 1U) * A64_FRAME_WIDTH * 3U;
  char error[256] = {0};
  a64_cpu_halt halt;
  uint64_t halting_hash;
  unsigned frame;
  /* Stop mid-frame so the halting frame has both colors. */
  if (!test_present(app) ||
      !require(a64_sdl3_app_advance(app, A64_PAL_CYCLES_PER_FRAME / 2U, error,
                                    sizeof(error)),
               "advance to mid-frame") ||
      !require(a64_machine_schedule_input(
                   app->machine,
                   a64_machine_guest_cycles(app->machine) + 1U,
                   &fire) == A64_OK,
               "fire is scheduled") ||
      !require(a64_sdl3_app_advance(app, A64_TEST_CHUNK, error, sizeof(error)),
               "halting advance") ||
      !require(a64_machine_cpu_halt(app->machine, &halt) == A64_OK &&
                   halt.halted == 1U,
               "the CPU halted in the short piece") ||
      !present_one(app) ||
      !require(memcmp(app->frame_rgb24, expected_frame, 3U) == 0 &&
                   memcmp(app->frame_rgb24 + last_row,
                          expected_frame + last_row, 3U) != 0,
               "the halting frame is presented")) {
    return 0;
  }
  halting_hash = app->rendered_pixel_hash;
  for (frame = 0U; frame < 3U; ++frame) {
    if (!present_one(app) ||
        !require(app->rendered_pixel_hash == halting_hash,
                 "later frames keep the halting frame")) {
      return 0;
    }
  }
  return 1;
}

int main(int argc, char **argv) {
  static a64_sdl3_app app;
  const bool halt = argc == 2 && strcmp(argv[1], "--halt") == 0;
  const int passed =
      open_player(&app) && (halt ? test_halt(&app) : test_present(&app));
  a64_sdl3_app_close(&app);
  return passed ? EXIT_SUCCESS : EXIT_FAILURE;
}
