#include "frontend.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_TEST_MAX_FRAMES 140U
#define A64_TEST_MAX_SECONDS UINT64_C(30)
#define A64_TEST_DISPLAY_X UINT32_C(32)
#define A64_TEST_DISPLAY_Y UINT32_C(36)
#define A64_TEST_C64_CELL_PIXELS (8U * A64_SDL3_WINDOW_SCALE)

static const uint8_t trail_title_codes[] = {
    20U, 18U, 1U, 9U, 12U, 32U, 17U, 21U, 5U, 19U, 20U};
static const uint8_t trail_start_codes[] = {
    6U, 9U, 18U, 5U, 32U, 20U, 15U, 32U, 19U, 20U, 1U, 18U, 20U};
static const uint8_t trail_play_hint_codes[] = {
    18U, 9U, 7U, 8U, 20U, 32U, 20U, 15U, 32U, 18U,
    5U, 1U, 3U, 8U, 32U, 19U, 20U, 1U, 18U};
static const uint8_t trail_win_codes[] = {
    25U, 15U, 21U, 32U, 23U, 9U, 14U};

static unsigned checks;
static unsigned failures;

typedef struct virtual_gamepad {
  SDL_JoystickID id;
  SDL_Joystick *joystick;
} virtual_gamepad;

static void check(bool condition, const char *description) {
  ++checks;
  (void)printf("%s: %s\n", condition ? "PASS" : "FAIL", description);
  if (!condition) {
    ++failures;
  }
}

static bool process_frame(a64_sdl3_app *app, char *error,
                          size_t error_capacity);

static bool push_key(a64_sdl3_app *app, SDL_EventType type,
                     SDL_Scancode scancode) {
  SDL_Event event;
  SDL_zero(event);
  event.type = type;
  event.key.type = type;
  event.key.timestamp = SDL_GetTicksNS();
  event.key.windowID = app->window_id;
  event.key.key = SDL_GetKeyFromScancode(scancode, SDL_KMOD_NONE, false);
  event.key.scancode = scancode;
  event.key.down = type == SDL_EVENT_KEY_DOWN;
  return SDL_PushEvent(&event);
}

static bool push_focus_event(a64_sdl3_app *app, SDL_EventType type) {
  SDL_Event event;
  SDL_zero(event);
  event.type = type;
  event.window.type = type;
  event.window.timestamp = SDL_GetTicksNS();
  event.window.windowID = app->window_id;
  return SDL_PushEvent(&event);
}

static bool attach_virtual_gamepad(virtual_gamepad *pad, const char *name,
                                   char *error, size_t error_capacity) {
  SDL_VirtualJoystickDesc description;
  SDL_INIT_INTERFACE(&description);
  description.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  description.naxes = SDL_GAMEPAD_AXIS_COUNT;
  description.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  description.axis_mask =
      (Uint32)((UINT32_C(1) << (unsigned)SDL_GAMEPAD_AXIS_COUNT) -
               UINT32_C(1));
  description.button_mask =
      (Uint32)((UINT32_C(1) << (unsigned)SDL_GAMEPAD_BUTTON_COUNT) -
               UINT32_C(1));
  description.name = name;
  pad->id = SDL_AttachVirtualJoystick(&description);
  if (pad->id == 0U) {
    (void)snprintf(error, error_capacity,
                   "virtual SDL gamepad attach failed: %s", SDL_GetError());
    return false;
  }
  pad->joystick = SDL_OpenJoystick(pad->id);
  if (pad->joystick == NULL) {
    (void)snprintf(error, error_capacity,
                   "virtual SDL joystick open failed: %s", SDL_GetError());
    (void)SDL_DetachVirtualJoystick(pad->id);
    pad->id = 0U;
    return false;
  }
  return true;
}

static void close_virtual_gamepad(virtual_gamepad *pad) {
  if (pad->joystick != NULL) {
    SDL_CloseJoystick(pad->joystick);
    pad->joystick = NULL;
  }
  if (pad->id != 0U) {
    (void)SDL_DetachVirtualJoystick(pad->id);
    pad->id = 0U;
  }
}

static bool set_virtual_button(virtual_gamepad *pad,
                               SDL_GamepadButton button, bool down,
                               char *error, size_t error_capacity) {
  if (pad->joystick == NULL ||
      !SDL_SetJoystickVirtualButton(pad->joystick, (int)button, down)) {
    (void)snprintf(error, error_capacity,
                   "virtual SDL gamepad button update failed: %s",
                   SDL_GetError());
    return false;
  }
  SDL_UpdateJoysticks();
  return true;
}

static bool update_virtual_button(virtual_gamepad *pad,
                                 SDL_GamepadButton button, bool down,
                                 a64_sdl3_app *app, char *error,
                                 size_t error_capacity) {
  return set_virtual_button(pad, button, down, error, error_capacity) &&
         a64_sdl3_app_poll_events(app, error, error_capacity);
}

static bool update_virtual_button_and_process(
    virtual_gamepad *pad, SDL_GamepadButton button, bool down,
    a64_sdl3_app *app, char *error, size_t error_capacity) {
  return set_virtual_button(pad, button, down, error, error_capacity) &&
         process_frame(app, error, error_capacity);
}

static bool check_gamepad_mapping(a64_sdl3_app *app, virtual_gamepad *pad,
                                  SDL_GamepadButton button, uint8_t mask,
                                  char *error, size_t error_capacity) {
  bool pressed;
  bool released;
  if (!update_virtual_button(pad, button, true, app, error, error_capacity)) {
    return false;
  }
  pressed = (app->held_input.joystick_port2 & mask) != 0U;
  if (!update_virtual_button(pad, button, false, app, error, error_capacity)) {
    return false;
  }
  released = (app->held_input.joystick_port2 & mask) == 0U;
  return pressed && released;
}

static bool prepare_gamepad(a64_sdl3_app *app, virtual_gamepad *pad,
                            char *error, size_t error_capacity) {
  bool started;
  if (!push_focus_event(app, SDL_EVENT_WINDOW_FOCUS_GAINED) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "window focus-gain event failed: %s\n", error);
    return false;
  }
  started = attach_virtual_gamepad(pad, "Admiral64 test gamepad", error,
                                   error_capacity);
  if (!started) {
    (void)fprintf(stderr, "%s\n", error);
    return false;
  }
  SDL_UpdateJoysticks();
  if (!a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "virtual gamepad add event failed: %s\n", error);
    return false;
  }
  check(app->gamepad != NULL && app->gamepad_id == pad->id,
        "SDL opened the attached mapped virtual gamepad");
  if (app->gamepad == NULL || app->gamepad_id != pad->id) {
    return false;
  }
  check(check_gamepad_mapping(app, pad, SDL_GAMEPAD_BUTTON_DPAD_UP,
                              UINT8_C(0x01), error, error_capacity) &&
            check_gamepad_mapping(app, pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN,
                                  UINT8_C(0x02), error, error_capacity) &&
            check_gamepad_mapping(app, pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
                                  UINT8_C(0x04), error, error_capacity) &&
            check_gamepad_mapping(app, pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT,
                                  UINT8_C(0x08), error, error_capacity) &&
            check_gamepad_mapping(app, pad, SDL_GAMEPAD_BUTTON_SOUTH,
                                  UINT8_C(0x10), error, error_capacity),
        "virtual gamepad D-pad and south button map to port 2 bits");
  if (failures != 0U) {
    return false;
  }

  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true, app,
                             error, error_capacity) ||
      !push_key(app, SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RIGHT) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "keyboard and gamepad overlap failed: %s\n", error);
    return false;
  }
  check(app->held_input.joystick_port2 == UINT8_C(0x08),
        "keyboard and gamepad can hold the same direction together");
  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false, app,
                             error, error_capacity)) {
    return false;
  }
  check(app->held_input.joystick_port2 == UINT8_C(0x08),
        "releasing the gamepad keeps an overlapping keyboard direction held");
  if (!push_key(app, SDL_EVENT_KEY_UP, SDL_SCANCODE_RIGHT) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "overlap keyboard release failed: %s\n", error);
    return false;
  }
  check(app->held_input.joystick_port2 == 0U,
        "releasing both overlapping sources clears the direction");

  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true, app,
                             error, error_capacity) ||
      !push_key(app, SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LEFT) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "held disconnect setup failed: %s\n", error);
    return false;
  }
  close_virtual_gamepad(pad);
  if (!a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "virtual gamepad removal event failed: %s\n", error);
    return false;
  }
  check(app->gamepad == NULL && app->gamepad_joystick == 0U &&
            app->held_input.joystick_port2 == UINT8_C(0x04),
        "disconnect clears held gamepad input while preserving keyboard input");
  if (!push_key(app, SDL_EVENT_KEY_UP, SDL_SCANCODE_LEFT) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "disconnect keyboard release failed: %s\n", error);
    return false;
  }
  check(app->held_input.joystick_port2 == 0U,
        "disconnect leaves no stale direction after keyboard release");

  if (!attach_virtual_gamepad(pad, "Admiral64 replacement gamepad", error,
                              error_capacity)) {
    (void)fprintf(stderr, "%s\n", error);
    return false;
  }
  SDL_UpdateJoysticks();
  if (!a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "replacement gamepad add event failed: %s\n", error);
    return false;
  }
  check(app->gamepad != NULL && app->gamepad_id == pad->id,
        "SDL opens a replacement gamepad after the active device disconnects");
  if (app->gamepad == NULL || app->gamepad_id != pad->id) {
    return false;
  }

  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true, app,
                             error, error_capacity) ||
      !push_focus_event(app, SDL_EVENT_WINDOW_FOCUS_LOST) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "focus-loss lifecycle failed: %s\n", error);
    return false;
  }
  check(app->held_input.joystick_port2 == 0U &&
            app->gamepad_joystick == 0U,
        "focus loss clears a held gamepad direction");
  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false, app,
                             error, error_capacity) ||
      !push_focus_event(app, SDL_EVENT_WINDOW_FOCUS_GAINED) ||
      !a64_sdl3_app_poll_events(app, error, error_capacity)) {
    (void)fprintf(stderr, "focus-gain lifecycle failed: %s\n", error);
    return false;
  }
  check(app->held_input.joystick_port2 == 0U,
        "focus gain stays neutral until the gamepad sends a fresh press");
  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_SOUTH, true, app,
                             error, error_capacity)) {
    return false;
  }
  check((app->held_input.joystick_port2 & UINT8_C(0x10)) != 0U,
        "a fresh gamepad press is accepted after focus returns");
  if (!update_virtual_button(pad, SDL_GAMEPAD_BUTTON_SOUTH, false, app,
                             error, error_capacity)) {
    return false;
  }
  return true;
}

static bool process_frame(a64_sdl3_app *app, char *error,
                          size_t error_capacity) {
  if (app->frames_rendered >= A64_TEST_MAX_FRAMES) {
    (void)snprintf(error, error_capacity,
                   "desktop replay exceeded %u rendered frames",
                   A64_TEST_MAX_FRAMES);
    return false;
  }
  return a64_sdl3_app_process_frame(app, error, error_capacity);
}

static bool advance_startup(a64_sdl3_app *app, char *error,
                            size_t error_capacity) {
  unsigned attempts = 0U;
  while (a64_machine_guest_cycles(app->machine) < app->run_release_cycle &&
         attempts < 20U) {
    if (!process_frame(app, error, error_capacity)) {
      return false;
    }
    ++attempts;
  }
  if (a64_machine_guest_cycles(app->machine) < app->run_release_cycle) {
    (void)snprintf(error, error_capacity,
                   "scheduled BASIC RUN did not finish within 20 frames");
    return false;
  }
  return true;
}

static bool check_key_mapping(a64_sdl3_app *app, SDL_Scancode scancode,
                              unsigned row, uint8_t mask) {
  char error[256] = {0};
  bool pressed;
  bool released;
  if (!push_key(app, SDL_EVENT_KEY_DOWN, scancode) ||
      !a64_sdl3_app_poll_events(app, error, sizeof(error))) {
    (void)fprintf(stderr, "keyboard mapping event failed: %s\n", error);
    return false;
  }
  pressed = (app->held_input.keyboard_rows[row] & mask) != 0U;
  if (!push_key(app, SDL_EVENT_KEY_UP, scancode) ||
      !a64_sdl3_app_poll_events(app, error, sizeof(error))) {
    (void)fprintf(stderr, "keyboard release event failed: %s\n", error);
    return false;
  }
  released = (app->held_input.keyboard_rows[row] & mask) == 0U;
  return pressed && released;
}

static bool check_joystick_mapping(a64_sdl3_app *app, SDL_Scancode scancode,
                                   uint8_t mask) {
  char error[256] = {0};
  bool pressed;
  bool released;
  if (!push_key(app, SDL_EVENT_KEY_DOWN, scancode) ||
      !a64_sdl3_app_poll_events(app, error, sizeof(error))) {
    (void)fprintf(stderr, "joystick mapping event failed: %s\n", error);
    return false;
  }
  pressed = (app->held_input.joystick_port2 & mask) != 0U;
  if (!push_key(app, SDL_EVENT_KEY_UP, scancode) ||
      !a64_sdl3_app_poll_events(app, error, sizeof(error))) {
    (void)fprintf(stderr, "joystick release event failed: %s\n", error);
    return false;
  }
  released = (app->held_input.joystick_port2 & mask) == 0U;
  return pressed && released;
}

static uint64_t cell_region_hash(const a64_sdl3_app *app, unsigned row,
                                unsigned column, unsigned cell_count) {
  const int x = (int)((A64_TEST_DISPLAY_X + column * 8U) *
                      A64_SDL3_WINDOW_SCALE);
  const int y = (int)((A64_TEST_DISPLAY_Y + row * 8U) *
                      A64_SDL3_WINDOW_SCALE);
  const int width = (int)(cell_count * A64_TEST_C64_CELL_PIXELS);
  const int height = (int)A64_TEST_C64_CELL_PIXELS;
  return a64_sdl3_app_rendered_rect_hash(app, x, y, width, height);
}

static bool rendered_text_matches_at(const a64_sdl3_app *app, unsigned row,
                                     unsigned column, const uint8_t *codes,
                                     unsigned code_count) {
  unsigned y_scroll;
  for (y_scroll = 0U; y_scroll < 8U; ++y_scroll) {
    bool matches = true;
    unsigned code_index;
    for (code_index = 0U; code_index < code_count && matches; ++code_index) {
      unsigned foreground_pixels = 0U;
      unsigned background_pixels = 0U;
      unsigned glyph_y;
      if (codes[code_index] == UINT8_C(0x20)) {
        continue;
      }
      for (glyph_y = 0U; glyph_y < 8U && matches; ++glyph_y) {
        const uint8_t glyph = app->character_rom[(size_t)codes[code_index] * 8U +
                                                  glyph_y];
        unsigned glyph_x;
        for (glyph_x = 0U; glyph_x < 8U; ++glyph_x) {
          const int sample_x =
              (int)((A64_TEST_DISPLAY_X + (column + code_index) * 8U +
                     glyph_x) *
                    A64_SDL3_WINDOW_SCALE);
          const int sample_y =
              (int)((A64_TEST_DISPLAY_Y + row * 8U + y_scroll + glyph_y) *
                    A64_SDL3_WINDOW_SCALE);
          const int background_y =
              (int)((A64_TEST_DISPLAY_Y + (row + 1U) * 8U + y_scroll +
                     glyph_y) *
                    A64_SDL3_WINDOW_SCALE);
          const uint64_t sample = a64_sdl3_app_rendered_rect_hash(
              app, sample_x, sample_y, (int)A64_SDL3_WINDOW_SCALE,
              (int)A64_SDL3_WINDOW_SCALE);
          const uint64_t blank = a64_sdl3_app_rendered_rect_hash(
              app, sample_x, background_y, (int)A64_SDL3_WINDOW_SCALE,
              (int)A64_SDL3_WINDOW_SCALE);
          const bool expected_ink =
              (glyph & (uint8_t)(UINT8_C(0x80) >> glyph_x)) != 0U;
          if (sample == 0U || blank == 0U) {
            matches = false;
            break;
          }
          if (expected_ink && sample != blank) {
            ++foreground_pixels;
          }
          if (!expected_ink && sample == blank) {
            ++background_pixels;
          }
        }
      }
      if (foreground_pixels < 4U || background_pixels < 8U) {
        matches = false;
      }
    }
    if (matches) {
      return true;
    }
  }
  return false;
}

static bool rendered_text_visible_on_row(const a64_sdl3_app *app,
                                         unsigned row, const uint8_t *codes,
                                         unsigned code_count) {
  unsigned column;
  if (code_count > 40U) {
    return false;
  }
  for (column = 0U; column + code_count <= 40U; ++column) {
    if (rendered_text_matches_at(app, row, column, codes, code_count)) {
      return true;
    }
  }
  return false;
}

static bool player_visible_at(const a64_sdl3_app *app, unsigned column) {
  static const uint8_t player_code[] = {0U};
  return rendered_text_matches_at(app, 14U, column, player_code, 1U);
}

static bool title_is_visible(const a64_sdl3_app *app) {
  return rendered_text_matches_at(app, 4U, 14U, trail_title_codes,
                                  (unsigned)sizeof(trail_title_codes)) &&
         rendered_text_matches_at(app, 8U, 13U, trail_start_codes,
                                  (unsigned)sizeof(trail_start_codes));
}

static bool playfield_is_visible(const a64_sdl3_app *app) {
  return rendered_text_visible_on_row(app, 8U, trail_play_hint_codes,
                                      (unsigned)sizeof(trail_play_hint_codes));
}

static bool win_is_visible(const a64_sdl3_app *app) {
  return rendered_text_visible_on_row(app, 6U, trail_win_codes,
                                      (unsigned)sizeof(trail_win_codes));
}

static bool wait_for_visual(a64_sdl3_app *app,
                            bool (*visible)(const a64_sdl3_app *app),
                            unsigned frame_limit, char *error,
                            size_t error_capacity) {
  unsigned frame;
  for (frame = 0U; frame < frame_limit && !visible(app); ++frame) {
    if (!process_frame(app, error, error_capacity)) {
      return false;
    }
  }
  if (!visible(app)) {
    (void)snprintf(error, error_capacity,
                   "expected guest state was not visible within %u frames",
                   frame_limit);
    return false;
  }
  return process_frame(app, error, error_capacity) && visible(app);
}

static bool press_and_process(a64_sdl3_app *app, SDL_Scancode scancode,
                              char *error, size_t error_capacity) {
  return push_key(app, SDL_EVENT_KEY_DOWN, scancode) &&
         process_frame(app, error, error_capacity);
}

static bool release_and_process(a64_sdl3_app *app, SDL_Scancode scancode,
                                char *error, size_t error_capacity) {
  return push_key(app, SDL_EVENT_KEY_UP, scancode) &&
         process_frame(app, error, error_capacity);
}

int main(int argc, char **argv) {
  a64_sdl3_app app;
  virtual_gamepad gamepad = {0U, NULL};
  char error[512] = {0};
  bool gamepad_mode = false;
  uint64_t start_ns;
  uint64_t title_hash;
  uint64_t title_text_hash;
  uint64_t play_hash;
  uint64_t first_move_hash;
  uint64_t win_hash;
  uint64_t win_region;
  uint64_t final_frames;
  uint64_t final_pcm_samples;
  size_t final_queue_bytes;
  unsigned wait;

  if (argc == 4 && strcmp(argv[3], "--gamepad") == 0) {
    gamepad_mode = true;
  } else if (argc != 3) {
    (void)fprintf(stderr,
                  "Usage: desktop_play_test FIRMWARE_DIRECTORY TRAIL_QUEST.PRG [--gamepad]\n");
    return EXIT_FAILURE;
  }
  if (gamepad_mode &&
      !SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1")) {
    (void)fprintf(stderr, "gamepad background event hint failed: %s\n",
                  SDL_GetError());
    return EXIT_FAILURE;
  }
  start_ns = SDL_GetTicksNS();
  if (!a64_sdl3_app_open(&app, argv[1], argv[2], true, true, error,
                         sizeof(error))) {
    (void)fprintf(stderr, "desktop_play_test: %s\n", error);
    a64_sdl3_app_close(&app);
    return EXIT_FAILURE;
  }

  if (gamepad_mode && !prepare_gamepad(&app, &gamepad, error, sizeof(error))) {
    failures += 1U;
    goto done;
  }

  check(check_joystick_mapping(&app, SDL_SCANCODE_UP, UINT8_C(0x01)) &&
            check_joystick_mapping(&app, SDL_SCANCODE_DOWN, UINT8_C(0x02)) &&
            check_joystick_mapping(&app, SDL_SCANCODE_LEFT, UINT8_C(0x04)) &&
            check_joystick_mapping(&app, SDL_SCANCODE_RIGHT, UINT8_C(0x08)) &&
            check_joystick_mapping(&app, SDL_SCANCODE_LCTRL, UINT8_C(0x10)),
        "SDL arrows and left control map to released port 2 joystick bits");
  check(check_key_mapping(&app, SDL_SCANCODE_RETURN, 0U, UINT8_C(0x02)) &&
            check_key_mapping(&app, SDL_SCANCODE_SPACE, 7U, UINT8_C(0x10)) &&
            check_key_mapping(&app, SDL_SCANCODE_W, 1U, UINT8_C(0x02)) &&
            check_key_mapping(&app, SDL_SCANCODE_A, 1U, UINT8_C(0x04)) &&
            check_key_mapping(&app, SDL_SCANCODE_S, 1U, UINT8_C(0x20)) &&
            check_key_mapping(&app, SDL_SCANCODE_D, 2U, UINT8_C(0x04)),
        "SDL Return, Space and WASD map to guest keyboard matrix rows");

  if (!gamepad_mode) {
    if (!push_key(&app, SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RIGHT) ||
        !a64_sdl3_app_poll_events(&app, error, sizeof(error)) ||
        !push_focus_event(&app, SDL_EVENT_WINDOW_FOCUS_LOST) ||
        !a64_sdl3_app_poll_events(&app, error, sizeof(error))) {
      (void)fprintf(stderr, "focus-loss event failed: %s\n", error);
      failures += 1U;
    } else {
      check(app.held_input.joystick_port2 == 0U,
            "window focus loss releases every held host input");
    }
  }

  if (!advance_startup(&app, error, sizeof(error)) ||
      !wait_for_visual(&app, title_is_visible, 20U, error, sizeof(error))) {
    (void)fprintf(stderr, "visible BASIC RUN title failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  title_hash = app.rendered_pixel_hash;
  title_text_hash = cell_region_hash(
      &app, 4U, 14U, (unsigned)sizeof(trail_title_codes));
  check(title_text_hash != 0U,
        "SDL presentation shows the Trail Quest title after guest BASIC RUN");

  if ((gamepad_mode
           ? !update_virtual_button_and_process(
                 &gamepad, SDL_GAMEPAD_BUTTON_SOUTH, true, &app, error,
                 sizeof(error))
           : !press_and_process(&app, SDL_SCANCODE_LCTRL, error,
                                sizeof(error))) ||
      !process_frame(&app, error, sizeof(error)) ||
      (gamepad_mode
           ? !update_virtual_button_and_process(
                 &gamepad, SDL_GAMEPAD_BUTTON_SOUTH, false, &app, error,
                 sizeof(error))
           : !release_and_process(&app, SDL_SCANCODE_LCTRL, error,
                                  sizeof(error))) ||
      !wait_for_visual(&app, playfield_is_visible, 12U, error, sizeof(error))) {
    (void)fprintf(stderr, "Trail Quest fire start failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  play_hash = app.rendered_pixel_hash;
  check(play_hash != title_hash && playfield_is_visible(&app) &&
            player_visible_at(&app, 20U),
        "SDL port 2 fire press and release shows the player glyph");

  if ((gamepad_mode
           ? !update_virtual_button_and_process(
                 &gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true, &app, error,
                 sizeof(error))
           : !press_and_process(&app, SDL_SCANCODE_RIGHT, error,
                                sizeof(error))) ||
      !process_frame(&app, error, sizeof(error)) ||
      (gamepad_mode
           ? !update_virtual_button_and_process(
                 &gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false, &app, error,
                 sizeof(error))
           : !release_and_process(&app, SDL_SCANCODE_RIGHT, error,
                                  sizeof(error)))) {
    (void)fprintf(stderr, "first Trail Quest move failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  for (wait = 0U; wait < 12U &&
                 !player_visible_at(&app, 21U);
       ++wait) {
    if (!process_frame(&app, error, sizeof(error))) {
      (void)fprintf(stderr, "first movement render failed: %s\n", error);
      failures += 1U;
      goto done;
    }
  }
  first_move_hash = app.rendered_pixel_hash;
  check(player_visible_at(&app, 21U) && !player_visible_at(&app, 20U) &&
            first_move_hash != play_hash,
        "SDL Right press and release visibly moves the player one cell");
  if (!process_frame(&app, error, sizeof(error)) ||
      !process_frame(&app, error, sizeof(error))) {
    (void)fprintf(stderr, "neutral movement frames failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  check(player_visible_at(&app, 21U),
        "released Right leaves the player at the same rendered cell");

  if ((gamepad_mode
           ? !update_virtual_button_and_process(
                 &gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true, &app, error,
                 sizeof(error))
           : !push_key(&app, SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RIGHT)) ||
      !process_frame(&app, error, sizeof(error)) ||
      !process_frame(&app, error, sizeof(error)) ||
      !push_focus_event(&app, SDL_EVENT_WINDOW_FOCUS_LOST) ||
      !process_frame(&app, error, sizeof(error))) {
    (void)fprintf(stderr, "focus-loss move failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  check(app.held_input.joystick_port2 == 0U,
        "focus loss releases a held direction during play");
  for (wait = 0U; wait < 12U && !win_is_visible(&app); ++wait) {
    if (!process_frame(&app, error, sizeof(error))) {
      (void)fprintf(stderr, "win render failed: %s\n", error);
      failures += 1U;
      goto done;
    }
  }
  win_region = cell_region_hash(
      &app, 6U, 16U, (unsigned)sizeof(trail_win_codes));
  win_hash = app.rendered_pixel_hash;
  check(win_is_visible(&app) && win_region != 0U &&
            win_hash != first_move_hash,
        "focus-loss release renders Trail Quest's YOU WIN message");
  if (!process_frame(&app, error, sizeof(error)) ||
      !process_frame(&app, error, sizeof(error))) {
    (void)fprintf(stderr, "neutral win frames failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  check(win_is_visible(&app) &&
            cell_region_hash(&app, 6U, 16U,
                             (unsigned)sizeof(trail_win_codes)) == win_region,
        "released controls preserve the visible win state");

  if ((gamepad_mode &&
       (!push_focus_event(&app, SDL_EVENT_WINDOW_FOCUS_GAINED) ||
        !a64_sdl3_app_poll_events(&app, error, sizeof(error)) ||
        !update_virtual_button(&gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true,
                               &app, error, sizeof(error)))) ||
      !push_key(&app, SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F5) ||
      !a64_sdl3_app_poll_events(&app, error, sizeof(error))) {
    (void)fprintf(stderr, "F5 restart event failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  check(SDL_GetAudioStreamQueued(app.audio_stream) == 0 &&
            app.held_input.joystick_port2 == 0U,
        "F5 clears queued PCM and held input before cold reboot");
  if (gamepad_mode) {
    SDL_UpdateJoysticks();
    if (!a64_sdl3_app_poll_events(&app, error, sizeof(error))) {
      (void)fprintf(stderr, "held gamepad update after F5 failed: %s\n", error);
      failures += 1U;
      goto done;
    }
    check(app.held_input.joystick_port2 == 0U,
          "F5 does not restore a gamepad button that stayed physically held");
    if (!update_virtual_button(&gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false,
                               &app, error, sizeof(error)) ||
        !update_virtual_button(&gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true,
                               &app, error, sizeof(error))) {
      (void)fprintf(stderr, "post-F5 gamepad fresh press failed: %s\n", error);
      failures += 1U;
      goto done;
    }
    check((app.held_input.joystick_port2 & UINT8_C(0x08)) != 0U,
          "F5 accepts a fresh gamepad press after release");
    if (!update_virtual_button(&gamepad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, false,
                               &app, error, sizeof(error))) {
      (void)fprintf(stderr, "post-F5 gamepad release failed: %s\n", error);
      failures += 1U;
      goto done;
    }
  }
  if (!advance_startup(&app, error, sizeof(error)) ||
      !wait_for_visual(&app, title_is_visible, 20U, error, sizeof(error))) {
    (void)fprintf(stderr, "F5 BASIC RUN title failed: %s\n", error);
    failures += 1U;
    goto done;
  }
  check(cell_region_hash(&app, 4U, 14U,
                         (unsigned)sizeof(trail_title_codes)) == title_text_hash,
        "F5 reloads the owned firmware and PRG into the original title state");
  check(app.audio_samples_produced > 0U &&
            app.max_queued_audio_bytes <= A64_SDL3_AUDIO_QUEUE_LIMIT_BYTES,
        "bounded signed mono PCM reached the SDL audio stream");

  if (!push_key(&app, SDL_EVENT_KEY_DOWN, SDL_SCANCODE_ESCAPE) ||
      !a64_sdl3_app_poll_events(&app, error, sizeof(error))) {
    (void)fprintf(stderr, "Escape quit event failed: %s\n", error);
    failures += 1U;
  }
  check(!app.running, "Escape exits the desktop event loop");
  check(app.frames_rendered <= A64_TEST_MAX_FRAMES,
        "desktop replay stayed within its frame ceiling");
  check(SDL_GetTicksNS() - start_ns <=
            A64_TEST_MAX_SECONDS * UINT64_C(1000000000),
        "desktop replay stayed within its 30 second time ceiling");

done:
  final_frames = app.frames_rendered;
  final_pcm_samples = app.audio_samples_produced;
  final_queue_bytes = app.max_queued_audio_bytes;
  close_virtual_gamepad(&gamepad);
  a64_sdl3_app_close(&app);
  check(app.machine == NULL && app.prg == NULL && app.window == NULL &&
            app.audio_stream == NULL && app.rendered_pixels == NULL,
        "SDL, machine and owned media cleanup completed");
  (void)printf("desktop_play%s: checks=%u failures=%u frames=%" PRIu64
               " pcm_samples=%" PRIu64 " max_queue_bytes=%zu\n",
               gamepad_mode ? "_gamepad" : "",
               checks, failures, final_frames, final_pcm_samples,
               final_queue_bytes);
  return failures == 0U ? EXIT_SUCCESS : EXIT_FAILURE;
}
