#include "frontend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_SDL3_MAX_CATCHUP_STEPS 3U
#define A64_SDL3_NANOSECONDS_PER_SECOND UINT64_C(1000000000)
#define A64_SDL3_MAX_ELAPSED_NS UINT64_C(250000000)

static int run_player(const char *firmware_directory, const char *prg_path) {
  a64_sdl3_app app;
  char error[512];
  uint64_t last_time_ns;
  uint64_t cycle_fraction = 0U;
  uint64_t cycles_due = 0U;
  int result = EXIT_SUCCESS;

  if (!a64_sdl3_app_open(&app, firmware_directory, prg_path, false, false,
                         error, sizeof(error))) {
    (void)fprintf(stderr, "admiral64-play: %s\n", error);
    a64_sdl3_app_close(&app);
    return EXIT_FAILURE;
  }

  last_time_ns = SDL_GetTicksNS();
  while (app.running) {
    const uint64_t now_ns = SDL_GetTicksNS();
    uint64_t elapsed_ns = now_ns - last_time_ns;
    unsigned steps = 0U;

    last_time_ns = now_ns;
    if (!a64_sdl3_app_poll_events(&app, error, sizeof(error))) {
      (void)fprintf(stderr, "admiral64-play: %s\n", error);
      result = EXIT_FAILURE;
      break;
    }
    if (!app.running) {
      break;
    }
    if (elapsed_ns > A64_SDL3_MAX_ELAPSED_NS) {
      elapsed_ns = A64_SDL3_MAX_ELAPSED_NS;
    }
    cycle_fraction += elapsed_ns * (uint64_t)A64_GUEST_CLOCK_HZ;
    cycles_due += cycle_fraction / A64_SDL3_NANOSECONDS_PER_SECOND;
    cycle_fraction %= A64_SDL3_NANOSECONDS_PER_SECOND;
    if (cycles_due >
        (uint64_t)A64_PAL_CYCLES_PER_FRAME * A64_SDL3_MAX_CATCHUP_STEPS) {
      cycles_due =
          (uint64_t)A64_PAL_CYCLES_PER_FRAME * A64_SDL3_MAX_CATCHUP_STEPS;
    }

    while (cycles_due > 0U && steps < A64_SDL3_MAX_CATCHUP_STEPS) {
      uint64_t chunk = cycles_due;
      if (chunk > (uint64_t)A64_PAL_CYCLES_PER_FRAME) {
        chunk = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
      }
      if (!a64_sdl3_app_advance(&app, chunk, error, sizeof(error))) {
        (void)fprintf(stderr, "admiral64-play: %s\n", error);
        result = EXIT_FAILURE;
        app.running = false;
        break;
      }
      cycles_due -= chunk;
      ++steps;
    }
    if (cycles_due > 0U) {
      /* Drop excess time after the bounded catch-up window. */
      cycles_due = 0U;
    }
    SDL_Delay(1U);
  }

  a64_sdl3_app_close(&app);
  return result;
}

int main(int argc, char **argv) {
  if (argc != 4 || strcmp(argv[1], "--firmware-dir") != 0) {
    (void)fprintf(stderr,
                  "Usage: admiral64-play --firmware-dir DIR GAME.prg\n");
    return EXIT_FAILURE;
  }
  return run_player(argv[2], argv[3]);
}
