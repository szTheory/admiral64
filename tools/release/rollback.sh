#!/bin/sh
# Restore what install.sh replaced. Self-contained. Targets Linux x86_64.
set -eu

CORE=admiral64_libretro.so
CRT=Beacon.crt
BACKUP=.a64-previous
NEWLINE='
'
lock_held=
core_temp=
crt_temp=

fail() {
  printf 'rollback: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: rollback.sh --core-dir DIR --content-dir DIR' >&2
  exit 2
}

# Removes only what this run created.
cleanup() {
  # A second signal must not interrupt the cleanup.
  trap '' HUP INT TERM PIPE
  [ -z "$core_temp" ] || rm -f -- "$core_temp" || :
  [ -z "$crt_temp" ] || rm -f -- "$crt_temp" || :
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

# Sets value. The record is parsed, never sourced.
read_key() {
  count=$(grep -c "^$1=" "$state" || :)
  [ "$count" != 0 ] || fail "state record is missing key $1: $state"
  [ "$count" = 1 ] || fail "state record repeats key $1: $state"
  value=$(sed -n "s/^$1=//p" "$state")
}

require_previous() {
  [ "$1" = absent ] || is_digest "$1" || fail "state record has an invalid digest: $state"
}

# Sets restore when the previous file, or its absence, has to be put back.
check_target() {
  target=$1
  previous=$2
  installed=$3
  backup="$target$BACKUP"
  restore=
  if [ -L "$target" ]; then
    fail "target is a symlink: $target"
  elif [ -e "$target" ] && [ ! -f "$target" ]; then
    fail "target is not a regular file: $target"
  fi
  current=absent
  [ ! -f "$target" ] || current=$(sha256_file "$target")
  [ "$current" = "$installed" ] || [ "$current" = "$previous" ] ||
    fail "target was changed after install: $target"
  if [ -e "$backup" ] || [ -L "$backup" ]; then
    [ "$previous" != absent ] || fail "unexpected backup: $backup"
    [ -f "$backup" ] && [ ! -L "$backup" ] && [ "$(sha256_file "$backup")" = "$previous" ] ||
      fail "backup digest differs: $backup"
    restore=1
  elif [ "$current" != "$previous" ]; then
    [ "$previous" = absent ] || fail "needed backup is missing: $backup"
    restore=1
  fi
}

[ "$#" -eq 4 ] || usage
core_argument=
content_argument=
have_core=
have_content=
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
    *) usage ;;
  esac
  shift 2
done
[ -n "$core_argument" ] && [ -n "$content_argument" ] || usage

command -v sha256sum >/dev/null 2>&1 || command -v shasum >/dev/null 2>&1 ||
  fail 'sha256sum or shasum is required'
resolve_directory core "$core_argument"
core_dir=$resolved_dir
resolve_directory content "$content_argument"
content_dir=$resolved_dir

core_target="$core_dir/$CORE"
crt_target="$content_dir/$CRT"
state="$core_dir/admiral64-install.state"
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

# Validate everything before the first write.
[ -f "$state" ] && [ ! -L "$state" ] || fail "no install record: $state"
read_key core_previous
core_previous=$value
read_key core_installed
core_installed=$value
read_key crt_previous
crt_previous=$value
read_key crt_installed
crt_installed=$value
read_key content_dir
recorded_content=$value
require_previous "$core_previous"
require_previous "$crt_previous"
is_digest "$core_installed" && is_digest "$crt_installed" ||
  fail "state record has an invalid digest: $state"
[ "$recorded_content" = "$content_dir" ] ||
  fail "the install record is for a different content directory: $recorded_content"
check_target "$core_target" "$core_previous" "$core_installed"
core_restore=$restore
check_target "$crt_target" "$crt_previous" "$crt_installed"
crt_restore=$restore

# Sets temp_copy to a verified copy of the backup beside its target.
copy_backup() {
  cp -p -- "$1$BACKUP" "$temp_copy"
  [ "$(sha256_file "$temp_copy")" = "$2" ] || fail "copy differs for $1"
}

if [ -n "$core_restore" ]; then
  if [ "$core_previous" = absent ]; then
    rm -f -- "$core_target"
  else
    trap '' HUP INT TERM PIPE
    core_temp=$(mktemp "$core_dir/.admiral64-old.XXXXXX")
    arm_signals
    temp_copy=$core_temp
    copy_backup "$core_target" "$core_previous"
    mv -f -- "$core_temp" "$core_target"
    core_temp=
  fi
fi
if [ -n "$crt_restore" ]; then
  if [ "$crt_previous" = absent ]; then
    rm -f -- "$crt_target"
  else
    trap '' HUP INT TERM PIPE
    crt_temp=$(mktemp "$content_dir/.admiral64-old.XXXXXX")
    arm_signals
    temp_copy=$crt_temp
    copy_backup "$crt_target" "$crt_previous"
    mv -f -- "$crt_temp" "$crt_target"
    crt_temp=
  fi
fi

# Backups go next and the record last, so an interrupted run can be repeated.
rm -f -- "$core_target$BACKUP" "$crt_target$BACKUP"
rm -f -- "$state"

printf 'rollback: restored %s\n' "$core_target"
printf 'rollback: restored %s\n' "$crt_target"
