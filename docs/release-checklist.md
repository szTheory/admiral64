# Release checklist

The steps a maintainer runs before deciding to publish an experimental
release. Each step has its command and the result that passes. Run them from a
committed, clean, public-only checkout. Nothing here and nothing in the scripts
it names creates a tag, a release or an upload.

1. **Public tree and history.** Nothing private, reserved or oversized is
   tracked or in history.

   ```sh
   tools/check-public-tree.sh --history HEAD
   ```

   Passes with exit status 0.

   The release version is `project(VERSION)` in `CMakeLists.txt`. Change it
   there, update the documents that name it, and run:

   ```sh
   tools/check-version.sh
   ```

   Ends with `check-version: ok`.

2. **Hermetic release cases.** Packaging, install, rollback, receipts and the
   promotion gate behave on synthetic inputs.

   ```sh
   tools/check-release-scripts.sh
   ```

   Ends with `check-release-scripts: passed N cases`.

3. **Hosted CI.** The continuous integration run for the revision to publish
   is green. It needs the revision to be pushed, which is a separate decision
   and is not run by any script here.

4. **libfuturo and speed gates.** The hosted `libfuturo` job is the primary
   gate: it clones the pinned `v0.4.0` SDK and Nesturbator revisions and runs
   the consumer with its fingerprint control. Run the same gate locally when
   the pinned clone is reachable; the CI job remains the primary evidence and
   this run is the offline fallback.

   ```sh
   tools/check-libfuturo.sh --fingerprint-control
   ```

   Ends with a `check-libfuturo:` line whose `result=pass` follows
   `fingerprint_restored=`. The hosted `speed` job runs the same-host gate and
   its planted slowdown; run both locally:

   ```sh
   tools/check-speed.sh
   tools/check-speed-mutant.sh
   tools/check-speed-floor.sh
   ```

   Each ends with a `result=pass` line naming its thresholds:
   `check-speed: baseline_revision=38c78d7e48bac74c71dd72760b69787d46f26ee5 ... rt_floor_percent=60 ipf_tolerance_percent=10 result=pass`
   and `check-speed-mutant: ... witness=rt-floor result=pass`. The speed gate
   records a same-host real-time ratio and a deterministic instructions-per-frame
   value against the committed baseline; it does not claim absolute performance
   on every host. The floor check prints `check-speed-floor: ok 60` and fails
   when the value quoted here diverges from the gate's `RT_FLOOR_PERCENT`.

5. **Candidate and archive.** Build the candidate and archive, then read the
   identities from the archive.

   ```sh
   tools/prepare-release.sh
   tar -xzOf dist/admiral64-v0.5.0-linux-x86_64.tar.gz admiral64-v0.5.0-linux-x86_64/PROVENANCE.txt
   ```

   Record `candidate_manifest`, `candidate_source_revision`, `core_sha256` and
   `beacon_crt_sha256`, and note `packaging_revision`.

6. **macOS, Windows and Linux.** Pull requests are gated on Linux only, so a
   release needs its own platforms run for `candidate_source_revision`. Start
   one on a pushed branch or tag that points at that revision, wait for it to
   finish, and then ask for the receipt. Pushing that ref is a separate
   decision.

   ```sh
   gh workflow run platforms.yml --ref BRANCH_OR_TAG
   mkdir -p .local/receipts
   tools/check-platform-gate.sh CANDIDATE_SOURCE_REVISION > .local/receipts/platforms.txt
   ```

   Passes with exit status 0 and a receipt that says `result=pass`. The gate
   also needs Linux: a `public-history.yml` run for the same revision whose
   `ci-required` job succeeded, such as the run for a push to `main` or a tag,
   or one started with `gh workflow run public-history.yml --ref BRANCH_OR_TAG`.
   The macOS, Windows and `ci-required` jobs must all have succeeded; a failed,
   skipped, cancelled or missing job, or a pull request run, does not count.

   The SDL3 desktop front end is deliberately not built on pull requests;
   `platforms-macos` gates it here. Its ROM-dependent tests run only locally,
   through `tools/check-open-inputs.sh --desktop`.

7. **Archive digest against the evidence record.** Read the archive SHA-256
   from the `.sha256` file, not from `PROVENANCE.txt`, and compare it with the
   archive SHA-256 in the evidence record.

   ```sh
   (cd dist && shasum -a 256 -c admiral64-v0.5.0-linux-x86_64.tar.gz.sha256)
   cat dist/admiral64-v0.5.0-linux-x86_64.tar.gz.sha256
   ```

   If it differs from the record, extract both archives and run
   `diff -r` on them. If a member that ran on the Deck differs (the core,
   `beacon.crt`, `admiral64_libretro.info`, `install.sh` or `rollback.sh`),
   qualify again. Otherwise record that the archive was rewrapped.

8. **Build inputs since the candidate.** Compare the candidate's source
   revision with HEAD over the build inputs.

   ```sh
   git diff --quiet CANDIDATE_SOURCE_REVISION HEAD -- src include integrations games tests CMakeLists.txt tools/libretro-builder tools/c64gs tools/check-libretro.sh tools/check-beacon.sh
   ```

   A difference means rebuild the candidate, write new stock receipts and run
   the [replay](deck-qualification.md#11-replay-a-later-candidate) or a new
   physical session. No difference means a rewrap keeps the receipts.

9. **Rights and notices.** `tools/release/RIGHTS.md` states no item that
   awaits an owner decision, and the notices are in the archive listing.

   ```sh
   tar -tzf dist/admiral64-v0.5.0-linux-x86_64.tar.gz
   ```

10. **Receipts against the candidate.** Validate the stock and Deck receipts before the gate.

   ```sh
   tools/check-promotion.sh --check-receipt stock .local/receipts/c64gs-stock-MANIFEST.txt .local/c64gs-candidate
   tools/check-promotion.sh --check-receipt deck .local/receipts/deck-MANIFEST.txt .local/c64gs-candidate
   ```

   Each prints `receipt accepted`. To reuse an earlier physical Deck session,
   check `replay .local/receipts/replay-MANIFEST.txt` here in place of `deck`.

11. **Final archive gate.** Run it on the final archive with the three receipts.

   ```sh
   tools/check-promotion.sh dist/admiral64-v0.5.0-linux-x86_64.tar.gz \
     --stock .local/receipts/c64gs-stock-MANIFEST.txt \
     --deck .local/receipts/deck-MANIFEST.txt \
     --platforms .local/receipts/platforms.txt
   ```

   Prints `eligible`. A pass publishes nothing. With an earlier candidate's
   physical receipt as `--deck`, add `--replay` and check the line that names
   the receipt carried forward. Scripted input and PCM do not prove audible
   speakers or a physical pad; only that carried observation does.

12. **Release notes.** List the evidence: the core and cartridge digests, the
    ES-DE and RetroArch versions, the receipt dates and the platforms run ID. If
    the physical Deck observation was carried forward, say so and name the
    candidate it was made on. Label the release experimental.

## Authorize publication

The maintainer decides whether to publish. This checklist and the scripts it
names do not publish anything, and whatever happens after that decision is
outside this checklist.
