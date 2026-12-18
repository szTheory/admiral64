# VIC timing evidence

This file records the rights-cleared results of re-running the Phase 10 VICE
match and cartridge sweep on the Phase 12 core, beside the timer-A
measurements taken by the Phase 12 witnesses. It contains counts, hashes and
provenance only. It makes no general C64 compatibility claim.

## Provenance

Every row below is bound to one of these runs. Raw captures, owner firmware and
retail media are retained privately and are not part of this file.

| Run id | Revision | Reference and build | Date |
|---|---|---|---|
| `12-04-vice-match-2026-12-18T02:52Z` | `9fc72aa892e3f01b4e44f0511301c6eb5ed82617` | `admiral64-p10-vice:research`, digest `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`; VICE 3.9, `-model c64gs`, `-sidmodel 0`, SID engine 1 (reSID), dummy sound; firmware `390852-01.u4` `sha256:5a5e650a655a58f1d7c7ce57f70809eec1a3932f7c81ed6782cfe962ca0f9975` and `901225-01.u5` `sha256:fd0d53b8480e86163ac98998976c72cc58d5dd8eb824ed7b829774e74213b420` | 2026-12-18 |
| `12-04-sweep-2026-12-18T03:05Z` | `be9def6deadf4c6c9e5f9ec6cba77d99bf36e0e2` | `admiral64-p12-builder:local`, image `sha256:ad542b1d7242ec8d7bb07987349b0587fee18c0745f5e68ee0298c99a5b44144`, Ubuntu 22.04, cc 11.4.0, cmake 3.28.3, Release; candidate core `sha256:ae6853dbf95771966009619fed0dd40e0b97df010d9b0c5b2faa7d1bcdd8d566`; same firmware digests | 2026-12-18 |
| `12-03-cycle-2026-12-17` | `9fc72aa892e3f01b4e44f0511301c6eb5ed82617` | pinned VICE 3.9 capture of the authored 0/3/8-sprite CIA1 timer-A fixture, CRT `sha256:afbde7959afc3958c091c7b0fa4d81874451bd353f00bb411b4a089b70a4aa32`, program `sha256:9104a3027223582bf8a347eb7494b30213b03e4ca92a319b961c5167e8bfc1de`; current core from the same revision | 2026-12-17 |
| `12-02-den-2026-12-17` | pre-change `5d3fafd`, post-change `0c028dd` | pinned VICE 3.9 display-off reference from the Phase 10 input set; current core from the same revisions | 2026-12-17 |

The VICE match was measured at `9fc72aa`. Two commits are later than that
revision: `be9def6` changes the libretro scheduled BASIC RUN input hold, and
`803196b` adds this evidence document and adjusts the open-firmware play notes.
Neither touches the CPU, VIC or SID core, and the match loads cartridges
directly, so the match rows remain valid for the core they measured. The sweep
candidate is `be9def6`.

## Timer convention

Every timer column in this file uses one convention: `elapsed = 0xFFFF - raw`.
The CIA1 timer-A counts down from `$FFFF`, and the guest stores the raw
`$DC04`/`$DC05` pair. All values below, current and Phase 10 input, are the
computed elapsed count, so they compare directly with no hidden offset or
inverted sign.

## Sprite DMA: CIA1 timer-A, 0 / 3 / 8 sprites

Columns are `elapsed = 0xFFFF - raw`. Phase 10 rows are inputs, never current
results.

| Row | 0 sprites | 3 sprites | 8 sprites | delta 3 | delta 8 | Basis |
|---|---:|---:|---:|---:|---:|---|
| Phase 10 VICE 3.9 (input) | 10796 | 11028 | 11238 | 232 | 442 | Phase 10 pinned capture, perturbed fixture |
| Phase 10 core (input) | 10797 | 10797 | 10797 | 0 | 0 | Phase 10 core with no sprite DMA |
| Phase 10 probe (input) | 10797 | 11027 | 11237 | 230 | 440 | Phase 10 throwaway window experiment |
| VICE 3.9, this phase | 10925 | 11114 | 11367 | 189 | 442 | Fresh `12-03-cycle` capture, unperturbed fixture |
| Current core, this phase | 10911 | 11098 | 11350 | 187 | 439 | `pal_vic_sprite_dma` witness |

The fixture stores the raw pair at `$C000..$C005`, so it does not perturb the
sprite registers. The current core is within 3 cycles of the fresh reference
on both deltas. The absolute residual at zero sprites is `-14`; it is
independent of sprite DMA and belongs to the locked bad-line BA finish-then-stop
grant, recorded as an explained difference rather than relaxed. No Phase 10
value is quoted as a current result.

The fixture's second `$D012` wait compares against `$30` after the `$C8` (200)
wait. Because `$D012` exposes only the low eight bits of the 312-line raster
counter, that next match is line 304, not line 48: the timer-A window starts at
line 304 (frame cycle 19183, raster cycle 31), wraps the frame boundary and
crosses the sprite band in the next frame. The pinned VICE capture runs the
identical bytes, so the reference and core rows measure the same interval; this
note corrects the described raster origin only, and the results are unchanged.

## Display-off loop

Columns are `elapsed = 0xFFFF - raw`.

| Row | Elapsed | Basis |
|---|---:|---|
| VICE 3.9 reference (input) | 10280 | Phase 10 input, tolerance +/- 2 cycles |
| Phase 10 core (input) | 10840 | Phase 10 input; predates the per-line DEN gate |
| Pre-change core, this phase | 10281 | Detached-worktree run at `5d3fafd` |
| Post-change core, this phase | 10281 | `0c028dd` DEN frame latch |

The pre-change core already produced 10281 because the Phase 11 per-line
`$D011` bit-4 gate yields no bad lines while DEN stays clear. The
discriminating pre-change evidence is the two mid-frame DEN cases, not this
count. The current core is one cycle above the reference.

## VICE match

Frame comparison, moving-sprite title, shipped setup; identical geometry,
alignment and palette mapping in before and after.

| Row | Spitball frames differing | Spitball pixels differing | Ultrex frames differing | Ultrex pixels differing |
|---|---:|---:|---:|---:|
| Phase 10 inputs | 1500 / 1800 | 2,903,353 | 1698 / 1800 | 3,094,245 |
| This phase (`9fc72aa`) | 1111 / 1800 | 477,050 | 1589 / 1800 | 3,024,737 |

Ultrex title, frames 12-270: the Phase 10 input had no moving sprite at
12,13,14,15,16,30,129 and a second copy at 246,270; this phase has no moving
sprite at 12,13,14,15,16 and a second copy at 246,247; VICE shows none at
12,13,14,15,16,44.

Expected differences, one line each:

- The remaining pixel differences come from unmodelled animation phase,
  unexpanded single-colour sprites, no collisions and no border sprites.
- The Phase 10 blank frames at 30 and 129 are gone now that sprite bus
  stealing is modelled; VICE's blank at 44 is not reproduced and one
  single-frame copy remains at 246,247.
- The `-14` zero-sprite residual is the locked bad-line BA grant (VIC-01) and
  is unchanged by sprite DMA.

## Cartridge sweep

36 cartridges, one 1800-frame pad-0 schedule, control run with the pad
released.

| Row | Cartridges | Refused | Non-uniform | Audio | Input | Admitted | Video |
|---|---:|---:|---:|---:|---:|---:|---:|
| Phase 10 candidate (input) | 36 | 27 | 6 | 0 | 3 | 0 | 0 |
| This phase (`be9def6`) | 36 | 27 | 5 | 1 | 3 | 0 | 0 |

First-fault groups are unchanged: normal 8 KiB EXROM/GAME 17, only normal
type 0 10, none 9.

Nine rows changed, each with its expected-difference note:

- Attack of the Mutant Camels: video hash changed; the frame-latched DEN and
  per-sprite DMA alter the pixels, rung and fault unchanged.
- Falconian Invaders: non-uniform to audio; the three-voice SID now produces
  non-zero samples for its writes, video hash also changed as above.
- Moondust, Omega Race, Pitfall!, Tenpins: video hash changed; DEN latch and
  sprite DMA pixels, rung and fault unchanged.
- Retro Ball, Spitball, Ultrex Quadro Maze: video and audio hash changed; DEN
  latch, sprite DMA and the three-voice SID, rung and fault unchanged.

## Rights and provenance

Raw frame captures, cartridge images, owner firmware and sweep results are
retained privately. This file contains only counts, hashes and provenance. No
media, firmware or private path is included here. The behavioural limits that
remain are stated in [Open firmware and PRG play](open-firmware-play.md):
unexpanded single-colour sprites, no collisions, sprites not drawn in the
border, and the unmodelled SID filter and combined waveforms.
