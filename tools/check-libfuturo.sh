#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-libfuturo.XXXXXX")
SDK_ORIGIN=https://github.com/szTheory/libfuturo.git
SDK_REVISION=ee59aae281ff2d21a157c5aa2377197994fec559
NESTURBATOR_ORIGIN=https://github.com/szTheory/nesturbator.git
NESTURBATOR_REVISION=2338608ab184f040620a30d17756f5e06a42d4e3
FINGERPRINT_CONTROL=0
CHILD_PID=

if [ "$#" -gt 1 ]; then
  printf '%s\n' 'usage: tools/check-libfuturo.sh [--fingerprint-control]' >&2
  exit 2
fi
if [ "$#" -eq 1 ]; then
  [ "$1" = '--fingerprint-control' ] || {
    printf '%s\n' 'usage: tools/check-libfuturo.sh [--fingerprint-control]' >&2
    exit 2
  }
  FINGERPRINT_CONTROL=1
fi

cleanup() {
  if [ -n "$CHILD_PID" ]; then
    kill "$CHILD_PID" 2>/dev/null || true
    wait "$CHILD_PID" 2>/dev/null || true
    CHILD_PID=
  fi
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf '%s\n' "check-libfuturo: failed to remove task root $TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

run_checked() {
  "$@" &
  CHILD_PID=$!
  wait "$CHILD_PID"
  CHILD_PID=
}

fail() {
  printf 'check-libfuturo: %s\n' "$*" >&2
  exit 1
}

read_producer_id() {
  receipt=$1
  [ -s "$receipt" ] || fail 'configure-time producer build receipt is missing'
  producer_id=$(cat "$receipt")
  case "$producer_id" in
    sha256:*) ;;
    *) fail "invalid producer build ID: $producer_id" ;;
  esac
}

configure_sdk() {
  run_checked cmake -S "$SDK_SOURCE" -B "$SDK_BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX_ORIGINAL" \
    -DLIBFUTURO_ENABLE_ADMIRAL64=ON \
    -DCMAKE_PREFIX_PATH= \
    -DCMAKE_MODULE_PATH= \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
}

check_notices() {
  prefix=$1
  for relative_path in \
    share/licenses/libfuturo/LICENSE \
    share/licenses/nesturbator/LICENSE \
    share/licenses/nesturbator/THIRD-PARTY-NOTICES.md; do
    [ -s "$prefix/$relative_path" ] || \
      fail "required pinned-upstream notice is missing: $relative_path"
  done
}

run_consumer() {
  selected_prefix=$1
  selected_build=$2
  label=$3
  [ ! -e "$selected_build/CMakeCache.txt" ] || \
    fail "$label consumer build cache was not fresh"
  mkdir -p "$selected_build"
  run_checked cmake -S "$CONSUMER_SOURCE" -B "$selected_build" \
    -DA64_PREFIX="$selected_prefix" \
    -DEXPECTED_BUILD_ID="$BASELINE_BUILD_ID" \
    -DCMAKE_PREFIX_PATH= \
    -DCMAKE_MODULE_PATH= \
    -Dlibfuturo_DIR= \
    -Dnesturbator_DIR= \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH=OFF
  run_checked cmake --build "$selected_build" \
    --target admiral64_libfuturo_consumer --parallel 2
  selected_tests=$(ctest --test-dir "$selected_build" -N 2>&1)
  printf '%s\n' "$selected_tests"
  selected_count=$(printf '%s\n' "$selected_tests" | \
    sed -n 's/^Total Tests: //p' | tail -n 1)
  [ "$selected_count" = 1 ] || \
    fail "$label consumer expected one test, found ${selected_count:-unknown}"
  run_checked ctest --test-dir "$selected_build" --verbose \
    --output-on-failure --timeout 10
}

cmake_version=$(cmake --version | awk 'NR == 1 { print $3 }')
if ! printf '%s\n' "$cmake_version" | awk -F. \
  '{ exit !($1 > 3 || ($1 == 3 && $2 >= 25)) }'; then
  fail "CMake 3.25 or newer is required; found $cmake_version"
fi

unset CMAKE_PREFIX_PATH CMAKE_MODULE_PATH CMAKE_TOOLCHAIN_FILE
unset libfuturo_DIR libfuturo_ROOT nesturbator_DIR nesturbator_ROOT
unset FETCHCONTENT_SOURCE_DIR_NESTURBATOR

SDK_SOURCE="$TASK_ROOT/sdk-src"
SDK_BUILD="$TASK_ROOT/sdk-build"
PREFIX_ORIGINAL="$TASK_ROOT/prefix-original"
PREFIX_MOVED="$TASK_ROOT/prefix-moved"
CONSUMER_SOURCE="$TASK_ROOT/consumer-src"
CONSUMER_ORIGINAL_BUILD="$TASK_ROOT/consumer-original-build"
CONSUMER_MOVED_BUILD="$TASK_ROOT/consumer-moved-build"
MACHINE_LINK="$SDK_SOURCE/src/admiral64/machine.c"
MUTATED_MACHINE="$TASK_ROOT/machine-mutated.c"
PRODUCER_RECEIPT="$SDK_BUILD/admiral64-producer-build-id.txt"
mkdir -p "$SDK_BUILD" "$PREFIX_ORIGINAL" "$CONSUMER_SOURCE"

printf 'check-libfuturo: cmake=%s compiler=%s fingerprint_control=%s\n' \
  "$cmake_version" "$(cc --version 2>/dev/null | sed -n '1p')" \
  "$FINGERPRINT_CONTROL"
run_checked git clone "$SDK_ORIGIN" "$SDK_SOURCE"
actual_origin=$(git -C "$SDK_SOURCE" remote get-url origin)
[ "$actual_origin" = "$SDK_ORIGIN" ] || \
  fail "unexpected SDK origin: $actual_origin"
# The pinned commit is no longer on an upstream branch, so a clone alone lacks it.
run_checked git -C "$SDK_SOURCE" fetch --quiet origin "$SDK_REVISION"
run_checked git -C "$SDK_SOURCE" checkout --detach "$SDK_REVISION"
actual_revision=$(git -C "$SDK_SOURCE" rev-parse HEAD)
[ "$actual_revision" = "$SDK_REVISION" ] || \
  fail "unexpected SDK revision: $actual_revision"
[ -z "$(git -C "$SDK_SOURCE" status --porcelain=v1 --untracked-files=all)" ] || \
  fail 'pinned SDK checkout is not clean before patching'

git -C "$SDK_SOURCE" apply --check "$PROJECT_ROOT/integrations/libfuturo/admiral64.patch"
git -C "$SDK_SOURCE" apply "$PROJECT_ROOT/integrations/libfuturo/admiral64.patch"
mkdir -p "$SDK_SOURCE/include/admiral64" "$SDK_SOURCE/src/admiral64"
ln -s "$PROJECT_ROOT/include/admiral64/machine.h" \
  "$SDK_SOURCE/include/admiral64/machine.h"
ln -s "$PROJECT_ROOT/src/machine.c" "$MACHINE_LINK"
ln -s "$PROJECT_ROOT/src/cpu6510.c" "$SDK_SOURCE/src/admiral64/cpu6510.c"
ln -s "$PROJECT_ROOT/src/machine_internal.h" \
  "$SDK_SOURCE/src/admiral64/machine_internal.h"
ln -s "$PROJECT_ROOT/integrations/libfuturo/admiral64_adapter.c" \
  "$SDK_SOURCE/src/admiral64/adapter.c"
ln -s "$PROJECT_ROOT/tests/fixtures/pal_diagnostic.h" \
  "$SDK_SOURCE/src/admiral64/pal_diagnostic.h"
printf '%s\n' \
  'check-libfuturo: staged C source labels:' \
  '  src/synthetic.c' \
  '  src/nesturbator_adapter.c' \
  '  src/sha256.c' \
  '  src/admiral64/adapter.c' \
  '  src/admiral64/machine.c' \
  '  src/admiral64/cpu6510.c' \
  '  src/admiral64/machine_internal.h'

configure_started=$(date +%s)
configure_sdk
configure_finished=$(date +%s)
configure_seconds=$((configure_finished - configure_started))
read_producer_id "$PRODUCER_RECEIPT"
BASELINE_BUILD_ID=$producer_id

if [ "$FINGERPRINT_CONTROL" -eq 1 ]; then
  ORIGINAL_RULE='static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(12);'
  MUTATED_RULE='static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(13);'
  [ "$(grep -Fc "$ORIGINAL_RULE" "$PROJECT_ROOT/src/machine.c")" -eq 1 ] || \
    fail 'trusted BA boundary is missing or ambiguous'
  sed 's/static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(12);/static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(13);/' \
    "$PROJECT_ROOT/src/machine.c" >"$MUTATED_MACHINE"
  [ "$(grep -Fc "$MUTATED_RULE" "$MUTATED_MACHINE")" -eq 1 ] || \
    fail 'fingerprint mutant does not contain exactly one BA boundary change'
  [ "$(grep -Fc "$ORIGINAL_RULE" "$MUTATED_MACHINE" || true)" -eq 0 ] || \
    fail 'fingerprint mutant retained the original BA boundary'
  diff_lines=$(diff -u "$PROJECT_ROOT/src/machine.c" "$MUTATED_MACHINE" | \
    awk '/^[-+][^+-]/ { count += 1 } END { print count + 0 }' || true)
  [ "$diff_lines" -eq 2 ] || \
    fail 'fingerprint mutant changed more than the BA threshold'

  rm "$MACHINE_LINK"
  ln -s "$MUTATED_MACHINE" "$MACHINE_LINK"
  configure_sdk
  read_producer_id "$PRODUCER_RECEIPT"
  MUTATED_BUILD_ID=$producer_id
  [ "$MUTATED_BUILD_ID" != "$BASELINE_BUILD_ID" ] || \
    fail 'one-cycle machine source change did not change producer identity'

  rm "$MACHINE_LINK"
  ln -s "$PROJECT_ROOT/src/machine.c" "$MACHINE_LINK"
  configure_sdk
  read_producer_id "$PRODUCER_RECEIPT"
  RESTORED_BUILD_ID=$producer_id
  [ "$RESTORED_BUILD_ID" = "$BASELINE_BUILD_ID" ] || \
    fail 'restoring original machine bytes did not restore producer identity'
  printf 'check-libfuturo: fingerprint baseline=%s changed=%s restored=%s result=pass\n' \
    "$BASELINE_BUILD_ID" "$MUTATED_BUILD_ID" "$RESTORED_BUILD_ID"
else
  MUTATED_BUILD_ID=not-run
  RESTORED_BUILD_ID=not-run
fi

compile_started=$(date +%s)
run_checked cmake --build "$SDK_BUILD" --target libfuturo --parallel 2
compile_finished=$(date +%s)
compile_seconds=$((compile_finished - compile_started))

DEPENDENCY_SOURCE="$SDK_BUILD/_deps/nesturbator-src"
[ -d "$DEPENDENCY_SOURCE" ] || fail 'pinned Nesturbator source was not populated'
dependency_origin=$(git -C "$DEPENDENCY_SOURCE" remote get-url origin)
dependency_revision=$(git -C "$DEPENDENCY_SOURCE" rev-parse HEAD)
[ "$dependency_origin" = "$NESTURBATOR_ORIGIN" ] || \
  fail "unexpected Nesturbator origin: $dependency_origin"
[ "$dependency_revision" = "$NESTURBATOR_REVISION" ] || \
  fail "unexpected Nesturbator revision: $dependency_revision"

run_checked cmake --install "$SDK_BUILD" --prefix "$PREFIX_ORIGINAL"
check_notices "$PREFIX_ORIGINAL"

# The witness defines every lf_admiral64_ symbol itself, so the archived
# adapter object is not linked; only the machine comes from the archive.
ln -s "$PROJECT_ROOT/integrations/libfuturo/halt_witness.c" \
  "$SDK_SOURCE/src/halt_witness.c"
SDK_ARCHIVE=$(find "$PREFIX_ORIGINAL" -name 'liblibfuturo.a' | head -n 1)
[ -n "$SDK_ARCHIVE" ] || fail 'installed static archive is missing'
run_checked cc -std=c17 -DLF_HAS_ADMIRAL64=1 -I"$SDK_SOURCE/src" -I"$SDK_SOURCE/include" \
  "$SDK_SOURCE/src/halt_witness.c" "$SDK_ARCHIVE" \
  -o "$TASK_ROOT/halt_witness"
run_checked "$TASK_ROOT/halt_witness"

mv "$SDK_SOURCE" "$TASK_ROOT/.sdk-src-hidden"
mv "$SDK_BUILD" "$TASK_ROOT/.sdk-build-hidden"
[ ! -e "$SDK_SOURCE" ] && [ ! -e "$SDK_BUILD" ] || \
  fail 'producer source/build paths remain discoverable before consumer configure'
[ -d "$PREFIX_ORIGINAL" ] || fail 'original SDK install prefix is missing'

ln -s "$PROJECT_ROOT/integrations/libfuturo/consumer/CMakeLists.txt" \
  "$CONSUMER_SOURCE/CMakeLists.txt"
ln -s "$PROJECT_ROOT/integrations/libfuturo/consumer/main.c" \
  "$CONSUMER_SOURCE/main.c"
ln -s "$PROJECT_ROOT/tests/fixtures/pal_diagnostic.h" \
  "$CONSUMER_SOURCE/pal_diagnostic.h"
run_consumer "$PREFIX_ORIGINAL" "$CONSUMER_ORIGINAL_BUILD" original

mv "$PREFIX_ORIGINAL" "$PREFIX_MOVED"
[ ! -e "$PREFIX_ORIGINAL" ] || \
  fail 'original SDK install path still exists after relocation'
[ -d "$PREFIX_MOVED" ] || fail 'relocated SDK install prefix is missing'
check_notices "$PREFIX_MOVED"
run_consumer "$PREFIX_MOVED" "$CONSUMER_MOVED_BUILD" relocated

printf 'check-libfuturo: sdk=%s nesturbator=%s producer_build_id=%s original_consumer=pass relocated_consumer=pass halt_witness=pass notices=libfuturo,nesturbator fingerprint_baseline=%s fingerprint_changed=%s fingerprint_restored=%s configure_seconds=%s compile_seconds=%s result=pass\n' \
  "$actual_revision" "$dependency_revision" "$BASELINE_BUILD_ID" \
  "$BASELINE_BUILD_ID" "$MUTATED_BUILD_ID" "$RESTORED_BUILD_ID" \
  "$configure_seconds" "$compile_seconds"
