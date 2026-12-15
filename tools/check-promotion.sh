#!/bin/sh
# Decide whether a release archive has stock-firmware and Steam Deck evidence
# for its exact core and cartridge. Local only: this publishes nothing.
set -eu
export LC_ALL=C

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
NAME=admiral64-v0.1.0-linux-x86_64
CORE=admiral64_libretro.so
ROM_KERNAL_SHA1=21940ef5f1bfe67d7537164f7ca130a1095b067a
ROM_CHAR_SHA1=adc7c31e18c7c7413d54802ef2f4193da14711aa
# Every key a receipt must hold, with a value.
COMMON_KEYS='receipt result firmware core_sha256 beacon_crt_sha256 source_revision candidate_manifest'
STOCK_KEYS='frontend_image rom_390852_01_u4_sha1 rom_901225_01_u5_sha1'
DECK_KEYS='host mode entry launch xbox_input win_cue esde_version retroarch_version date'
WORK_ROOT=

fail() {
  printf 'check-promotion: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: tools/check-promotion.sh ARCHIVE [--stock FILE] [--deck FILE]' >&2
  exit 2
}

cleanup() {
  if [ -n "$WORK_ROOT" ]; then
    chmod -R u+rwX "$WORK_ROOT" 2>/dev/null || :
    rm -rf "$WORK_ROOT"
  fi
}

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$1" | awk '{ print $1 }'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 < "$1" | awk '{ print $1 }'
  else
    fail 'install sha256sum or shasum to check digests'
  fi
}

# is_hex VALUE LENGTH
is_hex() {
  case "$1" in
    ''|*[!0-9a-f]*) return 1 ;;
  esac
  [ "${#1}" -eq "$2" ]
}

# Receipts are read as text and never sourced or evaluated.
value() {
  sed -n "s/^$1=//p" < "$2"
}

# require KIND FILE KEY WANTED
require() {
  [ "$(value "$3" "$2")" = "$4" ] || fail "$1 receipt needs $3=$4"
}

# check_receipt KIND FILE KIND_KEYS
check_receipt() {
  [ "$(grep -c -v -e '^[a-z0-9_][a-z0-9_]*=' -e '^#' -e '^$' < "$2" || :)" = 0 ] ||
    fail "$1 receipt has a line that is not key=value"
  repeated=$(sed -n 's/^\([a-z0-9_]*\)=.*/\1/p' < "$2" | sort | uniq -d | sed -n '1p')
  [ -z "$repeated" ] || fail "$1 receipt repeats key $repeated"
  # First, so a receipt of the wrong type is named as such.
  require "$1" "$2" receipt "$1"
  for key in $COMMON_KEYS $3; do
    [ -n "$(value "$key" "$2")" ] || fail "$1 receipt is missing key $key"
  done
  require "$1" "$2" result pass
  require "$1" "$2" firmware stock
  [ "$(value core_sha256 "$2")" = "$core_digest" ] ||
    fail "$1 receipt core_sha256 differs from the archive core"
  [ "$(value beacon_crt_sha256 "$2")" = "$crt_digest" ] ||
    fail "$1 receipt beacon_crt_sha256 differs from the archive cartridge"
  # Recorded for the reader, not compared: a rewrap that changes only documents
  # keeps the evidence, while any core or cartridge change voids it.
  is_hex "$(value source_revision "$2")" 40 ||
    fail "$1 receipt source_revision is not a commit ID"
  is_hex "$(value candidate_manifest "$2")" 64 ||
    fail "$1 receipt candidate_manifest is not a digest"
}

archive=
stock=
deck=
have_stock=
have_deck=
while [ "$#" -gt 0 ]; do
  case "$1" in
    --stock)
      [ "$#" -ge 2 ] && [ -z "$have_stock" ] || usage
      have_stock=1
      stock=$2
      shift 2
      ;;
    --deck)
      [ "$#" -ge 2 ] && [ -z "$have_deck" ] || usage
      have_deck=1
      deck=$2
      shift 2
      ;;
    ''|-*) usage ;;
    *)
      [ -z "$archive" ] || usage
      archive=$1
      shift
      ;;
  esac
done
[ -n "$archive" ] || usage

[ -f "$archive" ] || fail "archive is missing: $archive"
[ -f "$archive.sha256" ] || fail "archive digest file is missing: $archive.sha256"
[ "$(awk 'NR == 1 { print $1 }' < "$archive.sha256")" = "$(sha256_file "$archive")" ] ||
  fail 'archive digest differs from its .sha256 file'

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM
WORK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-promotion.XXXXXX")

# Look at every member before extracting any. tar reads standard input, so no
# archive name can be taken for a remote host.
tar -tzf - < "$archive" > "$WORK_ROOT/names" ||
  fail 'archive cannot be listed; it is corrupt or truncated'
[ -s "$WORK_ROOT/names" ] || fail 'archive is empty'
while IFS= read -r member || [ -n "$member" ]; do
  case "$member" in
    /*) fail "archive member has an absolute name: $member" ;;
  esac
  case "/$member/" in
    */../*) fail "archive member name climbs out of the bundle: $member" ;;
  esac
  case "$member" in
    "$NAME"/*) ;;
    *) fail "archive member is outside $NAME/: $member" ;;
  esac
done < "$WORK_ROOT/names"
tar -tvzf - < "$archive" > "$WORK_ROOT/types" ||
  fail 'archive cannot be listed; it is corrupt or truncated'
[ -z "$(cut -c1 < "$WORK_ROOT/types" | tr -d 'd\n-')" ] ||
  fail 'archive holds a link or special file'

mkdir "$WORK_ROOT/out"
tar -xzf - -C "$WORK_ROOT/out" < "$archive" || fail 'archive cannot be extracted'
odd=$(find "$WORK_ROOT/out" \( ! -type f ! -type d \) -o \( -type f -links +1 \))
[ -z "$odd" ] || fail 'archive holds a link or special file'
bundle="$WORK_ROOT/out/$NAME"

[ -f "$bundle/SHA256SUMS" ] || fail 'bundle SHA256SUMS is missing'
: > "$WORK_ROOT/listed"
while IFS= read -r line || [ -n "$line" ]; do
  digest=${line%%  *}
  path=${line#*  }
  is_hex "$digest" 64 && [ "$line" = "$digest  $path" ] && [ -n "$path" ] ||
    fail 'bundle SHA256SUMS has a malformed line'
  case "/$path/" in
    //*|*/../*) fail "bundle SHA256SUMS names an unsafe path: $path" ;;
  esac
  [ -f "$bundle/$path" ] || fail "bundle file is missing: $path"
  [ "$(sha256_file "$bundle/$path")" = "$digest" ] ||
    fail "bundle file digest differs: $path"
  printf '%s\n' "$path" >> "$WORK_ROOT/listed"
done < "$bundle/SHA256SUMS"
(cd "$bundle" && find . -type f ! -path ./SHA256SUMS | sed 's|^\./||' | sort) > "$WORK_ROOT/present"
sort "$WORK_ROOT/listed" | cmp -s - "$WORK_ROOT/present" ||
  fail 'bundle SHA256SUMS does not list exactly the bundle files'
# The file set is fixed. A listed extra file is as unwelcome as an unlisted one.
sed '/^SHA256SUMS$/d' "$SCRIPT_DIR/release/members.txt" | sort |
  cmp -s - "$WORK_ROOT/present" || fail 'bundle is not exactly the expected file set'

"$SCRIPT_DIR/check-libretro.sh" --verify-candidate "$bundle/candidate" ||
  fail 'the candidate inside the archive does not verify'
[ -f "$bundle/candidate/beacon.crt" ] || fail 'the candidate inside the archive has no beacon.crt'
# The digests to match come from the archive, never from a receipt.
core_digest=$(awk -v name="$CORE" '$2 == name { print $1 }' "$bundle/candidate/SHA256SUMS")
crt_digest=$(awk '$2 == "beacon.crt" { print $1 }' "$bundle/candidate/SHA256SUMS")
is_hex "$core_digest" 64 && is_hex "$crt_digest" 64 ||
  fail 'the candidate manifest lacks a core or cartridge digest'

missing=
if [ -z "$have_stock" ] || [ ! -f "$stock" ]; then
  printf '%s\n' 'check-promotion: stock receipt is missing' >&2
  missing=1
fi
if [ -z "$have_deck" ] || [ ! -f "$deck" ]; then
  printf '%s\n' 'check-promotion: deck receipt is missing' >&2
  missing=1
fi
[ -z "$missing" ] || exit 1

check_receipt stock "$stock" "$STOCK_KEYS"
require stock "$stock" rom_390852_01_u4_sha1 "$ROM_KERNAL_SHA1"
require stock "$stock" rom_901225_01_u5_sha1 "$ROM_CHAR_SHA1"
check_receipt deck "$deck" "$DECK_KEYS"
require deck "$deck" host steamdeck
require deck "$deck" mode gaming
require deck "$deck" launch pass
require deck "$deck" xbox_input pass
require deck "$deck" win_cue pass

printf 'check-promotion: eligible: core_sha256=%s beacon_crt_sha256=%s\n' \
  "$core_digest" "$crt_digest"
printf '%s\n' 'check-promotion: publication requires separate authorization; nothing was published'
