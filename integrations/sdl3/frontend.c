#include "frontend.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_SDL3_WINDOW_WIDTH ((int)A64_FRAME_WIDTH * 2)
#define A64_SDL3_WINDOW_HEIGHT ((int)A64_FRAME_HEIGHT * 2)
#define A64_SDL3_MAX_PRG_BYTES                                                \
  ((size_t)(A64_BASIC_PRG_RAM_END - A64_BASIC_PRG_LOAD_ADDRESS) + (size_t)2U)
#define A64_SDL3_RUN_KEY_COUNT 4U
#define A64_SDL3_RETURN_HOLD_CYCLES UINT64_C(10000)

static bool set_error(char *error, size_t error_capacity, const char *format,
                      ...) {
  va_list args;
  if (error != NULL && error_capacity > 0U) {
    va_start(args, format);
    (void)vsnprintf(error, error_capacity, format, args);
    va_end(args);
  }
  return false;
}

static const char *firmware_issue_name(a64_firmware_issue issue) {
  switch (issue) {
  case A64_FIRMWARE_ISSUE_MISSING:
    return "missing ROM role";
  case A64_FIRMWARE_ISSUE_BAD_SIZE:
    return "ROM role has the wrong size";
  case A64_FIRMWARE_ISSUE_ALLOCATION:
    return "machine allocation failed";
  case A64_FIRMWARE_ISSUE_HALTED:
    return "CPU halted before BASIC READY";
  case A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE:
    return "BASIC READY was not visible";
  case A64_FIRMWARE_ISSUE_READY_TIMEOUT:
    return "BASIC READY timed out";
  case A64_FIRMWARE_ISSUE_NONE:
  default:
    return "unknown firmware error";
  }
}

static const char *media_issue_name(a64_media_issue issue) {
  switch (issue) {
  case A64_MEDIA_ISSUE_MISSING_INPUT:
    return "missing PRG data";
  case A64_MEDIA_ISSUE_SESSION_NOT_READY:
    return "machine is not at a fresh BASIC READY prompt";
  case A64_MEDIA_ISSUE_TRUNCATED:
    return "PRG is truncated";
  case A64_MEDIA_ISSUE_UNSUPPORTED_LOAD_ADDRESS:
    return "PRG load address must be $0801";
  case A64_MEDIA_ISSUE_MALFORMED_LINK:
    return "malformed BASIC line link";
  case A64_MEDIA_ISSUE_UNSUPPORTED_TOKEN:
    return "BASIC line must use SYS";
  case A64_MEDIA_ISSUE_UNSUPPORTED_FORMAT:
    return "unsupported BASIC SYS PRG format";
  case A64_MEDIA_ISSUE_MALFORMED_TERMINATOR:
    return "malformed BASIC line terminator";
  case A64_MEDIA_ISSUE_MALFORMED_END_MARKER:
    return "malformed BASIC end marker";
  case A64_MEDIA_ISSUE_DECIMAL_OVERFLOW:
    return "SYS entry address is out of range";
  case A64_MEDIA_ISSUE_ENTRY_OUTSIDE_PAYLOAD:
    return "SYS entry is outside the PRG payload";
  case A64_MEDIA_ISSUE_PAYLOAD_TOO_LARGE:
    return "PRG exceeds the $A000 BASIC RAM limit";
  case A64_MEDIA_ISSUE_NONE:
  default:
    return "unknown PRG error";
  }
}

static bool build_path(char *path, size_t path_capacity,
                       const char *directory, const char *filename,
                       char *error, size_t error_capacity) {
  const size_t directory_length = strlen(directory);
  const char *separator = directory_length > 0U &&
                                 directory[directory_length - 1U] == '/'
                             ? ""
                             : "/";
  const int written = snprintf(path, path_capacity, "%s%s%s", directory,
                               separator, filename);
  if (written < 0 || (size_t)written >= path_capacity) {
    return set_error(error, error_capacity,
                     "firmware path is too long for '%s'", filename);
  }
  return true;
}

static FILE *open_media_file(const char *path, const char *role,
                             char *error, size_t error_capacity) {
  SDL_PathInfo info;
  FILE *file;
  if (!SDL_GetPathInfo(path, &info)) {
    (void)set_error(error, error_capacity,
                    "%s file '%s' could not be opened: %s",
                    role, path, SDL_GetError());
    return NULL;
  }
  if (info.type != SDL_PATHTYPE_FILE) {
    (void)set_error(error, error_capacity,
                    "%s path '%s' must point to a regular file", role, path);
    return NULL;
  }
  file = fopen(path, "rb");
  if (file == NULL) {
    (void)set_error(error, error_capacity,
                    "%s file '%s' could not be opened: %s",
                    role, path, strerror(errno));
  }
  return file;
}

static bool read_exact_file(const char *path, uint8_t *destination,
                            size_t expected_size, const char *role,
                            char *error, size_t error_capacity) {
  FILE *file = open_media_file(path, role, error, error_capacity);
  long file_size;
  size_t bytes_read;
  if (file == NULL) {
    return false;
  }
  if (fseek(file, 0L, SEEK_END) != 0 || (file_size = ftell(file)) < 0L ||
      fseek(file, 0L, SEEK_SET) != 0) {
    (void)fclose(file);
    return set_error(error, error_capacity, "%s file '%s' could not be sized",
                     role, path);
  }
  if ((uint64_t)file_size != (uint64_t)expected_size) {
    (void)fclose(file);
    return set_error(error, error_capacity,
                     "%s file '%s' has %ld bytes; expected %zu", role, path,
                     file_size, expected_size);
  }
  bytes_read = fread(destination, 1U, expected_size, file);
  if (bytes_read != expected_size || ferror(file) != 0) {
    (void)fclose(file);
    return set_error(error, error_capacity, "%s file '%s' could not be read",
                     role, path);
  }
  if (fclose(file) != 0) {
    return set_error(error, error_capacity, "%s file '%s' could not be closed",
                     role, path);
  }
  return true;
}

static bool load_firmware_files(a64_sdl3_app *app,
                                const char *firmware_directory,
                                char *error, size_t error_capacity) {
  char path[4096];
  if (firmware_directory == NULL || firmware_directory[0] == '\0') {
    return set_error(error, error_capacity, "firmware directory is required");
  }
  if (!build_path(path, sizeof(path), firmware_directory, "basic_generic.rom",
                  error, error_capacity) ||
      !read_exact_file(path, app->basic_rom, sizeof(app->basic_rom), "BASIC ROM",
                       error, error_capacity)) {
    return false;
  }
  if (!build_path(path, sizeof(path), firmware_directory, "kernal_generic.rom",
                  error, error_capacity) ||
      !read_exact_file(path, app->kernal_rom, sizeof(app->kernal_rom),
                       "KERNAL ROM", error, error_capacity)) {
    return false;
  }
  if (!build_path(path, sizeof(path), firmware_directory,
                  "chargen_openroms.rom", error, error_capacity) ||
      !read_exact_file(path, app->character_rom, sizeof(app->character_rom),
                       "character ROM", error, error_capacity)) {
    return false;
  }
  return true;
}

static bool read_prg_file(a64_sdl3_app *app, const char *prg_path,
                          char *error, size_t error_capacity) {
  FILE *file;
  long file_size;
  size_t bytes_read;
  if (prg_path == NULL || prg_path[0] == '\0') {
    return set_error(error, error_capacity, "a PRG path is required");
  }
  file = open_media_file(prg_path, "PRG", error, error_capacity);
  if (file == NULL) {
    return false;
  }
  if (fseek(file, 0L, SEEK_END) != 0 || (file_size = ftell(file)) < 0L ||
      fseek(file, 0L, SEEK_SET) != 0) {
    (void)fclose(file);
    return set_error(error, error_capacity, "PRG file '%s' could not be sized",
                     prg_path);
  }
  if (file_size < 2L || (uint64_t)file_size > (uint64_t)A64_SDL3_MAX_PRG_BYTES) {
    (void)fclose(file);
    return set_error(error, error_capacity,
                     "PRG file '%s' has %ld bytes; expected 2 through %zu",
                     prg_path, file_size, A64_SDL3_MAX_PRG_BYTES);
  }
  app->prg_size = (size_t)file_size;
  app->prg = malloc(app->prg_size);
  if (app->prg == NULL) {
    (void)fclose(file);
    return set_error(error, error_capacity, "PRG file '%s' could not be allocated",
                     prg_path);
  }
  bytes_read = fread(app->prg, 1U, app->prg_size, file);
  if (bytes_read != app->prg_size || ferror(file) != 0) {
    (void)fclose(file);
    return set_error(error, error_capacity, "PRG file '%s' could not be read",
                     prg_path);
  }
  if (fclose(file) != 0) {
    return set_error(error, error_capacity, "PRG file '%s' could not be closed",
                     prg_path);
  }
  return true;
}

static bool boot_and_load(a64_sdl3_app *app, char *error,
                          size_t error_capacity) {
  a64_firmware_set firmware = {
      .basic = {app->basic_rom, sizeof(app->basic_rom)},
      .kernal = {app->kernal_rom, sizeof(app->kernal_rom)},
      .character = {app->character_rom, sizeof(app->character_rom)},
  };
  a64_firmware_diagnostic firmware_diagnostic = {
      .role = A64_FIRMWARE_ROLE_NONE,
      .issue = A64_FIRMWARE_ISSUE_NONE,
  };
  a64_media_diagnostic media_diagnostic = {A64_MEDIA_ISSUE_NONE};
  a64_status status = a64_machine_boot_firmware(&app->machine, &firmware,
                                                &firmware_diagnostic);
  if (status != A64_OK) {
    return set_error(error, error_capacity,
                     "Open ROMs firmware boot failed (%s, status %d)",
                     firmware_issue_name(firmware_diagnostic.issue),
                     (int)status);
  }
  status = a64_machine_load_prg(app->machine, app->prg, app->prg_size,
                                &media_diagnostic);
  if (status != A64_OK) {
    return set_error(error, error_capacity, "PRG '%s' was refused: %s (status %d)",
                     app->prg_path, media_issue_name(media_diagnostic.issue),
                     (int)status);
  }

  {
    static const uint8_t run_keys[A64_SDL3_RUN_KEY_COUNT][2] = {
        {2U, UINT8_C(0x02)}, /* R */
        {3U, UINT8_C(0x40)}, /* U */
        {4U, UINT8_C(0x80)}, /* N */
        {0U, UINT8_C(0x02)}, /* RETURN */
    };
    a64_input_state neutral = {0};
    uint64_t next_cycle = a64_machine_guest_cycles(app->machine) + 1U;
    unsigned index;
    for (index = 0U; index < A64_SDL3_RUN_KEY_COUNT; ++index) {
      a64_input_state pressed = {0};
      const uint64_t hold_cycles = index + 1U == A64_SDL3_RUN_KEY_COUNT
                                       ? A64_SDL3_RETURN_HOLD_CYCLES
                                       : (uint64_t)A64_PAL_CYCLES_PER_FRAME * 2U;
      const uint64_t release_cycle = next_cycle + hold_cycles;
      pressed.keyboard_rows[run_keys[index][0]] = run_keys[index][1];
      if (a64_machine_schedule_input(app->machine, next_cycle, &pressed) !=
              A64_OK ||
          a64_machine_schedule_input(app->machine, release_cycle, &neutral) !=
              A64_OK) {
        return set_error(error, error_capacity,
                         "BASIC RUN key sequence could not be scheduled");
      }
      next_cycle += (uint64_t)A64_PAL_CYCLES_PER_FRAME * 3U;
      if (index + 1U == A64_SDL3_RUN_KEY_COUNT) {
        app->run_release_cycle = release_cycle;
      }
    }
  }
  app->halt_reported = false;
  app->halt_frame_presented = false;
  return true;
}

/* Log once that the guest CPU has stopped. */
static void report_halt(a64_sdl3_app *app) {
  a64_cpu_halt halt;
  if (app->halt_reported ||
      a64_machine_cpu_halt(app->machine, &halt) != A64_OK || halt.halted == 0U) {
    return;
  }
  app->halt_reported = true;
  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
               "admiral64: CPU halted on undocumented opcode $%02X at $%04X",
               (unsigned)halt.opcode, (unsigned)halt.address);
}

static bool initialize_sdl(a64_sdl3_app *app, bool hidden_window,
                           char *error, size_t error_capacity) {
  const SDL_AudioSpec audio_spec = {
      .format = SDL_AUDIO_S16,
      .channels = 1,
      .freq = (int)A64_AUDIO_SAMPLE_RATE_HZ,
  };
  const SDL_WindowFlags window_flags = hidden_window ? SDL_WINDOW_HIDDEN : 0;
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    return set_error(error, error_capacity, "SDL could not initialize: %s",
                     SDL_GetError());
  }
  app->sdl_initialized = true;
  app->window = SDL_CreateWindow("Admiral64", A64_SDL3_WINDOW_WIDTH,
                                 A64_SDL3_WINDOW_HEIGHT, window_flags);
  if (app->window == NULL) {
    return set_error(error, error_capacity, "SDL window could not be created: %s",
                     SDL_GetError());
  }
  app->window_id = SDL_GetWindowID(app->window);
  app->renderer = SDL_CreateRenderer(app->window, NULL);
  if (app->renderer == NULL) {
    return set_error(error, error_capacity,
                     "SDL renderer could not be created: %s", SDL_GetError());
  }
  app->texture = SDL_CreateTexture(app->renderer, SDL_PIXELFORMAT_RGB24,
                                   SDL_TEXTUREACCESS_STREAMING,
                                   (int)A64_FRAME_WIDTH, (int)A64_FRAME_HEIGHT);
  if (app->texture == NULL) {
    return set_error(error, error_capacity,
                     "SDL RGB24 texture could not be created: %s",
                     SDL_GetError());
  }
  if (!SDL_SetTextureScaleMode(app->texture, SDL_SCALEMODE_NEAREST)) {
    return set_error(error, error_capacity,
                     "SDL texture scaling could not be configured: %s",
                     SDL_GetError());
  }
  app->audio_stream = SDL_OpenAudioDeviceStream(
      SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &audio_spec, NULL, NULL);
  if (app->audio_stream == NULL) {
    return set_error(error, error_capacity,
                     "SDL mono audio stream could not be opened: %s",
                     SDL_GetError());
  }
  if (!SDL_ResumeAudioStreamDevice(app->audio_stream)) {
    return set_error(error, error_capacity,
                     "SDL audio playback could not start: %s", SDL_GetError());
  }
  app->gamepad_focused = (SDL_GetWindowFlags(app->window) &
                          SDL_WINDOW_INPUT_FOCUS) != 0U;
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
    SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "Gamepad support unavailable: %s",
                SDL_GetError());
  }
  return true;
}

bool a64_sdl3_app_open(a64_sdl3_app *app, const char *firmware_directory,
                       const char *prg_path, bool hidden_window,
                       bool capture_rendered_pixels, char *error,
                       size_t error_capacity) {
  if (app == NULL || error == NULL || error_capacity == 0U) {
    return false;
  }
  error[0] = '\0';
  memset(app, 0, sizeof(*app));
  app->capture_rendered_pixels = capture_rendered_pixels;
  if (!load_firmware_files(app, firmware_directory, error, error_capacity) ||
      !read_prg_file(app, prg_path, error, error_capacity)) {
    a64_sdl3_app_close(app);
    return false;
  }
  if (a64_machine_create(NULL, &app->machine) != A64_OK) {
    (void)set_error(error, error_capacity, "machine allocation failed");
    a64_sdl3_app_close(app);
    return false;
  }
  /* app_path is a private copy so diagnostics remain valid during restart. */
  {
    const size_t path_size = strlen(prg_path) + 1U;
    app->prg_path = malloc(path_size);
    if (app->prg_path == NULL) {
      (void)set_error(error, error_capacity, "PRG path could not be allocated");
      a64_sdl3_app_close(app);
      return false;
    }
    memcpy(app->prg_path, prg_path, path_size);
  }
  if (!boot_and_load(app, error, error_capacity) ||
      !initialize_sdl(app, hidden_window, error, error_capacity)) {
    a64_sdl3_app_close(app);
    return false;
  }
  app->running = true;
  return true;
}

void a64_sdl3_app_close(a64_sdl3_app *app) {
  if (app == NULL) {
    return;
  }
  if (app->gamepad != NULL) {
    SDL_CloseGamepad(app->gamepad);
  }
  if (app->audio_stream != NULL) {
    SDL_DestroyAudioStream(app->audio_stream);
  }
  if (app->texture != NULL) {
    SDL_DestroyTexture(app->texture);
  }
  if (app->renderer != NULL) {
    SDL_DestroyRenderer(app->renderer);
  }
  if (app->window != NULL) {
    SDL_DestroyWindow(app->window);
  }
  if (app->sdl_initialized) {
    SDL_Quit();
  }
  a64_machine_destroy(&app->machine);
  free(app->prg);
  free(app->prg_path);
  free(app->rendered_pixels);
  memset(app, 0, sizeof(*app));
}

bool a64_sdl3_app_restart(a64_sdl3_app *app, char *error,
                          size_t error_capacity) {
  if (app == NULL || app->machine == NULL || app->prg == NULL) {
    return set_error(error, error_capacity, "player session is not initialized");
  }
  if (app->audio_stream != NULL && !SDL_ClearAudioStream(app->audio_stream)) {
    return set_error(error, error_capacity, "queued audio could not be cleared: %s",
                     SDL_GetError());
  }
  app->held_input = (a64_input_state){0};
  app->keyboard_joystick = 0U;
  app->gamepad_joystick = 0U;
  app->input_dirty = false;
  app->run_release_cycle = 0U;
  if (!boot_and_load(app, error, error_capacity)) {
    return false;
  }
  return true;
}

static bool change_bit(uint8_t *value, uint8_t bit, bool down) {
  const uint8_t before = *value;
  if (down) {
    *value = (uint8_t)(*value | bit);
  } else {
    *value = (uint8_t)(*value & (uint8_t)~bit);
  }
  return *value != before;
}

static void combine_joystick(a64_sdl3_app *app) {
  const uint8_t combined = (uint8_t)(app->keyboard_joystick |
                                     app->gamepad_joystick);
  if (app->held_input.joystick_port2 != combined) {
    app->held_input.joystick_port2 = combined;
    app->input_dirty = true;
  }
}

static void open_gamepad(a64_sdl3_app *app, SDL_JoystickID id) {
  if (app->gamepad == NULL) {
    app->gamepad = SDL_OpenGamepad(id);
    if (app->gamepad != NULL) {
      app->gamepad_id = id;
    }
  }
}

static void remove_gamepad(a64_sdl3_app *app, SDL_JoystickID id) {
  SDL_JoystickID *devices;
  int count = 0;
  int i;
  if (app->gamepad == NULL || app->gamepad_id != id) {
    return;
  }
  SDL_CloseGamepad(app->gamepad);
  app->gamepad = NULL;
  app->gamepad_id = 0U;
  app->gamepad_joystick = 0U;
  combine_joystick(app);
  devices = SDL_GetGamepads(&count);
  for (i = 0; devices != NULL && i < count && app->gamepad == NULL; ++i) {
    if (devices[i] != id) {
      open_gamepad(app, devices[i]);
    }
  }
  SDL_free(devices);
}

static void update_gamepad_button(a64_sdl3_app *app,
                                  const SDL_GamepadButtonEvent *button) {
  uint8_t bit;
  if (!app->running || !app->gamepad_focused || app->gamepad == NULL ||
      button->which != app->gamepad_id) {
    return;
  }
  switch (button->button) {
  case SDL_GAMEPAD_BUTTON_DPAD_UP:
    bit = UINT8_C(0x01);
    break;
  case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
    bit = UINT8_C(0x02);
    break;
  case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    bit = UINT8_C(0x04);
    break;
  case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
    bit = UINT8_C(0x08);
    break;
  case SDL_GAMEPAD_BUTTON_SOUTH:
    bit = UINT8_C(0x10);
    break;
  default:
    return;
  }
  if (change_bit(&app->gamepad_joystick, bit,
                 button->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)) {
    combine_joystick(app);
  }
}

static void update_key(a64_sdl3_app *app, SDL_Scancode scancode, bool down) {
  a64_input_state next = app->held_input;
  bool changed = false;
  next.joystick_port2 = app->keyboard_joystick;
  switch (scancode) {
  case SDL_SCANCODE_UP:
    changed = change_bit(&next.joystick_port2, UINT8_C(0x01), down);
    break;
  case SDL_SCANCODE_DOWN:
    changed = change_bit(&next.joystick_port2, UINT8_C(0x02), down);
    break;
  case SDL_SCANCODE_LEFT:
    changed = change_bit(&next.joystick_port2, UINT8_C(0x04), down);
    break;
  case SDL_SCANCODE_RIGHT:
    changed = change_bit(&next.joystick_port2, UINT8_C(0x08), down);
    break;
  case SDL_SCANCODE_LCTRL:
    changed = change_bit(&next.joystick_port2, UINT8_C(0x10), down);
    break;
  case SDL_SCANCODE_RETURN:
    changed = change_bit(&next.keyboard_rows[0], UINT8_C(0x02), down);
    break;
  case SDL_SCANCODE_SPACE:
    changed = change_bit(&next.keyboard_rows[7], UINT8_C(0x10), down);
    break;
  case SDL_SCANCODE_W:
    changed = change_bit(&next.keyboard_rows[1], UINT8_C(0x02), down);
    break;
  case SDL_SCANCODE_A:
    changed = change_bit(&next.keyboard_rows[1], UINT8_C(0x04), down);
    break;
  case SDL_SCANCODE_S:
    changed = change_bit(&next.keyboard_rows[1], UINT8_C(0x20), down);
    break;
  case SDL_SCANCODE_D:
    changed = change_bit(&next.keyboard_rows[2], UINT8_C(0x04), down);
    break;
  default:
    break;
  }
  if (changed) {
    app->keyboard_joystick = next.joystick_port2;
    next.joystick_port2 = (uint8_t)(app->keyboard_joystick |
                                    app->gamepad_joystick);
    if (memcmp(&app->held_input, &next, sizeof(next)) != 0) {
      app->held_input = next;
      app->input_dirty = true;
    }
  }
}

static void release_all_input(a64_sdl3_app *app) {
  const a64_input_state neutral = {0};
  app->keyboard_joystick = 0U;
  app->gamepad_joystick = 0U;
  if (memcmp(&app->held_input, &neutral, sizeof(neutral)) != 0) {
    app->held_input = neutral;
    app->input_dirty = true;
  }
}

bool a64_sdl3_app_poll_events(a64_sdl3_app *app, char *error,
                              size_t error_capacity) {
  SDL_Event event;
  if (app == NULL || app->window == NULL) {
    return set_error(error, error_capacity, "SDL player is not initialized");
  }
  while (SDL_PollEvent(&event)) {
    switch (event.type) {
    case SDL_EVENT_QUIT:
      release_all_input(app);
      app->running = false;
      break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      if (event.window.windowID == 0U || event.window.windowID == app->window_id) {
        release_all_input(app);
        app->running = false;
      }
      break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
      if (event.window.windowID == 0U || event.window.windowID == app->window_id) {
        app->gamepad_focused = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
        if (!app->gamepad_focused) {
          release_all_input(app);
        }
      }
      break;
    case SDL_EVENT_GAMEPAD_ADDED:
      if (app->running) {
        open_gamepad(app, event.gdevice.which);
      }
      break;
    case SDL_EVENT_GAMEPAD_REMOVED:
      remove_gamepad(app, event.gdevice.which);
      break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
      update_gamepad_button(app, &event.gbutton);
      break;
    case SDL_EVENT_KEY_DOWN:
      if (event.key.windowID != 0U && event.key.windowID != app->window_id) {
        break;
      }
      if (event.key.repeat) {
        break;
      }
      if (event.key.scancode == SDL_SCANCODE_ESCAPE) {
        release_all_input(app);
        app->running = false;
      } else if (event.key.scancode == SDL_SCANCODE_F5) {
        if (!a64_sdl3_app_restart(app, error, error_capacity)) {
          return false;
        }
      } else {
        update_key(app, event.key.scancode, true);
      }
      break;
    case SDL_EVENT_KEY_UP:
      if (event.key.windowID == 0U || event.key.windowID == app->window_id) {
        update_key(app, event.key.scancode, false);
      }
      break;
    default:
      break;
    }
  }
  return true;
}

static bool schedule_host_input(a64_sdl3_app *app, char *error,
                                size_t error_capacity) {
  const uint64_t guest_cycle = a64_machine_guest_cycles(app->machine);
  if (guest_cycle < app->run_release_cycle || !app->input_dirty) {
    return true;
  }
  if (guest_cycle == UINT64_MAX ||
      a64_machine_schedule_input(app->machine, guest_cycle + 1U,
                                 &app->held_input) != A64_OK) {
    return set_error(error, error_capacity,
                     "host input could not be scheduled on the guest keyboard");
  }
  app->input_dirty = false;
  return true;
}

static uint64_t hash_bytes(uint64_t hash, const uint8_t *bytes, size_t count) {
  size_t index;
  for (index = 0U; index < count; ++index) {
    hash ^= bytes[index];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static bool render_frame(a64_sdl3_app *app, char *error,
                         size_t error_capacity) {
  SDL_FRect destination = {0.0F, 0.0F, (float)A64_SDL3_WINDOW_WIDTH,
                           (float)A64_SDL3_WINDOW_HEIGHT};
  if (!SDL_UpdateTexture(app->texture, NULL, app->frame_rgb24,
                         (int)(A64_FRAME_WIDTH * 3U)) ||
      !SDL_SetRenderDrawColor(app->renderer, 0U, 0U, 0U, SDL_ALPHA_OPAQUE) ||
      !SDL_RenderClear(app->renderer) ||
      !SDL_RenderTexture(app->renderer, app->texture, NULL, &destination)) {
    return set_error(error, error_capacity, "SDL frame rendering failed: %s",
                     SDL_GetError());
  }
  if (app->capture_rendered_pixels) {
    SDL_Surface *surface = SDL_RenderReadPixels(app->renderer, NULL);
    if (surface == NULL) {
      return set_error(error, error_capacity,
                       "SDL rendered pixels could not be read: %s",
                       SDL_GetError());
    }
    {
      const size_t bytes_per_pixel = (size_t)SDL_BYTESPERPIXEL(surface->format);
      const size_t row_bytes = (size_t)surface->w * bytes_per_pixel;
      const uint8_t *pixels = surface->pixels;
      uint64_t hash = UINT64_C(1469598103934665603);
      size_t captured_bytes;
      uint8_t *captured;
      int row;
      if (bytes_per_pixel == 0U || pixels == NULL || surface->pitch < 0 ||
          (size_t)surface->pitch < row_bytes) {
        SDL_DestroySurface(surface);
        return set_error(error, error_capacity,
                         "SDL returned an invalid rendered pixel surface");
      }
      if ((size_t)surface->h > SIZE_MAX / row_bytes) {
        SDL_DestroySurface(surface);
        return set_error(error, error_capacity,
                         "SDL rendered pixel surface is too large");
      }
      captured_bytes = row_bytes * (size_t)surface->h;
      if (captured_bytes > app->rendered_pixels_capacity) {
        captured = realloc(app->rendered_pixels, captured_bytes);
        if (captured == NULL) {
          SDL_DestroySurface(surface);
          return set_error(error, error_capacity,
                           "SDL rendered pixel capture could not be allocated");
        }
        app->rendered_pixels = captured;
        app->rendered_pixels_capacity = captured_bytes;
      }
      for (row = 0; row < surface->h; ++row) {
        hash = hash_bytes(hash, pixels + (size_t)row * (size_t)surface->pitch,
                          row_bytes);
        memcpy(app->rendered_pixels + (size_t)row * row_bytes,
               pixels + (size_t)row * (size_t)surface->pitch, row_bytes);
      }
      app->rendered_pixel_hash = hash;
      app->rendered_pixels_row_bytes = row_bytes;
      app->rendered_pixels_bytes_per_pixel = bytes_per_pixel;
      app->rendered_pixels_width = surface->w;
      app->rendered_pixels_height = surface->h;
    }
    SDL_DestroySurface(surface);
  }
  SDL_RenderPresent(app->renderer);
  return true;
}

static bool queue_audio(a64_sdl3_app *app, const int16_t *samples,
                        size_t sample_count, char *error,
                        size_t error_capacity) {
  size_t bytes = sample_count * sizeof(samples[0]);
  int queued_bytes;
  int new_queued_bytes;
  if (sample_count == 0U) {
    return true;
  }
  if (bytes > A64_SDL3_AUDIO_QUEUE_LIMIT_BYTES || bytes > (size_t)INT_MAX) {
    return set_error(error, error_capacity,
                     "one PAL audio block exceeds the bounded SDL queue");
  }
  queued_bytes = SDL_GetAudioStreamQueued(app->audio_stream);
  if (queued_bytes < 0) {
    return set_error(error, error_capacity, "SDL audio queue could not be read: %s",
                     SDL_GetError());
  }
  if ((size_t)queued_bytes > A64_SDL3_AUDIO_QUEUE_LIMIT_BYTES - bytes) {
    if (!SDL_ClearAudioStream(app->audio_stream)) {
      return set_error(error, error_capacity,
                       "SDL audio queue could not be bounded: %s",
                       SDL_GetError());
    }
  }
  if (!SDL_PutAudioStreamData(app->audio_stream, samples, (int)bytes)) {
    return set_error(error, error_capacity, "SDL PCM could not be queued: %s",
                     SDL_GetError());
  }
  new_queued_bytes = SDL_GetAudioStreamQueued(app->audio_stream);
  if (new_queued_bytes < 0 ||
      (size_t)new_queued_bytes > A64_SDL3_AUDIO_QUEUE_LIMIT_BYTES) {
    return set_error(error, error_capacity,
                     "SDL audio queue exceeded its %zu-byte limit",
                     A64_SDL3_AUDIO_QUEUE_LIMIT_BYTES);
  }
  if ((size_t)new_queued_bytes > app->max_queued_audio_bytes) {
    app->max_queued_audio_bytes = (size_t)new_queued_bytes;
  }
  app->audio_samples_produced += sample_count;
  return true;
}

/* guest_cycles must not cross a frame boundary: the machine's frame buffer is
 * complete only until the first cycle of the next frame. */
static bool advance_within_frame(a64_sdl3_app *app, uint64_t guest_cycles,
                                 char *error, size_t error_capacity) {
  int16_t audio[A64_SDL3_MAX_FRAME_AUDIO_SAMPLES];
  a64_advance_result result = {0U, 0U, 0U};
  a64_status status;
  bool frozen;
  /* The halting frame is still presented; later frames keep it and are silent. */
  frozen = app->halt_frame_presented;
  status = a64_machine_advance_av(app->machine, guest_cycles, audio,
                                  sizeof(audio) / sizeof(audio[0]), &result);
  if (status != A64_OK || result.elapsed_guest_cycles != guest_cycles ||
      result.audio_samples_produced > sizeof(audio) / sizeof(audio[0])) {
    return set_error(error, error_capacity,
                     "machine AV advance failed with status %d", (int)status);
  }
  report_halt(app);
  if (frozen) {
    memset(audio, 0, result.audio_samples_produced * sizeof(audio[0]));
  }
  if (!queue_audio(app, audio, result.audio_samples_produced, error,
                   error_capacity)) {
    return false;
  }
  if (result.frame_valid != 0U) {
    if (!frozen) {
      if (a64_machine_copy_frame_rgb24(app->machine, app->frame_rgb24,
                                       sizeof(app->frame_rgb24),
                                       (size_t)A64_FRAME_WIDTH * (size_t)3U) !=
          A64_OK) {
        return set_error(error, error_capacity,
                         "machine RGB24 frame could not be copied");
      }
      app->halt_frame_presented = app->halt_reported;
    }
    if (!render_frame(app, error, error_capacity)) {
      return false;
    }
    ++app->frames_rendered;
  }
  return true;
}

bool a64_sdl3_app_advance(a64_sdl3_app *app, uint64_t guest_cycles,
                          char *error, size_t error_capacity) {
  if (app == NULL || app->machine == NULL || app->audio_stream == NULL ||
      app->renderer == NULL || app->texture == NULL || guest_cycles == 0U ||
      guest_cycles > (uint64_t)A64_PAL_CYCLES_PER_FRAME) {
    return set_error(error, error_capacity, "invalid bounded PAL frame request");
  }
  if (!schedule_host_input(app, error, error_capacity)) {
    return false;
  }
  while (guest_cycles > 0U) {
    const uint64_t to_boundary =
        (uint64_t)A64_PAL_CYCLES_PER_FRAME -
        a64_machine_guest_cycles(app->machine) %
            (uint64_t)A64_PAL_CYCLES_PER_FRAME;
    const uint64_t step =
        guest_cycles < to_boundary ? guest_cycles : to_boundary;
    if (!advance_within_frame(app, step, error, error_capacity)) {
      return false;
    }
    guest_cycles -= step;
  }
  return true;
}

bool a64_sdl3_app_process_frame(a64_sdl3_app *app, char *error,
                                size_t error_capacity) {
  if (!a64_sdl3_app_poll_events(app, error, error_capacity)) {
    return false;
  }
  if (!app->running) {
    return true;
  }
  return a64_sdl3_app_advance(app, (uint64_t)A64_PAL_CYCLES_PER_FRAME, error,
                              error_capacity);
}

uint64_t a64_sdl3_app_rendered_rect_hash(const a64_sdl3_app *app, int x,
                                         int y, int width, int height) {
  uint64_t hash = UINT64_C(1469598103934665603);
  const size_t bytes_per_pixel =
      app == NULL ? 0U : app->rendered_pixels_bytes_per_pixel;
  size_t row_bytes;
  int row;
  if (app == NULL || app->rendered_pixels == NULL || x < 0 || y < 0 ||
      width <= 0 || height <= 0 || x > app->rendered_pixels_width - width ||
      y > app->rendered_pixels_height - height || bytes_per_pixel == 0U) {
    return 0U;
  }
  row_bytes = (size_t)width * bytes_per_pixel;
  for (row = 0; row < height; ++row) {
    const uint8_t *pixels =
        app->rendered_pixels + (size_t)(y + row) *
                                   app->rendered_pixels_row_bytes +
        (size_t)x * bytes_per_pixel;
    hash = hash_bytes(hash, pixels, row_bytes);
  }
  return hash;
}
