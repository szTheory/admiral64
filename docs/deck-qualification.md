# Qualify Beacon on a Steam Deck

This runbook records one Gaming Mode session on the Steam Deck. It proves that
the exact core and cartridge a release would ship launch from the **Commodore
64 Games System** entry in ES-DE into RetroArch, start and play with one Xbox
pad, and make the win cue audible. It does not cover other games, other hosts
or save states.

A person has to do this session once. A later candidate can reuse it, with a
[scripted replay](#11-replay-a-later-candidate) on the Deck, until a
controller, audio output or launch-route change needs it again.

Have these before you start:

- the release archive and its `.sha256` file from `dist/`
- the candidate manifest, core and cartridge digests the maintainer recorded
- a passing stock receipt for the same candidate manifest, written by
  `tools/check-c64gs.sh --stock`
- the owner-supplied C64GS system ROMs already in place in the frontend's
  `c64gs` system directory

Commands below run on the Deck unless a step says the maintainer machine.

## 1. Stage

Copy the archive and its `.sha256` file to the Deck, then check and extract it.

```sh
sha256sum -c admiral64-v0.4.0-linux-x86_64.tar.gz.sha256
tar -xzf admiral64-v0.4.0-linux-x86_64.tar.gz
cd admiral64-v0.4.0-linux-x86_64
sha256sum -c SHA256SUMS
```

Compare `candidate_manifest`, `core_sha256` and `beacon_crt_sha256` in
`PROVENANCE.txt` with the three values the maintainer recorded. Stop if any of
them differs.

## 2. Confirm the entry

Before anything is installed, open the existing **Commodore 64 Games System**
entry in ES-DE and write down:

- the core directory its launch command loads the core from
- the content directory (ROM directory) of the system
- the content file the Beacon entry points at, expected `Beacon.crt`

The core directory and the content directory are two of the three `DIR` values
for the next step; the third is the frontend's core-info directory. Record
`entry` as the system, the game and the content file, for example
`Commodore 64 Games System -> Beacon (Beacon.crt)`. If the file differs or any
directory cannot be determined, stop and record a failure (step 8). The
[entry definition](c64gs-play.md#launch-through-es-de) shows what the entry
looks like.

## 3. Install

Pass the two directories you wrote down and the frontend's core-info
directory. They are never defaulted.

```sh
./install.sh --core-dir DIR --content-dir DIR --core-info-dir DIR
```

It writes `admiral64_libretro.so` into the core directory, `Beacon.crt` into
the content directory and `admiral64_libretro.info` into the core-info
directory, and keeps a record so that step 9 can undo it.

## 4. Check the firmware identities

Run `sha1sum` on the two files the frontend already holds in the `c64gs`
directory of its system directory.

```sh
sha1sum SYSTEM_DIR/c64gs/390852-01.u4 SYSTEM_DIR/c64gs/901225-01.u5
```

Compare them with `rom_390852_01_u4_sha1` and `rom_901225_01_u5_sha1` in the
stock receipt. Set `firmware=stock` only if both match, and record match yes or
no with your observations. If they differ, stop and record a failure.

## 5. Play and observe

Start **Commodore 64 Games System** to Beacon from ES-DE in Gaming Mode with
one Xbox pad. Fire is the Xbox A button and the D-pad moves. Release a
direction before pressing again. Play to the beacon. The win cue must be
audible. Note the ES-DE and RetroArch versions as each application reports its
own version.

## 6. Fill the receipt

On the maintainer machine, copy `tools/release/deck-receipt.txt` to
`.local/receipts/deck-MANIFEST.txt` and keep it outside Git.

| Key | Where the value comes from |
|-----|----------------------------|
| `receipt` | `deck` |
| `result` | `pass` only if every observation below is `pass` |
| `firmware` | `stock` only after the SHA-1 comparison in step 4 matched |
| `core_sha256`, `beacon_crt_sha256` | the files you ran, checked in step 1 |
| `source_revision` | `candidate_source_revision` in `PROVENANCE.txt` |
| `candidate_manifest` | `candidate_manifest` in `PROVENANCE.txt` |
| `host`, `mode` | observed: `steamdeck`, `gaming` |
| `entry` | observed in step 2, naming the content file |
| `launch`, `xbox_input`, `win_cue` | observed in step 5: `pass` or `fail` |
| `esde_version`, `retroarch_version` | the numbers each application reports |
| `date` | the day of the session, `YYYY-MM-DD` |

## 7. Validate

On the maintainer machine:

```sh
tools/check-promotion.sh --check-receipt deck .local/receipts/deck-MANIFEST.txt .local/c64gs-candidate
```

It refuses placeholders and any receipt that does not name the staged
candidate. Then ask the archive gate as the
[maintainer workflow](maintainer-workflow.md#release-candidate-and-promotion)
describes.

## 8. If anything fails

Record `result=fail` and set each failing key to `fail`. Never edit a digest.
Do not retry into a pass without saying so when you report the result. The
validation command refuses a failed receipt, which is intended.

## 9. Roll back

```sh
./rollback.sh --core-dir DIR --content-dir DIR --core-info-dir DIR
```

with the same three directories. It puts back the core, cartridge and `.info`
that were there before step 3, or removes the three it added.

## 10. Requalification

Any change to the core or cartridge digest after a stock or Deck receipt
invalidates both receipts as evidence about those bytes. A rebuild of the
candidate at another revision changes the manifest and invalidates both
receipts even when the bytes are equal. A rewrap of the same candidate does
not. The gate compares exact digests, revision and manifest, and the
[release checklist](release-checklist.md) runs it again on the final archive.
The one exception is the earlier physical Deck receipt that step 11 carries
forward: it is reused only when its core and cartridge digests equal the
archive's, so any source change that alters those bytes forces a fresh
session. The stock receipt is never carried; write it again for each candidate.

## 11. Replay a later candidate

`tools/prepare-release.sh` leaves `dist/deck-replay/`, holding
`libretro_abi_test`, built in the pinned builder image, and `deck-replay.sh`.
Copy that directory and the archive to the Deck, stage the archive as in step 1,
and run:

```sh
./deck-replay.sh ./libretro_abi_test \
  admiral64-v0.4.0-linux-x86_64/candidate SYSTEM_DIR replay.txt
```

`SYSTEM_DIR` is the frontend system directory from step 4. The script installs
nothing. It checks the candidate against its `SHA256SUMS` and both ROM SHA-1s,
drives the core with controller input to the win, and writes a `receipt=replay`
file. A failed run removes the earlier replay receipt and writes none. Copy the
file back to `.local/receipts/replay-MANIFEST.txt` and pass it with `--replay`
beside the earlier physical receipt:

```sh
tools/check-promotion.sh dist/admiral64-v0.4.0-linux-x86_64.tar.gz \
  --stock .local/receipts/c64gs-stock-MANIFEST.txt \
  --deck .local/receipts/deck-EARLIER_MANIFEST.txt \
  --replay .local/receipts/replay-MANIFEST.txt \
  --platforms .local/receipts/platforms.txt
```

The gate names the physical receipt it carried forward. It refuses when any of
these differs between that receipt's `source_revision` and the candidate's, or
when Git cannot compare them: `integrations/libretro/`, `src/sid.c`,
`src/machine_internal.h`, `src/machine.c`, `src/cpu6510.c`,
`tools/release/install.sh`, `tools/release/rollback.sh`,
`tools/release/members.txt`, `tools/libretro-builder/` and `games/beacon/`.
It also refuses when the carried receipt's `core_sha256` or
`beacon_crt_sha256` differs from the archive's: a carried receipt is reused
only for the bytes it was made on, so any source change that alters those
bytes forces a fresh session. Then run the physical session again. Run it
again too after a change the gate cannot see, such as a new controller, audio
device, ES-DE entry or RetroArch setup.

The replay has a limit. Its PCM is what the core hands to a frontend, and its
controller is a script. It does not prove that the speakers are audible, that a
physical pad works, or that ES-DE launches the game on the Deck. The carried
observation covers those, for the earlier candidate it was made on.
