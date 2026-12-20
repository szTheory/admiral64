# Open firmware and PRG play

This guide describes the qualified native route from a cold firmware boot to
a guest program that visibly responds to keyboard and joystick input. It
covers the bounded BASIC `SYS` PRG path. It does not claim general C64 game or
cartridge compatibility.

## Reproduce the route

The offline authored-game suite needs CMake 3.25 or newer, a C17 compiler,
Git, and CTest. It needs no downloaded firmware or game files. The external
`--play` route also needs the cc65 `cl65` compiler so it can build Trail Quest
from the checked-in C source:

```sh
tools/check-pal.sh
tools/check-pal.sh -R '^native_prg_(refusal|game)$'
```

The pinned, external boot and game checks use bounded HTTPS downloads in a
temporary directory and remove that directory when they finish:

```sh
tools/check-open-inputs.sh --boot
tools/check-open-inputs.sh --play
```

`--play` verifies the three firmware roles and the publisher's 4,512-byte
Snake PRG, then compiles the authored Trail Quest source. It records and checks
the generated PRG's size and SHA-256. It runs exactly the
`open_firmware_ready`, `open_firmware_typing`, and `open_firmware_play` CTests.
The play test starts Snake by typing `RUN` into BASIC, selects keyboard play
with SPACE or joystick play with port 2 fire, and compares each directed path
to a neutral run at the same guest-cycle checkpoint. Both directed runs move
the visible head from `(20,13)` to `(20,12)`; the aligned neutral run moves it
right to `(21,13)`. It then boots Trail Quest from its generated PRG, types
`RUN` through the guest keyboard matrix, checks the rendered title, starts
play with port 2 fire, and compares one Right press and release against a
cycle-aligned neutral run. A second Right press reaches the visible goal.
Trail Quest replays at full-frame and quarter-frame partitions with identical
screen, frame, and guest-cycle observations.

Run the remaining native, timing, SDK, and public-tree checks with:

```sh
tools/check-timing-mutant.sh
tools/check-cpu-mutant.sh
tools/check-libfuturo.sh --fingerprint-control
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD
tools/check-pal.sh --public-checkout
```

The timing check requires a deliberate one-cycle BA mutation to fail its
named witness. `tools/check-pal.sh` also compares minimized NMOS BNE register
and bus observations for taken page crossings in both directions, a same-page
branch, and an untaken branch. The vectors are attributed to the pinned
SingleStepTests/65x02 commit in `tests/fixtures/NOTICE-65X02.md`. The
libfuturo check builds an installed consumer and verifies
that the package fingerprint follows the source and remains stable after
relocation. `--public-checkout` clones the local committed source into a clean
checkout, checks that private paths are absent, then runs the native suite
there. These checks do not push a branch or run a hosted workflow.

## CPU coverage and halts

The core runs all 151 documented 6510 instructions. Each of the other 105
opcodes stops the machine. `a64_machine_cpu_halt` then reports the opcode, its
address and the guest cycle of its fetch, until a reset. This adds no game
compatibility claim.

In the libretro core, a halt during play shows one notice, logs one line, keeps
the halting frame and goes silent. Reset, reload and quit work as usual. The
libfuturo adapter sets the stop reason `LF_STOP_CORE_HALTED`, and the desktop
front end logs one line, keeps the picture and goes silent.

| Test | What it checks |
|---|---|
| `cpu_vectors` | Registers, memory, cycle count and bus accesses of documented instructions against selected reference cases |
| `cpu_brk` | BRK and its return, and its order against IRQ and NMI |
| `cpu_stalls` | The same reference cases with VIC bus stalls |
| `cpu_undocumented` | All 105 undocumented opcodes halt |
| `native_cartridge_halt` | The halt query, and BRK, on the whole machine |
| `libretro_abi_halt` | The notice, log line, frozen picture and silence |

```sh
tools/check-pal.sh -R '^cpu_|^native_cartridge_halt$'
tools/check-cpu-mutant.sh
cmake -S . -B /path/outside/checkout/libretro-build -DA64_BUILD_LIBRETRO=ON
cmake --build /path/outside/checkout/libretro-build
ctest --test-dir /path/outside/checkout/libretro-build -R '^libretro_abi_halt$'
```

`libretro_abi_halt` needs the libretro build, which supports macOS and Linux
x86_64. `tools/check-cpu-mutant.sh` requires three one-line CPU mutations to fail their named
witnesses. `tools/check-libfuturo.sh` prints `halt_witness=pass` when the
adapter reports the halt. In an SDL3 build with ROM inputs or without,
`desktop_play_halt` checks that the desktop front end holds the halting picture,
and `desktop_play_present` checks that it presents complete frames. Both use
dummy drivers, so a real display, audio device and RetroArch or ES-DE notice
have no automated check.

The reference cases in `tests/fixtures/nmos_cpu_vectors.h` come from the pinned
SingleStepTests/65x02 commit named in `tests/fixtures/NOTICE-65X02.md`. To
regenerate the header, give the extractor a cache directory outside the
checkout. It refuses a source file that does not match its SHA-256 in
`tools/65x02-v1.sha256`. `--self-test` needs no source files: it checks the
refusals and that the committed header matches its digest there, so update that
line after an intended regeneration.

```sh
python3 -I tools/extract-65x02-vectors.py \
  --source /path/outside/checkout/65x02-cache --fetch \
  --out tests/fixtures/nmos_cpu_vectors.h
python3 -I tools/extract-65x02-vectors.py --self-test
```

Two behaviors are not modelled:

- An NMI that arrives during a running BRK or IRQ sequence does not redirect
  it. The sequence finishes and the NMI is taken at the next instruction
  boundary.
- A change to the I flag affects IRQ polling at the next instruction boundary,
  with no one-instruction delay.

## Sprite coverage

Sprites are drawn unexpanded and single colour, in front of the character
pixels, inside the 320 by 200 window. A sprite starts only if it is enabled
when the raster matches its Y register, shows its first row on the next line and
runs for 21 lines, whatever Y and the enable bit say meanwhile. The
`pal_vic_sprite_timing` test covers this.

Bad lines follow the display-enable bit latched at raster cycle 1 of raster
line `$30`, once per frame, so a mid-frame change waits for the next frame. A
write later on line `$30` itself also waits for the next frame, and a bad line
never opens only part of its DMA window: the latched bit gates the whole line.
While a sprite is running, sprite DMA steals the documented bus cycles per
active sprite, so the CPU stalls on lines with sprites.

These are not modelled:

- The pointer and row data are read column by column as the line is drawn, not
  latched once per line.
- A sprite with X or Y expansion, multicolour or background priority set is not
  drawn and does not collide.
- Sprite-background collision and both collision interrupts are not raised.
- Sprites are not drawn or collided in the border.

## Firmware roles and cold boot

The qualified Open ROMs revision is
[`ad178dbe4d48cd6a317737a8e0e7e662f7e33d32`](https://github.com/MEGA65/open-roms/tree/ad178dbe4d48cd6a317737a8e0e7e662f7e33d32).
The script fetches these distinct roles and checks their byte count and
SHA-256 before booting:

| Role | File | Bytes | SHA-256 |
|---|---|---:|---|
| BASIC | `basic_generic.rom` | 8,192 | `54a1464b4b27c9dc61bbd62a818fdd12ec99af9089111005a5add0ad0e6bd5ec` |
| KERNAL | `kernal_generic.rom` | 8,192 | `88e86ed3d0c710edab8f90ad146faa8de1ead11f43494b176c7b54724ca721c6` |
| Character | `chargen_openroms.rom` | 4,096 | `5e3451466841b93df7e01e4b635b07b8d8633351bae483b1961d96b3131186e7` |

`a64_machine_boot_firmware` takes the three caller-owned spans for the call,
copies accepted bytes into a candidate machine, and lets it run for at most
300 PAL frames. It replaces the owned machine only after BASIC `READY` is
visible with rendered character glyphs. A bad role size, missing role,
allocation failure, halted CPU, blank character image, or boot timeout returns
a role/issue diagnostic and preserves the previous machine. The pinned boot
check reaches visible `READY` at frame 10.

The Open ROMs package and per-file terms are recorded in its
[binary-role README](https://github.com/MEGA65/open-roms/blob/ad178dbe4d48cd6a317737a8e0e7e662f7e33d32/bin/README.md)
and [license and notices](https://github.com/MEGA65/open-roms/blob/ad178dbe4d48cd6a317737a8e0e7e662f7e33d32/LICENSE).
The test downloads only the named generic roles; it does not copy those images
into the repository.

## Bounded PRG contract

`a64_machine_load_prg` accepts one deliberately narrow format in a freshly
booted, compatible BASIC `READY` session:

- The first two bytes are the little-endian load address `$0801`.
- There is one linked BASIC line. Its next-line pointer must point exactly to
  the first byte of the end marker, immediately after the line terminator.
  The line contains token `$9E` (`SYS`), decimal entry
  digits, an optional PETSCII space before or after the digits, and a zero
  terminator.
- The two-byte BASIC end marker after the line must be zero. The decimal `SYS`
  address must point at executable bytes after that marker and before the end
  of the copied program.
- The payload is at most 38,911 bytes, occupies `$0801` through `$9FFF`, and
  cannot cross `$A000`. The two-byte load address is in addition to that
  payload limit.
- The loader copies the borrowed input on success and updates BASIC's start,
  end, variable, and array pointers. It stages the guest bytes; it does not
  execute `RUN` for the caller.

The test enters `RUN` through the scheduled keyboard matrix, observes BASIC
reach `SYS 2061` at `$080D`, and checks the guest's screen and color RAM after
execution. For any later launch, boot or reset into a fresh `READY` session,
load the PRG again, and enter `RUN`. Reset clears program RAM. A successful
firmware boot replaces the complete machine session, so media must be staged
again afterwards.

Refusals are actionable through `a64_media_diagnostic.issue`:

| Cause | Diagnostic | Status |
|---|---|---|
| Null data, fewer than two load-address bytes, truncated BASIC line/end marker, or malformed terminators | `MISSING_INPUT`, `TRUNCATED`, `MALFORMED_TERMINATOR`, or `MALFORMED_END_MARKER` | `A64_INVALID_ARGUMENT` |
| Load address other than `$0801`, malformed line link, non-`SYS` token, missing decimal digits, or decimal overflow | `UNSUPPORTED_LOAD_ADDRESS`, `MALFORMED_LINK`, `UNSUPPORTED_TOKEN`, `UNSUPPORTED_FORMAT`, or `DECIMAL_OVERFLOW` | `A64_INVALID_ARGUMENT` |
| `SYS` target is inside the BASIC stub or outside the copied executable bytes | `ENTRY_OUTSIDE_PAYLOAD` | `A64_INVALID_ARGUMENT` |
| Candidate exceeds the `$A000` RAM ceiling | `PAYLOAD_TOO_LARGE` | `A64_LIMIT_EXCEEDED` |
| The current machine is not a fresh `READY` session | `SESSION_NOT_READY` | `A64_NOT_LOADED` |

Preflight happens before guest RAM or BASIC pointers change. A refused load
does not disturb the active program, which continues in lockstep with an
independent control machine in the continuation test. The caller should use a
fresh, successfully booted machine when replacing media.

## Why this PRG route is selected

The native qualification uses two distinct game fixtures:

| Fixture | Purpose | Observed behavior |
|---|---|---|
| Project-authored **Relay** (`tests/fixtures/relay_game.h`) | Offline rights-cleared regression fixture generated into a PRG by the test | Waiting title, RETURN start and release, bounded left/right movement, goal and nonzero SID cue; both joystick ports and reset/replay are checked |
| Christopher G. Chandler's independently published **Snake** | External behavioral comparison through real Open ROMs and the public PRG loader | Keyboard and joystick title choices; a legal up input changes the aligned path from rightward `(21,13)` to upward `(20,12)` |
| Project-authored **Trail Quest** (`tests/fixtures/trail_quest.c`) | Opt-in `cl65 -t c64 -Oirs` build in the temporary directory used by `--play` | Real BASIC `RUN`, character-mode title, port 2 fire start, Right press and release, neutral comparison, visible goal, and full/quarter-frame replay |

The original Trail Quest fixture source is available under the
[MIT License](../tests/fixtures/LICENSE-trail-quest.txt). The generated PRG is
1,117 bytes with SHA-256
`e1f25854cb9d04115c7e9421799597214c32c1ac35b48cc0d49e11f91a0dc531` when
compiled with cc65 `cl65 V2.18 - N/A`. The open-input script checks this
artifact before running the game test. Port 2 fire starts the game; Right
advances one cell and is released before the next action. No generated PRG,
firmware, or publisher game binary is stored in Git.

The Snake input is pinned to the publisher's `snake.prg` at
[`f1900d0ba2999c5b643654d3de4fcbbf3e6e8c66c10a8b9737d244870de6d3a9`](https://www.cehost.com/snake/snake.prg).
Its source and MIT notice are pinned at
[`628b4f2651d3910aaf32f7adf6a536585e885997`](https://github.com/cgchandler/snake/tree/628b4f2651d3910aaf32f7adf6a536585e885997),
with the [source](https://github.com/cgchandler/snake/blob/628b4f2651d3910aaf32f7adf6a536585e885997/snake.c)
and [license](https://github.com/cgchandler/snake/blob/628b4f2651d3910aaf32f7adf6a536585e885997/LICENSE)
available separately. The publisher binary is a checked test input, not a
vendored dependency; its game assets and source are not copied into Relay.

The initial C64maze candidate also has a compatible `$0801`/`SYS 2061` PRG
envelope, but its pinned source includes `vic_font.h`, which credits a
Commodore VIC-20 character ROM dump, and the game uses high-resolution bitmap
rendering. It is therefore not part of this route. The selected character-mode
Snake exercises the existing text screen and input matrix with a small,
inspectable response. See the pinned
[C64maze font source](https://github.com/DarwinNE/C64maze/blob/26366c16c8c0f88ae87fb5af9b10fd037f6caec8/vic_font.h)
and [C64 renderer](https://github.com/DarwinNE/C64maze/blob/26366c16c8c0f88ae87fb5af9b10fd037f6caec8/ports/C64.c)
for that comparison.

## Input mapping and observable limits

`a64_input_state` uses `1` for a pressed button or matrix key. The machine
exposes the corresponding CIA pin low, as a C64 joystick switch does:
Within each joystick byte, bits 0 through 4 are up, down, left, right, and
fire, respectively.

| Control | Scheduled native input | Guest-visible connection |
|---|---|---|
| Snake keyboard selection | SPACE: keyboard row 7, bit 4 | KERNAL scans the keyboard matrix |
| Snake keyboard turn | W: keyboard row 1, bit 1 | Pinned Snake's keyboard scan recognizes up |
| Snake joystick selection | Port 2 fire, bit 4 | CIA1 PRA at `$DC00`, active low |
| Snake joystick turn | Port 2 up, bit 0 | CIA1 PRA at `$DC00`, active low |
| Trail Quest start | Port 2 fire, bit 4 | CIA1 PRA at `$DC00`, active low |
| Trail Quest move | Port 2 right, bit 3 | CIA1 PRA at `$DC00`, active low |
| Relay joystick 1 | Port 1 up/down/left/right/fire | CIA1 PRB at `$DC01`, active low |
| Relay joystick 2 | Port 2 up/down/left/right/fire | CIA1 PRA at `$DC00`, active low |

The Snake test observes the title's port 2 choice, checks the actual active-low
fire and up bits at CIA1 PRA, and confirms all inputs are released after the
selection and directional press. It also checks repeatable PAL frame and PCM
counts. Trail Quest likewise checks that fire and Right appear as active-low
CIA1 inputs, that they return high after release, and that the neutral control
does not move the player. These are deterministic headless machine
observations, not a physical keyboard, joystick, host display, or frontend
acceptance test.

## PRG and CRT are different boot paths

The selected native loader handles a bounded PRG that is copied into ordinary
RAM under BASIC and started by guest `RUN`. A normal generic type-0 8 KiB CRT
uses the cartridge port instead. Its 64-byte CRT header identifies type `$0000`
and an 8 KiB game mode: EXROM is low, GAME is high, and a CHIP block maps one
8 KiB ROM bank at `$8000-$9FFF`. The ROM begins with a cold-start vector at
`$8000-$8001`, a warm-start vector at `$8002-$8003`, then the `CBM80` signature
at `$8004-$8008`. On reset, the KERNAL checks that signature and jumps through
the cold-start vector. The cartridge must therefore supply ROM mapping and
startup behavior as well as its game bytes; a raw PRG loader does not emulate
that contract. See the [VICE CRT format reference](https://vice-emu.sourceforge.io/vice_17.html)
and the pinned [Open ROMs reset entry](https://github.com/MEGA65/open-roms/blob/ad178dbe4d48cd6a317737a8e0e7e662f7e33d32/src/kernal/init/fce2.hw_entry_reset.s).

The selected route stays with PRG because the supported native API already
boots three named firmware roles and the tests exercise a bounded BASIC
`SYS` envelope. It does not claim type-0 CRT loading, cartridge port banking,
Ultimax mode, disk or tape transport, or bank-switching hardware.

## SDK and frontend scope

`tools/check-libfuturo.sh --fingerprint-control` qualifies the existing
installed libfuturo PAL diagnostic consumer. That SDK profile exercises
frame work, audio/video output, input bits, and refusal behavior, but its media
operations remain unsupported; it is not the PRG loader or a game-play API.

The native C machine and the libfuturo diagnostic also do not qualify a hosted
play session. libretro remains the first owner-play route for RetroArch and
ES-DE; real host keyboard/joystick mapping and frontend rendering belong to
that acceptance path. This guide records the bounded native route and the
separate package diagnostic so their evidence is not conflated.
