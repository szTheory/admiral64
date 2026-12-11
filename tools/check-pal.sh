#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_TMP=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-pal.XXXXXX")
PUBLIC_CHECKOUT=0

cleanup() {
  rm -rf "$TASK_TMP"
  if [ -e "$TASK_TMP" ]; then
    printf 'check-pal: failed to remove task scratch %s\n' "$TASK_TMP" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

if [ "${1:-}" = '--public-checkout' ]; then
  PUBLIC_CHECKOUT=1
  shift
fi

fail() {
  printf 'check-pal: %s\n' "$*" >&2
  exit 1
}

append_step_summary() {
  [ -n "${GITHUB_STEP_SUMMARY:-}" ] || return 0
  {
    printf '%s\n\n' '## Native PAL gate'
    printf '%s\n' "- Source revision: $gate_revision"
    printf '%s\n' "- Checkout: $gate_mode"
    printf '%s\n' "- CMake: $gate_cmake_version"
    printf '%s\n' "- C compiler: $gate_compiler"
    printf '%s\n' "- C compiler version: $gate_compiler_version"
    printf '%s\n' "- Configure: ${gate_configure_seconds}s"
    printf '%s\n' "- Build: ${gate_build_seconds}s"
    printf '%s\n' "- CTest: ${gate_ctest_seconds}s"
    printf '%s\n\n' "- Overall native gate: ${gate_overall_seconds}s"
  } >> "$GITHUB_STEP_SUMMARY"
}

run_native_gate() {
  gate_root=$1
  BUILD_DIR=$2
  gate_mode=$3
  shift 3

  gate_started=$(date +%s)
  gate_revision=$(git -C "$gate_root" rev-parse HEAD)
  gate_cmake_version=$(cmake --version | awk 'NR == 1 { print $3 }')
  printf 'check-pal: mode=%s source_revision=%s cmake=%s\n' \
    "$gate_mode" "$gate_revision" "$gate_cmake_version"

  configure_started=$(date +%s)
  cmake -S "$gate_root" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Debug
  configure_finished=$(date +%s)
  gate_configure_seconds=$((configure_finished - configure_started))

  gate_compiler=$(sed -n \
    's/^CMAKE_C_COMPILER:[^=]*=//p' "$BUILD_DIR/CMakeCache.txt" | sed -n '1p')
  [ -n "$gate_compiler" ] || fail 'CMake did not record the selected C compiler'
  gate_compiler_version=$("$gate_compiler" --version 2>/dev/null | sed -n '1p')
  [ -n "$gate_compiler_version" ] || \
    fail "could not read compiler version from $gate_compiler"
  printf 'check-pal: compiler=%s compiler_version=%s\n' \
    "$gate_compiler" "$gate_compiler_version"

  build_started=$(date +%s)
  cmake --build "$BUILD_DIR" --parallel 2
  build_finished=$(date +%s)
  gate_build_seconds=$((build_finished - build_started))

  SELECTED=$(ctest --test-dir "$BUILD_DIR" -N "$@" 2>&1)
  printf '%s\n' "$SELECTED"
  TOTAL=$(printf '%s\n' "$SELECTED" | \
    sed -n 's/^Total Tests: //p' | tail -n 1)
  case "$TOTAL" in
    ''|*[!0-9]*) fail 'could not determine selected CTest count' ;;
    0) fail 'selected suite contains zero tests' ;;
  esac

  ctest_started=$(date +%s)
  ctest --test-dir "$BUILD_DIR" --verbose --output-on-failure "$@"
  ctest_finished=$(date +%s)
  gate_ctest_seconds=$((ctest_finished - ctest_started))
  gate_finished=$(date +%s)
  gate_overall_seconds=$((gate_finished - gate_started))

  printf 'check-pal: source_revision=%s cmake=%s compiler=%s compiler_version=%s configure_seconds=%s build_seconds=%s ctest_seconds=%s overall_seconds=%s result=pass\n' \
    "$gate_revision" "$gate_cmake_version" "$gate_compiler" \
    "$gate_compiler_version" "$gate_configure_seconds" \
    "$gate_build_seconds" "$gate_ctest_seconds" "$gate_overall_seconds"
  append_step_summary
}

unset CMAKE_PREFIX_PATH CMAKE_MODULE_PATH CMAKE_TOOLCHAIN_FILE
unset libfuturo_DIR libfuturo_ROOT nesturbator_DIR nesturbator_ROOT
unset FETCHCONTENT_SOURCE_DIR_NESTURBATOR

if [ "$PUBLIC_CHECKOUT" -eq 1 ]; then
  PUBLIC_ROOT="$TASK_TMP/public-checkout"
  PUBLIC_BUILD="$TASK_TMP/public-build"
  git clone --no-local "$PROJECT_ROOT" "$PUBLIC_ROOT"
  [ -z "$(git -C "$PUBLIC_ROOT" status --porcelain=v1 --untracked-files=all)" ] || \
    fail 'public checkout clone is not clean'
  tools_root="$PUBLIC_ROOT/tools"
  "$tools_root/check-public-tree.sh" --history HEAD
  for private_path in .planning .local .gsd; do
    [ ! -e "$PUBLIC_ROOT/$private_path" ] || \
      fail "public checkout contains reserved path $private_path"
  done
  for sdk_path in "$TASK_TMP/libfuturo" "$TASK_TMP/nesturbator"; do
    [ ! -e "$sdk_path" ] || \
      fail "native public checkout unexpectedly has SDK sibling $sdk_path"
  done
  printf 'check-pal: public_checkout=%s private_paths=absent sdk_siblings=absent\n' \
    "$(git -C "$PUBLIC_ROOT" rev-parse HEAD)"
  run_native_gate "$PUBLIC_ROOT" "$PUBLIC_BUILD" public-checkout "$@"
else
  run_native_gate "$PROJECT_ROOT" "$TASK_TMP/build" local "$@"
fi
