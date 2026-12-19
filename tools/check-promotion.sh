#!/bin/sh
# Decide whether a release archive has stock-firmware and Steam Deck evidence
# for its exact core and cartridge, and a macOS and Windows pass for its source
# revision. The Deck evidence may instead be a replay receipt for the exact
# candidate plus an earlier candidate's physical receipt, while no file in
# CARRY_PATHS differs between the two source revisions. Local only: this publishes nothing.
set -eu
export LC_ALL=C

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
VERSION=$("$SCRIPT_DIR/version.sh")
NAME=admiral64-v$VERSION-linux-x86_64
CORE=admiral64_libretro.so
ROM_KERNAL_SHA1=21940ef5f1bfe67d7537164f7ca130a1095b067a
ROM_CHAR_SHA1=adc7c31e18c7c7413d54802ef2f4193da14711aa
# Every key a receipt must hold, with a value.
COMMON_KEYS='receipt result firmware core_sha256 beacon_crt_sha256 source_revision candidate_manifest'
STOCK_KEYS='frontend_image rom_390852_01_u4_sha1 rom_901225_01_u5_sha1'
DECK_KEYS='host mode entry launch xbox_input win_cue esde_version retroarch_version date'
REPLAY_KEYS='host date rom_390852_01_u4_sha1 rom_901225_01_u5_sha1 harness_sha256'
# A change to any of these since the physical session needs that session again:
# the adapter (controller mapping and audio output), the machine core and CPU
# (the bytes the observation ran on), SID synthesis and its voice state (audio
# output), what installs the files, the toolchain that decides where the core
# loads, and Beacon's controls and cue.
CARRY_PATHS='integrations/libretro src/sid.c src/machine_internal.h
  src/machine.c src/cpu6510.c
  tools/release/install.sh tools/release/rollback.sh tools/release/members.txt
  tools/libretro-builder games/beacon'
WORK_ROOT=
CRT_CONTENT_NAME=Beacon.crt

fail() {
  printf 'check-promotion: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: tools/check-promotion.sh ARCHIVE [--stock FILE] [--deck FILE] [--replay FILE] [--platforms FILE]' \
    '       tools/check-promotion.sh --check-receipt stock|deck|replay FILE CANDIDATE_DIR' >&2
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

# check_format KIND FILE
check_format() {
  [ "$(grep -c -v -e '^[a-z0-9_][a-z0-9_]*=' -e '^#' -e '^$' < "$2" || :)" = 0 ] ||
    fail "$1 receipt has a line that is not key=value"
  repeated=$(sed -n 's/^\([a-z0-9_]*\)=.*/\1/p' < "$2" | sort | uniq -d | sed -n '1p')
  [ -z "$repeated" ] || fail "$1 receipt repeats key $repeated"
}

# check_form KIND FILE KIND_KEYS: a complete passing receipt, of any candidate.
check_form() {
  check_format "$1" "$2"
  # First, so a receipt of the wrong type is named as such.
  require "$1" "$2" receipt "$1"
  for key in $COMMON_KEYS $3; do
    [ -n "$(value "$key" "$2")" ] || fail "$1 receipt is missing key $key"
  done
  require "$1" "$2" result pass
  require "$1" "$2" firmware stock
  for key in $COMMON_KEYS $3; do
    if value "$key" "$2" | tr 'A-Z' 'a-z' | grep -Eqx 'pending|todo|tbd|unknown|none|n/a|na'; then
      fail "$1 receipt $key holds the placeholder; write what you observed"
    fi
  done
}

# check_receipt KIND FILE KIND_KEYS: the same, for the exact candidate.
# Needs core_digest, crt_digest, expect_revision, expect_manifest and
# expect_source (where the last two came from) set by the caller.
check_receipt() {
  check_form "$1" "$2" "$3"
  [ "$(value core_sha256 "$2")" = "$core_digest" ] ||
    fail "$1 receipt core_sha256 differs from the archive core"
  [ "$(value beacon_crt_sha256 "$2")" = "$crt_digest" ] ||
    fail "$1 receipt beacon_crt_sha256 differs from the archive cartridge"
  is_hex "$(value source_revision "$2")" 40 ||
    fail "$1 receipt source_revision is not a commit ID"
  is_hex "$(value candidate_manifest "$2")" 64 ||
    fail "$1 receipt candidate_manifest is not a digest"
  # The same bytes built at another revision are another candidate.
  if [ "$(value source_revision "$2")" != "$expect_revision" ]; then
    fail "$1 receipt source_revision differs from $expect_source; qualify the staged candidate again"
  fi
  if [ "$(value candidate_manifest "$2")" != "$expect_manifest" ]; then
    fail "$1 receipt candidate_manifest differs from $expect_source; qualify the staged candidate again"
  fi
}

# One decision per receipt kind, used by the archive gate and the helper.
check_stock_receipt() {
  check_receipt stock "$1" "$STOCK_KEYS"
  require stock "$1" rom_390852_01_u4_sha1 "$ROM_KERNAL_SHA1"
  require stock "$1" rom_901225_01_u5_sha1 "$ROM_CHAR_SHA1"
}

check_replay_receipt() {
  check_receipt replay "$1" "$REPLAY_KEYS"
  require replay "$1" host steamdeck
  require replay "$1" rom_390852_01_u4_sha1 "$ROM_KERNAL_SHA1"
  require replay "$1" rom_901225_01_u5_sha1 "$ROM_CHAR_SHA1"
}

# What a person saw and heard on the Deck.
check_deck_observations() {
  require deck "$1" host steamdeck
  require deck "$1" mode gaming
  require deck "$1" launch pass
  require deck "$1" xbox_input pass
  require deck "$1" win_cue pass
  if ! value date "$1" | grep -Eqx '[0-9]{4}-[0-9]{2}-[0-9]{2}'; then
    fail 'deck receipt date is not YYYY-MM-DD'
  fi
  for key in esde_version retroarch_version; do
    if ! value "$key" "$1" | grep -Eq '[0-9]+\.[0-9]+'; then
      fail "deck receipt $key needs a dotted version number"
    fi
  done
  if ! value entry "$1" | grep -qF "$CRT_CONTENT_NAME"; then
    fail 'deck receipt entry does not name Beacon.crt; confirm the content file the entry launches'
  fi
}

check_deck_receipt() {
  check_receipt deck "$1" "$DECK_KEYS"
  check_deck_observations "$1"
}

# A physical receipt of an earlier candidate. The caller has already accepted a
# replay receipt for this one.
check_carried_deck_receipt() {
  check_form deck "$1" "$DECK_KEYS"
  old_revision=$(value source_revision "$1")
  is_hex "$old_revision" 40 || fail 'deck receipt source_revision is not a commit ID'
  is_hex "$(value candidate_manifest "$1")" 64 ||
    fail 'deck receipt candidate_manifest is not a digest'
  for key in core_sha256 beacon_crt_sha256; do
    is_hex "$(value "$key" "$1")" 64 || fail "deck receipt $key is not a digest"
  done
  # A carried receipt is reused only for the bytes it was made on: its core and
  # cartridge digests must equal the archive's, not merely look like digests.
  [ "$(value core_sha256 "$1")" = "$core_digest" ] ||
    fail 'carried deck receipt core_sha256 differs from the archive core'
  [ "$(value beacon_crt_sha256 "$1")" = "$crt_digest" ] ||
    fail 'carried deck receipt beacon_crt_sha256 differs from the archive cartridge'
  check_deck_observations "$1"
  repository="$SCRIPT_DIR/.."
  git -C "$repository" cat-file -e "$old_revision^{commit}" 2>/dev/null ||
    fail "git does not know the physical receipt revision $old_revision"
  git -C "$repository" cat-file -e "$expect_revision^{commit}" 2>/dev/null ||
    fail "git does not know the candidate revision $expect_revision"
  # shellcheck disable=SC2086 # CARRY_PATHS is a deliberate word list
  changed=$(GIT_NO_REPLACE_OBJECTS=1 git -C "$repository" diff --name-only --no-renames \
    --no-ext-diff "$old_revision" "$expect_revision" -- $CARRY_PATHS) ||
    fail 'git could not compare the physical receipt revision with the candidate'
  [ -z "$changed" ] || fail "cannot carry the physical receipt; retest on the Deck, these changed:
$changed"
}

# Written by tools/check-platform-gate.sh. It names a revision, not bytes.
check_platforms_receipt() {
  check_format platforms "$1"
  require platforms "$1" receipt platforms
  require platforms "$1" result pass
  if [ "$(value source_revision "$1")" != "$expect_revision" ]; then
    fail "platforms receipt source_revision differs from $expect_source"
  fi
  value run_id "$1" | grep -Eqx '[0-9]+' || fail 'platforms receipt needs a numeric run_id'
}

# derive_candidate DIR sets the digests, revision and manifest of a candidate.
derive_candidate() {
  [ -f "$1/beacon.crt" ] || fail 'the candidate has no beacon.crt'
  core_digest=$(awk -v name="$CORE" '$2 == name { print $1 }' "$1/SHA256SUMS")
  crt_digest=$(awk '$2 == "beacon.crt" { print $1 }' "$1/SHA256SUMS")
  is_hex "$core_digest" 64 && is_hex "$crt_digest" 64 ||
    fail 'the candidate manifest lacks a core or cartridge digest'
  cand_manifest=$(sha256_file "$1/SHA256SUMS")
  cand_revision=$(sed -n 's/^source_revision=//p' < "$1/BUILD.txt")
  is_hex "$cand_revision" 40 || fail 'the candidate BUILD.txt lacks its source revision'
}

# Validate one receipt against a candidate directory before the archive gate.
if [ "${1:-}" = --check-receipt ]; then
  [ "$#" -eq 4 ] || usage
  case "$2" in
    stock|deck|replay) ;;
    *) usage ;;
  esac
  [ -f "$3" ] || fail "$2 receipt is missing: $3"
  [ -d "$4" ] || fail "candidate directory is missing: $4"
  "$SCRIPT_DIR/check-libretro.sh" --verify-candidate "$4" ||
    fail 'the candidate does not verify'
  derive_candidate "$4"
  expect_revision=$cand_revision
  expect_manifest=$cand_manifest
  expect_source='the candidate'
  "check_${2}_receipt" "$3"
  printf 'check-promotion: %s receipt accepted: candidate_manifest=%s core_sha256=%s beacon_crt_sha256=%s\n' \
    "$2" "$expect_manifest" "$core_digest" "$crt_digest"
  exit 0
fi

archive=
stock=
deck=
platforms=
replay=
have_replay=
have_stock=
have_deck=
have_platforms=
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
    --replay)
      [ "$#" -ge 2 ] && [ -z "$have_replay" ] || usage
      have_replay=1
      replay=$2
      shift 2
      ;;
    --platforms)
      [ "$#" -ge 2 ] && [ -z "$have_platforms" ] || usage
      have_platforms=1
      platforms=$2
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
# The digests to match come from the archive, never from a receipt.
derive_candidate "$bundle/candidate"
# PROVENANCE.txt is read as text and must agree with the candidate it ships.
for key in candidate_manifest candidate_source_revision core_sha256 beacon_crt_sha256; do
  [ "$(grep -c "^$key=" < "$bundle/PROVENANCE.txt" || :)" = 1 ] ||
    fail "PROVENANCE.txt lacks or repeats key $key"
  [ -n "$(value "$key" "$bundle/PROVENANCE.txt")" ] ||
    fail "PROVENANCE.txt lacks or repeats key $key"
done
for key in candidate_manifest candidate_source_revision core_sha256 beacon_crt_sha256; do
  case "$key" in
    candidate_manifest) want=$cand_manifest ;;
    candidate_source_revision) want=$cand_revision ;;
    core_sha256) want=$core_digest ;;
    beacon_crt_sha256) want=$crt_digest ;;
  esac
  if [ "$(value "$key" "$bundle/PROVENANCE.txt")" != "$want" ]; then
    fail "the archive PROVENANCE.txt does not match its candidate: $key"
  fi
done
expect_revision=$(value candidate_source_revision "$bundle/PROVENANCE.txt")
expect_manifest=$(value candidate_manifest "$bundle/PROVENANCE.txt")
expect_source='the archive PROVENANCE.txt'

missing=
if [ -z "$have_stock" ] || [ ! -f "$stock" ]; then
  printf '%s\n' 'check-promotion: stock receipt is missing' >&2
  missing=1
fi
if [ -z "$have_deck" ] || [ ! -f "$deck" ]; then
  printf '%s\n' 'check-promotion: deck receipt is missing' >&2
  missing=1
fi
if [ -z "$have_platforms" ] || [ ! -f "$platforms" ]; then
  printf '%s\n' 'check-promotion: platforms receipt is missing' >&2
  missing=1
fi
if [ -n "$have_replay" ] && [ ! -f "$replay" ]; then
  printf '%s\n' 'check-promotion: replay receipt is missing' >&2
  missing=1
fi
[ -z "$missing" ] || exit 1

check_stock_receipt "$stock"
carried=
[ -z "$have_replay" ] || check_replay_receipt "$replay"
deck_manifest=$(value candidate_manifest "$deck")
if [ -n "$have_replay" ] && [ -n "$deck_manifest" ] && [ "$deck_manifest" != "$expect_manifest" ]; then
  check_carried_deck_receipt "$deck"
  carried=1
else
  check_deck_receipt "$deck"
fi
check_platforms_receipt "$platforms"

if [ -n "$carried" ]; then
  printf 'check-promotion: carried forward the physical Deck receipt %s: source_revision=%s candidate_manifest=%s date=%s\n' \
    "$deck" "$old_revision" "$deck_manifest" "$(value date "$deck")"
fi

printf 'check-promotion: eligible: core_sha256=%s beacon_crt_sha256=%s\n' \
  "$core_digest" "$crt_digest"
printf '%s\n' 'check-promotion: publication requires separate authorization; nothing was published'
