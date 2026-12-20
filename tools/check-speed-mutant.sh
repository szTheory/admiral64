#!/bin/sh
# Prove the speed gate catches a real slowdown. The trusted tree must pass the
# gate, and a tree whose only change is one planted block-scoped volatile spin
# loop at the opcode-fetch site must fail with the designated real-time witness,
# not a compile, timeout or runtime failure.
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-speed-mutant.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-speed-mutant: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-speed-mutant: %s\n' "$*" >&2
  exit 1
}

# stage_source_tree ROOT CPU6510_FILE: symlink the real tree into ROOT and use
# CPU6510_FILE in place of the real fetch implementation.
stage_source_tree() {
  root=$1
  cpu_file=$2
  mkdir -p "$root/src"
  ln -s "$PROJECT_ROOT/include" "$root/include"
  ln -s "$PROJECT_ROOT/tests" "$root/tests"
  ln -s "$PROJECT_ROOT/src/machine.c" "$root/src/machine.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" "$root/src/machine_internal.h"
  if [ -e "$PROJECT_ROOT/src/sid.c" ]; then
    ln -s "$PROJECT_ROOT/src/sid.c" "$root/src/sid.c"
  fi
  ln -s "$cpu_file" "$root/src/cpu6510.c"
}

TRUSTED_SOURCE="$TASK_ROOT/trusted-source"
MUTATED_SOURCE="$TASK_ROOT/mutated-source"
TRUSTED_CPU="$PROJECT_ROOT/src/cpu6510.c"
MUTATED_CPU="$TASK_ROOT/cpu6510-mutated.c"
TRUSTED_LOG="$TASK_ROOT/trusted-speed.log"
MUTATED_LOG="$TASK_ROOT/mutated-speed.log"
ORIGINAL_RULE='      decode_opcode(cpu);'
MUTATED_RULE='      decode_opcode(cpu); { volatile unsigned spin = 256U; while (spin-- > 0U) { } }'

# One exact fetch line, replaced by the same line followed by a one-line,
# block-scoped volatile spin loop. The line must be unique in the trusted tree.
[ "$(grep -Fxc "$ORIGINAL_RULE" "$TRUSTED_CPU")" -eq 1 ] ||
  fail 'the trusted opcode-fetch line is missing or ambiguous'
sed "s/^      decode_opcode(cpu);\$/      decode_opcode(cpu); { volatile unsigned spin = 256U; while (spin-- > 0U) { } }/" \
  "$TRUSTED_CPU" > "$MUTATED_CPU"
[ "$(grep -Fxc "$MUTATED_RULE" "$MUTATED_CPU")" -eq 1 ] ||
  fail 'the mutant does not carry exactly one planted spin loop'
[ "$(grep -Fxc "$ORIGINAL_RULE" "$MUTATED_CPU" || true)" -eq 0 ] ||
  fail 'the mutant retained the original fetch line'
DIFF_LINES=$(diff -u "$TRUSTED_CPU" "$MUTATED_CPU" | \
  awk '/^[-+][^+-]/ { count += 1 } END { print count + 0 }' || true)
[ "$DIFF_LINES" -eq 2 ] ||
  fail 'the mutant changed more than the one fetch line'

stage_source_tree "$TRUSTED_SOURCE" "$TRUSTED_CPU"
stage_source_tree "$MUTATED_SOURCE" "$MUTATED_CPU"

if ! A64_SPEED_SOURCE_ROOT="$TRUSTED_SOURCE" \
  "$PROJECT_ROOT/tools/check-speed.sh" > "$TRUSTED_LOG" 2>&1; then
  cat "$TRUSTED_LOG" >&2
  fail 'the trusted tree failed the speed gate'
fi
if ! grep -F 'result=pass' "$TRUSTED_LOG" > /dev/null; then
  cat "$TRUSTED_LOG" >&2
  fail 'the trusted gate did not print a pass result line'
fi

if A64_SPEED_SOURCE_ROOT="$MUTATED_SOURCE" \
  "$PROJECT_ROOT/tools/check-speed.sh" > "$MUTATED_LOG" 2>&1; then
  cat "$MUTATED_LOG" >&2
  fail 'the planted slowdown passed the speed gate'
fi
if ! grep -F 'check-speed: real-time multiple below floor' \
  "$MUTATED_LOG" > /dev/null; then
  cat "$MUTATED_LOG" >&2
  fail 'the mutant failed without the designated real-time witness'
fi
if grep -E '(^|::)timeout|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted|failed to compile' \
  "$MUTATED_LOG" > /dev/null; then
  cat "$MUTATED_LOG" >&2
  fail 'the mutant failed for a compile, timeout or runtime reason'
fi

grep -F 'check-speed: real-time multiple below floor' "$MUTATED_LOG"
printf 'check-speed-mutant: changed_rule=%s baseline=pass mutant=expected-failure witness=rt-floor result=pass\n' \
  "$MUTATED_RULE"
