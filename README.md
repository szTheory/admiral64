# admiral64

admiral64 is a portable C emulator for Commodore 64 gaming. Its primary target
is the PAL C64 Games System, played through a libretro core. It is
experimental: stock-firmware and Steam Deck checks are tracked separately from
the development checks in this repository.

All 151 documented 6510 instructions run. An undocumented one stops the
machine, which is reported through `a64_machine_cpu_halt` and, in the libretro
core, by an on-screen notice. This makes no new game compatibility claim.

## Play

- [Beacon on the C64 Games System](docs/c64gs-play.md)
- [PRG programs in RetroArch](docs/retroarch-play.md)
- [Open firmware](docs/open-firmware-play.md)
- [Desktop front end](docs/desktop-play.md)

## Build a release candidate

From a committed, clean checkout with Git, curl and a local Docker engine:

```sh
tools/prepare-release.sh
```

It builds the Linux x86_64 core and Beacon, runs the authored-firmware checks,
writes `dist/admiral64-v0.4.0-linux-x86_64.tar.gz` with its `.sha256`, and
exercises install and rollback. It publishes nothing. See the
[maintainer workflow](docs/maintainer-workflow.md#release-candidate-and-promotion).

## Maintain

- [Qualify on a Steam Deck](docs/deck-qualification.md)
- [Release checklist](docs/release-checklist.md)

## Licenses

| Files | Terms |
|-------|-------|
| `src/`, `include/`, `tools/`, the adapters and SDL3 front end under `integrations/`, the test programs and everything not listed below | Apache-2.0 (`LICENSE`) |
| `tests/fixtures/cartridge_kernal.h`, `tests/fixtures/pal_diagnostic.h`, `tests/fixtures/relay_game.h` | Apache-2.0 |
| `tests/fixtures/trail_quest.c` | MIT (`tests/fixtures/LICENSE-trail-quest.txt`) |
| `tests/fixtures/nmos_branch_vectors.h`, `tests/fixtures/nmos_cpu_vectors.h` | MIT, copyright 2024 Thomas Harte et al (`tests/fixtures/NOTICE-65X02.md`) |
| `games/beacon/` | MIT (`games/beacon/LICENSE`) |
| `integrations/libretro/libretro.h` | MIT, the RetroArch team notice in the header |
| `integrations/libfuturo/admiral64.patch` | Apache-2.0 for the lines this project adds; its context lines remain under the libfuturo project's own license and are not granted here |
