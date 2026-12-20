#!/bin/sh
# Proves cpu_vectors catches a wrong result, a wrong cycle count and a wrong
# bus address: each one-line mutant of a temporary copy of src/cpu6510.c must
# fail at its named witness. Tracked source is never written.
set -eu

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-cpu-mutant.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TRUSTED_CPU="$PROJECT_ROOT/src/cpu6510.c"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cpu-mutant.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-cpu-mutant: failed to remove task root %s\n' "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-cpu-mutant: %s\n' "$*" >&2
  exit 1
}

# stage NAME: a source tree of symlinks with its own copy of the CPU core.
stage() {
  source_root="$TASK_ROOT/$1-source"
  mkdir -p "$source_root/src"
  ln -s "$PROJECT_ROOT/CMakeLists.txt" "$source_root/CMakeLists.txt"
  ln -s "$PROJECT_ROOT/version.txt" "$source_root/version.txt"
  ln -s "$PROJECT_ROOT/include" "$source_root/include"
  ln -s "$PROJECT_ROOT/tests" "$source_root/tests"
  ln -s "$PROJECT_ROOT/integrations" "$source_root/integrations"
  ln -s "$PROJECT_ROOT/src/machine.c" "$source_root/src/machine.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" \
    "$source_root/src/machine_internal.h"
  ln -s "$PROJECT_ROOT/src/sid.c" "$source_root/src/sid.c"
  cp "$TRUSTED_CPU" "$source_root/src/cpu6510.c"
}

# run_vectors NAME: build and run only cpu_vectors; returns the CTest status.
run_vectors() {
  build="$TASK_ROOT/$1-build"
  log="$TASK_ROOT/$1.log"
  if ! {
    cmake -S "$TASK_ROOT/$1-source" -B "$build" -DCMAKE_BUILD_TYPE=Debug &&
      cmake --build "$build" --target cpu_vectors_test --parallel 2
  } >"$log" 2>&1; then
    cat "$log" >&2
    fail "$1 did not build"
  fi
  ctest --test-dir "$build" --no-tests=error --verbose --output-on-failure \
    --timeout 10 -R '^cpu_vectors$' >"$log" 2>&1
}

# mutant NAME ORIGINAL SED_SCRIPT OPCODE FIELD
mutant() {
  name=$1
  original=$2
  script=$3
  witness="FAIL: CPU_VECTOR opcode=\\\$$4 case=[0-9a-f ]+ field=$5 "

  [ "$(grep -Fc -- "$original" "$TRUSTED_CPU")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/cpu6510.c"
  sed "$script" "$TRUSTED_CPU" >"$mutated"
  changed=$(diff "$TRUSTED_CPU" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_vectors "$name"; then
    fail "$name: mutant unexpectedly passed cpu_vectors"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! line=$(grep -E -m 1 -o -- "$witness.*" "$log"); then
    cat "$log" >&2
    fail "$name: mutant failed without its witness opcode=\$$4 field=$5"
  fi
  printf 'check-cpu-mutant: mutant=%s result=expected-failure witness: %s\n' \
    "$name" "$line"
}

stage baseline
if ! run_vectors baseline; then
  cat "$TASK_ROOT/baseline.log" >&2
  fail 'trusted cpu_vectors baseline did not pass'
fi

mutant decimal-result \
  'adjusted = flag_sum >= 160U ? flag_sum + 96U : flag_sum;' \
  's/flag_sum >= 160U ?/flag_sum >= 176U ?/' \
  69 a
mutant page-cross-cycles \
  'if (provisional != cpu->effective_address) {' \
  's/if (provisional != cpu->effective_address) {/if (cpu->opcode != 0U) {/' \
  BD cycles
mutant rti-dummy-address \
  'const uint8_t rti_dummy_sp = cpu->sp;' \
  's/rti_dummy_sp = cpu->sp;/rti_dummy_sp = (uint8_t)(cpu->sp + 1U);/' \
  40 bus
