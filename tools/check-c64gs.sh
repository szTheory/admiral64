#!/bin/sh
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
check="$root/tools/check-libretro.sh"
case "${1:-}" in
  --authored|--stock|--halt) mode=${1#--} ;;
  *) mode= ;;
esac
if [ "$#" -ne 2 ] || [ -z "$mode" ]; then
  printf '%s\n' 'Usage: tools/check-c64gs.sh --authored|--stock|--halt CANDIDATE_DIR' >&2
  exit 2
fi

fail() {
  printf 'check-c64gs: %s\n' "$*" >&2
  exit 1
}

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$1" | awk '{ print $1 }'
  else
    shasum -a 256 < "$1" | awk '{ print $1 }'
  fi
}

# A failed run must not leave an earlier pass for this mode and candidate, so
# remove it before any check that can fail. The other mode's receipt stays.
receipts="$root/.local/receipts"
resolved=$(CDPATH='' cd -- "$2" 2>/dev/null && pwd -P) || resolved=$2
directory_name=$(basename -- "$resolved")
manifest_name=
if [ -f "$resolved/SHA256SUMS" ] && [ -r "$resolved/SHA256SUMS" ]; then
  manifest_name=$(sha256_file "$resolved/SHA256SUMS")
fi
for name in "$directory_name" "$manifest_name"; do
  case "$name" in
    ''|*[!0-9a-f]*) continue ;;
  esac
  [ "${#name}" -ne 64 ] || rm -f -- "$receipts/c64gs-$mode-$name.txt"
done

candidate=$(CDPATH='' cd -- "$2" && pwd -P) || fail 'candidate directory is unavailable'
"$check" --verify-candidate "$candidate"
manifest=$(sha256_file "$candidate/SHA256SUMS")
[ "${candidate##*/}" = "$manifest" ] || fail 'candidate directory must match its manifest digest'
grep -qx 'abi_cartridge_authored=pass' "$candidate/BUILD.txt" ||
  fail 'candidate has no cartridge ABI receipt'
revision=$(sed -n 's/^source_revision=//p' "$candidate/BUILD.txt")
case "$revision" in
  ''|*[!0-9a-f]*) fail 'candidate has no valid source revision' ;;
esac
[ "${#revision}" -eq 40 ] || fail 'candidate source revision must be a full Git commit ID'

work=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-c64gs.XXXXXX")
work=$(CDPATH='' cd -- "$work" && pwd -P)
receipt_part=
cleanup() {
  if [ -s "$work/container" ]; then
    docker rm -f "$(cat "$work/container")" >/dev/null 2>&1 || :
  fi
  [ -z "$receipt_part" ] || rm -f -- "$receipt_part"
  rm -rf "$work"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

mkdir "$work/system"
if [ "$mode" = stock ]; then
  "$check" --verify-firmware "$root/.local/firmware"
  mkdir "$work/system/c64gs"
  for rom in 390852-01.u4 901225-01.u5; do
    cp "$root/.local/firmware/c64gs/$rom" "$work/system/c64gs/$rom"
  done
  "$check" --verify-firmware "$work/system" > "$work/firmware.log"
  cat "$work/firmware.log"
  rom_kernal_sha1=$(sed -n 's|^check-libretro: verified c64gs/390852-01\.u4 (SHA-1 \(.*\))$|\1|p' \
    "$work/firmware.log")
  rom_char_sha1=$(sed -n 's|^check-libretro: verified c64gs/901225-01\.u5 (SHA-1 \(.*\))$|\1|p' \
    "$work/firmware.log")
fi

if [ -n "${DOCKER_CONTEXT:-}" ] || [ -z "${DOCKER_HOST:-}" ]; then
  docker_host=$(docker context inspect --format '{{.Endpoints.docker.Host}}')
else
  docker_host=$DOCKER_HOST
fi
case "$docker_host" in
  unix:///*) ;;
  *) fail 'select a local Docker engine with a Unix socket for the private profile' ;;
esac

mkdir "$work/source"
git -C "$root" archive "$revision" > "$work/source.tar"
tar -xf "$work/source.tar" -C "$work/source"
# The image is prepared before the offline test container sees any ROMs.
# CI sets A64_DOCKER_CACHE_DIR to reuse image layers across runs; unset means a plain build.
cache_args=
if [ -n "${A64_DOCKER_CACHE_DIR:-}" ]; then
  cache_args="--load --cache-from type=local,src=$A64_DOCKER_CACHE_DIR/c64gs --cache-to type=local,dest=$A64_DOCKER_CACHE_DIR/c64gs,mode=max"
fi
# shellcheck disable=SC2086 # cache_args is a deliberate word list
docker build $cache_args --platform linux/amd64 --iidfile "$work/image" "$root/tools/c64gs"
image=$(cat "$work/image")
printf 'check-c64gs: firmware=%s candidate_manifest=%s source=%s image=%s\n' \
  "$mode" "$manifest" "$revision" "$image"
status=0
# The authored route now makes eight ES-DE launches (Beacon, 16 KiB, Ultimax,
# Dinamic, Ocean, GS3, Zaxxon and Magic Desk), so the three-launch 240-second
# budget is deliberately raised.
docker run --rm --init --cidfile "$work/container" --pull never --platform linux/amd64 \
  --network none --read-only --tmpfs /tmp:exec,size=768m \
  --user "$(id -u):$(id -g)" \
  --mount "type=bind,source=$work/source,target=/src,readonly" \
  --mount "type=bind,source=$work/system,target=/firmware,readonly" \
  --mount "type=bind,source=$candidate,target=/candidate,readonly" \
  --mount "type=bind,source=$root/tools/c64gs,target=/smoke,readonly" \
  "$image" timeout -k 5s 900s /smoke/run.sh "$mode" > "$work/run.log" 2>&1 ||
  status=$?
cat "$work/run.log"
[ "$status" -eq 0 ] || fail "container route exited with status $status"
"$check" --verify-candidate "$candidate"
# A halt run is CI evidence, not stock or Deck evidence: it proves the core log
# named the halt inside the real frontend, so it exits before the receipt block.
if [ "$mode" = halt ]; then
  printf 'check-c64gs: halt ABI and isolated ES-DE → RetroArch smoke passed\n'
  exit 0
fi
# The 16 KiB, Ultimax and Magic Desk CRTs are generated inside the container,
# so their digests come from the captured run log. Record only a parsed,
# validated value.
authored16=
authored_ultimax=
authored_magic_desk=
authored_dinamic=
authored_ocean=
authored_gs3=
authored_zaxxon=
if [ "$mode" = authored ]; then
  authored16=$(sed -n 's/^authored16_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored16" in
    ''|*[!0-9a-f]*) fail 'authored 16 KiB digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored16}" -eq 64 ] ||
    fail 'authored 16 KiB digest must be 64 hex characters'
  authored_ultimax=$(sed -n 's/^authored_ultimax_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored_ultimax" in
    ''|*[!0-9a-f]*) fail 'authored Ultimax digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored_ultimax}" -eq 64 ] ||
    fail 'authored Ultimax digest must be 64 hex characters'
  authored_magic_desk=$(sed -n 's/^authored_magic_desk_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored_magic_desk" in
    ''|*[!0-9a-f]*) fail 'authored Magic Desk digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored_magic_desk}" -eq 64 ] ||
    fail 'authored Magic Desk digest must be 64 hex characters'
  authored_dinamic=$(sed -n 's/^authored_dinamic_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored_dinamic" in
    ''|*[!0-9a-f]*) fail 'authored Dinamic digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored_dinamic}" -eq 64 ] ||
    fail 'authored Dinamic digest must be 64 hex characters'
  authored_ocean=$(sed -n 's/^authored_ocean_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored_ocean" in
    ''|*[!0-9a-f]*) fail 'authored Ocean digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored_ocean}" -eq 64 ] ||
    fail 'authored Ocean digest must be 64 hex characters'
  authored_gs3=$(sed -n 's/^authored_gs3_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored_gs3" in
    ''|*[!0-9a-f]*) fail 'authored GS3 digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored_gs3}" -eq 64 ] ||
    fail 'authored GS3 digest must be 64 hex characters'
  authored_zaxxon=$(sed -n 's/^authored_zaxxon_crt_sha256=//p' "$work/run.log" | tail -n 1)
  case "$authored_zaxxon" in
    ''|*[!0-9a-f]*) fail 'authored Zaxxon digest is missing or not lowercase hex' ;;
  esac
  [ "${#authored_zaxxon}" -eq 64 ] ||
    fail 'authored Zaxxon digest must be 64 hex characters'
fi
# The receipt names its mode twice, so an authored pass cannot be read as stock
# evidence or overwrite it.
receipt="$receipts/c64gs-$mode-$manifest.txt"
mkdir -p "$receipts"
receipt_part=$(mktemp "$receipts/.c64gs.XXXXXX")
{
  printf 'receipt=%s\n' "$mode"
  printf 'result=pass\n'
  printf 'firmware=%s\n' "$mode"
  printf 'core_sha256=%s\n' \
    "$(awk '$2 == "admiral64_libretro.so" { print $1 }' "$candidate/SHA256SUMS")"
  printf 'beacon_crt_sha256=%s\n' \
    "$(awk '$2 == "beacon.crt" { print $1 }' "$candidate/SHA256SUMS")"
  if [ "$mode" = authored ]; then
    printf 'authored16_crt_sha256=%s\n' "$authored16"
    printf 'authored_ultimax_crt_sha256=%s\n' "$authored_ultimax"
    printf 'authored_magic_desk_crt_sha256=%s\n' "$authored_magic_desk"
    printf 'authored_dinamic_crt_sha256=%s\n' "$authored_dinamic"
    printf 'authored_ocean_crt_sha256=%s\n' "$authored_ocean"
    printf 'authored_gs3_crt_sha256=%s\n' "$authored_gs3"
    printf 'authored_zaxxon_crt_sha256=%s\n' "$authored_zaxxon"
  fi
  printf 'source_revision=%s\n' "$revision"
  printf 'candidate_manifest=%s\n' "$manifest"
  printf 'frontend_image=%s\n' "$image"
  if [ "$mode" = stock ]; then
    printf 'rom_390852_01_u4_sha1=%s\n' "$rom_kernal_sha1"
    printf 'rom_901225_01_u5_sha1=%s\n' "$rom_char_sha1"
  fi
} > "$receipt_part"
mv -f -- "$receipt_part" "$receipt"
receipt_part=
printf 'check-c64gs: receipt=%s\n' "$receipt"
printf 'check-c64gs: %s ABI and isolated ES-DE → RetroArch smoke passed\n' "$mode"
