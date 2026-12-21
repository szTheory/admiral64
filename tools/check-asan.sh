#!/bin/sh
# The ASan/UBSan boundary gate: a temporary build with the address and
# undefined-behavior sanitizers runs the banked, preflight, latch, Zaxxon,
# differential-matrix and the Dinamic and Zaxxon fixture cases. It is a phase
# gate, never part of the fast check.
#
# Usage: tools/check-asan.sh
set -eu
LC_ALL=C
export LC_ALL

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-asan.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)

fail() {
  printf 'check-asan: %s\n' "$*" >&2
  exit 1
}

work=$(mktemp -d "${TMPDIR:-/tmp}/a64-asan.XXXXXX")
cleanup() {
  rm -rf "$work"
  if [ -e "$work" ]; then
    printf 'check-asan: failed to remove work root %s\n' "$work" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

build="$work/build"
log="$work/asan.log"

if ! {
  cmake -S "$PROJECT_ROOT" -B "$build" -DCMAKE_BUILD_TYPE=Debug \
    -DCMAKE_C_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
    -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined' &&
    cmake --build "$build" --target native_mapper_test crt_decode_matrix_test \
      native_cartridge_test --parallel 2
} >"$log" 2>&1; then
  cat "$log" >&2
  fail 'the sanitizer configure or build failed'
fi

if ! ctest --test-dir "$build" --no-tests=error --output-on-failure \
  --timeout 60 \
  -R '^(native_mapper_banked|native_mapper_preflight|native_mapper_latch|native_mapper_zaxxon|crt_decode_matrix|native_cartridge_decode|native_cartridge_ocean|native_cartridge_gs3|native_cartridge_dinamic|native_cartridge_zaxxon)$' \
  >"$log" 2>&1; then
  cat "$log" >&2
  fail 'a sanitizer case failed'
fi

if grep -E 'AddressSanitizer|UndefinedBehaviorSanitizer|runtime error|heap-buffer-overflow' \
  "$log" >/dev/null; then
  cat "$log" >&2
  fail 'the sanitizer log contains a diagnostic'
fi

printf 'check-asan=pass\n'
