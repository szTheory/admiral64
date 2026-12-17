# Play a PAL PRG in RetroArch

For Beacon, see [C64GS cartridge play](c64gs-play.md).

This core runs the bounded BASIC `SYS` PRG format using the separate BASIC,
KERNAL and character firmware roles described in the [open firmware
guide](open-firmware-play.md). The qualification inputs are the project-authored
Relay and the pinned, independently published Snake. The Linux x86_64 ABI gate
exercises startup, input, frame/audio callbacks, rejected loads, reset and
unload/reload. Steam Deck and Flatpak compatibility require a run with the
actual frontend and exact core bytes.

## Build and stage

With CMake 3.20 or newer and a C17 compiler on Linux x86_64, build the core
without fetching inputs:

```sh
cmake -S . -B build-libretro -DCMAKE_BUILD_TYPE=Release -DA64_BUILD_LIBRETRO=ON
cmake --build build-libretro --target admiral64_libretro
```

For a qualification candidate, set `A64_LIBRETRO_IMAGE` to the ID of a
locally installed Linux amd64 Docker image with a C17 compiler, CMake,
binutils, Python 3 and cc65. `tools/libretro-builder/Dockerfile` provides it.
The staging script fetches and verifies the open inputs on the host. In a
network-disabled container it builds a clean committed source snapshot and
the Beacon CRT, inspects the ELF and runs the synthetic frontend against the
exact copied core. The final line is the candidate directory.

```sh
export A64_LIBRETRO_IMAGE="$(docker build --quiet --platform linux/amd64 tools/libretro-builder)"
tools/check-libretro.sh --stage
tools/check-libretro.sh --verify-candidate "$candidate_dir"
```

Set `candidate_dir` to the path printed by staging before running the second
command. The directory is under `.local/retroarch-candidates/`, keyed by the
manifest SHA-256. It contains the ELF, a manifest, build receipt, libretro header
notice, generated Relay PRG and Beacon CRT. `BUILD.txt` identifies ELF dependencies and
required libc symbol versions. The installed frontend process must provide
these symbols and an x86_64 Linux loader. For a Flatpak build, check its
installed runtime as well as SteamOS.

## Run a scoped direct test

Use the existing RetroArch installation. On the Deck, create a new
app-readable test directory and point `play_dir` to its absolute path. For
Flatpak, choose a directory already accessible to
`org.libretro.RetroArch`. Keep this run's content, settings and logs there.

1. Copy the candidate files to the top of `play_dir`. From that directory run
   `sha256sum -c SHA256SUMS` and compare
   `sha256sum < admiral64_libretro.so` with `CORE-SHA256`.
2. Acquire pinned inputs separately with
   `tools/check-open-inputs.sh --stage "$input_dir"`, where `input_dir` is a
   new directory path on the build host. Copy the three verified firmware
   files into `play_dir/system` and `snake.prg` into `play_dir`. Verify every
   copied input against the digests in `BUILD.txt`.
3. Create `play_dir/data`, `play_dir/logs`, and `play_dir/playlists`. Save this configuration as
   `play_dir/retroarch.cfg`, substituting the absolute test path for
   `/path/to/test`:

   ```ini
   system_directory = "/path/to/test/system"
   savefile_directory = "/path/to/test/data"
   savestate_directory = "/path/to/test/data"
   log_dir = "/path/to/test/logs"
   playlist_directory = "/path/to/test/playlists"
   content_history_path = "/path/to/test/playlists/content_history.lpl"
   content_favorites_path = "/path/to/test/playlists/content_favorites.lpl"
   content_image_history_path = "/path/to/test/playlists/content_image_history.lpl"
   content_music_history_path = "/path/to/test/playlists/content_music_history.lpl"
   content_video_history_path = "/path/to/test/playlists/content_video_history.lpl"
   history_list_enable = "false"
   core_options_path = "/path/to/test/data/retroarch-core-options.cfg"
   auto_overrides_enable = "false"
   auto_remaps_enable = "false"
   config_save_on_exit = "false"
   ```

4. Launch with the explicit core and Relay path. Use the line for the installed
   frontend. For Snake, substitute `snake.prg` for `relay.prg`.

   ```sh
   retroarch --config "$play_dir/retroarch.cfg" --verbose \
     -L "$play_dir/admiral64_libretro.so" "$play_dir/relay.prg" \
     >"$play_dir/logs/relay.log" 2>&1

   flatpak run org.libretro.RetroArch --config "$play_dir/retroarch.cfg" --verbose \
     -L "$play_dir/admiral64_libretro.so" "$play_dir/relay.prg" \
     >"$play_dir/logs/relay.log" 2>&1
   ```

   [RetroArch command-line reference](https://docs.libretro.com/guides/cli-intro/)

The firmware names are `basic_generic.rom`, `kernal_generic.rom`, and
`chargen_openroms.rom`. If content fails to load, check the log for a missing
system directory, named firmware role, XRGB8888 negotiation or media
diagnostic. Check the filenames, digests, application permissions and PRG
format before retrying. A frontend loader error can also indicate an
architecture or runtime dependency mismatch.

## Controls and observations

The reported output is PAL 384 × 272 XRGB8888 at 985,248 / 19,656 frames per
second and 48 kHz stereo S16. The core duplicates the machine's mono samples
into both channels. Run at normal speed and note the frontend audio and
display synchronization settings with any observed stutter or underruns.

Digital directions map directly and RetroPad B is fire. For PRG media the core
polls Return, Space and WASD from the frontend keyboard, and RetroPad port 1
maps to C64 joystick port 1 and RetroPad port 2 to C64 joystick port 2.

In cartridges the pads cross over: RetroPad player 1 controls guest port 2 and
player 2 controls guest port 1. A pad that is absent or set to none reads
neutral, and cartridges ignore the keyboard. Assign the physical
controller to the desired RetroArch port for each run. Keep the keyboard
available to the frontend.

- **Relay**. Press Return from the waiting screen, move left and right, then
  release. Test each controller port separately and verify the WIN cue.
- **Snake**. Choose keyboard play with Space and steer with WASD. For joystick
  play, select with port 2 fire and steer with its directions.
- **Reset and relaunch**. Reset Relay from its active play state in the Quick
  Menu and start again. Quit the test instance and relaunch the same explicit
  command. Confirm the title and controls work again.

Record the frontend version and distribution, SteamOS and runtime versions,
the verified loaded digest, and the actual video, audio, pacing and control
observations. To roll back, quit the test instance and remove its test
directory after retaining the required evidence. The commands select a
test-specific configuration and require no system or Flatpak permission changes.
