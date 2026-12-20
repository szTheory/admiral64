# admiral64 v0.5.0 (experimental prerelease)

A PAL Commodore 64 Games System emulator core for libretro on Linux x86_64.
This is the next public release after v0.3.0; v0.4.0 was qualified but never
published, so its changes are included here.

## What changed

- **Cartridge layouts.** Plain 8 KiB, plain 16 KiB in both corpus encodings,
  Ultimax and Magic Desk (type 19) cartridges now cold-boot and play through
  the same ES-DE/RetroArch route.
- **Machine.** Three-voice SID with a real noise LFSR, the BA/AEC bus-stall
  corrections, the frame-latched DEN, sprite DMA, and all 151 documented 6510
  instructions.
- **Play.** Frontend pad 2 drives guest port 1 in cartridges; scripted
  two-player matches finish with either side winning.

## Claim boundary

- **Layouts:** plain 8 KiB, plain 16 KiB (two 8 KiB CHIPs and one 16 KiB CHIP),
  Ultimax (the exact two-CHIP `$8000`/`$E000` shape) and Magic Desk (type 19).
- **Named refusals:** the other bank-switched mappers (types 5, 15, 17, 18), the
  three 8 KiB images that declare GAME low, other CRT versions and every
  malformed shape.
- **Content:** Beacon is the only game claimed to work. The 36-cartridge sweep
  is reported as counts by layout; individual corpus titles are not identified
  or claimed.
- **Hosts:** Linux x86_64 libretro core only. macOS and Windows are gates, not
  release assets.
- **Sound:** audible, not chip-faithful. No SID filter, combined waveforms are
  unmodelled, the envelope is simplified, sprites are single-colour, sprite
  collisions raise no interrupt and `$D01F` is not modelled.

## Evidence

| Receipt | Date | Host | Observation |
|---------|------|------|-------------|
| `stock.txt` | 2026-12-19 | isolated frontend | Stock firmware in an isolated ES-DE 3.5.0 → RetroArch 1.22.2 run |
| `deck.txt` | 2026-12-19 | Steam Deck | Gaming Mode, Xbox pad, launch, input and audible win observed |
| `platforms.txt` | 2026-12-19 | GitHub Actions | macOS and Windows gates for the source revision |

- **Source revision:** `542c9b597c0128637c97f9ec4cb788b6d39ad3fe`
- **Archive SHA-256:** `84b96cadd3e2b6d803ef7a87e7e7b7aea24bc9ae5902c8f71c1a3a561c6d5d10`
- **Candidate manifest:** `f7d81fe586d4bcdfffabb8c9d55e4b00c4ce1afdf9979c0c6671044620e6c139`
- **Core SHA-256:** `3c082d6d28aad84100fce8f41433e4951efb3695a238927723c47763304225da`
- **Beacon CRT SHA-256:** `fd7b118424f0def4bff0674dbc65649c176b9a71d41e8fe88537e96bc8667745`

The stock firmware and Deck observations are owner-local and self-attested. CI
verifies each receipt's binding to this archive — its candidate manifest,
source revision, core and cartridge digests — not the observation itself.

## Verify the download

Take the archive digest from this release page, not only from the sibling
`.sha256` file, which cannot prove the pair was not replaced.

```sh
sha256sum -c admiral64-v0.5.0-linux-x86_64.tar.gz.sha256
tar -xzf admiral64-v0.5.0-linux-x86_64.tar.gz
cd admiral64-v0.5.0-linux-x86_64
sha256sum -c SHA256SUMS
gh attestation verify admiral64-v0.5.0-linux-x86_64.tar.gz --repo szTheory/admiral64
```

## Install and play

The archive's `README.md` has the install, play, rollback and recovery steps.
You supply the C64GS system ROMs; no firmware or game file is included.

## Rights

The archive's `RIGHTS.md` is the engineering rights review for every shipped
file. admiral64 is Apache-2.0; Beacon is MIT. The review is not legal advice.

## Immutability

Published assets are immutable. A defect is fixed by a new version; assets are
never replaced in place.
