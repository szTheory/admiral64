#!/bin/sh
# Prove the seven committed decode headers are load-bearing. Each capture
# script is staged with a copy of its committed header, one byte of that header
# is flipped, and the script's own --check must fail with the named mismatch
# message rather than a timeout or crash. The baseline for every table is the
# unmutated --check the CI job runs immediately before this harness. Tracked
# files are never written and nothing is written under the checkout.
set -eu

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-capture-mutant.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-capture-mutant.XXXXXX")
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-capture-mutant: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-capture-mutant: %s\n' "$*" >&2
  exit 1
}

command -v docker >/dev/null 2>&1 ||
  fail 'docker is required for the pinned VICE 3.9 capture'
docker image inspect "$VICE_IMAGE" >/dev/null 2>&1 ||
  fail "the pinned image $VICE_IMAGE is not present"
if [ -z "${A64_OPEN_ROMS_DIR:-}" ] || [ ! -d "$A64_OPEN_ROMS_DIR" ]; then
  fail 'set A64_OPEN_ROMS_DIR to the staged open-roms directory'
fi

# mutate_one_byte FILE: flip the first hex digit of the first emitted table
# byte. The arrays are the only lines that begin with four spaces and 0x, so a
# byte in a comment is never touched.
mutate_one_byte() {
  file=$1
  awk '
    !done && /^    0x[0-9A-F]/ {
      first = substr($0, 7, 1)
      if (first == "0") first = "1"
      else first = "0"
      print substr($0, 1, 6) first substr($0, 8)
      done = 1
      next
    }
    { print }
  ' "$file" >"$file.mutated" || return 1
  mv "$file.mutated" "$file"
}

# check_table NAME SCRIPT HEADER: stage the capture script and its committed
# header, flip one header byte, and require the script's own --check mismatch.
check_table() {
  name=$1
  script=$2
  header=$3
  tree="$TASK_ROOT/$name"
  log="$TASK_ROOT/$name.log"
  mkdir -p "$tree/tools" "$tree/tests/fixtures"
  cp "$PROJECT_ROOT/tools/$script" "$tree/tools/$script"
  cp "$PROJECT_ROOT/tests/fixtures/$header" "$tree/tests/fixtures/$header"
  cp "$PROJECT_ROOT/tests/fixtures/$header" "$TASK_ROOT/$name.orig"
  mutate_one_byte "$tree/tests/fixtures/$header" ||
    fail "$name: could not mutate the committed header"
  changed=$(cmp -l "$TASK_ROOT/$name.orig" "$tree/tests/fixtures/$header" |
    wc -l | tr -d '[:space:]')
  [ "$changed" = 1 ] ||
    fail "$name: the mutation did not change exactly one byte"

  if sh "$tree/tools/$script" --check >"$log" 2>&1; then
    cat "$log" >&2
    fail "$name: the perturbed header passed --check"
  fi
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: the mutant failed for a timeout or crash, not the mismatch"
  fi
  witness="the fresh capture differs from tests/fixtures/$header"
  if ! grep -F "$witness" "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: the mutant failed without the expected mismatch message"
  fi
  printf 'check-capture-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
    "$name"
  grep -F "$witness" "$log"
}

check_table cartridge-decode-8k \
  capture-cartridge-decode.sh cartridge_decode.h
check_table cartridge-decode-ultimax \
  capture-cartridge-decode-ultimax.sh cartridge_decode_ultimax.h
check_table cartridge-decode-magic-desk \
  capture-cartridge-decode-magic-desk.sh cartridge_decode_magic_desk.h
check_table cartridge-decode-ocean \
  capture-cartridge-decode-ocean.sh cartridge_decode_ocean.h
check_table cartridge-decode-gs3 \
  capture-cartridge-decode-gs3.sh cartridge_decode_gs3.h
check_table cartridge-decode-dinamic \
  capture-cartridge-decode-dinamic.sh cartridge_decode_dinamic.h
check_table cartridge-decode-zaxxon \
  capture-cartridge-decode-zaxxon.sh cartridge_decode_zaxxon.h
