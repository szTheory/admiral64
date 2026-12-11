#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-libfuturo.XXXXXX")
SDK_ORIGIN=https://github.com/szTheory/libfuturo.git
SDK_REVISION=ee59aae281ff2d21a157c5aa2377197994fec559
NESTURBATOR_ORIGIN=https://github.com/szTheory/nesturbator.git
NESTURBATOR_REVISION=2338608ab184f040620a30d17756f5e06a42d4e3
CHILD_PID=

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

cmake_version=$(cmake --version | awk 'NR == 1 { print $3 }')
if ! printf '%s\n' "$cmake_version" | awk -F. '{ exit !($1 > 3 || ($1 == 3 && $2 >= 25)) }'; then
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
CONSUMER_BUILD="$TASK_ROOT/consumer-build"
mkdir -p "$SDK_BUILD" "$PREFIX_ORIGINAL" "$CONSUMER_SOURCE" "$CONSUMER_BUILD"

printf 'check-libfuturo: cmake=%s compiler=%s\n' "$cmake_version" \
  "$(cc --version 2>/dev/null | sed -n '1p')"
run_checked git clone "$SDK_ORIGIN" "$SDK_SOURCE"
actual_origin=$(git -C "$SDK_SOURCE" remote get-url origin)
[ "$actual_origin" = "$SDK_ORIGIN" ] || fail "unexpected SDK origin: $actual_origin"
run_checked git -C "$SDK_SOURCE" checkout --detach "$SDK_REVISION"
actual_revision=$(git -C "$SDK_SOURCE" rev-parse HEAD)
[ "$actual_revision" = "$SDK_REVISION" ] || fail "unexpected SDK revision: $actual_revision"
[ -z "$(git -C "$SDK_SOURCE" status --porcelain=v1 --untracked-files=all)" ] ||
  fail 'pinned SDK checkout is not clean before patching'

git -C "$SDK_SOURCE" apply --check "$PROJECT_ROOT/integrations/libfuturo/admiral64.patch"
git -C "$SDK_SOURCE" apply "$PROJECT_ROOT/integrations/libfuturo/admiral64.patch"
mkdir -p "$SDK_SOURCE/include/admiral64" "$SDK_SOURCE/src/admiral64"
ln -s "$PROJECT_ROOT/include/admiral64/machine.h" \
  "$SDK_SOURCE/include/admiral64/machine.h"
ln -s "$PROJECT_ROOT/src/machine.c" "$SDK_SOURCE/src/admiral64/machine.c"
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
run_checked cmake -S "$SDK_SOURCE" -B "$SDK_BUILD" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$PREFIX_ORIGINAL" \
  -DLIBFUTURO_ENABLE_ADMIRAL64=ON \
  -DCMAKE_PREFIX_PATH= \
  -DCMAKE_MODULE_PATH= \
  -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
  -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
configure_finished=$(date +%s)
configure_seconds=$((configure_finished - configure_started))

PRODUCER_RECEIPT="$SDK_BUILD/admiral64-producer-build-id.txt"
[ -s "$PRODUCER_RECEIPT" ] || fail 'configure-time producer build receipt is missing'
PRODUCER_BUILD_ID=$(cat "$PRODUCER_RECEIPT")
case "$PRODUCER_BUILD_ID" in
  sha256:*) ;;
  *) fail "invalid producer build ID: $PRODUCER_BUILD_ID" ;;
esac

compile_started=$(date +%s)
run_checked cmake --build "$SDK_BUILD" --target libfuturo --parallel 2
compile_finished=$(date +%s)
compile_seconds=$((compile_finished - compile_started))

DEPENDENCY_SOURCE="$SDK_BUILD/_deps/nesturbator-src"
[ -d "$DEPENDENCY_SOURCE" ] || fail 'pinned Nesturbator source was not populated'
dependency_origin=$(git -C "$DEPENDENCY_SOURCE" remote get-url origin)
dependency_revision=$(git -C "$DEPENDENCY_SOURCE" rev-parse HEAD)
[ "$dependency_origin" = "$NESTURBATOR_ORIGIN" ] ||
  fail "unexpected Nesturbator origin: $dependency_origin"
[ "$dependency_revision" = "$NESTURBATOR_REVISION" ] ||
  fail "unexpected Nesturbator revision: $dependency_revision"

run_checked cmake --install "$SDK_BUILD" --prefix "$PREFIX_ORIGINAL"
mv "$PREFIX_ORIGINAL" "$PREFIX_MOVED"
mv "$SDK_SOURCE" "$TASK_ROOT/.sdk-src-hidden"
mv "$SDK_BUILD" "$TASK_ROOT/.sdk-build-hidden"

ln -s "$PROJECT_ROOT/integrations/libfuturo/consumer/CMakeLists.txt" \
  "$CONSUMER_SOURCE/CMakeLists.txt"
ln -s "$PROJECT_ROOT/integrations/libfuturo/consumer/main.c" \
  "$CONSUMER_SOURCE/main.c"
ln -s "$PROJECT_ROOT/tests/fixtures/pal_diagnostic.h" \
  "$CONSUMER_SOURCE/pal_diagnostic.h"

run_checked cmake -S "$CONSUMER_SOURCE" -B "$CONSUMER_BUILD" \
  -DA64_MOVED_PREFIX="$PREFIX_MOVED" \
  -DEXPECTED_BUILD_ID="$PRODUCER_BUILD_ID" \
  -DCMAKE_PREFIX_PATH= \
  -DCMAKE_MODULE_PATH= \
  -Dlibfuturo_DIR= \
  -Dnesturbator_DIR= \
  -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
  -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
  -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH=OFF
run_checked cmake --build "$CONSUMER_BUILD" \
  --target admiral64_libfuturo_consumer --parallel 2

SELECTED=$(ctest --test-dir "$CONSUMER_BUILD" -N 2>&1)
printf '%s\n' "$SELECTED"
TOTAL=$(printf '%s\n' "$SELECTED" | sed -n 's/^Total Tests: //p' | tail -n 1)
[ "$TOTAL" = 1 ] || fail "expected one consumer test, found ${TOTAL:-unknown}"
test_started=$(date +%s)
run_checked ctest --test-dir "$CONSUMER_BUILD" --verbose --output-on-failure --timeout 10
test_finished=$(date +%s)
test_seconds=$((test_finished - test_started))

printf 'check-libfuturo: sdk=%s nesturbator=%s build_id=%s profile=admiral64-pal-diagnostic configuration=admiral64-pal-diagnostic-default frames=1 pixel=88,00,00 configure_seconds=%s compile_seconds=%s consumer_test_seconds=%s result=pass\n' \
  "$actual_revision" "$dependency_revision" "$PRODUCER_BUILD_ID" \
  "$configure_seconds" "$compile_seconds" "$test_seconds"
