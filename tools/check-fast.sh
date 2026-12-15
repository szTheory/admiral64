#!/bin/sh
# The inner-loop check, about 10 seconds: the public-tree check of the index,
# lint at warning level over tools/*.sh, the PAL gate and the timing
# mutation. It is a fast subset and not a substitute for
# tools/check-release-scripts.sh or the hosted run.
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
step shellcheck shellcheck -S warning tools/*.sh
step pal tools/check-pal.sh
step timing-mutant tools/check-timing-mutant.sh

printf 'check-fast: ok in %ss (fast subset only, not a substitute for tools/check-release-scripts.sh and the hosted run)\n' \
  "$(( $(date +%s) - started ))"
