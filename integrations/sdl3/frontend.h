#ifndef ADMIRAL64_SDL3_FRONTEND_H
#define ADMIRAL64_SDL3_FRONTEND_H

#include <SDL3/SDL.h>

#include <admiral64/machine.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define A64_SDL3_FRAME_BYTES \
  ((size_t)A64_FRAME_WIDTH * (size_t)A64_FRAME_HEIGHT * (size_t)3U)
#define A64_SDL3_WINDOW_SCALE 2U
#define A64_SDL3_AUDIO_QUEUE_LIMIT_BYTES ((size_t)24000U)
#define A64_SDL3_MAX_FRAME_AUDIO_SAMPLES                                      \
  (((size_t)A64_PAL_CYCLES_PER_FRAME * (size_t)A64_AUDIO_SAMPLE_RATE_HZ +    \
    (size_t)A64_GUEST_CLOCK_HZ - (size_t)1U) /                               \
   (size_t)A64_GUEST_CLOCK_HZ)

typedef struct a64_sdl3_app {
  uint8_t basic_rom[A64_BASIC_ROM_BYTES];
  uint8_t kernal_rom[A64_KERNAL_ROM_BYTES];
  uint8_t character_rom[A64_CHARACTER_ROM_BYTES];
  uint8_t *prg;
  size_t prg_size;
  char *prg_path;

  a64_machine *machine;
  a64_input_state held_input;
  uint8_t keyboard_joystick;
  uint8_t gamepad_joystick;
  uint64_t run_release_cycle;
  uint64_t frames_rendered;
  uint64_t audio_samples_produced;
  size_t max_queued_audio_bytes;
  uint64_t rendered_pixel_hash;
  uint8_t *rendered_pixels;
  size_t rendered_pixels_capacity;
  size_t rendered_pixels_row_bytes;
  size_t rendered_pixels_bytes_per_pixel;
  int rendered_pixels_width;
  int rendered_pixels_height;

  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Texture *texture;
  SDL_AudioStream *audio_stream;
  SDL_Gamepad *gamepad;
  SDL_JoystickID gamepad_id;
  SDL_WindowID window_id;

  uint8_t frame_rgb24[A64_SDL3_FRAME_BYTES];
  bool sdl_initialized;
  bool running;
  bool input_dirty;
  bool gamepad_focused;
  bool capture_rendered_pixels;
  bool halt_reported;
  bool halt_frame_presented;
} a64_sdl3_app;

bool a64_sdl3_app_open(a64_sdl3_app *app, const char *firmware_directory,
                       const char *prg_path, bool hidden_window,
                       bool capture_rendered_pixels, char *error,
                       size_t error_capacity);
void a64_sdl3_app_close(a64_sdl3_app *app);
bool a64_sdl3_app_poll_events(a64_sdl3_app *app, char *error,
                              size_t error_capacity);
bool a64_sdl3_app_advance(a64_sdl3_app *app, uint64_t guest_cycles,
                          char *error, size_t error_capacity);
bool a64_sdl3_app_process_frame(a64_sdl3_app *app, char *error,
                                size_t error_capacity);
bool a64_sdl3_app_restart(a64_sdl3_app *app, char *error,
                          size_t error_capacity);
uint64_t a64_sdl3_app_rendered_rect_hash(const a64_sdl3_app *app, int x,
                                         int y, int width, int height);

#endif
