#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
TASK_ROOT=
PUBLICATION_DIR=
DIGEST_LOCK=
CORE=admiral64_libretro.so
HEADER_REVISION=83c4b417bc9f0752d52f7f404369197cdd2ac3a0
HEADER_SHA256=c448a55ea794a4afc27cd84de99fc6551563096264392eb1d1006c9c26b190b3

fail() {
  printf 'check-libretro: %s\n' "$*" >&2
  exit 1
}

cleanup() {
  if [ -n "$TASK_ROOT" ] && [ -s "$TASK_ROOT/container" ]; then
    docker rm -f "$(cat "$TASK_ROOT/container")" >/dev/null 2>&1 || :
  fi
  [ -z "$PUBLICATION_DIR" ] || rm -rf "$PUBLICATION_DIR"
  [ -z "$DIGEST_LOCK" ] || rmdir "$DIGEST_LOCK"
  [ -z "$TASK_ROOT" ] || rm -rf "$TASK_ROOT"
}

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$1" | awk '{ print $1 }'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 < "$1" | awk '{ print $1 }'
  else
    fail 'install sha256sum or shasum to check the candidate digest'
  fi
}

manifest() {
  manifest_dir=$1
  set -- "$CORE" relay.prg BUILD.txt LIBRETRO-LICENSE.txt admiral64_libretro.info
  if [ -e "$manifest_dir/beacon.crt" ] ||
     grep -qx 'abi_cartridge_authored=pass' "$manifest_dir/BUILD.txt"; then
    set -- "$@" beacon.crt BEACON-LICENSE.txt
  fi
  for entry do
    [ -f "$manifest_dir/$entry" ] && [ ! -L "$manifest_dir/$entry" ] &&
      [ -s "$manifest_dir/$entry" ] || fail "candidate is missing a regular $entry"
    digest=$(sha256_file "$manifest_dir/$entry")
    printf '%s  %s\n' "$digest" "$entry"
  done
}

verify_candidate() {
  candidate=$1
  for entry in "$CORE" relay.prg BUILD.txt LIBRETRO-LICENSE.txt SHA256SUMS CORE-SHA256 \
      admiral64_libretro.info; do
    [ -f "$candidate/$entry" ] && [ ! -L "$candidate/$entry" ] &&
      [ -s "$candidate/$entry" ] || fail "candidate is missing a regular $entry"
  done
  expected_core=$(sha256_file "$candidate/$CORE")
  printf '%s\n' "$expected_core" | cmp -s - "$candidate/CORE-SHA256" ||
    fail 'CORE-SHA256 differs from the candidate core'
  manifest "$candidate" | cmp -s - "$candidate/SHA256SUMS" ||
    fail 'SHA256SUMS differs from the candidate files'
  if ! grep -qx 'abi_tracer=pass' "$candidate/BUILD.txt" ||
     ! grep -qx 'abi_lifecycle=pass' "$candidate/BUILD.txt"; then
    fail 'candidate has no passing ABI receipt'
  fi
  if [ -e "$candidate/beacon.crt" ] &&
     ! grep -qx 'abi_cartridge_authored=pass' "$candidate/BUILD.txt"; then
    fail 'cartridge candidate has no passing authored CRT ABI receipt'
  fi
  printf 'check-libretro: verified candidate %s\n' "$expected_core"
}

verify_firmware() {
  firmware_directory=$1/c64gs
  for file_name in 390852-01.u4 901225-01.u5; do
    firmware_path="$firmware_directory/$file_name"
    [ -f "$firmware_path" ] || fail "supply owner firmware c64gs/$file_name"
    case "$file_name" in
      390852-01.u4) expected_bytes=16384
        expected_sha1=21940ef5f1bfe67d7537164f7ca130a1095b067a ;;
      901225-01.u5) expected_bytes=4096
        expected_sha1=adc7c31e18c7c7413d54802ef2f4193da14711aa ;;
    esac
    actual_bytes=$(wc -c < "$firmware_path" | tr -d '[:space:]')
    [ "$actual_bytes" = "$expected_bytes" ] ||
      fail "c64gs/$file_name must contain $expected_bytes bytes"
    if command -v sha1sum >/dev/null 2>&1; then
      actual_sha1=$(sha1sum < "$firmware_path" | awk '{ print $1 }')
    else
      actual_sha1=$(shasum -a 1 < "$firmware_path" | awk '{ print $1 }')
    fi
    [ "$actual_sha1" = "$expected_sha1" ] ||
      fail "c64gs/$file_name differs from the reference C64GS firmware"
    printf 'check-libretro: verified c64gs/%s (SHA-1 %s)\n' "$file_name" "$actual_sha1"
  done
}

case "${1:-}" in
  --verify-candidate)
    [ "$#" -eq 2 ] || fail 'usage: tools/check-libretro.sh --verify-candidate DIR'
    verify_candidate "$2"
    exit 0
    ;;
  --verify-firmware)
    [ "$#" -eq 2 ] || fail 'usage: tools/check-libretro.sh --verify-firmware SYSTEM_DIR'
    verify_firmware "$2"
    exit 0
    ;;
  --stage)
    [ "$#" -eq 1 ] || fail 'usage: tools/check-libretro.sh --stage'
    ;;
  *) fail 'usage: tools/check-libretro.sh --stage | --verify-candidate DIR | --verify-firmware SYSTEM_DIR' ;;
esac

command -v docker >/dev/null 2>&1 || fail 'Docker is required to stage the Linux core'
[ -n "${A64_LIBRETRO_IMAGE:-}" ] || fail 'set A64_LIBRETRO_IMAGE to a local Linux amd64 builder'
image=$(docker image inspect --format '{{.Id}} {{.Os}}/{{.Architecture}}' "$A64_LIBRETRO_IMAGE") ||
  fail 'could not inspect the configured local builder'
case "$image" in
  sha256:*' linux/amd64') image_id=${image% *} ;;
  *) fail "expected a Linux amd64 image, got $image" ;;
esac
revision=$(git -C "$PROJECT_ROOT" rev-parse HEAD)
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-libretro.XXXXXX")
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
TASK_ROOT=$(CDPATH='' cd -- "$TASK_ROOT" && pwd -P)

git clone --quiet --no-local --no-checkout "$PROJECT_ROOT" "$TASK_ROOT/source"
git -C "$TASK_ROOT/source" checkout --quiet --detach "$revision"
source="$TASK_ROOT/source"
for private_path in .planning .local .gsd; do
  [ ! -e "$source/$private_path" ] || fail "snapshot contains reserved path $private_path"
done
(cd "$source" && tools/check-public-tree.sh --history HEAD)

header="$source/integrations/libretro/libretro.h"
[ "$(sha256_file "$header")" = "$HEADER_SHA256" ] || fail 'vendored libretro API header digest differs'
occupied="$TASK_ROOT/occupied-inputs"
mkdir "$occupied"
printf '%s\n' sentinel > "$occupied/existing"
if "$source/tools/check-open-inputs.sh" --stage "$occupied" > "$TASK_ROOT/refusal.log" 2>&1; then
  fail 'open-input staging accepted a nonempty directory'
fi
[ "$(cat "$occupied/existing")" = sentinel ] ||
  fail 'open-input staging changed an existing caller file'
"$source/tools/check-open-inputs.sh" --stage "$TASK_ROOT/inputs"
mkdir "$TASK_ROOT/work" "$TASK_ROOT/work/candidate"
candidate="$TASK_ROOT/work/candidate"
cp "$source/games/beacon/LICENSE" "$candidate/BEACON-LICENSE.txt"

docker run --rm --init --cidfile "$TASK_ROOT/container" --interactive --pull=never \
  --platform linux/amd64 --network none \
  --user "$(id -u):$(id -g)" --entrypoint sh \
  -v "$source:/src:ro" -v "$TASK_ROOT/inputs:/inputs:ro" \
  -v "$TASK_ROOT/work:/work" "$image_id" -seu <<'LINUX'
export LC_ALL=C
[ "$(uname -m)" = x86_64 ]
unset CFLAGS CPPFLAGS LDFLAGS CC CMAKE_PREFIX_PATH CMAKE_TOOLCHAIN_FILE
cmake -S /src -B /work/build -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON \
  -DA64_BUILD_LIBRETRO=ON -DA64_TEST_ROM_DIR=/inputs
cmake --build /work/build --parallel 2
candidate=/work/candidate
core="$candidate/admiral64_libretro.so"
cp /work/build/admiral64_libretro.so "$core"
cp /src/integrations/libretro/admiral64_libretro.info "$candidate/admiral64_libretro.info"
readelf --file-header "$core" > /work/elf.txt
grep -Eq 'Class:[[:space:]]+ELF64' /work/elf.txt
grep -Eq 'Type:[[:space:]]+DYN' /work/elf.txt
grep -Eq 'Machine:[[:space:]]+Advanced Micro Devices X86-64' /work/elf.txt
readelf --dynamic --wide "$core" > /work/dynamic.txt
if grep -Eq '\(RPATH\)|\(RUNPATH\)|FLAGS_1.*PIE' /work/dynamic.txt; then
  printf '%s\n' 'check-libretro: core has build-local search paths or is a PIE' >&2
  exit 1
fi
readelf --version-info --wide "$core" > /work/versions.txt
core_before=$(sha256sum < "$core")
python3 /src/games/beacon/build.py "$candidate/beacon.crt"
python3 /src/games/beacon/build.py /work/beacon-rebuild.crt
cmp "$candidate/beacon.crt" /work/beacon-rebuild.crt || {
  printf '%s\n' 'check-libretro: Beacon CRT did not reproduce byte for byte' >&2
  exit 1
}
crt_before=$(sha256sum < "$candidate/beacon.crt")
if ! timeout 10s /work/build/native_cartridge_test "$candidate/beacon.crt" \
    > /work/beacon-native.log 2>&1; then
  cat /work/beacon-native.log
  printf '%s\n' 'check-libretro: Beacon native test failed' >&2
  exit 1
fi
cat /work/beacon-native.log
beacon_golden=pass
if grep -q 'golden comparison skipped' /work/beacon-native.log; then
  beacon_golden=skipped
fi
timeout 45s /work/build/libretro_abi_test tracer "$core" /inputs --emit-relay "$candidate/relay.prg"
timeout 45s /work/build/libretro_abi_test lifecycle "$core" /inputs
mkdir /work/cartridge-system
/work/build/libretro_abi_test emit-cartridge-firmware /work/cartridge-system
timeout 45s /work/build/libretro_abi_test cartridge "$core" /work/cartridge-system "$candidate/beacon.crt"
timeout 45s /work/build/libretro_abi_test crt-layout "$core"
timeout 45s /work/build/libretro_abi_test halt "$core"
timeout 45s /work/build/libretro_abi_test pads "$core"
timeout 120s /work/build/cartridge_sweep --self-test "$core"
[ "$core_before" = "$(sha256sum < "$core")" ]
[ "$crt_before" = "$(sha256sum < "$candidate/beacon.crt")" ] || {
  printf '%s\n' 'check-libretro: Beacon CRT changed during the ABI checks' >&2
  exit 1
}

compiler=$(sed -n 's/^CMAKE_C_COMPILER:[^=]*=//p' /work/build/CMakeCache.txt)
{
  printf 'cmake='
  cmake --version | sed -n '1p'
  printf 'compiler='
  "$compiler" --version | sed -n '1p'
  printf 'beacon_assembler=%s\n' "$(ca65 --version 2>&1)"
  printf 'beacon_linker=%s\n' "$(ld65 --version 2>&1)"
  sed -n '/^ID=/p; /^VERSION_ID=/p' /etc/os-release
  sed -n '/^CMAKE_BUILD_TYPE:/p; /^CMAKE_C_FLAGS:/p; /^CMAKE_C_FLAGS_RELEASE:/p' \
    /work/build/CMakeCache.txt
  printf '%s\n' 'cmake_minimum=3.20' 'network=none' 'platform=linux/amd64'
  sed -n '/Class:/p; /Type:/p; /Machine:/p' /work/elf.txt
  grep '(NEEDED)' /work/dynamic.txt || :
  cat /work/versions.txt
  cd /inputs
  sha256sum basic_generic.rom kernal_generic.rom chargen_openroms.rom snake.prg
  sha256sum "$candidate/relay.prg" | sed 's|  /work/candidate/|  |'
  (cd /work/cartridge-system && sha256sum c64gs/390852-01.u4 c64gs/901225-01.u5) |
    sed 's|  c64gs/|  authored/c64gs/|'
  printf '%s\n' 'abi_tracer=pass' 'abi_lifecycle=pass' 'abi_cartridge_authored=pass' \
    'abi_crt_layout=pass' 'abi_halt=pass' 'abi_pads=pass'
  printf 'beacon_golden=%s\n' "$beacon_golden"
} > "$candidate/BUILD.txt"
LINUX

{
  printf 'source_revision=%s\nimage_id=%s\n' "$revision" "$image_id"
  printf 'libretro_header_version=1\nlibretro_header_sha256=%s\n' "$HEADER_SHA256"
  printf 'libretro_header_source=https://github.com/libretro/RetroArch/blob/%s/libretro-common/include/libretro.h\n' "$HEADER_REVISION"
} >> "$candidate/BUILD.txt"
sed -n '/^ \* Copyright (C) 2010-2024 The RetroArch team$/,/^ \*\/$/p' "$header" |
  sed -e '/^ \*\/$/d' -e 's/^ \* \{0,1\}//' > "$candidate/LIBRETRO-LICENSE.txt"
core_digest=$(sha256_file "$candidate/$CORE")
printf '%s\n' "$core_digest" > "$candidate/CORE-SHA256"
manifest "$candidate" > "$candidate/SHA256SUMS"
verify_candidate "$candidate"

candidate_root="$PROJECT_ROOT/.local/retroarch-candidates"
manifest_digest=$(sha256_file "$candidate/SHA256SUMS")
destination="$candidate_root/$manifest_digest"
mkdir -p "$candidate_root"
if [ ! -e "$destination" ]; then
  lock="$destination.lock"
  mkdir "$lock" || fail 'another staging process owns this candidate'
  DIGEST_LOCK=$lock
  if [ ! -e "$destination" ]; then
    PUBLICATION_DIR=$(mktemp -d "$candidate_root/.stage.XXXXXX")
    cp "$candidate/"* "$PUBLICATION_DIR/"
    verify_candidate "$PUBLICATION_DIR"
    mv "$PUBLICATION_DIR" "$destination"
    PUBLICATION_DIR=
  fi
fi
verify_candidate "$destination"
cmp -s "$candidate/SHA256SUMS" "$destination/SHA256SUMS" ||
  fail 'candidate directory is already occupied by a different manifest'
printf '%s\n' "$destination"
