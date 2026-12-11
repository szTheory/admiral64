#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
TASK_TMP=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-pal.XXXXXX")

cleanup() {
  rm -rf "$TASK_TMP"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

BUILD_DIR="$TASK_TMP/build"
cd "$PROJECT_ROOT"
cmake -S "$PROJECT_ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$BUILD_DIR" --parallel 2

SELECTED=$(ctest --test-dir "$BUILD_DIR" -N "$@" 2>&1)
printf '%s\n' "$SELECTED"
TOTAL=$(printf '%s\n' "$SELECTED" | sed -n 's/^Total Tests: //p' | tail -n 1)
case "$TOTAL" in
  ''|*[!0-9]*)
    printf '%s\n' 'check-pal: could not determine selected CTest count' >&2
    exit 1
    ;;
  0)
    printf '%s\n' 'check-pal: selected suite contains zero tests' >&2
    exit 1
    ;;
esac
ctest --test-dir "$BUILD_DIR" --verbose --output-on-failure "$@"
