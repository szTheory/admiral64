#!/bin/sh
# Hermetic success, refusal and recovery cases for packaging, install and
# rollback. No Docker and no network. Output is TAP.
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
PACKAGE="$PROJECT_ROOT/tools/package-release.sh"
NAME=admiral64-v0.1.0-linux-x86_64
CORE=admiral64_libretro.so
NEWLINE='
'

fail() {
  printf 'check-release-scripts: %s\n' "$*" >&2
  exit 1
}

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-release-scripts.sh' >&2
  exit 2
fi

ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-release-test.XXXXXX")
ROOT=$(CDPATH='' cd -- "$ROOT" && pwd -P)
cleanup() {
  chmod -R u+w "$ROOT" 2>/dev/null || :
  rm -rf "$ROOT"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

REAL_CP=$(command -v cp)
REAL_MV=$(command -v mv)

digest() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$1" | awk '{ print $1 }'
  else
    shasum -a 256 < "$1" | awk '{ print $1 }'
  fi
}

die() {
  printf '%s\n' "$*"
  exit 1
}

# Builds a candidate with tiny fake files under $1 and sets CANDIDATE.
# $2 is the source revision; $3 is "uncartridged" for one without Beacon.
make_candidate() {
  build="$1/build"
  mkdir -p "$build"
  printf 'fake core\n' > "$build/$CORE"
  printf 'fake relay\n' > "$build/relay.prg"
  printf 'fake libretro license\n' > "$build/LIBRETRO-LICENSE.txt"
  set -- "$1" "$2" "${3:-}" "$CORE" relay.prg BUILD.txt LIBRETRO-LICENSE.txt
  {
    printf '%s\n' 'abi_tracer=pass' 'abi_lifecycle=pass'
    [ "$3" = uncartridged ] || printf '%s\n' 'abi_cartridge_authored=pass'
    printf 'source_revision=%s\n' "$2"
  } > "$build/BUILD.txt"
  if [ "$3" != uncartridged ]; then
    printf 'fake cartridge\n' > "$build/beacon.crt"
    printf 'fake beacon license\n' > "$build/BEACON-LICENSE.txt"
    set -- "$@" beacon.crt BEACON-LICENSE.txt
  fi
  parent=$1
  shift 3
  digest "$build/$CORE" > "$build/CORE-SHA256"
  for file; do
    printf '%s  %s\n' "$(digest "$build/$file")" "$file"
  done > "$build/SHA256SUMS"
  CANDIDATE="$parent/$(digest "$build/SHA256SUMS")"
  "$REAL_MV" "$build" "$CANDIDATE"
}

# Sorted path, type, link target and content digest of everything under $1.
snapshot() {
  (
    cd "$1"
    find . -exec sh -c '
      for path; do
        if [ -L "$path" ]; then
          printf "link %s -> %s\n" "$path" "$(readlink "$path")"
        elif [ -d "$path" ]; then
          printf "dir %s\n" "$path"
        elif [ -f "$path" ]; then
          if command -v sha256sum >/dev/null 2>&1; then
            sum=$(sha256sum < "$path")
          else
            sum=$(shasum -a 256 < "$path")
          fi
          printf "file %s %s\n" "$path" "$sum"
        else
          printf "other %s\n" "$path"
        fi
      done
    ' sh {} +
  ) | LC_ALL=C sort
}

same_as() {
  snapshot "$PROFILE" > "$CASE/after"
  diff "$1" "$CASE/after" || die 'the profile changed'
}

no_leftovers() {
  left=$(find "$PROFILE" -name 'admiral64-install.lock' -o -name '.admiral64*')
  [ -z "$left" ] || die "left behind: $left"
}

# refuses STATUS MESSAGE COMMAND...: COMMAND must fail that way and change nothing.
refuses() {
  want_status=$1
  want_message=$2
  shift 2
  snapshot "$PROFILE" > "$CASE/before"
  if "$@" > "$CASE/out" 2>&1; then
    cat "$CASE/out"
    die "unexpected success, wanted: $want_message"
  else
    status=$?
  fi
  cat "$CASE/out"
  [ "$status" = "$want_status" ] || die "status $status, wanted $want_status"
  grep -F -- "$want_message" "$CASE/out" >/dev/null || die "missing message: $want_message"
  same_as "$CASE/before"
}

succeeds() {
  if "$@" > "$CASE/out" 2>&1; then
    cat "$CASE/out"
  else
    status=$?
    cat "$CASE/out"
    die "command failed with status $status"
  fi
  no_leftovers
}

# A private bundle copy and an empty profile with spaces in its names.
new_profile() {
  BUNDLE="$CASE/bundle"
  cp -R "$MASTER_BUNDLE" "$BUNDLE"
  PROFILE="$CASE/profile"
  CORE_DIR="$PROFILE/core dir"
  CONTENT_DIR="$PROFILE/content dir"
  mkdir -p "$CORE_DIR" "$CONTENT_DIR"
}

previous_files() {
  printf 'previous core\n' > "$CORE_DIR/$CORE"
  printf 'previous cartridge\n' > "$CONTENT_DIR/Beacon.crt"
}

install_bundle() {
  "$BUNDLE/install.sh" --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR"
}

rollback_bundle() {
  "$BUNDLE/rollback.sh" --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR"
}

is_installed() {
  cmp "$BUNDLE/candidate/$CORE" "$CORE_DIR/$CORE" || die 'core not installed'
  cmp "$BUNDLE/candidate/beacon.crt" "$CONTENT_DIR/Beacon.crt" || die 'cartridge not installed'
}

# Replaces one command for the script under test: $1 is cp or mv, $2 matches
# its last argument, $3 is what happens instead or first.
shim() {
  case "$1" in
    cp) real=$REAL_CP ;;
    mv) real=$REAL_MV ;;
  esac
  mkdir -p "$CASE/shim"
  {
    printf '#!/bin/sh\nfor argument; do last=$argument; done\n'
    printf 'case "$last" in\n  %s) %s ;;\nesac\n' "$2" "$3"
    printf 'exec "%s" "$@"\n' "$real"
  } > "$CASE/shim/$1"
  chmod +x "$CASE/shim/$1"
}

shimmed() {
  PATH="$CASE/shim:$PATH" "$@"
}

# The script must fail and leave neither lock nor temporary file.
fails_cleanly() {
  if "$@" > "$CASE/out" 2>&1; then
    cat "$CASE/out"
    die 'unexpected success'
  fi
  cat "$CASE/out"
  no_leftovers
}

round_trip() {
  snapshot "$PROFILE" > "$CASE/start"
  succeeds install_bundle
  is_installed
  [ -f "$CORE_DIR/admiral64-install.state" ] || die 'no state record'
  succeeds rollback_bundle
  same_as "$CASE/start"
}

case_bundle_layout() {
  PROFILE=$MASTER_BUNDLE
  (cd "$PROFILE" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) > "$CASE/members"
  for member in LICENSE NOTICE PROVENANCE.txt SHA256SUMS install.sh rollback.sh \
      candidate/BEACON-LICENSE.txt candidate/BUILD.txt candidate/CORE-SHA256 \
      candidate/LIBRETRO-LICENSE.txt candidate/SHA256SUMS "candidate/$CORE" \
      candidate/beacon.crt candidate/relay.prg; do
    grep -qx -- "$member" "$CASE/members" || die "missing member $member"
  done
  [ "$(wc -l < "$CASE/members" | tr -d ' ')" = 14 ] || die 'unexpected members'
  diff -r "$MASTER_CANDIDATE" "$PROFILE/candidate" || die 'candidate/ differs'
  for key in packaging_revision candidate_manifest candidate_source_revision \
      core_sha256 beacon_crt_sha256; do
    grep -q "^$key=[0-9a-f]" "$PROFILE/PROVENANCE.txt" || die "PROVENANCE lacks $key"
  done
  listed=$(awk '{ print $2 }' "$PROFILE/SHA256SUMS")
  [ "$listed" = "$(grep -vx SHA256SUMS "$CASE/members")" ] || die 'SHA256SUMS order or set'
  [ -x "$PROFILE/install.sh" ] && [ -x "$PROFILE/rollback.sh" ] || die 'scripts not executable'
}

case_round_trip_present() {
  new_profile
  previous_files
  round_trip
}

case_round_trip_absent() {
  new_profile
  round_trip
}

case_round_trip_core_only() {
  new_profile
  printf 'previous core\n' > "$CORE_DIR/$CORE"
  round_trip
}

case_round_trip_symlinked() {
  new_profile
  previous_files
  ln -s 'core dir' "$PROFILE/core link"
  ln -s 'content dir' "$PROFILE/content link"
  snapshot "$PROFILE" > "$CASE/start"
  succeeds "$BUNDLE/install.sh" --core-dir "$PROFILE/core link" \
    --content-dir "$PROFILE/content link"
  is_installed
  grep -qx "content_dir=$CONTENT_DIR" "$CORE_DIR/admiral64-install.state" ||
    die 'the record does not hold the resolved content directory'
  cd "$PROFILE"
  succeeds "$BUNDLE/rollback.sh" --content-dir 'content dir' --core-dir 'core link'
  same_as "$CASE/start"
}

case_reinstall() {
  new_profile
  previous_files
  succeeds install_bundle
  snapshot "$PROFILE" > "$CASE/installed"
  succeeds install_bundle
  grep -F 'already installed' "$CASE/out" || die 'no already installed message'
  same_as "$CASE/installed"
}

case_usage() {
  new_profile
  previous_files
  script="$BUNDLE/$1"
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR"
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR" --other "$CONTENT_DIR"
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR" --core-dir "$CONTENT_DIR"
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR" --content-dir ''
  refuses 2 'Usage:' "$script"
}

case_missing_directory() {
  new_profile
  previous_files
  refuses 1 'core directory does not exist' "$BUNDLE/$1" \
    --core-dir "$PROFILE/absent" --content-dir "$CONTENT_DIR"
  refuses 1 'content directory does not exist' "$BUNDLE/$1" \
    --core-dir "$CORE_DIR" --content-dir "$PROFILE/absent"
}

case_unwritable_directory() {
  new_profile
  previous_files
  chmod 555 "$CORE_DIR"
  refuses 1 'core directory is not writable' install_bundle
  chmod 755 "$CORE_DIR"
  chmod 555 "$CONTENT_DIR"
  refuses 1 'content directory is not writable' install_bundle
  chmod 755 "$CONTENT_DIR"
}

flip_byte() {
  { printf 'X'; tail -c +2 "$1"; } > "$CASE/flipped"
  cat "$CASE/flipped" > "$1"
}

# $1 is how to damage the bundle, $2 the expected message.
case_bundle() {
  new_profile
  previous_files
  case "$1" in
    missing) rm "$BUNDLE/candidate/beacon.crt" ;;
    empty) : > "$BUNDLE/candidate/beacon.crt" ;;
    symlink)
      "$REAL_MV" "$BUNDLE/candidate/beacon.crt" "$CASE/elsewhere.crt"
      ln -s "$CASE/elsewhere.crt" "$BUNDLE/candidate/beacon.crt" ;;
    flip-core) flip_byte "$BUNDLE/candidate/$CORE" ;;
    flip-crt) flip_byte "$BUNDLE/candidate/beacon.crt" ;;
    flip-sums) flip_byte "$BUNDLE/SHA256SUMS" ;;
    malformed) printf 'not a manifest line\n' >> "$BUNDLE/SHA256SUMS" ;;
    unsafe)
      printf '%s  %s\n' "$(digest "$BUNDLE/LICENSE")" ../bundle/LICENSE >> "$BUNDLE/SHA256SUMS" ;;
    unlisted)
      grep -v '  rollback.sh$' "$BUNDLE/SHA256SUMS" > "$CASE/sums"
      cat "$CASE/sums" > "$BUNDLE/SHA256SUMS" ;;
    extra) printf 'extra\n' > "$BUNDLE/candidate/firmware.rom" ;;
    extra-dotfile) printf 'extra\n' > "$BUNDLE/candidate/.extra" ;;
  esac
  refuses 1 "$2" install_bundle
}

# $1 is core or crt, $2 the kind of entry, $3 the expected message.
case_target() {
  new_profile
  previous_files
  case "$1" in
    core) target="$CORE_DIR/$CORE" ;;
    crt) target="$CONTENT_DIR/Beacon.crt" ;;
  esac
  rm "$target"
  case "$2" in
    symlink)
      printf 'elsewhere\n' > "$PROFILE/elsewhere"
      ln -s "$PROFILE/elsewhere" "$target" ;;
    directory) mkdir "$target" ;;
    fifo) mkfifo "$target" ;;
  esac
  refuses 1 "$3: $target" install_bundle
}

case_stray_backup() {
  new_profile
  previous_files
  printf 'stray\n' > "$CORE_DIR/$CORE.a64-previous"
  refuses 1 "stray backup exists: $CORE_DIR/$CORE.a64-previous" install_bundle
  grep -F 'targets were not changed by this run' "$CASE/out" || die 'no advice'
  rm "$CORE_DIR/$CORE.a64-previous"
  ln -s "$PROFILE/nowhere" "$CONTENT_DIR/Beacon.crt.a64-previous"
  refuses 1 "stray backup exists: $CONTENT_DIR/Beacon.crt.a64-previous" install_bundle
}

case_other_record() {
  new_profile
  previous_files
  succeeds install_bundle
  mkdir "$PROFILE/other"
  refuses 1 'a record of a different install exists' "$BUNDLE/install.sh" \
    --core-dir "$CORE_DIR" --content-dir "$PROFILE/other"
  grep -F 'rollback.sh' "$CASE/out" || die 'does not name rollback.sh'
}

case_record_path() {
  new_profile
  previous_files
  ln -s "$PROFILE/nowhere" "$CORE_DIR/admiral64-install.state"
  refuses 1 'state record path is not a regular file' install_bundle
}

case_held_lock() {
  new_profile
  previous_files
  [ "$1" = install.sh ] || succeeds install_bundle
  mkdir "$CORE_DIR/admiral64-install.lock"
  refuses 1 'cannot take the lock' "$BUNDLE/$1" \
    --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR"
  [ -d "$CORE_DIR/admiral64-install.lock" ] || die 'removed a lock it did not take'
}

# The sibling without the newline exists, so stripping it would hit that one.
case_newline() {
  new_profile
  previous_files
  script="$BUNDLE/$1"
  mkdir "$PROFILE/bad${NEWLINE}name" "$CORE_DIR$NEWLINE" "$CONTENT_DIR$NEWLINE"
  refuses 1 'core directory path contains a newline' "$script" \
    --core-dir "$PROFILE/bad${NEWLINE}name" --content-dir "$CONTENT_DIR"
  refuses 1 'core directory path contains a newline' "$script" \
    --core-dir "$CORE_DIR$NEWLINE" --content-dir "$CONTENT_DIR"
  refuses 1 'content directory path contains a newline' "$script" \
    --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR$NEWLINE"
  ln -s "content dir$NEWLINE" "$PROFILE/innocent"
  refuses 1 'content directory resolves to a path with a newline' "$script" \
    --core-dir "$CORE_DIR" --content-dir "$PROFILE/innocent"
}

case_failure_before_record() {
  new_profile
  previous_files
  snapshot "$PROFILE" > "$CASE/start"
  shim cp '*/Beacon.crt.a64-previous' 'exit 1'
  fails_cleanly shimmed install_bundle
  same_as "$CASE/start"
}

# $1 is how placing the second target goes wrong.
case_half_install() {
  new_profile
  previous_files
  snapshot "$PROFILE" > "$CASE/start"
  shim mv '*/Beacon.crt' "$1"
  fails_cleanly shimmed install_bundle
  cmp "$BUNDLE/candidate/$CORE" "$CORE_DIR/$CORE" || die 'the core was not placed'
  printf 'previous cartridge\n' | cmp - "$CONTENT_DIR/Beacon.crt" || die 'cartridge changed'
  refuses 1 'is incomplete' install_bundle
  grep -F 'run rollback.sh' "$CASE/out" || die 'does not name rollback.sh'
  succeeds rollback_bundle
  same_as "$CASE/start"
}

case_target_put_back() {
  new_profile
  previous_files
  snapshot "$PROFILE" > "$CASE/start"
  succeeds install_bundle
  "$REAL_CP" -p "$CONTENT_DIR/Beacon.crt.a64-previous" "$CONTENT_DIR/Beacon.crt"
  succeeds rollback_bundle
  same_as "$CASE/start"
}

# $1 is how restoring the second target goes wrong.
case_rollback_interrupted() {
  new_profile
  previous_files
  snapshot "$PROFILE" > "$CASE/start"
  succeeds install_bundle
  shim mv '*/Beacon.crt' "$1"
  fails_cleanly shimmed rollback_bundle
  succeeds rollback_bundle
  same_as "$CASE/start"
}

case_rollback_resumes() {
  new_profile
  previous_files
  snapshot "$PROFILE" > "$CASE/start"
  succeeds install_bundle
  "$REAL_CP" -p "$CORE_DIR/$CORE.a64-previous" "$CORE_DIR/$CORE"
  "$REAL_CP" -p "$CONTENT_DIR/Beacon.crt.a64-previous" "$CONTENT_DIR/Beacon.crt"
  rm "$CORE_DIR/$CORE.a64-previous"
  succeeds rollback_bundle
  same_as "$CASE/start"
}

# $1 is how to disturb an installed profile, $2 the expected message.
case_rollback_refuses() {
  new_profile
  previous_files
  succeeds install_bundle
  state="$CORE_DIR/admiral64-install.state"
  case "$1" in
    no-record) rm "$state" ;;
    duplicate) grep '^core_installed=' "$state" > "$CASE/line"; cat "$CASE/line" >> "$state" ;;
    missing-key) grep -v '^crt_previous=' "$state" > "$CASE/state"; cat "$CASE/state" > "$state" ;;
    bad-previous)
      sed 's/^core_previous=.*/core_previous=xyz/' "$state" > "$CASE/state"
      cat "$CASE/state" > "$state" ;;
    bad-installed)
      sed 's/^crt_installed=.*/crt_installed=absent/' "$state" > "$CASE/state"
      cat "$CASE/state" > "$state" ;;
    other-content)
      mkdir "$PROFILE/other"
      CONTENT_DIR="$PROFILE/other" ;;
    backup-missing) rm "$CORE_DIR/$CORE.a64-previous" ;;
    backup-digest) printf 'altered\n' > "$CONTENT_DIR/Beacon.crt.a64-previous" ;;
    edited-core) printf 'edited\n' > "$CORE_DIR/$CORE" ;;
    edited-crt) printf 'edited\n' > "$CONTENT_DIR/Beacon.crt" ;;
  esac
  refuses 1 "$2" rollback_bundle
  no_leftovers
}

# $1 is the flaw, $2 the expected message.
case_package_refuses() {
  PROFILE="$CASE/profile"
  mkdir -p "$PROFILE"
  case "$1" in
    no-receipt) make_candidate "$PROFILE" "$HEAD_REVISION" uncartridged ;;
    unlicensed) make_candidate "$PROFILE" "$FIRST_REVISION" ;;
    *) make_candidate "$PROFILE" "$HEAD_REVISION" ;;
  esac
  case "$1" in
    misnamed)
      "$REAL_MV" "$CANDIDATE" "$PROFILE/renamed"
      CANDIDATE="$PROFILE/renamed" ;;
    extra) printf 'extra\n' > "$CANDIDATE/firmware.rom" ;;
    extra-dotfile) printf 'extra\n' > "$CANDIDATE/.extra" ;;
    altered) flip_byte "$CANDIDATE/$CORE" ;;
    existing) mkdir "$PROFILE/out" ;;
  esac
  refuses 1 "$2" "$PACKAGE" --stage-only "$CANDIDATE" "$PROFILE/out"
}

cases=0
failures=0

# Runs one case in its own directory and shell, with errexit in force.
check() {
  title=$1
  shift
  cases=$((cases + 1))
  CASE="$ROOT/case-$cases"
  mkdir "$CASE"
  set +e
  ( set -e; "$@" ) > "$CASE/log" 2>&1
  result=$?
  set -e
  if [ "$result" -eq 0 ]; then
    printf 'ok %s - %s\n' "$cases" "$title"
  else
    failures=$((failures + 1))
    printf 'not ok %s - %s\n' "$cases" "$title"
    sed 's/^/# /' "$CASE/log"
  fi
}

printf 'TAP version 13\n'
HEAD_REVISION=$(git -C "$PROJECT_ROOT" rev-parse HEAD)
FIRST_REVISION=$(git -C "$PROJECT_ROOT" rev-list --max-parents=0 HEAD | tail -n 1)
mkdir "$ROOT/master"
make_candidate "$ROOT/master" "$HEAD_REVISION"
MASTER_CANDIDATE=$CANDIDATE
"$PACKAGE" --stage-only "$MASTER_CANDIDATE" "$ROOT/master/stage" > "$ROOT/master/log" 2>&1 || {
  sed 's/^/# /' "$ROOT/master/log"
  fail 'could not stage the synthetic candidate'
}
MASTER_BUNDLE="$ROOT/master/stage/$NAME"

check 'staged bundle holds exactly the named files' case_bundle_layout
check 'round trip over previous files' case_round_trip_present
check 'round trip from empty directories' case_round_trip_absent
check 'round trip with only a previous core' case_round_trip_core_only
check 'round trip through symlinked and relative directories' case_round_trip_symlinked
check 'reinstall changes nothing' case_reinstall

for script in install.sh rollback.sh; do
  check "$script refuses bad arguments" case_usage "$script"
  check "$script refuses a missing directory" case_missing_directory "$script"
  check "$script refuses a newline in a directory path" case_newline "$script"
  check "$script refuses a held lock and keeps it" case_held_lock "$script"
done
if [ "$(id -u)" = 0 ]; then
  printf '# unwritable-directory case skipped: running as uid 0\n'
else
  check 'install refuses an unwritable directory' case_unwritable_directory
fi

check 'install refuses a missing bundle file' \
  case_bundle missing 'bundle file is missing: candidate/beacon.crt'
check 'install refuses an empty bundle file' \
  case_bundle empty 'bundle file is empty: candidate/beacon.crt'
check 'install refuses a symlinked bundle file' \
  case_bundle symlink 'bundle file is a symlink: candidate/beacon.crt'
check 'install refuses a flipped core byte' \
  case_bundle flip-core "bundle file digest differs: candidate/$CORE"
check 'install refuses a flipped cartridge byte' \
  case_bundle flip-crt 'bundle file digest differs: candidate/beacon.crt'
check 'install refuses a flipped manifest byte' \
  case_bundle flip-sums 'bundle SHA256SUMS has a malformed line'
check 'install refuses a malformed manifest line' \
  case_bundle malformed 'bundle SHA256SUMS has a malformed line'
check 'install refuses a manifest path outside the bundle' \
  case_bundle unsafe 'bundle SHA256SUMS names an unsafe path'
check 'install refuses an unlisted script' \
  case_bundle unlisted 'bundle SHA256SUMS does not list rollback.sh'
check 'install refuses an extra candidate file' \
  case_bundle extra 'bundle candidate/ holds unexpected files'
check 'install refuses an extra candidate dotfile' \
  case_bundle extra-dotfile 'bundle candidate/ holds unexpected files'

for target in core crt; do
  check "install refuses a symlinked $target target" \
    case_target "$target" symlink 'target is a symlink'
  check "install refuses a directory $target target" \
    case_target "$target" directory 'target is a directory'
  check "install refuses a FIFO $target target" \
    case_target "$target" fifo 'target is not a regular file'
done
check 'install refuses a stray backup' case_stray_backup
check 'install refuses another install record' case_other_record
check 'install refuses a dangling record path' case_record_path

check 'failure before the record removes its backups' case_failure_before_record
check 'half-finished install after a failure rolls back' case_half_install 'exit 1'
check 'half-finished install after TERM rolls back' \
  case_half_install 'kill -TERM "$PPID"; exit 1'
check 'half-finished install after HUP rolls back' \
  case_half_install 'kill -HUP "$PPID"; exit 1'
check 'rollback accepts a target already put back' case_target_put_back
check 'rollback resumes after a failure' case_rollback_interrupted 'exit 1'
check 'rollback resumes after TERM' case_rollback_interrupted 'kill -TERM "$PPID"; exit 1'
check 'rollback resumes with one backup already removed' case_rollback_resumes

check 'rollback refuses without a record' \
  case_rollback_refuses no-record 'no install record'
check 'rollback refuses a duplicate key' \
  case_rollback_refuses duplicate 'state record repeats key core_installed'
check 'rollback refuses a missing key' \
  case_rollback_refuses missing-key 'state record is missing key crt_previous'
check 'rollback refuses a non-hex previous digest' \
  case_rollback_refuses bad-previous 'state record has an invalid digest'
check 'rollback refuses an invalid installed digest' \
  case_rollback_refuses bad-installed 'state record has an invalid digest'
check 'rollback refuses another content directory' \
  case_rollback_refuses other-content 'different content directory'
check 'rollback refuses a missing backup' \
  case_rollback_refuses backup-missing 'needed backup is missing'
check 'rollback refuses a wrong backup' \
  case_rollback_refuses backup-digest 'backup digest differs'
check 'rollback refuses an edited core' \
  case_rollback_refuses edited-core 'target was changed after install'
check 'rollback refuses an edited cartridge' \
  case_rollback_refuses edited-crt 'target was changed after install'

check 'packaging refuses a misnamed candidate' \
  case_package_refuses misnamed 'must be named by its manifest digest'
check 'packaging refuses a candidate without the cartridge receipt' \
  case_package_refuses no-receipt 'candidate has no cartridge ABI receipt'
check 'packaging refuses an extra file' \
  case_package_refuses extra 'must hold exactly its eight files'
check 'packaging refuses an extra dotfile' \
  case_package_refuses extra-dotfile 'must hold exactly its eight files'
check 'packaging refuses an altered core' \
  case_package_refuses altered 'CORE-SHA256 differs'
check 'packaging refuses an unlicensed source revision' \
  case_package_refuses unlicensed 'has no root LICENSE'
check 'packaging refuses an existing stage directory' \
  case_package_refuses existing 'stage directory already exists'

printf '1..%s\n' "$cases"
[ "$failures" -eq 0 ] || fail "failed $failures of $cases cases"
printf 'check-release-scripts: passed %s cases\n' "$cases"
