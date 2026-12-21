#!/bin/sh
# The inner-loop check, roughly 35-50 seconds: the public-tree check of the
# index, the single release version, the workflow checks, lint at warning level
# over tools/*.sh, the CPU vector fixture digests, the PAL gate, the speed floor,
# the timing mutation, the CPU mutations, the SID mutations and the mapper
# preflight. The mapper preflight's temporary configure and build (about 15-30
# seconds) dominates the added time. It is a fast subset and not a substitute
# for tools/check-release-scripts.sh or the hosted run.
set -eu

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-fast.sh' >&2
  exit 2
fi
if ! command -v shellcheck > /dev/null 2>&1; then
  printf '%s\n' 'check-fast: shellcheck is required (install it, for example with brew or apt); the fast check does not skip linting' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
cd "$PROJECT_ROOT"

LOG=$(mktemp "${TMPDIR:-/tmp}/admiral64-fast.XXXXXX")
cleanup() {
  rm -f "$LOG"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

started=$(date +%s)

# step LABEL COMMAND...: show the output only when the step fails.
step() {
  label=$1
  shift
  step_started=$(date +%s)
  if "$@" > "$LOG" 2>&1; then
    printf 'check-fast: %s ok (%ss)\n' "$label" "$(( $(date +%s) - step_started ))"
  else
    cat "$LOG"
    printf 'check-fast: FAILED at %s\n' "$label"
    exit 1
  fi
}

step public-tree tools/check-public-tree.sh --index
step version tools/check-version.sh
step workflows tools/check-workflows.sh
step release-please tools/check-release-please.sh .github/workflows/release-please.yml
step shellcheck shellcheck -S warning tools/*.sh
step cpu-vectors python3 -I tools/extract-65x02-vectors.py --self-test
step pal tools/check-pal.sh
step speed-floor tools/check-speed-floor.sh
step timing-mutant tools/check-timing-mutant.sh
step cpu-mutant tools/check-cpu-mutant.sh
step sid-mutant tools/check-sid-mutant.sh
step mapper-preflight tools/check-mapper-preflight.sh

printf 'check-fast: ok in %ss (fast subset only, not a substitute for tools/check-release-scripts.sh and the hosted run)\n' \
  "$(( $(date +%s) - started ))"
