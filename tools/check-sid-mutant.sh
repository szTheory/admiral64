#!/bin/sh
# Proves pal_sid_noise catches a wrong seed, tap, shift direction, clock edge or
# pre-change square: each one-line mutant of a temporary copy of src/sid.c must
# fail at the named noise witness. Tracked source is never written.
set -eu

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-sid-mutant.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TRUSTED_SID="$PROJECT_ROOT/src/sid.c"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-sid-mutant.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-sid-mutant: failed to remove task root %s\n' "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-sid-mutant: %s\n' "$*" >&2
  exit 1
}

# stage NAME: a source tree of symlinks with its own copy of the SID core.
stage() {
  source_root="$TASK_ROOT/$1-source"
  mkdir -p "$source_root/src"
  ln -s "$PROJECT_ROOT/CMakeLists.txt" "$source_root/CMakeLists.txt"
  ln -s "$PROJECT_ROOT/version.txt" "$source_root/version.txt"
  ln -s "$PROJECT_ROOT/include" "$source_root/include"
  ln -s "$PROJECT_ROOT/tests" "$source_root/tests"
  ln -s "$PROJECT_ROOT/integrations" "$source_root/integrations"
  ln -s "$PROJECT_ROOT/src/machine.c" "$source_root/src/machine.c"
  ln -s "$PROJECT_ROOT/src/cpu6510.c" "$source_root/src/cpu6510.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" \
    "$source_root/src/machine_internal.h"
  cp "$TRUSTED_SID" "$source_root/src/sid.c"
}

# run_noise NAME: build and run only pal_sid_noise; returns the CTest status.
run_noise() {
  build="$TASK_ROOT/$1-build"
  log="$TASK_ROOT/$1.log"
  if ! {
    cmake -S "$TASK_ROOT/$1-source" -B "$build" -DCMAKE_BUILD_TYPE=Debug &&
      cmake --build "$build" --target pal_diagnostic_test --parallel 2
  } >"$log" 2>&1; then
    cat "$log" >&2
    fail "$1 did not build"
  fi
  ctest --test-dir "$build" --no-tests=error --verbose --output-on-failure \
    --timeout 20 -R '^pal_sid_noise$' >"$log" 2>&1
}

# mutant NAME ORIGINAL SED_SCRIPT: apply one line and require a named failure.
mutant() {
  name=$1
  original=$2
  script=$3

  [ "$(grep -Fc -- "$original" "$TRUSTED_SID")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/sid.c"
  sed "$script" "$TRUSTED_SID" >"$mutated"
  changed=$(diff "$TRUSTED_SID" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_noise "$name"; then
    fail "$name: mutant unexpectedly passed pal_sid_noise"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! line=$(grep -E -m 1 -o 'sid_noise: mismatch.*' "$log"); then
    cat "$log" >&2
    fail "$name: mutant failed without the sid_noise mismatch witness"
  fi
  printf 'check-sid-mutant: mutant=%s result=expected-failure witness: %s\n' \
    "$name" "$line"
}

stage baseline
if ! run_noise baseline; then
  cat "$TASK_ROOT/baseline.log" >&2
  fail 'trusted pal_sid_noise baseline did not pass'
fi

mutant seed \
  'sid->voices[voice].noise_lfsr = UINT32_C(0x7FFFFE);' \
  's#UINT32_C(0x7FFFFE)#UINT32_C(0x7FFFFD)#'
mutant tap \
  'sr & UINT32_C(0x100000)' \
  's#sr & UINT32_C(0x100000)#sr \& UINT32_C(0x080000)#'
mutant shift-direction \
  '*sr = ((*sr << 1) | bit0) & UINT32_C(0x7FFFFF);' \
  's#\*sr = ((\*sr << 1) | bit0) \& UINT32_C(0x7FFFFF);#*sr = ((*sr >> 1) | (bit0 << 22)) \& UINT32_C(0x7FFFFF);#'
mutant clock \
  '(~before & entry->phase & UINT32_C(0x080000))' \
  's#(~before \& entry->phase \& UINT32_C(0x080000))#(~before \& entry->phase \& UINT32_C(0x040000))#'
mutant prechange-square \
  'return (uint8_t)(a64_sid_voice3_dac12(&machine->sid) >> 4U);' \
  's#return (uint8_t)(a64_sid_voice3_dac12(&machine->sid) >> 4U);#return (machine->sid.voices[2].phase \& UINT32_C(0x00800000)) != 0U ? UINT8_C(0xFF) : UINT8_C(0x00);#'
