#!/bin/sh
# Install the admiral64 core and Beacon into explicit directories.
# Self-contained: needs only this bundle. Targets Linux x86_64.
set -eu

CORE=admiral64_libretro.so
CRT=Beacon.crt
INFO=admiral64_libretro.info
BACKUP=.a64-previous
NEWLINE='
'
lock_held=
core_temp=
crt_temp=
info_temp=
state_temp=
core_backup_made=
crt_backup_made=
info_backup_made=
state=

fail() {
  printf 'install: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: install.sh --core-dir DIR --content-dir DIR --core-info-dir DIR' >&2
  exit 2
}

# Removes only what this run created.
cleanup() {
  # A second signal must not interrupt the cleanup.
  trap '' HUP INT TERM PIPE
  [ -z "$core_temp" ] || rm -f -- "$core_temp" || :
  [ -z "$crt_temp" ] || rm -f -- "$crt_temp" || :
  [ -z "$info_temp" ] || rm -f -- "$info_temp" || :
  [ -z "$state_temp" ] || rm -f -- "$state_temp" || :
  if [ -n "$state" ] && [ ! -e "$state" ] && [ ! -L "$state" ]; then
    [ -z "$core_backup_made" ] || rm -f -- "$core_backup_made" || :
    [ -z "$crt_backup_made" ] || rm -f -- "$crt_backup_made" || :
    [ -z "$info_backup_made" ] || rm -f -- "$info_backup_made" || :
  fi
  [ -z "$lock_held" ] || rmdir -- "$lock_held" || :
}

arm_signals() {
  trap 'exit 130' INT
  trap 'exit 1' HUP TERM PIPE
}

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$1" | awk '{ print $1 }'
  else
    shasum -a 256 < "$1" | awk '{ print $1 }'
  fi
}

is_digest() {
  case "$1" in
    ''|*[!0-9a-f]*) return 1 ;;
  esac
  [ "${#1}" -eq 64 ]
}

# Sets resolved_dir. The raw argument is tested before command substitution,
# which would strip a trailing newline.
resolve_directory() {
  role=$1
  raw=$2
  case "$raw" in
    *"$NEWLINE"*) fail "$role directory path contains a newline" ;;
    /*) ;;
    *) raw=./$raw ;;
  esac
  [ -d "$raw" ] || fail "$role directory does not exist: $2"
  resolved_dir=$(CDPATH='' cd -- "$raw" && pwd -P && printf x) ||
    fail "$role directory cannot be entered: $2"
  resolved_dir=${resolved_dir%"${NEWLINE}x"}
  case "$resolved_dir" in
    *"$NEWLINE"*) fail "$role directory resolves to a path with a newline" ;;
  esac
  [ -w "$resolved_dir" ] || fail "$role directory is not writable: $resolved_dir"
}

# Every listed file must be present and unaltered before anything is written.
verify_bundle() {
  sums="$bundle/SHA256SUMS"
  [ -f "$sums" ] && [ ! -L "$sums" ] && [ -s "$sums" ] ||
    fail 'bundle SHA256SUMS is missing or not a regular file'
  [ -d "$bundle/candidate" ] && [ ! -L "$bundle/candidate" ] ||
    fail 'bundle candidate/ is missing or not a directory'
  listed='|'
  while IFS= read -r line || [ -n "$line" ]; do
    digest=${line%%  *}
    path=${line#*  }
    is_digest "$digest" && [ "$line" = "$digest  $path" ] && [ -n "$path" ] ||
      fail 'bundle SHA256SUMS has a malformed line'
    case "/$path/" in
      //*|*/../*) fail "bundle SHA256SUMS names an unsafe path: $path" ;;
    esac
    [ ! -L "$bundle/$path" ] || fail "bundle file is a symlink: $path"
    [ -e "$bundle/$path" ] || fail "bundle file is missing: $path"
    [ -f "$bundle/$path" ] || fail "bundle file is not a regular file: $path"
    [ -s "$bundle/$path" ] || fail "bundle file is empty: $path"
    [ "$(sha256_file "$bundle/$path")" = "$digest" ] ||
      fail "bundle file digest differs: $path"
    listed="$listed$path|"
  done < "$sums"
  for path in install.sh rollback.sh candidate/$CORE candidate/relay.prg \
      candidate/BUILD.txt candidate/LIBRETRO-LICENSE.txt candidate/SHA256SUMS \
      candidate/CORE-SHA256 candidate/beacon.crt candidate/BEACON-LICENSE.txt \
      candidate/admiral64_libretro.info; do
    case "$listed" in
      *"|$path|"*) ;;
      *) fail "bundle SHA256SUMS does not list $path" ;;
    esac
  done
  entries=$(find "$bundle/candidate/." -mindepth 1 | wc -l | tr -d '[:space:]')
  [ "$entries" = 9 ] || fail 'bundle candidate/ holds unexpected files'
}

check_target() {
  if [ -L "$1" ]; then
    fail "target is a symlink: $1"
  elif [ -d "$1" ]; then
    fail "target is a directory: $1"
  elif [ -e "$1" ] && [ ! -f "$1" ]; then
    fail "target is not a regular file: $1"
  fi
}

check_no_backup() {
  if [ -e "$1$BACKUP" ] || [ -L "$1$BACKUP" ]; then
    fail "stray backup exists: $1$BACKUP; the targets were not changed by this run; move or remove that file, then install again"
  fi
}

current_digest() {
  if [ -f "$1" ]; then
    sha256_file "$1"
  else
    printf '%s\n' absent
  fi
}

recorded() {
  sed -n "s/^$1=//p" "$state"
}

[ "$#" -eq 6 ] || usage
core_argument=
content_argument=
info_argument=
have_core=
have_content=
have_info=
while [ "$#" -gt 0 ]; do
  case "$1" in
    --core-dir)
      [ -z "$have_core" ] || usage
      have_core=1
      core_argument=$2
      ;;
    --content-dir)
      [ -z "$have_content" ] || usage
      have_content=1
      content_argument=$2
      ;;
    --core-info-dir)
      [ -z "$have_info" ] || usage
      have_info=1
      info_argument=$2
      ;;
    *) usage ;;
  esac
  shift 2
done
[ -n "$core_argument" ] && [ -n "$content_argument" ] && [ -n "$info_argument" ] || usage

command -v sha256sum >/dev/null 2>&1 || command -v shasum >/dev/null 2>&1 ||
  fail 'sha256sum or shasum is required'
resolve_directory core "$core_argument"
core_dir=$resolved_dir
resolve_directory content "$content_argument"
content_dir=$resolved_dir
resolve_directory 'core info' "$info_argument"
info_dir=$resolved_dir
bundle=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
verify_bundle
core_new=$(sha256_file "$bundle/candidate/$CORE")
crt_new=$(sha256_file "$bundle/candidate/beacon.crt")
info_new=$(sha256_file "$bundle/candidate/$INFO")

core_target="$core_dir/$CORE"
crt_target="$content_dir/$CRT"
info_target="$info_dir/$INFO"
lock="$core_dir/admiral64-install.lock"

trap cleanup EXIT
# No signal may arrive between taking the lock and recording that we hold it.
trap '' HUP INT TERM PIPE
if mkdir -- "$lock" 2>/dev/null; then
  lock_held=$lock
fi
arm_signals
[ -n "$lock_held" ] ||
  fail "cannot take the lock $lock; the targets were not changed by this run; if no install or rollback is running, remove that directory"

check_target "$core_target"
check_target "$crt_target"
check_target "$info_target"
state="$core_dir/admiral64-install.state"
if [ -L "$state" ] || { [ -e "$state" ] && [ ! -f "$state" ]; }; then
  fail "state record path is not a regular file: $state"
fi
if [ -f "$state" ]; then
  if [ "$(recorded core_installed)" = "$core_new" ] &&
     [ "$(recorded crt_installed)" = "$crt_new" ] &&
     [ "$(recorded info_installed)" = "$info_new" ] &&
     [ "$(recorded content_dir)" = "$content_dir" ] &&
     [ "$(recorded info_dir)" = "$info_dir" ]; then
    if [ "$(current_digest "$core_target")" = "$core_new" ] &&
       [ "$(current_digest "$crt_target")" = "$crt_new" ] &&
       [ "$(current_digest "$info_target")" = "$info_new" ]; then
      printf '%s\n' 'install: already installed; nothing changed'
      exit 0
    fi
    fail "an install of this bundle is incomplete or its files changed: $state; run rollback.sh with the same directories first"
  fi
  fail "a record of a different install exists: $state; run rollback.sh with that install's directories first"
fi
check_no_backup "$core_target"
check_no_backup "$crt_target"
check_no_backup "$info_target"

core_previous=absent
crt_previous=absent
info_previous=absent
if [ -f "$core_target" ]; then
  core_backup_made="$core_target$BACKUP"
  cp -p -- "$core_target" "$core_backup_made"
  cmp -s -- "$core_target" "$core_backup_made" || fail "backup differs from $core_target"
  core_previous=$(sha256_file "$core_backup_made")
fi
if [ -f "$crt_target" ]; then
  crt_backup_made="$crt_target$BACKUP"
  cp -p -- "$crt_target" "$crt_backup_made"
  cmp -s -- "$crt_target" "$crt_backup_made" || fail "backup differs from $crt_target"
  crt_previous=$(sha256_file "$crt_backup_made")
fi
if [ -f "$info_target" ]; then
  info_backup_made="$info_target$BACKUP"
  cp -p -- "$info_target" "$info_backup_made"
  cmp -s -- "$info_target" "$info_backup_made" || fail "backup differs from $info_target"
  info_previous=$(sha256_file "$info_backup_made")
fi

# The record is complete before the first target changes.
trap '' HUP INT TERM PIPE
state_temp=$(mktemp "$core_dir/.admiral64-state.XXXXXX")
arm_signals
{
  printf 'core_previous=%s\n' "$core_previous"
  printf 'core_installed=%s\n' "$core_new"
  printf 'crt_previous=%s\n' "$crt_previous"
  printf 'crt_installed=%s\n' "$crt_new"
  printf 'info_previous=%s\n' "$info_previous"
  printf 'info_installed=%s\n' "$info_new"
  printf 'content_dir=%s\n' "$content_dir"
  printf 'info_dir=%s\n' "$info_dir"
} > "$state_temp"
chmod 644 "$state_temp"
mv -f -- "$state_temp" "$state"
state_temp=

trap '' HUP INT TERM PIPE
core_temp=$(mktemp "$core_dir/.admiral64-new.XXXXXX")
crt_temp=$(mktemp "$content_dir/.admiral64-new.XXXXXX")
info_temp=$(mktemp "$info_dir/.admiral64-new.XXXXXX")
arm_signals
cp -- "$bundle/candidate/$CORE" "$core_temp"
cp -- "$bundle/candidate/beacon.crt" "$crt_temp"
cp -- "$bundle/candidate/$INFO" "$info_temp"
[ "$(sha256_file "$core_temp")" = "$core_new" ] || fail "copy differs for $core_target"
[ "$(sha256_file "$crt_temp")" = "$crt_new" ] || fail "copy differs for $crt_target"
[ "$(sha256_file "$info_temp")" = "$info_new" ] || fail "copy differs for $info_target"
chmod 644 "$core_temp" "$crt_temp" "$info_temp"
mv -f -- "$core_temp" "$core_target"
core_temp=
mv -f -- "$crt_temp" "$crt_target"
crt_temp=
mv -f -- "$info_temp" "$info_target"
info_temp=

printf 'install: installed %s\n' "$core_target"
printf 'install: installed %s\n' "$crt_target"
printf 'install: installed %s\n' "$info_target"
printf '%s\n' 'install: undo with rollback.sh and the same directories'
