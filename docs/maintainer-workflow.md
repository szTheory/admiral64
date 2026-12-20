# Maintainer workflow

## Planning and public Git

The source repo ignores `.planning/`, `.local/` and `.gsd/`. Keep planning in a
separate checkout at `.planning/`. Project maintainers obtain its private
repository URL privately and can clone it into that directory in a fresh source
checkout. OpenGSD can read and write there with `commit_docs: false`. Save it
independently at useful checkpoints. Its seed includes a local save helper.
Review planning before backing it up. Keep credentials, ROMs, firmware, logs,
inventory and machine-specific records in `.local/` or outside both histories.

Install the public Git guards with `git config --local core.hooksPath .githooks`
from the source checkout. The commit guard checks the index. The push guard
checks the complete history of outgoing refs. The GitHub job checks history
without cloning the planning repo. These checks cover reserved paths including
a forced planning gitlink. Review content and staged diffs for sensitive data
in other locations, and keep local inputs out of release staging. CI can detect
a leak after a push, so run the local guards before sending refs. Avoid sweeping
ignored directories with `git clean -xdf`.

Full development and release checks should run from a public-only checkout
with synthetic or rights-cleared inputs. An owner-local gameplay run is a
separate manual check and can yield a minimized public regression without
publishing the original content or log.

## Inner loop and CI

Run the fast check while you work, and the full suite before you push:

```sh
tools/check-fast.sh
```

It takes roughly 35-50 seconds and runs eleven steps: the public-tree check of
the index, the single release version, the workflow checks,
`shellcheck -S warning` over `tools/*.sh`, the CPU vector fixture digests, the
PAL gate, the speed floor, the timing mutation, the CPU mutations, the SID
mutations and the mapper preflight. The mapper preflight's temporary configure
and build, about 15-30 seconds, dominates the added time. It stops at the first
failing step and refuses to run without `shellcheck` rather than skip the lint.
It is not a substitute for `tools/check-release-scripts.sh` or the hosted run.

`tools/check-release-scripts.sh` runs its hermetic cases as parallel shards by
default, each with its own scratch directory, and fails if any shard fails, is
killed, or if the cases that ran differ from `--list`. It ends with
`check-release-scripts: passed N cases`.

- `--list` prints `NUMBER`, a tab and the title of every case, and runs nothing.
- `--case PATTERN` runs only the cases whose title matches the extended regular
  expression. It exits 2 when none does, and it works with every other option.
- `--serial` runs one process in registration order. To reproduce a failure, take
  the number or title from the `not ok N` line and run
  `tools/check-release-scripts.sh --serial --case 'part of the title'`.
- `--jobs N` sets the number of shards, and `--shard I/N` runs one slice.

CI runs every shard with no subset. `tools/check-release-sharding.sh` proves that
the driver catches a failing, killed or missing case, and CI runs it too.

### Hosted runs

Pull requests are gated on Linux only, by `public-history.yml`. Branch
protection needs one status check, `ci-required`, which fails unless every
other job in that workflow succeeded. A new job goes into its `needs` list;
`tools/check-ci-required.sh` fails CI if one is missing.

`platforms.yml` builds and tests on macOS and Windows: weekly when `main` has
changed, on tags, on a pull request that edits the workflow, and on request.
Start a run with:

```sh
gh workflow run platforms.yml --ref <branch or tag>
```

Do not make its jobs required checks: they do not report on other pull
requests. They gate releases instead, through the platforms receipt below.

The SDL3 desktop front end is deliberately not built on pull requests. It is
built in hosted CI only by `platforms-macos`, which gates it at release. Tests
that need firmware are not registered in either workflow: the ROM-dependent
desktop tests run only locally, through `tools/check-open-inputs.sh --desktop`.

### Reusing Docker layers locally

`A64_DOCKER_CACHE_DIR` makes `tools/check-beacon.sh` and `tools/check-c64gs.sh`
(and so `tools/prepare-release.sh`) pass `--cache-from` and `--cache-to
type=local` with `mode=max` under `$A64_DOCKER_CACHE_DIR/libretro-builder` and
`$A64_DOCKER_CACHE_DIR/c64gs`. A Dockerfile edit then rebuilds only the changed
layers, and a cold apt download is not repeated. Unset, the builds are plain.
CI sets it to the Actions cache path.

Exporting a local cache needs a builder with the `docker-container` driver. The
default `docker` driver refuses with `Cache export is not supported for the
docker driver`. Create one, select it for the shell, run the script, and remove
both when you are done:

```sh
docker buildx create --name a64-cache --driver docker-container
export BUILDX_BUILDER=a64-cache
export A64_DOCKER_CACHE_DIR="$PWD/.local/docker-cache"
tools/check-beacon.sh
docker buildx rm a64-cache
rm -rf "$A64_DOCKER_CACHE_DIR"
```

Select the builder with `BUILDX_BUILDER`: the scripts run `docker build`, which
honors the variable but not `docker buildx use`. Keep the directory outside the
tracked tree, as `.local/` is.

## Release candidate and promotion

Build and check a candidate from a committed, clean, public-only checkout:

```sh
tools/prepare-release.sh
```

The command leaves the candidate under `.local/retroarch-candidates/` and the
archive and its `.sha256` under `dist/`. The bytes that ship are the stored
candidate's; promotion never rebuilds them.

Promotion needs three receipts, kept under `.local/receipts/` and outside Git
until sanitized:

- **Stock.** `tools/check-c64gs.sh --stock CANDIDATE_DIR` writes
  `c64gs-stock-MANIFEST.txt` after it passes. An `--authored` run writes its own
  receipt, which the gate refuses. A run removes the earlier receipt for its
  mode and candidate before it checks anything.
- **Deck.** Follow the [Deck qualification runbook](deck-qualification.md): it
  stages the candidate, installs it, runs the Gaming Mode check and fills the
  copy of `tools/release/deck-receipt.txt` with what you observed.
- **Replay.** For a later candidate, `tools/deck-replay.sh` on the Deck writes a
  replay receipt, passed with `--replay`, so the earlier physical receipt can
  stand. The runbook lists the changes that need a new session instead. Scripted
  PCM does not prove audible speakers or a physical pad.
- **Platforms.** `tools/check-platform-gate.sh REVISION > FILE` writes it when,
  for the candidate's source revision, a platforms run passed on both macOS and
  Windows and a `public-history.yml` run passed `ci-required` on Linux. Pull
  request runs do not count.

Check a receipt against the candidate before the gate sees it. The helper runs
the gate's own receipt decision and refuses placeholders and any receipt that
names another revision or manifest:

```sh
tools/check-promotion.sh --check-receipt stock .local/receipts/c64gs-stock-MANIFEST.txt .local/c64gs-candidate
tools/check-promotion.sh --check-receipt deck .local/receipts/deck-MANIFEST.txt .local/c64gs-candidate
```

Then ask the gate:

```sh
tools/check-promotion.sh dist/admiral64-v0.5.0-linux-x86_64.tar.gz \
  --stock .local/receipts/c64gs-stock-MANIFEST.txt \
  --deck .local/receipts/deck-MANIFEST.txt \
  --platforms .local/receipts/platforms.txt
```

It refuses unless the stock and Deck receipts say `result=pass` with
`firmware=stock` and name the core and cartridge digests inside that archive
(a carried Deck receipt instead needs a replay receipt that names them),
and the platforms receipt says `result=pass` for the archive's candidate source
revision. Receipts are self-attested: the gate prevents mistakes, not forgery. A passing gate
publishes nothing, and publication needs separate authorization. The
[release checklist](release-checklist.md) lists the maintainer steps and ends
at that authorization. Any change to
the core or cartridge bytes requires a new stock receipt and a new replay or
Deck receipt. The provenance of the
bundled material is recorded in
[`tools/release/RIGHTS.md`](../tools/release/RIGHTS.md).
