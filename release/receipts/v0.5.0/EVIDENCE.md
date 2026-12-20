# 0.5.0 release evidence

- **Tag:** `v0.5.0`
- **Source revision:** `542c9b597c0128637c97f9ec4cb788b6d39ad3fe`
- **Candidate tag:** `rc-0.5.0-2` at the same revision; `public-history` and
  `platforms` both green.
- **Archive SHA-256:** `84b96cadd3e2b6d803ef7a87e7e7b7aea24bc9ae5902c8f71c1a3a561c6d5d10`
- **Candidate manifest:** `f7d81fe586d4bcdfffabb8c9d55e4b00c4ce1afdf9979c0c6671044620e6c139`
- **Core SHA-256:** `3c082d6d28aad84100fce8f41433e4951efb3695a238927723c47763304225da`
- **Beacon CRT SHA-256:** `fd7b118424f0def4bff0674dbc65649c176b9a71d41e8fe88537e96bc8667745`
- **Platforms run:** `50576512892` (macOS and Windows)

## Receipts

| Receipt | Date | Host | Observation |
|---------|------|------|-------------|
| `stock.txt` | 2026-12-19 | isolated frontend | Stock firmware in an isolated ES-DE 3.5.0 → RetroArch 1.22.2 run |
| `deck.txt` | 2026-12-19 | Steam Deck | Gaming Mode, Xbox pad, launch, input and audible win observed |
| `platforms.txt` | 2026-12-19 | GitHub Actions | macOS and Windows gates for the source revision |

The stock firmware and Deck observations are owner-local and self-attested. CI
verifies each receipt's binding to this archive — its candidate manifest,
source revision, core and cartridge digests — not the observation itself.

## Scope

Only the Linux x86_64 libretro core is an artifact. macOS and Windows are
gates, not release assets. No firmware or game file is in the archive.
