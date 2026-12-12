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

fetch_asset() {
  role_name=$1
  role_bytes=$2
  role_sha256=$3
  asset_url=$4
  role_path="$TASK_ROOT/$role_name"
  # Also bound unknown-length responses on older curl versions. This ceiling
  # exceeds every pinned input and applies independently of HTTP metadata.
  (ulimit -f 32 && curl --fail --location --silent --show-error \
    --proto '=https' --proto-redir '=https' \
    --connect-timeout 10 --max-time 30 --max-filesize "$role_bytes" \
    -o "$role_path" "$asset_url") || \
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

fetch_asset basic_generic.rom 8192 \
  54a1464b4b27c9dc61bbd62a818fdd12ec99af9089111005a5add0ad0e6bd5ec \
  "$ASSET_URL/basic_generic.rom"
fetch_asset kernal_generic.rom 8192 \
  88e86ed3d0c710edab8f90ad146faa8de1ead11f43494b176c7b54724ca721c6 \
  "$ASSET_URL/kernal_generic.rom"
fetch_asset chargen_openroms.rom 4096 \
  5e3451466841b93df7e01e4b635b07b8d8633351bae483b1961d96b3131186e7 \
  "$ASSET_URL/chargen_openroms.rom"

if [ "$MODE" = '--play' ]; then
  fetch_asset snake.prg 4512 \
    f1900d0ba2999c5b643654d3de4fcbbf3e6e8c66c10a8b9737d244870de6d3a9 \
    https://www.cehost.com/snake/snake.prg
fi

CALLER_SENTINEL='preserve caller-owned trail_quest.c'
if [ "$MODE" = '--play' ]; then
  printf '%s\n' "$CALLER_SENTINEL" > "$TASK_ROOT/trail_quest.c"
fi

BUILD_DIR="$TASK_ROOT/build"
cmake -S "$PROJECT_ROOT" -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE=Debug -DA64_TEST_ROM_DIR="$TASK_ROOT"
cmake --build "$BUILD_DIR" --parallel 2

if [ "$MODE" = '--play' ]; then
  [ "$(cat "$TASK_ROOT/trail_quest.c")" = "$CALLER_SENTINEL" ] || \
    fail 'CMake changed the caller-owned trail_quest.c in the ROM directory'
  CL65_EXECUTABLE=$(sed -n \
    's/^A64_CL65_EXECUTABLE:FILEPATH=//p' "$BUILD_DIR/CMakeCache.txt" |
      sed -n '1p')
  [ -n "$CL65_EXECUTABLE" ] && [ -x "$CL65_EXECUTABLE" ] || \
    fail 'cc65 cl65 is required to compile the Trail Quest play fixture'
  CL65_VERSION=$("$CL65_EXECUTABLE" --version 2>&1 | sed -n '1p')
  [ -n "$CL65_VERSION" ] || fail 'could not read cc65 cl65 version'
  TRAIL_QUEST_PRG="$BUILD_DIR/trail_quest_fixture/trail_quest.prg"
  [ -f "$TRAIL_QUEST_PRG" ] || \
    fail 'CMake did not produce the Trail Quest PRG'
  TRAIL_QUEST_BYTES=$(wc -c < "$TRAIL_QUEST_PRG" | tr -d '[:space:]')
  TRAIL_QUEST_SHA256=$(sha256_file "$TRAIL_QUEST_PRG")
  [ "$TRAIL_QUEST_BYTES" = 1117 ] || \
    fail "Trail Quest PRG has $TRAIL_QUEST_BYTES bytes; expected 1117"
  [ "$TRAIL_QUEST_SHA256" = \
    e1f25854cb9d04115c7e9421799597214c32c1ac35b48cc0d49e11f91a0dc531 ] || \
    fail "Trail Quest PRG SHA-256 mismatch: $TRAIL_QUEST_SHA256"
  printf 'check-open-inputs: verified trail_quest.prg bytes=%s sha256=%s compiler="%s"\n' \
    "$TRAIL_QUEST_BYTES" "$TRAIL_QUEST_SHA256" "$CL65_VERSION"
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
