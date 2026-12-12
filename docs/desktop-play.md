# Play open homebrew on the desktop

The standalone player runs a supported [BASIC SYS PRG](open-firmware-play.md)
on the PAL machine. It uses installed SDL3 for video, audio and keyboard
input. The documented desktop setup uses Apple Silicon and SDL 3.2 or newer.

## Build and launch

With CMake, a C17 compiler and SDL3 available to CMake, build the player:

```sh
cmake -S . -B build-desktop -DA64_BUILD_SDL3=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-desktop --target admiral64-play
```

Acquire the pinned Open ROMs and independently published Snake into a new
directory, then launch:

```sh
mkdir -p .local
tools/check-open-inputs.sh --stage .local/desktop-inputs
build-desktop/admiral64-play --firmware-dir .local/desktop-inputs \
  .local/desktop-inputs/snake.prg
```

The acquisition command verifies the expected sizes and hashes and
requires a new destination. If you already have the files, point the
player at their directory. It expects `basic_generic.rom`,
`kernal_generic.rom`, and `chargen_openroms.rom` as separate firmware
roles. It boots BASIC, stages the program, and types `RUN` using the
guest keyboard. See the [firmware and game pins](open-firmware-play.md).

## Controls

| Desktop control | C64 or player action |
|---|---|
| Arrow keys | Guest joystick port 2 directions |
| Left Control | Guest joystick port 2 fire |
| Gamepad D-pad | Guest joystick port 2 directions |
| Gamepad south face button | Guest joystick port 2 fire |
| Return, Space, WASD | Corresponding guest keyboard keys |
| F5 | Restart the loaded program from a fresh boot |
| Escape | Exit |

In Snake, press Space to select keyboard play or use joystick fire to
select joystick play. The player uses one SDL-mapped gamepad at a time.
You can plug it in before launch or during play. The keyboard and gamepad
can both drive port 2. Unplugging the active pad releases its input while
preserving any keys you still hold. Focus loss and F5 clear held controls.
Use a fresh gamepad press after returning to the window or restarting.

The player presents 384 × 272 RGB24 frames at PAL cadence and queues mono
PCM at 48 kHz.

## Reproduce the playback checks

```sh
tools/check-open-inputs.sh --desktop
```

The check uses SDL dummy video and audio drivers, a virtual SDL gamepad,
and the compiled, MIT-licensed Trail Quest fixture. It needs a compatible
`cl65` and the pinned open inputs. It drives the same frontend event loop
through both keyboard and gamepad play, checks game visuals and lifecycle,
and removes its temporary build and inputs on exit.
A successful run establishes the exercised SDL integration on the test
host. Physical display, audio and Steam Deck observations have their own
acceptance routes.
