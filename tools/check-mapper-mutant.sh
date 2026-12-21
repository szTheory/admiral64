#!/bin/sh
# Proves the differential matrix is load-bearing: the type-first dispatch and
# the classifier's Magic Desk acceptance each fail at a named MATRIX_* witness
# when changed by one line. Only staged copies are mutated; tracked source is
# never written.
#
# Usage: tools/check-mapper-mutant.sh
set -eu
LC_ALL=C
export LC_ALL

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-mapper-mutant.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TRUSTED_DECODE="$PROJECT_ROOT/integrations/libretro/crt_decode.c"
TRUSTED_CLASSIFY="$PROJECT_ROOT/tests/cartridge_classify.c"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-mapper-mutant.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-mapper-mutant: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-mapper-mutant: %s\n' "$*" >&2
  exit 1
}

# stage NAME: a source tree of symlinks with real src/, integrations/libretro/
# and tests/ directories holding its own copies of the two mutated files. The
# copies live in the real parent directories, never through a symlinked one.
stage() {
  source_root="$TASK_ROOT/$1-source"
  mkdir -p "$source_root/src" "$source_root/integrations/libretro" \
    "$source_root/tests"
  ln -s "$PROJECT_ROOT/CMakeLists.txt" "$source_root/CMakeLists.txt"
  ln -s "$PROJECT_ROOT/version.txt" "$source_root/version.txt"
  ln -s "$PROJECT_ROOT/include" "$source_root/include"
  ln -s "$PROJECT_ROOT/tools" "$source_root/tools"
  ln -s "$PROJECT_ROOT/src/machine.c" "$source_root/src/machine.c"
  ln -s "$PROJECT_ROOT/src/cpu6510.c" "$source_root/src/cpu6510.c"
  ln -s "$PROJECT_ROOT/src/sid.c" "$source_root/src/sid.c"
  ln -s "$PROJECT_ROOT/src/machine_internal.h" \
    "$source_root/src/machine_internal.h"
  for file in admiral64_adapter.c crt_decode.h firmware_issue_names.c \
    firmware_issue_names.h libretro.h libretro.exports \
    admiral64_libretro.info; do
    ln -s "$PROJECT_ROOT/integrations/libretro/$file" \
      "$source_root/integrations/libretro/$file"
  done
  cp "$TRUSTED_DECODE" "$source_root/integrations/libretro/crt_decode.c"
  for entry in "$PROJECT_ROOT"/tests/*; do
    base=$(basename -- "$entry")
    if [ "$base" = cartridge_classify.c ]; then
      continue
    fi
    ln -s "$entry" "$source_root/tests/$base"
  done
  cp "$TRUSTED_CLASSIFY" "$source_root/tests/cartridge_classify.c"
}

# run_matrix NAME: build and run only crt_decode_matrix; returns the CTest
# status.
run_matrix() {
  build="$TASK_ROOT/$1-build"
  log="$TASK_ROOT/$1.log"
  if ! {
    cmake -S "$TASK_ROOT/$1-source" -B "$build" -DCMAKE_BUILD_TYPE=Debug \
      -DA64_BUILD_LIBRETRO=OFF &&
      cmake --build "$build" --target crt_decode_matrix_test --parallel 2
  } >"$log" 2>&1; then
    cat "$log" >&2
    fail "$1 did not build"
  fi
  ctest --test-dir "$build" --no-tests=error --verbose --output-on-failure \
    --timeout 30 -R '^crt_decode_matrix$' >"$log" 2>&1
}

# mutant NAME TRUSTED RELATIVE ORIGINAL SED_SCRIPT EXPECTED_WITNESS: copy the
# staged file, change exactly one line and require the named MATRIX_* failure.
# The guard, the failure message and the trailing grep all use
# EXPECTED_WITNESS, so a rule cannot pass by grepping another rule's witness.
mutant() {
  name=$1
  trusted=$2
  relative=$3
  original=$4
  script=$5
  expected_witness=$6

  [ "$(grep -Fc -- "$original" "$trusted")" -eq 1 ] ||
    fail "$name: the line to mutate is missing or ambiguous"
  stage "$name"
  mutated="$TASK_ROOT/$name-source/$relative"
  sed "$script" "$trusted" >"$mutated"
  changed=$(diff "$trusted" "$mutated" |
    awk '/^</ { old += 1 } /^>/ { new += 1 } END { print old + 0, new + 0 }')
  [ "$changed" = '1 1' ] || fail "$name: the mutant did not change one line"

  if run_matrix "$name"; then
    fail "$name: mutant unexpectedly passed crt_decode_matrix"
  fi
  log="$TASK_ROOT/$name.log"
  if grep -E '(^|\*\*\*)Timeout|\*\*\*Exception|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:|Segmentation fault|Abort trap|Subprocess aborted' \
    "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant run timed out or aborted"
  fi
  if ! grep -E -- "$expected_witness" "$log" >/dev/null; then
    cat "$log" >&2
    fail "$name: mutant failed without the $expected_witness witness"
  fi
  printf 'check-mapper-mutant: changed_rule=%s mutant=expected-failure\n' \
    "$name"
  grep -E -- "$expected_witness" "$log"
}

# The type arm must precede the EXROM/GAME pair: disabling it sends a type-19
# image down the (0,1) 8 KiB route, so the type-first witness fails.
mutant type-late \
  "$TRUSTED_DECODE" integrations/libretro/crt_decode.c \
  'if (a64_read_be16(data + 0x16U) == 19U) {' \
  's/if (a64_read_be16(data + 0x16U) == 19U) {/if (0) {/' \
  'FAIL: MATRIX_TYPE_FIRST_MAGIC_DESK_PAIR_HIGH'

# The classifier must accept a valid Magic Desk shape: forcing every type-19
# image to refused-chip makes the two implementations diverge.
mutant classifier-divergence \
  "$TRUSTED_CLASSIFY" tests/cartridge_classify.c \
  'tag = magic_desk_shape_matches(bytes, size) ? "magic-desk" : "refused-chip";' \
  's/tag = magic_desk_shape_matches(bytes, size) ? "magic-desk" : "refused-chip";/tag = "refused-chip";/' \
  'FAIL: MATRIX_(ACCEPTANCE|LAYOUT)_DIVERGENCE'

# The Ocean type arm must precede the EXROM/GAME pair: disabling it sends a
# type-5 image down the (0,1) 8 KiB route, so the type-first witness fails.
mutant ocean-type-late \
  "$TRUSTED_DECODE" integrations/libretro/crt_decode.c \
  'if (a64_read_be16(data + 0x16U) == 5U) {' \
  's/if (a64_read_be16(data + 0x16U) == 5U) {/if (0) {/' \
  'FAIL: MATRIX_TYPE_FIRST_OCEAN_PAIR_HIGH'

# The GS3 type arm must precede the EXROM/GAME pair: disabling it sends a
# type-15 image down the (0,1) 8 KiB route, so the type-first witness fails.
mutant gs3-type-late \
  "$TRUSTED_DECODE" integrations/libretro/crt_decode.c \
  'if (a64_read_be16(data + 0x16U) == 15U) {' \
  's/if (a64_read_be16(data + 0x16U) == 15U) {/if (0) {/' \
  'FAIL: MATRIX_TYPE_FIRST_GS3_PAIR_HIGH'

# The classifier must accept a valid Ocean shape: forcing every type-5 image
# to refused-chip makes the two implementations diverge.
mutant ocean-classifier-divergence \
  "$TRUSTED_CLASSIFY" tests/cartridge_classify.c \
  'tag = ocean_shape_matches(bytes, size) ? "ocean" : "refused-chip";' \
  's/tag = ocean_shape_matches(bytes, size) ? "ocean" : "refused-chip";/tag = "refused-chip";/' \
  'FAIL: MATRIX_(ACCEPTANCE|LAYOUT)_DIVERGENCE'

# The classifier must accept a valid GS3 shape: forcing every type-15 image to
# refused-chip makes the two implementations diverge.
mutant gs3-classifier-divergence \
  "$TRUSTED_CLASSIFY" tests/cartridge_classify.c \
  'tag = gs3_shape_matches(bytes, size) ? "gs3" : "refused-chip";' \
  's/tag = gs3_shape_matches(bytes, size) ? "gs3" : "refused-chip";/tag = "refused-chip";/' \
  'FAIL: MATRIX_(ACCEPTANCE|LAYOUT)_DIVERGENCE'

# The Dinamic type arm must precede the EXROM/GAME pair: disabling it sends a
# type-17 image down the (0,1) 8 KiB route, so the type-first witness fails.
mutant dinamic-type-late \
  "$TRUSTED_DECODE" integrations/libretro/crt_decode.c \
  'if (a64_read_be16(data + 0x16U) == 17U) {' \
  's/if (a64_read_be16(data + 0x16U) == 17U) {/if (0) {/' \
  'FAIL: MATRIX_TYPE_FIRST_DINAMIC_PAIR_HIGH'

# The Zaxxon type arm must precede the EXROM/GAME pair: disabling it sends a
# type-18 image down the (0,0) 16 KiB route, so the type-first witness fails.
mutant zaxxon-type-late \
  "$TRUSTED_DECODE" integrations/libretro/crt_decode.c \
  'if (a64_read_be16(data + 0x16U) == 18U) {' \
  's/if (a64_read_be16(data + 0x16U) == 18U) {/if (0) {/' \
  'FAIL: MATRIX_TYPE_FIRST_ZAXXON_PAIR_LOW'

# The classifier must accept a valid Dinamic shape: forcing every type-17 image
# to refused-chip makes the two implementations diverge.
mutant dinamic-classifier-divergence \
  "$TRUSTED_CLASSIFY" tests/cartridge_classify.c \
  'tag = dinamic_shape_matches(bytes, size) ? "dinamic" : "refused-chip";' \
  's/tag = dinamic_shape_matches(bytes, size) ? "dinamic" : "refused-chip";/tag = "refused-chip";/' \
  'FAIL: MATRIX_(ACCEPTANCE|LAYOUT)_DIVERGENCE'

# The classifier must accept a valid Zaxxon shape: forcing every type-18 image
# to refused-chip makes the two implementations diverge.
mutant zaxxon-classifier-divergence \
  "$TRUSTED_CLASSIFY" tests/cartridge_classify.c \
  'tag = zaxxon_shape_matches(bytes, size) ? "zaxxon" : "refused-chip";' \
  's/tag = zaxxon_shape_matches(bytes, size) ? "zaxxon" : "refused-chip";/tag = "refused-chip";/' \
  'FAIL: MATRIX_(ACCEPTANCE|LAYOUT)_DIVERGENCE'
