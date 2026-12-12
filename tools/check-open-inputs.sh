#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-open-inputs.XXXXXX")

cleanup() {
  result=$?
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-open-inputs: failed to remove task root %s\n' \
      "$TASK_ROOT" >&2
    exit 1
  fi
  exit "$result"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-open-inputs: %s\n' "$*" >&2
  exit 1
}

[ "$#" -eq 1 ] || fail 'usage: tools/check-open-inputs.sh --boot|--play'
MODE=$1
case "$MODE" in
  --boot|--play) ;;
  *) fail 'usage: tools/check-open-inputs.sh --boot|--play' ;;
esac

OPEN_ROMS_COMMIT=ad178dbe4d48cd6a317737a8e0e7e662f7e33d32
ASSET_URL=https://raw.githubusercontent.com/MEGA65/open-roms/$OPEN_ROMS_COMMIT/bin

sha256_file() {
  asset_path=$1
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$asset_path" | awk '{ print $1 }'
  elif command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$asset_path" | awk '{ print $1 }'
  else
    fail 'neither shasum nor sha256sum is available'
  fi
}

fetch_role() {
  role_name=$1
  role_bytes=$2
  role_sha256=$3
  role_path="$TASK_ROOT/$role_name"
  curl --fail --location --silent --show-error \
    --connect-timeout 10 --max-time 30 --max-filesize "$role_bytes" \
    -o "$role_path" "$ASSET_URL/$role_name" || \
    fail "HTTPS fetch failed for $role_name"
  actual_bytes=$(wc -c < "$role_path" | tr -d '[:space:]')
  [ "$actual_bytes" = "$role_bytes" ] || \
    fail "$role_name has $actual_bytes bytes; expected $role_bytes"
  actual_sha256=$(sha256_file "$role_path")
  [ "$actual_sha256" = "$role_sha256" ] || \
    fail "$role_name SHA-256 mismatch: $actual_sha256"
  printf 'check-open-inputs: verified %s bytes=%s sha256=%s\n' \
    "$role_name" "$actual_bytes" "$actual_sha256"
}

fetch_role basic_generic.rom 8192 \
  54a1464b4b27c9dc61bbd62a818fdd12ec99af9089111005a5add0ad0e6bd5ec
fetch_role kernal_generic.rom 8192 \
  88e86ed3d0c710edab8f90ad146faa8de1ead11f43494b176c7b54724ca721c6
fetch_role chargen_openroms.rom 4096 \
  5e3451466841b93df7e01e4b635b07b8d8633351bae483b1961d96b3131186e7

if [ "$MODE" = '--play' ]; then
  SNAKE_SHA256=f1900d0ba2999c5b643654d3de4fcbbf3e6e8c66c10a8b9737d244870de6d3a9
  curl --fail --location --silent --show-error \
    --connect-timeout 10 --max-time 30 --max-filesize 4512 \
    -o "$TASK_ROOT/snake.prg" https://www.cehost.com/snake/snake.prg || \
    fail 'HTTPS fetch failed for the pinned Snake publisher program'
  actual_bytes=$(wc -c < "$TASK_ROOT/snake.prg" | tr -d '[:space:]')
  [ "$actual_bytes" = 4512 ] || \
    fail "snake.prg has $actual_bytes bytes; expected 4512"
  actual_sha256=$(sha256_file "$TASK_ROOT/snake.prg")
  [ "$actual_sha256" = "$SNAKE_SHA256" ] || \
    fail "snake.prg SHA-256 mismatch: $actual_sha256"
  printf 'check-open-inputs: verified snake.prg bytes=%s sha256=%s\n' \
    "$actual_bytes" "$actual_sha256"
fi

BUILD_DIR="$TASK_ROOT/build"
cmake -S "$PROJECT_ROOT" -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE=Debug -DA64_TEST_ROM_DIR="$TASK_ROOT"
cmake --build "$BUILD_DIR" --parallel 2

if [ "$MODE" = '--play' ]; then
  TEST_REGEX='^open_firmware_(ready|typing|play)$'
  EXPECTED_TOTAL=3
else
  TEST_REGEX='^open_firmware_(ready|typing)$'
  EXPECTED_TOTAL=2
fi
SELECTED=$(ctest --test-dir "$BUILD_DIR" -N -R "$TEST_REGEX" 2>&1)
printf '%s\n' "$SELECTED"
TOTAL=$(printf '%s\n' "$SELECTED" | \
  sed -n 's/^Total Tests: //p' | tail -n 1)
[ "$TOTAL" = "$EXPECTED_TOTAL" ] || \
  fail "expected $EXPECTED_TOTAL firmware tests, discovered ${TOTAL:-unknown}"

ctest --test-dir "$BUILD_DIR" --verbose --output-on-failure \
  --timeout 180 -R "$TEST_REGEX"
