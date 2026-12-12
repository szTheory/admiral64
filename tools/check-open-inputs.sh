#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=
CLEAN_TASK_ROOT=1

cleanup() {
  result=$?
  if [ "$CLEAN_TASK_ROOT" -eq 1 ]; then
    rm -rf "$TASK_ROOT"
    if [ -e "$TASK_ROOT" ]; then
      printf 'check-open-inputs: failed to remove task root %s\n' \
        "$TASK_ROOT" >&2
      exit 1
    fi
  fi
  exit "$result"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-open-inputs: %s\n' "$*" >&2
  exit 1
}

[ "$#" -ge 1 ] || fail 'usage: tools/check-open-inputs.sh --boot|--play|--stage DIR'
MODE=$1
case "$MODE" in
  --boot|--play)
    [ "$#" -eq 1 ] || fail 'usage: tools/check-open-inputs.sh --boot|--play'
    TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-open-inputs.XXXXXX")
    ;;
  --stage)
    [ "$#" -eq 2 ] || fail 'usage: tools/check-open-inputs.sh --stage DIR'
    TASK_ROOT=$2
    [ -n "$TASK_ROOT" ] || fail 'stage directory must not be empty'
    mkdir -p "$TASK_ROOT"
    if [ -n "$(find "$TASK_ROOT" -mindepth 1 -print -quit)" ]; then
      fail "stage directory must be empty: $TASK_ROOT"
    fi
    CLEAN_TASK_ROOT=0
    ;;
  *) fail 'usage: tools/check-open-inputs.sh --boot|--play|--stage DIR' ;;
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

if [ "$MODE" = '--stage' ]; then
  fetch_asset snake.prg 4512 \
    f1900d0ba2999c5b643654d3de4fcbbf3e6e8c66c10a8b9737d244870de6d3a9 \
    https://www.cehost.com/snake/snake.prg
  actual_files=$(find "$TASK_ROOT" -mindepth 1 -maxdepth 1 -type f \
    -print | sed "s|^$TASK_ROOT/||" | LC_ALL=C sort)
  expected_files=$(printf '%s\n' basic_generic.rom chargen_openroms.rom \
    kernal_generic.rom snake.prg | LC_ALL=C sort)
  [ "$actual_files" = "$expected_files" ] || \
    fail 'staged directory does not contain exactly the four pinned input files'
  printf 'check-open-inputs: staged verified inputs in %s\n' "$TASK_ROOT"
  exit 0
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
