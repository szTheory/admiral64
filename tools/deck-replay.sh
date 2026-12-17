#!/bin/sh
# Replay Beacon's controller route to the win against one candidate core on a
# Steam Deck, with the stock ROMs, and record the result. Needs only sh and the
# usual coreutils: no repository and no Docker.
#
# Usage: deck-replay.sh HARNESS CANDIDATE_DIR SYSTEM_DIR RECEIPT
#
# HARNESS is libretro_abi_test from tools/prepare-release.sh, CANDIDATE_DIR the
# candidate/ directory of the extracted archive and SYSTEM_DIR the frontend
# system directory that holds c64gs/. The PCM it checks is what the core hands
# to the frontend: it shows nothing about speakers or a physical pad.
set -eu
export LC_ALL=C

CORE=admiral64_libretro.so
ROM_KERNAL_SHA1=21940ef5f1bfe67d7537164f7ca130a1095b067a
ROM_CHAR_SHA1=adc7c31e18c7c7413d54802ef2f4193da14711aa
WIN_LINE='PASS: controller alone reaches a visible win with nonzero stereo PCM'
# The Deck's DMI product name; the variable lets the hermetic cases stand in.
DMI_FILE=${A64_DECK_DMI_FILE:-/sys/devices/virtual/dmi/id/product_name}
WORK=
PART=

fail() {
  printf 'deck-replay: %s\n' "$*" >&2
  exit 1
}

cleanup() {
  [ -z "$PART" ] || rm -f -- "$PART"
  [ -z "$WORK" ] || rm -rf "$WORK"
}

# digest BITS FILE
digest() {
  if command -v "sha${1}sum" >/dev/null 2>&1; then
    "sha${1}sum" < "$2" | awk '{ print $1 }'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a "$1" < "$2" | awk '{ print $1 }'
  else
    fail "install sha${1}sum or shasum to check digests"
  fi
}

listed() {
  awk -v name="$1" '$2 == name { print $1 }' "$candidate/SHA256SUMS"
}

if [ "$#" -ne 4 ]; then
  printf '%s\n' 'Usage: deck-replay.sh HARNESS CANDIDATE_DIR SYSTEM_DIR RECEIPT' >&2
  exit 2
fi
receipt=$4
# A failed run must not leave an earlier pass, so remove it before any check
# that can fail. Only a replay receipt is ever removed.
if [ -e "$receipt" ] || [ -L "$receipt" ]; then
  [ -f "$receipt" ] && grep -qx 'receipt=replay' "$receipt" ||
    fail "not overwriting a file that is not a replay receipt: $receipt"
  rm -f -- "$receipt"
fi

[ -f "$1" ] && [ -x "$1" ] || fail "the harness is not an executable file: $1"
harness=$(CDPATH='' cd -- "$(dirname -- "$1")" && pwd -P)/$(basename -- "$1")
candidate=$(CDPATH='' cd -- "$2" && pwd -P) || fail 'candidate directory is unavailable'
system=$(CDPATH='' cd -- "$3" && pwd -P) || fail 'system directory is unavailable'

[ -f "$candidate/SHA256SUMS" ] || fail 'the candidate has no SHA256SUMS'
while read -r want file; do
  case "$file" in
    ''|*/*) fail 'the candidate SHA256SUMS has a malformed line' ;;
  esac
  [ -f "$candidate/$file" ] && [ "$(digest 256 "$candidate/$file")" = "$want" ] ||
    fail "the candidate file differs from SHA256SUMS: $file"
done < "$candidate/SHA256SUMS"
for file in "$CORE" beacon.crt BUILD.txt; do
  [ -n "$(listed "$file")" ] || fail "the candidate SHA256SUMS does not list $file"
done
revision=$(sed -n 's/^source_revision=//p' "$candidate/BUILD.txt")
[ -n "$revision" ] || fail 'the candidate BUILD.txt lacks its source revision'

for rom in "390852-01.u4 $ROM_KERNAL_SHA1" "901225-01.u5 $ROM_CHAR_SHA1"; do
  name=${rom% *}
  [ -f "$system/c64gs/$name" ] || fail "supply owner firmware c64gs/$name"
  [ "$(digest 1 "$system/c64gs/$name")" = "${rom#* }" ] ||
    fail "c64gs/$name differs from the reference C64GS firmware"
done

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM
WORK=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-replay.XXXXXX")
status=0
if command -v timeout >/dev/null 2>&1; then
  timeout 120 "$harness" cartridge "$candidate/$CORE" "$system" "$candidate/beacon.crt" \
    > "$WORK/log" 2>&1 || status=$?
else
  "$harness" cartridge "$candidate/$CORE" "$system" "$candidate/beacon.crt" \
    > "$WORK/log" 2>&1 || status=$?
fi
cat "$WORK/log"
[ "$status" -eq 0 ] || fail "the harness failed with status $status"
grep -Fxq "$WIN_LINE" "$WORK/log" || fail 'the harness did not report the win and its PCM'

host=other
if [ -f "$DMI_FILE" ]; then
  case "$(cat "$DMI_FILE")" in
    Jupiter|Galileo) host=steamdeck ;;
  esac
fi
PART=$(mktemp "$(dirname -- "$receipt")/.replay.XXXXXX")
{
  printf '%s\n' 'receipt=replay' 'result=pass' 'firmware=stock'
  printf 'core_sha256=%s\n' "$(listed "$CORE")"
  printf 'beacon_crt_sha256=%s\n' "$(listed beacon.crt)"
  printf 'source_revision=%s\n' "$revision"
  printf 'candidate_manifest=%s\n' "$(digest 256 "$candidate/SHA256SUMS")"
  printf 'host=%s\n' "$host"
  printf 'date=%s\n' "$(date +%Y-%m-%d)"
  printf 'rom_390852_01_u4_sha1=%s\n' "$ROM_KERNAL_SHA1"
  printf 'rom_901225_01_u5_sha1=%s\n' "$ROM_CHAR_SHA1"
  printf 'harness_sha256=%s\n' "$(digest 256 "$harness")"
} > "$PART"
mv -f -- "$PART" "$receipt"
PART=
printf 'deck-replay: host=%s receipt=%s\n' "$host" "$receipt"
