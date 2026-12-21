# Releasing

Every milestone ends with a published GitHub Release from a green `main`. The
release is automated; the only owner step is a fresh Deck observation when the
carried paths change.

## The flow

1. **Land work by pull request.** Every phase branch merges to `main` through a
   PR. The PR title must be a Conventional Commits subject; the required checks
   are `ci-required` and `PR title`.
2. **release-please opens the release PR.** On a push to `main`, a `feat:` or
   `fix:` makes release-please open `chore(main): release X.Y.Z`. It bumps
   `version.txt` and `CHANGELOG.md`. The action exposes `pr` as a JSON object
   string, so the `sync` job parses the release PR number from that JSON with
   `tools/release-please-pr.sh` and runs only when `prs_created` is `true`. It
   then runs `tools/set-version.sh` to update the `.info`, the bundle README and
   rights titles, and every archive-name example, and arms auto-merge. The sync
   excludes `release/receipts/`, so a published release's notes are never
   rewritten while the current version sites are still updated. The PR's final
   head is green.
3. **Merging creates the draft and the tag.** release-please creates a draft
   release and the `vX.Y.Z` tag at the release PR's merge commit.
4. **The release workflow publishes.** It verifies the tag binding, the
   committed receipts, rights coverage and the supplied archive digest, attests
   the assets, publishes the draft as an experimental prerelease, and
   re-downloads the result.
5. **The daily verifier re-checks it.** `verify-published-release.yml` runs at
   06:17 UTC, re-downloads the newest release, checks the digests and the
   attestation, and opens or updates one `release-drift` issue on failure. The
   next green run closes it.

## The first managed release

The `v0.5.0` tag is at `542c9b5`. The landing merge commit `5f70be5` is after
it and carries the v0.9 `feat:` title, so a release-please run at this baseline
proposes `0.6.0` with that feature in its changelog even though the feature
shipped in 0.5.0. The workflow stays dispatch-only until the next milestone's
first real `feat:`; drop the v0.9 landing line from the release PR's changelog
before merging it. A `bootstrap-sha` or `last-release-sha` does not change this
because release-please anchors on the latest release tag.

## The one owner step

Hosted CI cannot run stock firmware or a Steam Deck. When a candidate changes a
`CARRY_PATHS` file, record a fresh physical Deck receipt:

```sh
tools/check-c64gs.sh --stock <candidate-dir>
# Play the frozen archive on the Deck in Gaming Mode, then fill the receipt:
#   .local/receipts/deck-<manifest>.prefilled.txt
tools/check-promotion.sh --check-receipt deck <receipt> <candidate-dir>
```

Commit the sanitized receipts and `EVIDENCE.md` under
`release/receipts/vX.Y.Z/`. They contain digests, dates, host labels and
versions only; `tools/check-receipts-sanitized.sh` refuses an owner path.

## Publishing a frozen archive

When the archive is supplied rather than rebuilt (the 0.5.0 path):

```sh
gh release create vX.Y.Z --draft --prerelease --target <sha> \
  --notes-file release/receipts/vX.Y.Z/RELEASE-NOTES.md
gh release upload vX.Y.Z dist/admiral64-vX.Y.Z-linux-x86_64.tar.gz \
  dist/admiral64-vX.Y.Z-linux-x86_64.tar.gz.sha256
gh workflow run release.yml --ref main \
  -f tag=vX.Y.Z \
  -f source_sha=<sha> \
  -f expected_archive_sha256=<digest> \
  -f mode=frozen \
  -f source_release_id=<draft id>
```

The workflow downloads the draft, verifies the digest, receipts, rights
coverage and tag binding, then publishes. It never rebuilds a frozen archive.
`mode=build` rebuilds with `tools/prepare-release.sh` and is for the day the
archive is cross-host reproducible; it is not today.

## Rehearsal

Dispatch with `rehearsal=true` and a `rehearsal-<run>-<attempt>` tag. The
workflow publishes a throwaway prerelease, verifies it, and deletes the release
and tag. Run it before enabling immutable releases.

## Tag policy

- `vX.Y.Z` — a published release only.
- `rc-<version>-<n>` — a release candidate; never a release.
- `rehearsal-<run>-<attempt>` — a throwaway rehearsal.
- `milestone-vX.Y` — a milestone marker, never a release.

Hyphens, not slashes: GitHub's `*` tag filter does not cross `/`. The
`tag-namespace` ruleset blocks a new `vX.Y` tag. The local `v0.7`, `v0.8` and
`v0.9` tags are historical and must not be pushed.

## Release App

release-please needs a GitHub App token: a PR or tag created with
`GITHUB_TOKEN` starts no workflow. The App (`admiral64-release-4fed3c`) is
installed on this repository with contents, pull-requests and issues write.
Its client ID is the `RELEASE_APP_CLIENT_ID` variable and its private key is
the `RELEASE_APP_PRIVATE_KEY` secret. To recreate it, run
`tools/setup-release-app.sh` and follow its two browser clicks.

Prove the wiring without opening a release PR:

```sh
gh workflow run release-please.yml --ref main -f dry_run=true
```

The push trigger is enabled: the v0.11 evidence is committed and the 0.6.0
release is due, so a push to `main` runs release-please. Commits after the
release merge use only hidden types (`chore:`, `docs:`, `test:`, `ci:`,
`build:`, `refactor:`), so they never open another release PR; a `feat:` or
`fix:` after the merge would propose the next version.

## Recovery

- A failed release stays a draft; re-run the release workflow. It reuses the
  draft and refuses an asset whose digest differs.
- A published asset is immutable. A defect is fixed by a new version; never
  replace the assets in place.
- `RELEASE_AUTOPUBLISH=false` pauses publication without disabling the
  workflow; the release stays a draft. `gh workflow disable release.yml` is the
  hard stop.
- The milestone is not closed until `tools/milestone-close.sh` passes.
