# Play Beacon on PAL C64GS

Beacon is an original MIT-licensed game. The supported cartridge layout is
a version 1.0 C64 CRT with a single normal type 0, 8 KiB ROM CHIP in bank 0 at
`$8000`. The KERNAL starts from its reset vector and dispatches through the
cartridge's cold vector. See the [VICE CRT specification](https://vice-emu.sourceforge.io/vice_17.html#SEC446).

The decoder accepts eight layouts: Magic Desk (hardware type 19), the 8 KiB
layout, the plain 16 KiB normal layout, Ultimax, Ocean type 1 (hardware type 5),
C64 Game System System 3 (hardware type 15), Dinamic (hardware type 17) and
Zaxxon (hardware type 18). The 8 KiB
layout has EXROM low and GAME high. The plain 16 KiB normal layout has EXROM
low and GAME low and arrives in two encodings:
two 8 KiB ROM CHIP packets in bank 0 at `$8000` and `$A000`, or
one 16384-byte ROM CHIP at `$8000` whose 16384 bytes are split into ROML and
ROMH, the form the retail corpus uses.
Under the 16 KiB layout, ROMH at `$A000` replaces BASIC across `$A000-$BFFF`
when HIRAM is set, and LORAM and CHAREN do not matter; EXROM and GAME select
the layout at decode time. Ultimax has EXROM high and GAME low: two 8 KiB ROM
CHIP packets at `$8000` and `$E000`, the reset vector read from ROMH `$1FFC`,
and `$A000-$BFFF` reads open bus. Magic Desk (hardware type 19) carries 2 to 64
ordered banks; the selected bank answers at `$8000-$9FFF` and `$A000-$BFFF`
stays BASIC. A write to `$DE00` selects the bank, `$DE00-$DFFF` reads return
`$FF`, and reset selects bank 0. The 8 KiB Beacon route is unchanged.

Dinamic (hardware type 17) carries exactly 16 contiguous 8 KiB banks at
`$8000`; a read of `$DE00-$DE0F` selects the bank by the address low nibble,
the value is irrelevant, a write does not latch, and the guest still reads the
I/O open-bus value. The selected bank answers at `$8000` in 8K config. Zaxxon
(hardware type 18) carries one 4 KiB ROML at `$8000` bank 0 plus two 8 KiB ROMH
banks at `$A000`; the 4 KiB ROML is mirrored at `$8000-$9FFF`, a read of
`$8000-$8FFF` selects ROMH bank 0 and a read of `$9000-$9FFF` selects bank 1 by
address bit 12. The 8 KiB-ROML variant is refused.

The remaining limits are named as counts only. The decoder refuses
other CRT versions, malformed shapes,
the three 8 KiB images that also carry GAME low,
the single 8 KiB Ultimax-pair image, and the 16 KiB image rejected on its
ROML vector or autostart signature. Other bank-switched hardware types remain
refused. Those groups stay unresolved until a later compatibility milestone.

Ocean type 1 (hardware type 5) accepts 4, 8 or 16 contiguous 8 KiB banks and
C64 Game System System 3 (hardware type 15) accepts exactly 64 contiguous 8 KiB
banks; each selected bank answers at `$8000-$9FFF`, Ocean mirrors it at
`$A000-$BFFF`, and a write to `$DE00-$DEFF` selects the bank by value for Ocean
and by address for GS3. The three Ocean and one GS3 corpus cartridges, together
with the 2 Dinamic and 1 Zaxxon corpus cartridges, are
non-refused (never admitted; rung admitted stays 0), though one Ocean cartridge
halts on an undocumented CPU opcode the machine does not implement, so none is
claimed playable. The VIC read path does not serve cartridge ROM, so a corpus
game that uses cartridge ROM as VIC memory is not claimed playable; the authored
fixtures use RAM.

## Cartridge sweep

The private 36-cartridge sweep was re-run at 300 frames on the core built at
revision ebc7a49f79efdddbe2abc13da5829c1a99857834. It reports counts only: no
title, byte or owner path is recorded here.

```text
cartridges: 36
rung refused: 5
rung admitted: 0
rung video: 1
rung non-uniform: 18
rung audio: 6
rung input: 6
```

| layout | first fault | count |
|--------|-------------|-------|
| dinamic | none | 2 |
| magic-desk | none | 3 |
| ocean | none | 2 |
| refused-chip | refused: Ultimax ROM CHIP packet must load at $8000 | 1 |
| gs3 | none | 1 |
| ultimax | none | 1 |
| ocean | halted $FF@$A408 | 1 |
| zaxxon | none | 1 |
| roml-8k | none | 9 |
| roml-romh-16k | none | 11 |
| refused-chip | refused: 16 KiB mode requires exactly two ROM CHIP packets | 3 |
| roml-romh-16k | refused: machine rejected ROML vector or autostart signature | 1 |

## Check Beacon with authored firmware

From a committed, clean checkout, run:

```sh
tools/check-beacon.sh
```

The host needs Git, curl and Docker with a local Unix-socket engine. The
command builds Beacon and the Linux x86_64 core in Docker, checks the core ABI
and runs the isolated ES-DE to RetroArch smoke test with project-authored
firmware. It fetches the pinned open inputs and packages over the network,
while the tests run offline. A pass is development evidence only.
Stock-firmware and physical-controller qualification remain pending.

## Build and verify

To build only the CRT, use Python 3 and cc65 (`ca65` and `ld65`).

```sh
python3 games/beacon/build.py /path/to/test/beacon.crt
```

For Linux x86_64 staging, set `A64_LIBRETRO_IMAGE` to the ID of a builder
image as described in the
[libretro build guide](retroarch-play.md#build-and-stage).
`tools/check-libretro.sh --stage` builds from the committed source, checks
the staged ELF with authored boot firmware and repeats the Relay and Snake
ABI checks. The candidate contains `beacon.crt` and its license. Run
`tools/check-libretro.sh --verify-candidate "$candidate_dir"` before use.

For a Mac with matching RetroArch architecture, build a native host module
and ABI harness. The Linux candidate remains the Deck artifact.

```sh
build_dir=/path/to/build
cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DA64_BUILD_LIBRETRO=ON
cmake --build "$build_dir" --target admiral64_libretro libretro_abi_test
```

## Run the local qualification command

Place the owner-supplied `390852-01.u4` and `901225-01.u5` in
`.local/firmware/c64gs/`. Pass the manifest-named directory printed by the
staging command.

```sh
tools/check-c64gs.sh --stock "$candidate_dir"
```

This verifies the candidate and firmware identities, builds the ABI harness
from the candidate's source revision, and runs it against the existing Linux
x86_64 core. It then launches Beacon from the **Commodore 64 Games System**
entry in ES-DE 3.5.0, using RetroArch 1.18.0 on a private X display. The
script drives the isolated RetroPad bindings and checks title, fire,
movement and release, win, reset, and clean quit and relaunch. It also
checks RetroArch's win cue on a virtual audio output. Physical Xbox input,
speaker playback and Steam Deck Gaming Mode remain part of the later host check.

Docker prepares the frontend image using public inputs. The actual test
runs offline and keeps playlists, saves, logs and mappings inside the
disposable container. Use `--authored` in place of `--stock` to exercise
the same candidate and frontend sequence with project-authored firmware.

## Run the stock ABI check directly

In a private test directory, put the owner-supplied system ROM
`390852-01.u4` and character ROM `901225-01.u5` in the profile's
`system/c64gs/` directory. Check their lengths and reference identities
before stock qualification.

```sh
tools/check-libretro.sh --verify-firmware "$play_dir/system"
"$build_dir/libretro_abi_test" cartridge "$core" "$play_dir/system" "$play_dir/beacon.crt"
```

Use the harness and core built for the same host architecture. On macOS
the native core is `admiral64_libretro.dylib`. On Linux use the staged
`admiral64_libretro.so` with a Linux x86_64 harness. The ABI check exercises
the supplied core directly. The firmware remains in the private profile.

## Launch through ES-DE

Use a new `play_dir` visible to both frontends. Put the verified CRT at
`play_dir/ROMs/c64gs/Beacon.crt` and keep the host-compatible core and
firmware in the same profile. Set RetroArch's
`system_directory` to `play_dir/system` in a dedicated `retroarch.cfg`.
Apply the save, log and playlist paths from the
[direct test setup](retroarch-play.md#run-a-scoped-direct-test) before launch.
On macOS, check the verbose log for the configured profile paths.

1. Create a launcher `play-es-de.sh` in the profile, mark it executable,
   and substitute the installed binary and host-compatible core file.
   Keep the CRT as the final argument supplied by ES-DE.

   ```sh
   #!/bin/sh
   set -eu
   profile=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
   exec /absolute/path/to/retroarch --config "$profile/retroarch.cfg" \
     --verbose -L "$profile/admiral64_libretro.dylib" "$1" \
     >"$profile/logs/retroarch.log" 2>&1
   ```

2. Put the following system in
   `play_dir/ES-DE/custom_systems/es_systems.xml`. Substitute the absolute
   profile directory in both paths and XML-escape any special characters.
   Launch ES-DE with `--home "$play_dir"`.
   [ES-DE custom system documentation](https://gitlab.com/es-de/emulationstation-de/-/blob/master/INSTALL.md#es_systemsxml)

   ```xml
   <systemList>
     <system>
       <name>c64gs</name>
       <fullname>Commodore 64 Games System</fullname>
       <path>/path/to/test/ROMs/c64gs</path>
       <extension>.crt .CRT</extension>
       <command>"/path/to/test/play-es-de.sh" %ROM%</command>
       <platform>c64</platform>
       <theme>c64</theme>
     </system>
   </systemList>
   ```

3. Select Beacon in ES-DE using the controller. In cartridges, RetroPad
   player 1 controls guest port 2 and player 2 controls guest port 1. A pad
   that is absent or set to none reads neutral, and cartridges ignore the
   keyboard. Beacon uses guest port 2 only. Press south B (Xbox A) to start.
   Use the D-pad to reach the beacon. Observe a stable position after releasing a direction, the
   on-screen win and its audible cue. Use RetroArch's Quick Menu to reset
   and confirm the title returns. Quit to ES-DE and select the cartridge
   again to observe a fresh boot. Use the controller throughout.

Record the frontend versions, OS and architecture, SHA-256 digests of
the core and CRT, verified ROM identities, and observations for each step.
Quit the isolated frontend instances and remove the test profile after
retaining the evidence needed for the host receipt.
