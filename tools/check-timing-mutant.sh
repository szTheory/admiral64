#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-timing-mutant.XXXXXX")
CHILD_PID=

cleanup() {
  if [ -n "$CHILD_PID" ]; then
    kill "$CHILD_PID" 2>/dev/null || true
    wait "$CHILD_PID" 2>/dev/null || true
    CHILD_PID=
  fi
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-timing-mutant: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-timing-mutant: %s\n' "$*" >&2
  exit 1
}

stage_source_tree() {
  source_root=$1
  machine_file=$2
  mkdir -p "$source_root/src"
  ln -s "$PROJECT_ROOT/CMakeLists.txt" "$source_root/CMakeLists.txt"
  ln -s "$PROJECT_ROOT/version.txt" "$source_root/version.txt"
  ln -s "$PROJECT_ROOT/include" "$source_root/include"
  ln -s "$PROJECT_ROOT/tests" "$source_root/tests"
  # CMakeLists names the committed fixture script, so the staged tree needs it.
  ln -s "$PROJECT_ROOT/tools" "$source_root/tools"
  ln -s "$PROJECT_ROOT/integrations" "$source_root/integrations"
  ln -s "$machine_file" "$source_root/src/machine.c"
  ln -s "$PROJECT_ROOT/src/cpu6510.c" "$source_root/src/cpu6510.c"
  ln -s "$PROJECT_ROOT/src/sid.c" "$source_root/src/sid.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" \
    "$source_root/src/machine_internal.h"
}

TRUSTED_SOURCE="$TASK_ROOT/trusted-source"
MUTATED_SOURCE="$TASK_ROOT/mutated-source"
NORMAL_BUILD="$TASK_ROOT/normal-build"
MUTATED_BUILD="$TASK_ROOT/mutated-build"
TRUSTED_MACHINE="$PROJECT_ROOT/src/machine.c"
MUTATED_MACHINE="$TASK_ROOT/machine-mutated.c"
NORMAL_LOG="$TASK_ROOT/normal-test.log"
MUTATED_LOG="$TASK_ROOT/mutated-test.log"
ORIGINAL_RULE='static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(12);'
MUTATED_RULE='static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(13);'

[ "$(grep -Fc "$ORIGINAL_RULE" "$TRUSTED_MACHINE")" -eq 1 ] ||
  fail 'trusted BA boundary is missing or ambiguous'
stage_source_tree "$TRUSTED_SOURCE" "$TRUSTED_MACHINE"
sed 's/static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(12);/static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(13);/' \
  "$TRUSTED_MACHINE" >"$MUTATED_MACHINE"
[ "$(grep -Fc "$MUTATED_RULE" "$MUTATED_MACHINE")" -eq 1 ] ||
  fail 'mutant did not contain exactly one BA boundary change'
[ "$(grep -Fc "$ORIGINAL_RULE" "$MUTATED_MACHINE" || true)" -eq 0 ] ||
  fail 'mutant retained the original BA boundary'
DIFF_LINES=$(diff -u "$TRUSTED_MACHINE" "$MUTATED_MACHINE" | \
  awk '/^[-+][^+-]/ { count += 1 } END { print count + 0 }' || true)
[ "$DIFF_LINES" -eq 2 ] || fail 'mutant changed more than the BA threshold'
stage_source_tree "$MUTATED_SOURCE" "$MUTATED_MACHINE"

cmake -S "$TRUSTED_SOURCE" -B "$NORMAL_BUILD" \
  -DCMAKE_BUILD_TYPE=Debug
cmake --build "$NORMAL_BUILD" --parallel 2
SELECTED=$(ctest --test-dir "$NORMAL_BUILD" -N -R '^pal_cpu_vic$' 2>&1)
printf '%s\n' "$SELECTED"
TOTAL=$(printf '%s\n' "$SELECTED" | \
  sed -n 's/^Total Tests: //p' | tail -n 1)
[ "$TOTAL" = 1 ] || fail "trusted run selected ${TOTAL:-unknown} tests"
if ! ctest --test-dir "$NORMAL_BUILD" --verbose \
  --output-on-failure --timeout 10 -R '^pal_cpu_vic$' >"$NORMAL_LOG" 2>&1; then
  cat "$NORMAL_LOG" >&2
  fail 'trusted pal_cpu_vic baseline did not pass'
fi

cmake -S "$MUTATED_SOURCE" -B "$MUTATED_BUILD" \
  -DCMAKE_BUILD_TYPE=Debug
cmake --build "$MUTATED_BUILD" --parallel 2
MUTATED_SELECTED=$(ctest --test-dir "$MUTATED_BUILD" -N \
  -R '^pal_cpu_vic$' 2>&1)
printf '%s\n' "$MUTATED_SELECTED"
MUTATED_TOTAL=$(printf '%s\n' "$MUTATED_SELECTED" | \
  sed -n 's/^Total Tests: //p' | tail -n 1)
[ "$MUTATED_TOTAL" = 1 ] || fail "mutant run selected ${MUTATED_TOTAL:-unknown} tests"
if ctest --test-dir "$MUTATED_BUILD" --verbose \
  --output-on-failure --timeout 10 -R '^pal_cpu_vic$' >"$MUTATED_LOG" 2>&1; then
  fail 'one-cycle BA mutant unexpectedly passed pal_cpu_vic'
fi
if ! grep -F 'FAIL: PAL_VIC_BA_CYCLE_12' "$MUTATED_LOG" >/dev/null; then
  cat "$MUTATED_LOG" >&2
  fail 'mutant failed without the designated cycle-12 witness'
fi
if grep -E '(^|\*\*\*)Timeout|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
  "$MUTATED_LOG" >/dev/null; then
  cat "$MUTATED_LOG" >&2
  fail 'mutant run timed out or aborted after an unexpected runtime failure'
fi

printf 'check-timing-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
  "$MUTATED_RULE"
grep -F 'FAIL: PAL_VIC_BA_CYCLE_12' "$MUTATED_LOG"
