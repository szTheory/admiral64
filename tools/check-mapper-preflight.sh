#!/bin/sh
# The cheap mapper preflight: builds a temporary tree and runs the descriptor,
# bank-mask, reset-retention and differential-matrix cases. It never assumes a
# build directory and never writes tracked source.
#
# Usage: tools/check-mapper-preflight.sh
set -eu
LC_ALL=C
export LC_ALL

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-mapper-preflight.sh' >&2
  exit 2
fi

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)

fail() {
  printf 'check-mapper-preflight: %s\n' "$*" >&2
  exit 1
}

work=$(mktemp -d "${TMPDIR:-/tmp}/a64-mapper-preflight.XXXXXX")
cleanup() {
  rm -rf "$work"
  if [ -e "$work" ]; then
    printf 'check-mapper-preflight: failed to remove work root %s\n' \
      "$work" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

build=${A64_MAPPER_PREFLIGHT_BUILD:-"$work/build"}
log="$work/preflight.log"

if ! {
  cmake -S "$PROJECT_ROOT" -B "$build" -DCMAKE_BUILD_TYPE=Debug &&
    cmake --build "$build" --target native_mapper_test crt_decode_matrix_test \
      --parallel 2
} >"$log" 2>&1; then
  cat "$log" >&2
  fail 'the temporary configure or build failed'
fi

if ! ctest --test-dir "$build" --no-tests=error --output-on-failure \
  --timeout 30 \
  -R '^(native_mapper_preflight|native_mapper_descriptor|crt_decode_matrix)$' \
  >"$log" 2>&1; then
  cat "$log" >&2
  fail 'the mapper preflight cases failed'
fi

printf 'check-mapper-preflight=pass\n'
