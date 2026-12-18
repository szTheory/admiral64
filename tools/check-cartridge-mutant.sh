#!/bin/sh
# Proves native_cartridge_decode is load-bearing: the 16 KiB ROMH allocation
# gate and the HIRAM-only ROMH read gate each fail at the named
# DECODE_A000_PORT_2 witness when changed by one line. Tracked source is never
# written.
set -eu

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-cartridge-mutant.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TRUSTED_MACHINE="$PROJECT_ROOT/src/machine.c"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-mutant.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-cartridge-mutant: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-cartridge-mutant: %s\n' "$*" >&2
  exit 1
}

# stage NAME: a source tree of symlinks with its own copy of the machine core.
stage() {
  source_root="$TASK_ROOT/$1-source"
  mkdir -p "$source_root/src"
  ln -s "$PROJECT_ROOT/CMakeLists.txt" "$source_root/CMakeLists.txt"
  ln -s "$PROJECT_ROOT/include" "$source_root/include"
  ln -s "$PROJECT_ROOT/tests" "$source_root/tests"
  ln -s "$PROJECT_ROOT/src/cpu6510.c" "$source_root/src/cpu6510.c"
  ln -s "$PROJECT_ROOT/src/sid.c" "$source_root/src/sid.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" \
    "$source_root/src/machine_internal.h"
  cp "$TRUSTED_MACHINE" "$source_root/src/machine.c"
}

# run_decode NAME: build and run only native_cartridge_decode; returns the
# CTest status.
run_decode() {
  build="$TASK_ROOT/$1-build"
  log="$TASK_ROOT/$1.log"
  if ! {
    cmake -S "$TASK_ROOT/$1-source" -B "$build" -DCMAKE_BUILD_TYPE=Debug &&
      cmake --build "$build" --target native_cartridge_test --parallel 2
  } >"$log" 2>&1; then
    cat "$log" >&2
    fail "$1 did not build"
  fi
  ctest --test-dir "$build" --no-tests=error --verbose --output-on-failure \
    --timeout 10 -R '^native_cartridge_decode$' >"$log" 2>&1
}

# mutant NAME ORIGINAL SED_SCRIPT: apply one line and require the named
# DECODE_A000_PORT_2 failure.
mutant() {
  name=$1
  original=$2
  script=$3

  [ "$(grep -Fc -- "$original" "$TRUSTED_MACHINE")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/src/machine.c"
  sed "$script" "$TRUSTED_MACHINE" >"$mutated"
  changed=$(diff "$TRUSTED_MACHINE" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_decode "$name"; then
    fail "$name: mutant unexpectedly passed native_cartridge_decode"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! grep -F 'FAIL: DECODE_A000_PORT_2' "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant failed without the DECODE_A000_PORT_2 witness"
  fi
  printf 'check-cartridge-mutant: changed_rule=%s baseline=pass mutant=expected-failure\n' \
    "$name"
  grep -F 'FAIL: DECODE_A000_PORT_2' "$log"
}

stage baseline
if ! run_decode baseline; then
  cat "$TASK_ROOT/baseline.log" >&2
  fail 'trusted native_cartridge_decode baseline did not pass'
fi

# A 16 KiB image allocates no ROMH: the boot still qualifies, but $A000 stays
# RAM. Anchor on the preceding memcpy (unique to this site) so the identical
# validation gate in a64_machine_boot_cartridge_image is not also changed.
mutant no-romh-alloc \
  'memcpy(candidate->bus.roml, image->roml.data, A64_ROML_ROM_BYTES);' \
  '/memcpy(candidate->bus.roml, image->roml.data, A64_ROML_ROM_BYTES);/{
n
s/if (image->layout == A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K) {/if (0) {/
}'

# ROMH is gated on LORAM as well as HIRAM: only $01 ports 2 and 6 change.
mutant romh-hiram-only \
  'machine->bus.romh != NULL && hiram != 0U' \
  's/machine->bus.romh != NULL && hiram != 0U/machine->bus.romh != NULL \&\& loram != 0U \&\& hiram != 0U/'
