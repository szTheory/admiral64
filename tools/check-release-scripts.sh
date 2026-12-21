#!/bin/sh
# Hermetic success, refusal and recovery cases for packaging, install,
# rollback, the qualification receipts and the promotion gate. No Docker and no
# network. Output is TAP.
#
# Usage: tools/check-release-scripts.sh [--list] [--case PATTERN]
#          [--serial | [--jobs N] [--shard I/N]]
#
#   (no option)     run every case as parallel shards and fail if any shard
#                   fails, is killed, or if the cases that ran differ from --list
#   --serial        one process, the order and output of the earlier single run
#   --list          print NUMBER<TAB>TITLE for each case, run nothing
#   --case PATTERN  only cases whose title matches the extended regular expression
#                   (exit 2 when none does); composes with every other option
#   --shard I/N     run slice I of N of the selected cases (selected position k
#                   belongs to slice I when (k-1) mod N = I-1)
#   --jobs N        the number of parallel shards (default: online CPUs, at most 8)
#
# Shared-state audit for sharding. Every case and the scripts they drive
# (package-release.sh, check-promotion.sh, check-c64gs.sh) were read for state
# outside the process's own scratch root: fixed /tmp names, $HOME, writes under
# the checkout, git commands that write to the real repository, lock files,
# ports and exported environment. None shares a writable resource. Each process
# makes its own mktemp root with its own candidate and stage, and each case runs
# in its own subshell under $ROOT/case-N. The case that needs git objects
# writes them to a scratch store under its case directory through an alternate
# object directory, and the receipt writer runs on a copy of the scripts inside
# the case directory. The packager runs with --stage-only, which never refreshes
# the real index. So no case has to share a shard with another, and any partition
# is safe.
#
# Test hook, used only by tools/check-release-sharding.sh:
#   A64_RELEASE_SCRIPTS_FAULT=fail:N | kill:N | drop:N
# acts on global case number N when that case is selected in the process. fail
# makes the case fail, kill sends SIGKILL to the process itself, and drop makes
# the case vanish without a line and without counting it as run. A fault can only
# turn a pass into a failure, never the reverse: every effect fails the run.
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
SELF="$SCRIPT_DIR/check-release-scripts.sh"
PACKAGE="$PROJECT_ROOT/tools/package-release.sh"
GATE="$PROJECT_ROOT/tools/check-promotion.sh"
ROM_KERNAL_SHA1=21940ef5f1bfe67d7537164f7ca130a1095b067a
ROM_CHAR_SHA1=adc7c31e18c7c7413d54802ef2f4193da14711aa
VERSION=$("$PROJECT_ROOT/tools/version.sh")
NAME=admiral64-v$VERSION-linux-x86_64
CORE=admiral64_libretro.so
NEWLINE='
'

fail() {
  printf 'check-release-scripts: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: tools/check-release-scripts.sh [--list] [--case PATTERN] [--serial | [--jobs N] [--shard I/N]]' >&2
  exit 2
}

# A positive decimal number without a leading zero.
is_count() {
  case "$1" in
    ''|*[!0-9]*|0*) return 1 ;;
  esac
}

LIST=0
SERIAL=0
HAVE_CASE=0
PATTERN=
SHARD=
SHARD_I=
SHARD_N=
JOBS=
while [ "$#" -gt 0 ]; do
  case "$1" in
    --list) LIST=1; shift ;;
    --serial) SERIAL=1; shift ;;
    --case)
      [ "$#" -ge 2 ] || usage
      HAVE_CASE=1
      PATTERN=$2
      shift 2
      ;;
    --shard)
      [ "$#" -ge 2 ] || usage
      SHARD=$2
      shift 2
      case "$SHARD" in
        */*/*) usage ;;
        */*) ;;
        *) usage ;;
      esac
      SHARD_I=${SHARD%/*}
      SHARD_N=${SHARD#*/}
      is_count "$SHARD_I" || usage
      is_count "$SHARD_N" || usage
      [ "$SHARD_I" -le "$SHARD_N" ] || usage
      ;;
    --jobs)
      [ "$#" -ge 2 ] || usage
      JOBS=$2
      shift 2
      is_count "$JOBS" || usage
      ;;
    *) usage ;;
  esac
done
if [ "$SERIAL" -eq 1 ] && { [ -n "$SHARD" ] || [ -n "$JOBS" ]; }; then
  usage
fi
if [ "$HAVE_CASE" -eq 1 ]; then
  # An invalid expression is a usage error, not a case that matches nothing.
  set +e
  printf '' | grep -E -e "$PATTERN" > /dev/null 2>&1
  pattern_status=$?
  set -e
  [ "$pattern_status" -le 1 ] || usage
fi

FAULT_KIND=
FAULT_NUM=
if [ -n "${A64_RELEASE_SCRIPTS_FAULT:-}" ]; then
  FAULT_KIND=${A64_RELEASE_SCRIPTS_FAULT%%:*}
  FAULT_NUM=${A64_RELEASE_SCRIPTS_FAULT#*:}
  case "$FAULT_KIND" in
    fail|kill|drop) ;;
    *) printf 'check-release-scripts: bad A64_RELEASE_SCRIPTS_FAULT\n' >&2; exit 2 ;;
  esac
  if [ "$FAULT_NUM" = "$A64_RELEASE_SCRIPTS_FAULT" ] || ! is_count "$FAULT_NUM"; then
    printf 'check-release-scripts: bad A64_RELEASE_SCRIPTS_FAULT\n' >&2
    exit 2
  fi
fi

# The parallel driver: one worker process per shard, each with its own scratch
# root, and a check that the cases that ran are exactly the cases that --list names.
if [ "$LIST" -eq 0 ] && [ "$SERIAL" -eq 0 ] && [ -z "$SHARD" ]; then
  if [ -z "$JOBS" ]; then
    JOBS=$(getconf _NPROCESSORS_ONLN 2> /dev/null) || JOBS=1
    is_count "$JOBS" || JOBS=1
    [ "$JOBS" -le 8 ] || JOBS=8
  fi
  DRV=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-release-driver.XXXXXX")
  DRV=$(CDPATH='' cd -- "$DRV" && pwd -P)
  PIDS=
  drv_stop() {
    for pid in $PIDS; do
      kill -TERM "$pid" 2> /dev/null || :
    done
    for pid in $PIDS; do
      wait "$pid" 2> /dev/null || :
    done
    PIDS=
  }
  drv_cleanup() {
    chmod -R u+w "$DRV" 2> /dev/null || :
    rm -rf "$DRV"
  }
  trap drv_cleanup EXIT
  trap 'drv_stop; exit 130' INT
  trap 'drv_stop; exit 1' HUP TERM

  if [ "$HAVE_CASE" -eq 1 ]; then
    set +e; "$SELF" --list --case "$PATTERN" > "$DRV/list" 2> "$DRV/list.err"; list_status=$?; set -e
  else
    set +e; "$SELF" --list > "$DRV/list" 2> "$DRV/list.err"; list_status=$?; set -e
  fi
  if [ "$list_status" -ne 0 ]; then
    cat "$DRV/list.err" >&2
    exit "$list_status"
  fi
  total=$(wc -l < "$DRV/list" | tr -d ' ')
  [ "$total" -gt 0 ] || fail 'the case list is empty'
  [ "$JOBS" -le "$total" ] || JOBS=$total
  if [ "$JOBS" -le 1 ]; then
    drv_cleanup
    trap - EXIT
    if [ "$HAVE_CASE" -eq 1 ]; then exec "$SELF" --serial --case "$PATTERN"; fi
    exec "$SELF" --serial
  fi

  # Shards put their roots under the driver's scratch, so a killed shard leaves nothing behind.
  mkdir "$DRV/tmp"
  shard_tmp="$DRV/tmp"
  i=1
  while [ "$i" -le "$JOBS" ]; do
    if [ "$HAVE_CASE" -eq 1 ]; then
      TMPDIR=$shard_tmp "$SELF" --shard "$i/$JOBS" --case "$PATTERN" > "$DRV/shard-$i.out" 2>&1 &
    else
      TMPDIR=$shard_tmp "$SELF" --shard "$i/$JOBS" > "$DRV/shard-$i.out" 2>&1 &
    fi
    PIDS="$PIDS $!"
    i=$((i + 1))
  done
  i=1
  for pid in $PIDS; do
    set +e
    wait "$pid"
    printf '%s\n' "$?" > "$DRV/shard-$i.status"
    set -e
    i=$((i + 1))
  done
  PIDS=

  problems=0
  note() {
    printf 'check-release-scripts: %s\n' "$*" >&2
    problems=$((problems + 1))
  }
  printf 'TAP version 13\n'
  : > "$DRV/ran"
  sizes=
  i=1
  while [ "$i" -le "$JOBS" ]; do
    printf '# shard %s/%s\n' "$i" "$JOBS"
    cat "$DRV/shard-$i.out"
    sed -n 's/^not ok \([0-9][0-9]*\) - \(.*\)$/\1	\2/p; s/^ok \([0-9][0-9]*\) - \(.*\)$/\1	\2/p' \
      "$DRV/shard-$i.out" > "$DRV/shard-$i.cases"
    cat "$DRV/shard-$i.cases" >> "$DRV/ran"
    sizes="$sizes $(wc -l < "$DRV/shard-$i.cases" | tr -d ' ')"
    status=$(cat "$DRV/shard-$i.status")
    if [ "$status" -ge 128 ]; then
      note "shard $i/$JOBS was killed by a signal (status $status)"
    elif [ "$status" -ne 0 ]; then
      note "shard $i/$JOBS exited with status $status"
    fi
    i=$((i + 1))
  done
  LC_ALL=C sort "$DRV/list" > "$DRV/list.sorted"
  LC_ALL=C sort "$DRV/ran" > "$DRV/ran.sorted"
  if ! cmp -s "$DRV/list.sorted" "$DRV/ran.sorted"; then
    note 'the executed cases differ from the list'
    LC_ALL=C comm -23 "$DRV/list.sorted" "$DRV/ran.sorted" > "$DRV/missing"
    LC_ALL=C comm -13 "$DRV/list.sorted" "$DRV/ran.sorted" > "$DRV/extra"
    while IFS= read -r line; do printf 'check-release-scripts: missing: %s\n' "$line" >&2; done < "$DRV/missing"
    while IFS= read -r line; do printf 'check-release-scripts: unexpected or repeated: %s\n' "$line" >&2; done < "$DRV/extra"
  fi
  printf '# shards: %s jobs, cases per shard:%s\n' "$JOBS" "$sizes"
  [ "$problems" -eq 0 ] || fail "failed with $problems problem(s); no passing line is printed"
  printf '1..%s\n' "$total"
  printf 'check-release-scripts: passed %s cases\n' "$total"
  exit 0
fi

ROOT=
cleanup() {
  if [ -n "$ROOT" ]; then
    chmod -R u+w "$ROOT" 2>/dev/null || :
    rm -rf "$ROOT"
  fi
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
  printf 'fake libretro info\n' > "$build/admiral64_libretro.info"
  set -- "$1" "$2" "${3:-}" "$CORE" relay.prg BUILD.txt LIBRETRO-LICENSE.txt \
    admiral64_libretro.info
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
  CORE_INFO_DIR="$PROFILE/core info dir"
  mkdir -p "$CORE_DIR" "$CONTENT_DIR" "$CORE_INFO_DIR"
}

previous_files() {
  printf 'previous core\n' > "$CORE_DIR/$CORE"
  printf 'previous cartridge\n' > "$CONTENT_DIR/Beacon.crt"
  printf 'previous info\n' > "$CORE_INFO_DIR/admiral64_libretro.info"
}

install_bundle() {
  "$BUNDLE/install.sh" --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$CORE_INFO_DIR"
}

rollback_bundle() {
  "$BUNDLE/rollback.sh" --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$CORE_INFO_DIR"
}

is_installed() {
  cmp "$BUNDLE/candidate/$CORE" "$CORE_DIR/$CORE" || die 'core not installed'
  cmp "$BUNDLE/candidate/beacon.crt" "$CONTENT_DIR/Beacon.crt" || die 'cartridge not installed'
  cmp "$BUNDLE/candidate/admiral64_libretro.info" \
    "$CORE_INFO_DIR/admiral64_libretro.info" || die '.info not installed'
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
  for member in LICENSE NOTICE README.md RIGHTS.md PROVENANCE.txt SHA256SUMS \
      install.sh rollback.sh \
      candidate/BEACON-LICENSE.txt candidate/BUILD.txt candidate/CORE-SHA256 \
      candidate/LIBRETRO-LICENSE.txt candidate/SHA256SUMS "candidate/$CORE" \
      candidate/admiral64_libretro.info candidate/beacon.crt candidate/relay.prg; do
    grep -qx -- "$member" "$CASE/members" || die "missing member $member"
  done
  [ "$(wc -l < "$CASE/members" | tr -d ' ')" = 17 ] || die 'unexpected members'
  diff -r "$MASTER_CANDIDATE" "$PROFILE/candidate" || die 'candidate/ differs'
  for key in packaging_revision candidate_manifest candidate_source_revision \
      core_sha256 beacon_crt_sha256; do
    grep -q "^$key=[0-9a-f]" "$PROFILE/PROVENANCE.txt" || die "PROVENANCE lacks $key"
  done
  listed=$(awk '{ print $2 }' "$PROFILE/SHA256SUMS")
  [ "$listed" = "$(grep -vx SHA256SUMS "$CASE/members")" ] || die 'SHA256SUMS order or set'
  [ -x "$PROFILE/install.sh" ] && [ -x "$PROFILE/rollback.sh" ] || die 'scripts not executable'
}

# Every file that ships has a row in the rights review that ships with it.
case_rights_coverage() {
  (cd "$MASTER_BUNDLE" && find . -type f | sed 's|^\./||') > "$CASE/members"
  while IFS= read -r member; do
    grep -qF "\`$member\`" "$MASTER_BUNDLE/RIGHTS.md" || die "RIGHTS.md omits $member"
  done < "$CASE/members"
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
  ln -s 'core info dir' "$PROFILE/core info link"
  snapshot "$PROFILE" > "$CASE/start"
  succeeds "$BUNDLE/install.sh" --core-dir "$PROFILE/core link" \
    --content-dir "$PROFILE/content link" --core-info-dir "$PROFILE/core info link"
  is_installed
  grep -qx "content_dir=$CONTENT_DIR" "$CORE_DIR/admiral64-install.state" ||
    die 'the record does not hold the resolved content directory'
  grep -qx "info_dir=$CORE_INFO_DIR" "$CORE_DIR/admiral64-install.state" ||
    die 'the record does not hold the resolved core info directory'
  cd "$PROFILE"
  succeeds "$BUNDLE/rollback.sh" --content-dir 'content dir' --core-dir 'core link' \
    --core-info-dir 'core info link'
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

case_reinstall_info() {
  new_profile
  previous_files
  succeeds install_bundle
  rm "$CORE_INFO_DIR/admiral64_libretro.info"
  refuses 1 'an install of this bundle is incomplete or its files changed' install_bundle
  "$REAL_CP" "$BUNDLE/candidate/admiral64_libretro.info" \
    "$CORE_INFO_DIR/admiral64_libretro.info"
  flip_byte "$CORE_INFO_DIR/admiral64_libretro.info"
  refuses 1 'an install of this bundle is incomplete or its files changed' install_bundle
}

case_usage() {
  new_profile
  previous_files
  script="$BUNDLE/$1"
  # Each deep row passes exactly six arguments so it clears the arity guard
  # and reaches its own option guard: an unknown option, a repeated
  # --core-dir, and an empty --content-dir value.
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR" --other "$CORE_INFO_DIR"
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR" --core-dir "$CONTENT_DIR" --content-dir "$CONTENT_DIR"
  refuses 2 'Usage:' "$script" --core-dir "$CORE_DIR" --content-dir '' --core-info-dir "$CORE_INFO_DIR"
  # The arity row still pins the six-argument guard.
  refuses 2 'Usage:' "$script"
}

case_missing_directory() {
  new_profile
  previous_files
  refuses 1 'core directory does not exist' "$BUNDLE/$1" \
    --core-dir "$PROFILE/absent" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$CORE_INFO_DIR"
  refuses 1 'content directory does not exist' "$BUNDLE/$1" \
    --core-dir "$CORE_DIR" --content-dir "$PROFILE/absent" \
    --core-info-dir "$CORE_INFO_DIR"
  refuses 1 'core info directory does not exist' "$BUNDLE/$1" \
    --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$PROFILE/absent"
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
    info-missing) rm "$BUNDLE/candidate/admiral64_libretro.info" ;;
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
  rm "$CONTENT_DIR/Beacon.crt.a64-previous"
  printf 'stray\n' > "$CORE_INFO_DIR/admiral64_libretro.info.a64-previous"
  refuses 1 "stray backup exists: $CORE_INFO_DIR/admiral64_libretro.info.a64-previous" \
    install_bundle
}

case_other_record() {
  new_profile
  previous_files
  succeeds install_bundle
  mkdir "$PROFILE/other"
  refuses 1 'a record of a different install exists' "$BUNDLE/install.sh" \
    --core-dir "$CORE_DIR" --content-dir "$PROFILE/other" \
    --core-info-dir "$CORE_INFO_DIR"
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
    --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$CORE_INFO_DIR"
  [ -d "$CORE_DIR/admiral64-install.lock" ] || die 'removed a lock it did not take'
}

# The sibling without the newline exists, so stripping it would hit that one.
case_newline() {
  new_profile
  previous_files
  script="$BUNDLE/$1"
  mkdir "$PROFILE/bad${NEWLINE}name" "$CORE_DIR$NEWLINE" "$CONTENT_DIR$NEWLINE"
  refuses 1 'core directory path contains a newline' "$script" \
    --core-dir "$PROFILE/bad${NEWLINE}name" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$CORE_INFO_DIR"
  refuses 1 'core directory path contains a newline' "$script" \
    --core-dir "$CORE_DIR$NEWLINE" --content-dir "$CONTENT_DIR" \
    --core-info-dir "$CORE_INFO_DIR"
  refuses 1 'content directory path contains a newline' "$script" \
    --core-dir "$CORE_DIR" --content-dir "$CONTENT_DIR$NEWLINE" \
    --core-info-dir "$CORE_INFO_DIR"
  ln -s "content dir$NEWLINE" "$PROFILE/innocent"
  refuses 1 'content directory resolves to a path with a newline' "$script" \
    --core-dir "$CORE_DIR" --content-dir "$PROFILE/innocent" \
    --core-info-dir "$CORE_INFO_DIR"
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

# Sets UNLICENSED_REVISION to a commit with an empty tree, so it has no LICENSE
# whatever the shape of the real history. The object is written to a scratch store that reads the
# real one through an alternate, so the checkout's repository is left alone.
# The environment stays set for the case, which runs in its own shell.
unlicensed_revision() {
  scratch="$CASE/objects"
  mkdir -p "$scratch"
  real=$(git -C "$PROJECT_ROOT" rev-parse --path-format=absolute --git-path objects)
  GIT_ALTERNATE_OBJECT_DIRECTORIES=$real
  GIT_OBJECT_DIRECTORY=$scratch
  export GIT_ALTERNATE_OBJECT_DIRECTORIES GIT_OBJECT_DIRECTORY
  empty=$(git -C "$PROJECT_ROOT" mktree < /dev/null)
  UNLICENSED_REVISION=$(GIT_AUTHOR_NAME=test GIT_AUTHOR_EMAIL=test@example.invalid \
    GIT_COMMITTER_NAME=test GIT_COMMITTER_EMAIL=test@example.invalid \
    git -C "$PROJECT_ROOT" commit-tree -m synthetic "$empty")
}

# $1 is the flaw, $2 the expected message.
case_package_refuses() {
  PROFILE="$CASE/profile"
  mkdir -p "$PROFILE"
  case "$1" in
    no-receipt) make_candidate "$PROFILE" "$HEAD_REVISION" uncartridged ;;
    unlicensed) unlicensed_revision
      make_candidate "$PROFILE" "$UNLICENSED_REVISION" ;;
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

# Packs the bundle directory under $1, plus any further members, as the
# archive with a matching digest file.
pack() {
  from=$1
  shift
  COPYFILE_DISABLE=1 tar -C "$from" -P -czf "$ARCHIVE" "$NAME" "$@"
  sum_archive
}

sum_archive() {
  printf '%s  %s\n' "$(digest "$ARCHIVE")" "$NAME.tar.gz" > "$ARCHIVE.sha256"
}

# A synthetic passing receipt for the master bundle: $1 is stock or deck.
write_receipt() {
  {
    printf 'receipt=%s\n' "$1"
    printf '%s\n' 'result=pass' 'firmware=stock'
    printf 'core_sha256=%s\n' "$(digest "$MASTER_CANDIDATE/$CORE")"
    printf 'beacon_crt_sha256=%s\n' "$(digest "$MASTER_CANDIDATE/beacon.crt")"
    printf 'source_revision=%s\n' "$HEAD_REVISION"
    printf 'candidate_manifest=%s\n' "${MASTER_CANDIDATE##*/}"
    if [ "$1" = stock ]; then
      printf '%s\n' 'frontend_image=sha256:synthetic'
      printf 'rom_390852_01_u4_sha1=%s\n' "$ROM_KERNAL_SHA1"
      printf 'rom_901225_01_u5_sha1=%s\n' "$ROM_CHAR_SHA1"
    else
      printf '%s\n' 'host=steamdeck' 'mode=gaming' \
        'entry=Commodore 64 Games System -> Beacon (Beacon.crt)' \
        'launch=pass' 'xbox_input=pass' 'win_cue=pass' \
        'esde_version=3.5.0' 'retroarch_version=1.18.0' 'date=2026-12-14'
    fi
  } > "$2"
}

new_release() {
  PROFILE="$CASE/profile"
  mkdir -p "$PROFILE"
  ARCHIVE="$PROFILE/$NAME.tar.gz"
  pack "$ROOT/master/stage"
  STOCK="$PROFILE/stock.txt"
  DECK="$PROFILE/deck.txt"
  write_receipt stock "$STOCK"
  write_receipt deck "$DECK"
  PLATFORMS="$PROFILE/platforms.txt"
  printf '%s\n' 'receipt=platforms' 'result=pass' "source_revision=$HEAD_REVISION" \
    'run_id=1' > "$PLATFORMS"
}

promote() {
  "$GATE" "$ARCHIVE" --stock "$STOCK" --deck "$DECK" --platforms "$PLATFORMS" "$@"
}

eligible() {
  snapshot "$PROFILE" > "$CASE/before"
  succeeds promote
  grep -F 'publication requires separate authorization' "$CASE/out" ||
    die 'no authorization notice'
  same_as "$CASE/before"
}

edit() {
  sed "$2" "$1" > "$CASE/edit"
  cat "$CASE/edit" > "$1"
}

# Changes one hex digit of key $2 in receipt $1.
change_digit() {
  old=$(sed -n "s/^$2=//p" "$1")
  case "$old" in
    0*) new=1${old#?} ;;
    *) new=0${old#?} ;;
  esac
  edit "$1" "s/^$2=.*/$2=$new/"
}

receipt_file() {
  case "$1" in
    stock) printf '%s\n' "$STOCK" ;;
    deck) printf '%s\n' "$DECK" ;;
  esac
}

case_promotion_accepts() {
  new_release
  eligible
}

# $1 names the receipts that are supplied.
case_promotion_missing() {
  new_release
  case "$1" in
    none)
      refuses 1 'stock receipt is missing' "$GATE" "$ARCHIVE"
      grep -F 'deck receipt is missing' "$CASE/out" || die 'deck not named'
      grep -F 'platforms receipt is missing' "$CASE/out" || die 'platforms not named' ;;
    stock)
      refuses 1 'deck receipt is missing' "$GATE" "$ARCHIVE" --stock "$STOCK" \
        --platforms "$PLATFORMS" ;;
    deck)
      refuses 1 'stock receipt is missing' "$GATE" "$ARCHIVE" --deck "$DECK" \
        --platforms "$PLATFORMS" ;;
    platforms)
      refuses 1 'platforms receipt is missing' "$GATE" "$ARCHIVE" --stock "$STOCK" \
        --deck "$DECK" ;;
    absent-file)
      refuses 1 'stock receipt is missing' "$GATE" "$ARCHIVE" \
        --stock "$PROFILE/absent" --deck "$DECK" --platforms "$PLATFORMS" ;;
  esac
}

# $1 is the receipt to edit, $2 a sed expression, $3 the expected message.
case_promotion_receipt() {
  new_release
  edit "$(receipt_file "$1")" "$2"
  refuses 1 "$3" promote
}

case_promotion_digit() {
  new_release
  change_digit "$(receipt_file "$1")" "$2"
  refuses 1 "$1 receipt $2 differs" promote
}

case_promotion_appended() {
  new_release
  printf '%s\n' "$2" >> "$(receipt_file "$1")"
  refuses 1 "$3" promote
}

case_promotion_swapped() {
  new_release
  refuses 1 'stock receipt needs receipt=stock' \
    "$GATE" "$ARCHIVE" --stock "$DECK" --deck "$STOCK" --platforms "$PLATFORMS"
}

# $1 is a sed expression for the platforms receipt, $2 the expected message.
case_promotion_platforms() {
  new_release
  edit "$PLATFORMS" "$1"
  refuses 1 "$2" promote
}

# A gh that serves canned lines. $CASE/runs (platforms) and $CASE/linux-runs
# (public-history, a passing run 9 unless a case replaces it) hold
# "ID SHA EVENT" and $CASE/jobs-ID holds "NAME CONCLUSION", as the real --jq
# filters print them.
stub_gh() {
  mkdir -p "$CASE/shim"
  cat > "$CASE/shim/gh" <<STUB
#!/bin/sh
for argument; do
  case "\$argument" in
    repos/*/actions/workflows/platforms.yml/runs\?head_sha=*) exec cat '$CASE/runs' ;;
    repos/*/actions/workflows/public-history.yml/runs\?head_sha=*) exec cat '$CASE/linux-runs' ;;
    repos/*/actions/runs/*/jobs\?*)
      id=\${argument#*/actions/runs/}
      exec cat '$CASE/jobs-'"\${id%%/*}" ;;
  esac
done
exit 1
STUB
  chmod +x "$CASE/shim/gh"
  printf '9 %s push\n' "$HEAD_REVISION" > "$CASE/linux-runs"
  linux_job success
}

# linux_job CONCLUSION: the jobs of public-history run 9; "absent" leaves
# ci-required out.
linux_job() {
  printf '%s\n' 'pal-native success' > "$CASE/jobs-9"
  [ "$1" = absent ] || printf 'ci-required %s\n' "$1" >> "$CASE/jobs-9"
}

# jobs ID MACOS WINDOWS: "absent" leaves that job out.
jobs() {
  : > "$CASE/jobs-$1"
  [ "$2" = absent ] || printf 'platforms-macos %s\n' "$2" >> "$CASE/jobs-$1"
  [ "$3" = absent ] || printf 'platforms-windows %s\n' "$3" >> "$CASE/jobs-$1"
  printf '%s\n' 'changed success' >> "$CASE/jobs-$1"
}

platform_gate() {
  shimmed "$PROJECT_ROOT/tools/check-platform-gate.sh" "$HEAD_REVISION"
}

# The receipt comes from the second run, and the promotion gate takes it.
case_platform_gate_accepts() {
  new_release
  stub_gh
  printf '7 %s schedule\n8 %s workflow_dispatch\n' "$HEAD_REVISION" "$HEAD_REVISION" > "$CASE/runs"
  jobs 7 skipped skipped
  jobs 8 success success
  platform_gate > "$PLATFORMS" || die 'the platform gate refused a passing run'
  printf '%s\n' 'receipt=platforms' 'result=pass' "source_revision=$HEAD_REVISION" \
    'run_id=8' | diff - "$PLATFORMS" || die 'unexpected receipt'
  eligible
}

# $1 and $2 are the macOS and Windows conclusions of the only run.
case_platform_gate_job() {
  new_release
  stub_gh
  printf '7 %s workflow_dispatch\n' "$HEAD_REVISION" > "$CASE/runs"
  jobs 7 "$1" "$2"
  refuses 1 'no platforms run passed' platform_gate
  if grep -F 'receipt=' "$CASE/out"; then die 'a receipt was printed'; fi
}

# only_run LINE: the single listed run, whose jobs passed, is not evidence.
only_run() {
  stub_gh
  printf '%s' "$1" > "$CASE/runs"
  jobs 7 success success
  refuses 1 'no platforms run passed' platform_gate
}

# $1 is the run list.
case_platform_gate_run() {
  new_release
  only_run "$1"
}

case_platform_gate_pull_request() {
  new_release
  only_run "7 $HEAD_REVISION pull_request"
}

case_platform_gate_errors() {
  new_release
  stub_gh
  refuses 1 'could not list the platforms runs' platform_gate
  printf '7 %s schedule\n' "$HEAD_REVISION" > "$CASE/runs"
  refuses 1 'could not list the jobs of run 7' platform_gate
  refuses 2 'Usage:' "$PROJECT_ROOT/tools/check-platform-gate.sh"
  refuses 2 'Usage:' "$PROJECT_ROOT/tools/check-platform-gate.sh" HEAD
}

# Platforms passed, so only the Linux evidence can refuse.
linux_refused() {
  refuses 1 'no public-history run passed ci-required' platform_gate
  if grep -F 'receipt=' "$CASE/out"; then die 'a receipt was printed'; fi
}

new_passing_platforms() {
  new_release
  stub_gh
  printf '7 %s workflow_dispatch\n' "$HEAD_REVISION" > "$CASE/runs"
  jobs 7 success success
}

case_platform_gate_linux_job() {
  new_passing_platforms
  linux_job "$1"
  linux_refused
}

# $1 is the public-history run list.
case_platform_gate_linux_run() {
  new_passing_platforms
  printf '%s' "$1" > "$CASE/linux-runs"
  linux_refused
}

case_platform_gate_linux_pull_request() {
  new_passing_platforms
  printf '9 %s pull_request\n' "$HEAD_REVISION" > "$CASE/linux-runs"
  linux_refused
}

case_platform_gate_linux_errors() {
  new_passing_platforms
  rm "$CASE/linux-runs"
  refuses 1 'could not list the public-history runs' platform_gate
  printf '10 %s push\n' "$HEAD_REVISION" > "$CASE/linux-runs"
  refuses 1 'could not list the jobs of run 10' platform_gate
}

# The real workflow: every job is in ci-required's needs list.
case_ci_required_real() {
  "$PROJECT_ROOT/tools/check-ci-required.sh" \
    "$PROJECT_ROOT/.github/workflows/public-history.yml"
}

# A copy of the real workflow with one planted fault. $1 names it, $2 is the
# expected message.
case_ci_required_planted() {
  new_release
  planted="$CASE/workflow.yml"
  cp "$PROJECT_ROOT/.github/workflows/public-history.yml" "$planted"
  case "$1" in
    new-job)
      printf '\n  planted-job:\n    runs-on: ubuntu-latest\n' >> "$planted" ;;
    dropped)
      edit "$planted" 's/^\(    needs: .*\), pal-native\(, .*\)\]$/\1\2]/' ;;
    no-needs)
      edit "$planted" '/^    needs: /d' ;;
    no-gate)
      edit "$planted" 's/^  ci-required:$/  renamed:/' ;;
    odd-job)
      printf '\n  "quoted-job":\n    runs-on: ubuntu-latest\n' >> "$planted" ;;
  esac
  refuses 1 "$2" "$PROJECT_ROOT/tools/check-ci-required.sh" "$planted"
}

case_ci_required_block_list() {
  new_release
  planted="$CASE/workflow.yml"
  printf '%s\n' 'jobs:' '  ci-required:' '    needs:' '      - one # why' \
    '      - two' '    if: always()' '  one:' '    runs-on: x' '  two:' \
    '    runs-on: x' > "$planted"
  "$PROJECT_ROOT/tools/check-ci-required.sh" "$planted"
  edit "$planted" '/^      - two$/d'
  refuses 1 'job two is missing' "$PROJECT_ROOT/tools/check-ci-required.sh" "$planted"
}

# The real workflow gates libfuturo and speed before pal-native, keeps the
# mapper gates wired after pal-native, and every job stays wired: the exact
# needs order, the fingerprint control, both speed scripts, and pal-native
# last so a job appended after it is caught.
case_ci_needs_order() {
  workflow="$PROJECT_ROOT/.github/workflows/public-history.yml"
  need='    needs: [private-paths, beacon-authored, libfuturo, speed, cartridge-evidence, pal-native, mapper-gates]'
  grep -qxF -- "$need" "$workflow" ||
    die 'the ci-required needs list is not the expected order'
  last_job=$(grep -E '^  [A-Za-z_][A-Za-z0-9_-]*:$' "$workflow" |
    sed -n '$p' | sed 's/^  //; s/:$//')
  [ "$last_job" = 'pal-native' ] ||
    die 'pal-native is not the last job of public-history.yml'
  awk '/^  libfuturo:$/ { inside = 1; next }
       /^  [A-Za-z_]/ { inside = 0 }
       inside' "$workflow" |
    grep -qF -- '--fingerprint-control' ||
    die 'the libfuturo job does not run the fingerprint control'
  awk '/^  speed:$/ { inside = 1; next }
       /^  [A-Za-z_]/ { inside = 0 }
       inside' "$workflow" |
    grep -qF -- 'tools/check-speed.sh' ||
    die 'the speed job does not run tools/check-speed.sh'
  awk '/^  speed:$/ { inside = 1; next }
       /^  [A-Za-z_]/ { inside = 0 }
       inside' "$workflow" |
    grep -qF -- 'tools/check-speed-mutant.sh' ||
    die 'the speed job does not run tools/check-speed-mutant.sh'
  awk '/^  mapper-gates:$/ { inside = 1; next }
       /^  [A-Za-z_]/ { inside = 0 }
       inside' "$workflow" |
    grep -qF -- 'tools/check-asan.sh' ||
    die 'the mapper-gates job does not run tools/check-asan.sh'
  awk '/^  mapper-gates:$/ { inside = 1; next }
       /^  [A-Za-z_]/ { inside = 0 }
       inside' "$workflow" |
    grep -qF -- 'tools/check-mapper-mutant.sh' ||
    die 'the mapper-gates job does not run tools/check-mapper-mutant.sh'
}

case_promotion_blank_form() {
  new_release
  cp "$PROJECT_ROOT/tools/release/deck-receipt.txt" "$DECK"
  refuses 1 'deck receipt is missing key' promote
}

case_promotion_injection() {
  new_release
  marker="$CASE/executed"
  payload="\$(touch $marker)\`touch $marker\`;touch $marker"
  case "$1" in
    accepted-value)
      edit "$DECK" '/^entry=/d'
      printf 'entry=Beacon.crt %s\n' "$payload" >> "$DECK"
      eligible ;;
    compared-value)
      edit "$STOCK" '/^core_sha256=/d'
      printf 'core_sha256=%s\n' "$payload" >> "$STOCK"
      refuses 1 'stock receipt core_sha256 differs' promote ;;
    bare-command)
      printf 'touch %s\n' "$marker" >> "$STOCK"
      refuses 1 'stock receipt has a line that is not key=value' promote ;;
  esac
  [ ! -e "$marker" ] || die 'receipt content was executed'
}

# $1 is how to damage the archive, $2 the expected message.
case_promotion_archive() {
  new_release
  mkdir "$CASE/tree"
  cp -R "$MASTER_BUNDLE" "$CASE/tree/$NAME"
  printf 'stray\n' > "$CASE/tree/stray"
  case "$1" in
    no-digest) rm "$ARCHIVE.sha256" ;;
    wrong-digest)
      printf '%064d  %s\n' 0 "$NAME.tar.gz" > "$ARCHIVE.sha256" ;;
    truncated-old|truncated)
      size=$(wc -c < "$ARCHIVE" | tr -d ' ')
      head -c "$((size / 2))" "$ARCHIVE" > "$CASE/half"
      cat "$CASE/half" > "$ARCHIVE"
      [ "$1" = truncated-old ] || sum_archive ;;
    altered)
      flip_byte "$CASE/tree/$NAME/candidate/beacon.crt"
      pack "$CASE/tree" ;;
    unlisted)
      printf 'extra\n' > "$CASE/tree/$NAME/candidate/firmware.rom"
      pack "$CASE/tree" ;;
    listed)
      printf 'extra\n' > "$CASE/tree/$NAME/firmware.rom"
      printf '%s  %s\n' "$(digest "$CASE/tree/$NAME/firmware.rom")" firmware.rom \
        >> "$CASE/tree/$NAME/SHA256SUMS"
      pack "$CASE/tree" ;;
    dropped)
      rm "$CASE/tree/$NAME/README.md"
      edit "$CASE/tree/$NAME/SHA256SUMS" '/  README.md$/d'
      pack "$CASE/tree" ;;
    outside) pack "$CASE/tree" stray ;;
    climbing) pack "$CASE/tree" "$NAME/../stray" ;;
    absolute) pack "$CASE/tree" "$CASE/tree/stray" ;;
    symlink)
      ln -s "$CASE/tree/stray" "$CASE/tree/$NAME/link"
      pack "$CASE/tree" ;;
  esac
  refuses 1 "$2" promote
}

case_promotion_usage() {
  new_release
  refuses 2 'Usage:' "$GATE"
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" --stock
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" --stock "$STOCK" --stock "$STOCK"
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" --platforms
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" --platforms "$PLATFORMS" --platforms "$PLATFORMS"
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" --other "$STOCK"
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" "$ARCHIVE"
}

# The receipt writer runs as a copy under a temporary root, so the real
# checkout keeps its receipts.
new_checkout() {
  FAKE="$CASE/checkout"
  RECEIPTS="$FAKE/.local/receipts"
  mkdir -p "$FAKE/tools" "$RECEIPTS"
  cp "$PROJECT_ROOT/tools/check-c64gs.sh" "$PROJECT_ROOT/tools/check-libretro.sh" \
    "$FAKE/tools/"
}

seed_receipts() {
  for seeded in authored stock; do
    printf 'result=pass\n' > "$RECEIPTS/c64gs-$seeded-$1.txt"
  done
}

# $1 is the mode that must be gone, $2 the other, $3 the candidate name.
only_cleared() {
  [ ! -e "$RECEIPTS/c64gs-$1-$3.txt" ] || die "the $1 pass receipt survived"
  [ -f "$RECEIPTS/c64gs-$2-$3.txt" ] || die "the $2 receipt was removed"
}

# $1 is how the candidate is broken before an authored rerun.
case_receipt_cleared() {
  new_checkout
  make_candidate "$CASE" "$HEAD_REVISION"
  id=${CANDIDATE##*/}
  seed_receipts "$id"
  case "$1" in
    core)
      flip_byte "$CANDIDATE/$CORE"
      want='CORE-SHA256 differs' ;;
    manifest)
      flip_byte "$CANDIDATE/SHA256SUMS"
      altered=$(digest "$CANDIDATE/SHA256SUMS")
      seed_receipts "$altered"
      want='SHA256SUMS differs' ;;
    renamed)
      "$REAL_MV" "$CANDIDATE" "$CASE/renamed"
      CANDIDATE="$CASE/renamed"
      flip_byte "$CANDIDATE/$CORE"
      want='CORE-SHA256 differs' ;;
    absent)
      rm -rf "$CANDIDATE"
      want='candidate directory is unavailable' ;;
  esac
  if "$FAKE/tools/check-c64gs.sh" --authored "$CANDIDATE" > "$CASE/out" 2>&1; then
    die 'unexpected success'
  fi
  cat "$CASE/out"
  grep -F "$want" "$CASE/out" || die "missing message: $want"
  only_cleared authored stock "$id"
  [ "$1" != manifest ] || only_cleared authored stock "$altered"
}

case_stock_receipt_cleared() {
  new_checkout
  make_candidate "$CASE" "$HEAD_REVISION"
  id=${CANDIDATE##*/}
  seed_receipts "$id"
  if "$FAKE/tools/check-c64gs.sh" --stock "$CANDIDATE" > "$CASE/out" 2>&1; then
    die 'unexpected success'
  fi
  cat "$CASE/out"
  grep -F 'supply owner firmware' "$CASE/out" || die 'failed for another reason'
  only_cleared stock authored "$id"
}

# Runs the writer to the end with Docker stubbed out. For stock, zero-filled
# stand-ins replace the ROMs and sha1sum is stubbed; no firmware is involved.
# The gate must then take the stock receipt and refuse the authored one.
case_receipt_written() {
  new_checkout
  git init -q "$FAKE"
  git -C "$FAKE" add tools
  git -C "$FAKE" -c user.name=test -c user.email=test@example.invalid \
    -c commit.gpgsign=false -c core.hooksPath=/dev/null commit -q -m synthetic
  revision=$(git -C "$FAKE" rev-parse HEAD)
  make_candidate "$CASE" "$revision"
  id=${CANDIDATE##*/}
  mkdir "$CASE/shim"
  cat > "$CASE/shim/docker" <<'SHIM'
#!/bin/sh
case "$1" in
  build)
    while [ "$#" -gt 1 ]; do
      [ "$1" != --iidfile ] || printf 'sha256:synthetic\n' > "$2"
      shift
    done ;;
  run)
    # The authored route prints the fixture digest the receipt records; the
    # stub must emit it or the gate rightly refuses the receipt.
    previous=''
    for argument in "$@"; do
      if [ "$previous" = /smoke/run.sh ] && [ "$argument" = authored ]; then
        printf 'authored16_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        printf 'authored_ultimax_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        printf 'authored_magic_desk_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        printf 'authored_dinamic_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        printf 'authored_ocean_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        printf 'authored_gs3_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        printf 'authored_zaxxon_crt_sha256=%s\n' \
          0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
        break
      fi
      previous=$argument
    done ;;
  rm) ;;
  *) exit 1 ;;
esac
SHIM
  chmod +x "$CASE/shim/docker"
  if [ "$1" = stock ]; then
    mkdir -p "$FAKE/.local/firmware/c64gs"
    head -c 16384 /dev/zero > "$FAKE/.local/firmware/c64gs/390852-01.u4"
    head -c 4096 /dev/zero > "$FAKE/.local/firmware/c64gs/901225-01.u5"
    cat > "$CASE/shim/sha1sum" <<SHIM
#!/bin/sh
case "\$(wc -c | tr -d ' ')" in
  16384) printf '%s  -\n' $ROM_KERNAL_SHA1 ;;
  4096) printf '%s  -\n' $ROM_CHAR_SHA1 ;;
  *) exit 1 ;;
esac
SHIM
    chmod +x "$CASE/shim/sha1sum"
  fi
  PATH="$CASE/shim:$PATH" DOCKER_CONTEXT='' DOCKER_HOST=unix:///synthetic \
    "$FAKE/tools/check-c64gs.sh" "--$1" "$CANDIDATE" > "$CASE/out" 2>&1 || {
    cat "$CASE/out"
    die 'the writer failed'
  }
  written="$RECEIPTS/c64gs-$1-$id.txt"
  cat "$written"
  [ "$(ls -A "$RECEIPTS")" = "${written##*/}" ] || die 'unexpected files beside the receipt'
  for line in "receipt=$1" "firmware=$1" result=pass "candidate_manifest=$id" \
      "source_revision=$revision" frontend_image=sha256:synthetic; do
    grep -qx "$line" "$written" || die "receipt lacks $line"
  done
  new_release
  cp "$written" "$STOCK"
  edit "$STOCK" "s/^source_revision=.*/source_revision=$HEAD_REVISION/"
  edit "$STOCK" "s/^candidate_manifest=.*/candidate_manifest=${MASTER_CANDIDATE##*/}/"
  if [ "$1" = stock ]; then
    eligible
  else
    refuses 1 'stock receipt needs receipt=stock' promote
  fi
}

# The key names are read from the gate, so a new requirement cannot be missed.
case_writer_keys() {
  keys=$(sed -n "s/^COMMON_KEYS='\(.*\)'$/\1/p; s/^STOCK_KEYS='\(.*\)'$/\1/p" "$GATE")
  [ "$(printf '%s\n' $keys | wc -l | tr -d ' ')" -ge 10 ] || die 'gate key lists not found'
  for key in $keys; do
    grep -qF "printf '$key=" "$PROJECT_ROOT/tools/check-c64gs.sh" ||
      die "check-c64gs.sh does not write $key"
  done
}


# ---- The receipt helper and the PROVENANCE cross-checks ----

# decide MODE KIND: the receipt decision for one receipt, by the archive gate
# (which also takes the untouched receipt of the other kind) or by the helper.
decide() {
  case "$1" in
    gate) promote ;;
    helper) "$GATE" --check-receipt "$2" "$(receipt_file "$2")" "$MASTER_CANDIDATE" ;;
  esac
}

# case_edit MODE KIND SED MESSAGE: one receipt edit gets one verdict.
case_edit() {
  new_release
  edit "$(receipt_file "$2")" "$3"
  snapshot "$PROFILE" > "$CASE/before"
  if decide "$1" "$2" > "$CASE/out" 2>&1; then
    cat "$CASE/out"
    die "unexpected success, wanted: $4"
  else
    status=$?
  fi
  cat "$CASE/out"
  [ "$status" = 1 ] || die "status $status, wanted 1"
  grep -F -- "$4" "$CASE/out" >/dev/null || die "missing message: $4"
  same_as "$CASE/before"
}

# Both modes name where the expected value came from and what to do.
case_edit_advice() {
  new_release
  edit "$STOCK" "s/^$2=.*/$2=$3/"
  decide "$1" stock > "$CASE/out" 2>&1 && die 'unexpected success'
  cat "$CASE/out"
  grep -F "$2 differs from $4" "$CASE/out" || die 'source of the expected value not named'
  grep -F 'qualify the staged candidate again' "$CASE/out" || die 'no advice to qualify again'
}

case_decide_accepts() {
  new_release
  for kind in stock deck; do
    succeeds decide "$1" "$kind"
  done
  if [ "$1" = helper ]; then
    grep -F "${MASTER_CANDIDATE##*/}" "$CASE/out" || die 'the manifest is not named'
  fi
}

HEX40=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
HEX64=bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb

# The receipt edits whose verdict must be the same through the helper and the
# archive gate. $1 is a command that takes TITLE KIND SED MESSAGE.
each_edit() {
  for kind in stock deck; do
    "$1" "the $kind receipt of another type" "$kind" 's/^receipt=.*/receipt=authored/' \
      "$kind receipt needs receipt=$kind"
    "$1" "authored firmware in the $kind receipt" "$kind" 's/^firmware=.*/firmware=authored/' \
      "$kind receipt needs firmware=stock"
    "$1" "a pending result in the $kind receipt" "$kind" 's/^result=.*/result=pending/' \
      "$kind receipt needs result=pass"
    "$1" "a changed core digest in the $kind receipt" "$kind" 's/^core_sha256=./core_sha256=x/' \
      "$kind receipt core_sha256 differs"
    "$1" "a changed cartridge digest in the $kind receipt" "$kind" \
      's/^beacon_crt_sha256=./beacon_crt_sha256=x/' "$kind receipt beacon_crt_sha256 differs"
    "$1" "a repeated key in the $kind receipt" "$kind" '/^result=pass$/p' \
      "$kind receipt repeats key result"
    "$1" "a missing key in the $kind receipt" "$kind" '/^source_revision=/d' \
      "$kind receipt is missing key source_revision"
    "$1" "another source revision in the $kind receipt" "$kind" \
      "s/^source_revision=.*/source_revision=$HEX40/" "$kind receipt source_revision differs from"
    "$1" "another candidate manifest in the $kind receipt" "$kind" \
      "s/^candidate_manifest=.*/candidate_manifest=$HEX64/" \
      "$kind receipt candidate_manifest differs from"
    "$1" "a placeholder source revision in the $kind receipt" "$kind" \
      's/^source_revision=.*/source_revision=TODO/' "$kind receipt source_revision holds the placeholder"
  done
  "$1" 'a pending frontend image' stock 's/^frontend_image=.*/frontend_image=pending/' \
    'stock receipt frontend_image holds the placeholder'
  "$1" 'a TODO frontend image' stock 's/^frontend_image=.*/frontend_image=TODO/' \
    'stock receipt frontend_image holds the placeholder'
  "$1" 'a pending entry' deck 's/^entry=.*/entry=pending/' \
    'deck receipt entry holds the placeholder'
  "$1" 'a TODO ES-DE version' deck 's/^esde_version=.*/esde_version=TODO/' \
    'deck receipt esde_version holds the placeholder'
  "$1" 'a tbd RetroArch version' deck 's/^retroarch_version=.*/retroarch_version=tbd/' \
    'deck receipt retroarch_version holds the placeholder'
  "$1" 'an Unknown date' deck 's/^date=.*/date=Unknown/' \
    'deck receipt date holds the placeholder'
  "$1" 'a None entry' deck 's/^entry=.*/entry=None/' \
    'deck receipt entry holds the placeholder'
  "$1" 'an N/A version' deck 's/^esde_version=.*/esde_version=N\/A/' \
    'deck receipt esde_version holds the placeholder'
  "$1" 'an na date' deck 's/^date=.*/date=na/' 'deck receipt date holds the placeholder'
  "$1" 'a date written day first' deck 's/^date=.*/date=15\/12\/2026/' \
    'deck receipt date is not YYYY-MM-DD'
  "$1" 'a date without zero padding' deck 's/^date=.*/date=2026-1-5/' \
    'deck receipt date is not YYYY-MM-DD'
  "$1" 'a word for the ES-DE version' deck 's/^esde_version=.*/esde_version=latest/' \
    'deck receipt esde_version needs a dotted version number'
  "$1" 'a bare RetroArch version' deck 's/^retroarch_version=.*/retroarch_version=1/' \
    'deck receipt retroarch_version needs a dotted version number'
  "$1" 'an entry without the content file' deck 's/^entry=.*/entry=Games menu/' \
    'deck receipt entry does not name Beacon.crt'
  "$1" 'an entry that stops at the game' deck \
    's/^entry=.*/entry=Commodore 64 Games System -> Beacon/' \
    'deck receipt entry does not name Beacon.crt'
}

register_edit() {
  check "gate refuses $1" case_edit gate "$2" "$3" "$4"
  check "helper refuses $1" case_edit helper "$2" "$3" "$4"
}

case_helper_usage() {
  new_release
  refuses 2 'Usage:' "$GATE" --check-receipt
  refuses 2 'Usage:' "$GATE" --check-receipt deck
  refuses 2 'Usage:' "$GATE" --check-receipt deck "$DECK"
  refuses 2 'Usage:' "$GATE" --check-receipt other "$DECK" "$MASTER_CANDIDATE"
  refuses 2 'Usage:' "$GATE" --check-receipt deck "$DECK" "$MASTER_CANDIDATE" extra
  refuses 2 'Usage:' "$GATE" "$ARCHIVE" --check-receipt deck "$DECK" "$MASTER_CANDIDATE"
}

case_helper_form() {
  new_release
  cp "$PROJECT_ROOT/tools/release/deck-receipt.txt" "$DECK"
  refuses 1 'deck receipt is missing key' "$GATE" --check-receipt deck "$DECK" "$MASTER_CANDIDATE"
}

case_helper_absent() {
  new_release
  refuses 1 'deck receipt is missing' "$GATE" --check-receipt deck "$PROFILE/absent" \
    "$MASTER_CANDIDATE"
  refuses 1 'candidate directory is missing' "$GATE" --check-receipt deck "$DECK" \
    "$PROFILE/absent"
}

case_helper_swapped() {
  new_release
  refuses 1 'stock receipt needs receipt=stock' "$GATE" --check-receipt stock "$DECK" \
    "$MASTER_CANDIDATE"
  refuses 1 'deck receipt needs receipt=deck' "$GATE" --check-receipt deck "$STOCK" \
    "$MASTER_CANDIDATE"
}

case_helper_candidate() {
  new_release
  cp -R "$MASTER_CANDIDATE" "$CASE/altered"
  flip_byte "$CASE/altered/$CORE"
  refuses 1 'the candidate does not verify' "$GATE" --check-receipt deck "$DECK" "$CASE/altered"
}

case_helper_injection() {
  new_release
  marker="$CASE/executed"
  payload="\$(touch $marker)\`touch $marker\`;touch $marker"
  edit "$DECK" '/^entry=/d'
  printf 'entry=Beacon.crt %s\n' "$payload" >> "$DECK"
  succeeds "$GATE" --check-receipt deck "$DECK" "$MASTER_CANDIDATE"
  edit "$STOCK" '/^core_sha256=/d'
  printf 'core_sha256=%s\n' "$payload" >> "$STOCK"
  refuses 1 'stock receipt core_sha256 differs' "$GATE" --check-receipt stock "$STOCK" \
    "$MASTER_CANDIDATE"
  printf 'touch %s\n' "$marker" >> "$DECK"
  refuses 1 'deck receipt has a line that is not key=value' "$GATE" --check-receipt deck \
    "$DECK" "$MASTER_CANDIDATE"
  [ ! -e "$marker" ] || die 'receipt content was executed'
}

# A repacked archive whose PROVENANCE.txt is edited and whose SHA256SUMS is
# regenerated so that every file digest passes. $1 is the edit, $2 the message.
case_promotion_provenance() {
  new_release
  mkdir "$CASE/tree"
  cp -R "$MASTER_BUNDLE" "$CASE/tree/$NAME"
  prov="$CASE/tree/$NAME/PROVENANCE.txt"
  case "$1" in
    candidate_manifest) edit "$prov" "s/^candidate_manifest=.*/candidate_manifest=$HEX64/" ;;
    candidate_source_revision)
      edit "$prov" "s/^candidate_source_revision=.*/candidate_source_revision=$HEX40/" ;;
    core_sha256) edit "$prov" "s/^core_sha256=.*/core_sha256=$HEX64/" ;;
    beacon_crt_sha256) edit "$prov" "s/^beacon_crt_sha256=.*/beacon_crt_sha256=$HEX64/" ;;
    missing) edit "$prov" '/^core_sha256=/d' ;;
    repeated) printf 'core_sha256=%s\n' "$HEX64" >> "$prov" ;;
    empty) edit "$prov" 's/^beacon_crt_sha256=.*/beacon_crt_sha256=/' ;;
  esac
  edit "$CASE/tree/$NAME/SHA256SUMS" \
    "s/^[0-9a-f]*  PROVENANCE.txt\$/$(digest "$prov")  PROVENANCE.txt/"
  pack "$CASE/tree"
  refuses 1 "$2" promote
}

# The receipts are right for the candidate; the archive's claim is what is wrong.
case_promotion_provenance_receipts() {
  new_release
  mkdir "$CASE/tree"
  cp -R "$MASTER_BUNDLE" "$CASE/tree/$NAME"
  prov="$CASE/tree/$NAME/PROVENANCE.txt"
  edit "$prov" "s/^candidate_manifest=.*/candidate_manifest=$HEX64/"
  edit "$CASE/tree/$NAME/SHA256SUMS" \
    "s/^[0-9a-f]*  PROVENANCE.txt\$/$(digest "$prov")  PROVENANCE.txt/"
  pack "$CASE/tree"
  refuses 1 'does not match its candidate: candidate_manifest' promote
  grep -F 'differs from' "$CASE/out" && die 'a receipt was compared with a forged PROVENANCE.txt'
  return 0
}

# ---- The Deck replay and a carried physical observation ----

# Sets MADE_REVISION to a commit that is HEAD with a line added to file $1, or
# HEAD's own tree with no argument change for a path that does not exist. The
# objects go to the case's scratch store, as for unlicensed_revision.
changed_revision() {
  scratch="$CASE/objects"
  mkdir -p "$scratch"
  real=$(git -C "$PROJECT_ROOT" rev-parse --path-format=absolute --git-path objects)
  GIT_ALTERNATE_OBJECT_DIRECTORIES=$real
  GIT_OBJECT_DIRECTORY=$scratch
  export GIT_ALTERNATE_OBJECT_DIRECTORIES GIT_OBJECT_DIRECTORY
  GIT_INDEX_FILE="$CASE/index" git -C "$PROJECT_ROOT" read-tree "$HEAD_REVISION"
  blob=$( (git -C "$PROJECT_ROOT" show "$HEAD_REVISION:$1" 2>/dev/null || :
    printf 'earlier\n') | git -C "$PROJECT_ROOT" hash-object -w --stdin)
  GIT_INDEX_FILE="$CASE/index" git -C "$PROJECT_ROOT" update-index --add \
    --cacheinfo "100644,$blob,$1"
  tree=$(GIT_INDEX_FILE="$CASE/index" git -C "$PROJECT_ROOT" write-tree)
  MADE_REVISION=$(GIT_AUTHOR_NAME=test GIT_AUTHOR_EMAIL=test@example.invalid \
    GIT_COMMITTER_NAME=test GIT_COMMITTER_EMAIL=test@example.invalid \
    git -C "$PROJECT_ROOT" commit-tree -m earlier "$tree")
}

# A release whose Deck receipt is from an earlier candidate at revision $1, with
# a passing replay receipt for this one. The core and cartridge digests are left
# as write_receipt wrote them, so the accept case proves digest equality.
new_carried() {
  edit "$DECK" "s/^source_revision=.*/source_revision=$1/"
  edit "$DECK" "s/^candidate_manifest=.*/candidate_manifest=$HEX64/"
  REPLAY="$PROFILE/replay.txt"
  write_replay "$REPLAY"
}

write_replay() {
  write_receipt stock "$1"
  edit "$1" 's/^receipt=stock$/receipt=replay/'
  edit "$1" '/^frontend_image=/d'
  printf '%s\n' 'host=steamdeck' 'date=2026-12-17' "harness_sha256=$HEX64" >> "$1"
}

promote_replay() {
  promote --replay "$REPLAY"
}

# $1 is a file that may differ between the physical receipt and the candidate.
case_carry_accepts() {
  new_release
  changed_revision "$1"
  new_carried "$MADE_REVISION"
  succeeds promote_replay
  grep -F "carried forward the physical Deck receipt $DECK: source_revision=$MADE_REVISION candidate_manifest=$HEX64 date=2026-12-14" \
    "$CASE/out" || die 'the carried receipt is not named'
}

case_carry_exact() {
  new_release
  REPLAY="$PROFILE/replay.txt"
  write_replay "$REPLAY"
  succeeds promote_replay
  if grep -F 'carried forward' "$CASE/out"; then die 'an exact receipt was called carried'; fi
}

case_carry_path() {
  new_release
  changed_revision "$1"
  new_carried "$MADE_REVISION"
  refuses 1 'retest on the Deck' promote_replay
  grep -F "$1" "$CASE/out" || die 'the changed file is not named'
}

case_carry_without_replay() {
  new_release
  new_carried "$HEAD_REVISION"
  refuses 1 'candidate_manifest differs from the archive PROVENANCE.txt' promote
}

# $1 is replay or deck, $2 a sed expression, $3 the expected message.
case_carry_receipt() {
  new_release
  new_carried "$HEAD_REVISION"
  case "$1" in
    replay) edit "$REPLAY" "$2" ;;
    deck) edit "$DECK" "$2" ;;
  esac
  refuses 1 "$3" promote_replay
}

case_carry_absent_replay() {
  new_release
  new_carried "$HEAD_REVISION"
  rm "$REPLAY"
  refuses 1 'replay receipt is missing' promote_replay
}

case_carry_git_fails() {
  new_release
  new_carried "$HEAD_REVISION"
  mkdir -p "$CASE/shim"
  {
    printf '#!/bin/sh\ncase " $* " in *" diff "*) exit 128 ;; esac\n'
    printf 'exec "%s" "$@"\n' "$(command -v git)"
  } > "$CASE/shim/git"
  chmod +x "$CASE/shim/git"
  refuses 1 'git could not compare' shimmed promote_replay
}

# Stand-ins for a Deck: a harness that prints what $1 says, zero-filled files
# with a stubbed sha1sum in place of the ROMs, and a DMI product name.
new_deck() {
  new_release
  mkdir -p "$CASE/shim" "$CASE/system/c64gs" "$CASE/candidate-parent"
  make_candidate "$CASE/candidate-parent" "$HEAD_REVISION"
  head -c 16384 /dev/zero > "$CASE/system/c64gs/390852-01.u4"
  head -c 4096 /dev/zero > "$CASE/system/c64gs/901225-01.u5"
  cat > "$CASE/shim/sha1sum" <<SHIM
#!/bin/sh
case "\$(wc -c | tr -d ' ')" in
  16384) printf '%s  -\n' $ROM_KERNAL_SHA1 ;;
  4096) printf '%s  -\n' $ROM_CHAR_SHA1 ;;
  *) printf '%040d  -\n' 0 ;;
esac
SHIM
  printf '#!/bin/sh\nprintf "%%s\\n" "$*" > "%s"\n%s\n' "$CASE/harness.args" "$1" \
    > "$CASE/harness"
  chmod +x "$CASE/shim/sha1sum" "$CASE/harness"
  printf 'Galileo\n' > "$CASE/dmi"
  REPLAY="$PROFILE/replay.txt"
}

WIN="echo 'PASS: controller alone reaches a visible win with nonzero stereo PCM'"

replay() {
  A64_DECK_DMI_FILE="$CASE/dmi" shimmed "$PROJECT_ROOT/tools/deck-replay.sh" \
    "$CASE/harness" "$CANDIDATE" "$CASE/system" "$REPLAY"
}

case_replay_written() {
  new_deck "$WIN"
  succeeds replay
  cat "$REPLAY"
  [ "$(cat "$CASE/harness.args")" = "cartridge $CANDIDATE/$CORE $CASE/system $CANDIDATE/beacon.crt" ] ||
    die 'unexpected harness arguments'
  succeeds "$GATE" --check-receipt replay "$REPLAY" "$CANDIDATE"
}

case_replay_other_host() {
  new_deck "$WIN"
  printf 'Desktop\n' > "$CASE/dmi"
  succeeds replay
  refuses 1 'replay receipt needs host=steamdeck' \
    "$GATE" --check-receipt replay "$REPLAY" "$CANDIDATE"
}

# $1 is what the harness does, $2 how the inputs are broken, $3 the message.
case_replay_refuses() {
  new_deck "$1"
  write_replay "$REPLAY"
  case "$2" in
    core) flip_byte "$CANDIDATE/$CORE" ;;
    rom) printf 'x' >> "$CASE/system/c64gs/901225-01.u5" ;;
    no-rom) rm "$CASE/system/c64gs/390852-01.u4" ;;
    none) ;;
  esac
  if replay > "$CASE/out" 2>&1; then
    cat "$CASE/out"
    die 'unexpected success'
  fi
  cat "$CASE/out"
  grep -F "$3" "$CASE/out" || die "missing message: $3"
  [ ! -e "$REPLAY" ] || die 'a pass receipt survived'
  [ -z "$(find "$PROFILE" -name '.replay*')" ] || die 'a partial receipt was left'
}

case_replay_keeps_other_file() {
  new_deck "$WIN"
  printf 'receipt=deck\n' > "$REPLAY"
  refuses 1 'not overwriting' replay
}

# The line the script waits for is one the harness really prints.
case_replay_line() {
  line=$(sed -n "s/^WIN_LINE='PASS: \(.*\)'$/\1/p" "$PROJECT_ROOT/tools/deck-replay.sh")
  [ -n "$line" ] && grep -qF "\"$line\"" "$PROJECT_ROOT/tests/libretro_abi.c" ||
    die 'the harness does not print the line deck-replay.sh requires'
}

# ---- The public runbook and the maintainer checklist ----

RUNBOOK="$PROJECT_ROOT/docs/deck-qualification.md"
CHECKLIST="$PROJECT_ROOT/docs/release-checklist.md"
MAINTAINER="$PROJECT_ROOT/docs/maintainer-workflow.md"
RELEASING="$PROJECT_ROOT/docs/releasing.md"

line_of() {
  grep -n -x -- "$1" "$2" | sed -n '1s/:.*//p'
}

# The release-please pr output is a JSON object string in v5, so the helper
# parses .number and the workflow checker refuses a raw pass, a dropped guard or
# a helper invocation before the helper scripts are checked out.
case_release_please_pr() {
  mkdir "$CASE/profile"
  PROFILE=$CASE/profile
  out=$("$PROJECT_ROOT/tools/release-please-pr.sh" \
    '{"number":42,"title":"chore(main): release 0.6.0"}') ||
    die 'the helper refused a good pr JSON'
  [ "$out" = 42 ] || die "the helper printed $out, wanted 42"
  for json in '{}' '{"number":"abc"}' '{"number":42.5}' 'not json'; do
    refuses 1 'no numeric .number in the pr JSON' \
      "$PROJECT_ROOT/tools/release-please-pr.sh" "$json"
  done
  cp "$PROJECT_ROOT/.github/workflows/release-please.yml" "$CASE/workflow.yml"
  edit "$CASE/workflow.yml" '/^      prs_created:/d'
  refuses 1 'outputs no prs_created' \
    "$PROJECT_ROOT/tools/check-release-please.sh" "$CASE/workflow.yml"
  cp "$PROJECT_ROOT/.github/workflows/release-please.yml" \
    "$CASE/workflow-nocheckout.yml"
  edit "$CASE/workflow-nocheckout.yml" \
    '/- name: Check out the helper scripts/,/persist-credentials: false/d'
  refuses 1 'invokes the helper before any actions/checkout' \
    "$PROJECT_ROOT/tools/check-release-please.sh" "$CASE/workflow-nocheckout.yml"
  cp "$PROJECT_ROOT/.github/workflows/release-please.yml" \
    "$CASE/workflow-nopush.yml"
  edit "$CASE/workflow-nopush.yml" 's/persist-credentials: true/persist-credentials: false/'
  refuses 1 'cannot push without persisted credentials' \
    "$PROJECT_ROOT/tools/check-release-please.sh" "$CASE/workflow-nopush.yml"
}

# A scratch tree of the files the version check reads, then one disagreement.
case_version() {
  tree=$CASE/tree
  mkdir -p "$tree/tools/release" "$tree/integrations/libretro" \
    "$tree/release/receipts/v0.5.0"
  for path in version.txt CMakeLists.txt README.md tools/release/README.md tools/release/RIGHTS.md \
      integrations/libretro/admiral64_adapter.c integrations/libretro/admiral64_libretro.info \
      release/receipts/v0.5.0/RELEASE-NOTES.md tools/version.sh; do
    cp "$PROJECT_ROOT/$path" "$tree/$path"
  done
  git init -q "$tree"
  git -C "$tree" add .
  "$PROJECT_ROOT/tools/check-version.sh" "$tree" > /dev/null || die 'the unchanged tree is refused'
  [ -z "$1" ] && return 0
  edit "$tree/$1" "$2"
  PROFILE=$tree
  refuses 1 "$3" "$PROJECT_ROOT/tools/check-version.sh" "$tree"
}

# The version sync excludes the historical receipts, so a later release cannot
# rewrite a published release's notes. The current version sites are still
# updated, and a planted copy without the exclusion must rewrite the receipt.
case_version_receipts() {
  tree=$CASE/tree
  old=0.5.0
  bump=0.6.0
  next=0.7.0
  mkdir -p "$tree/tools/release" "$tree/integrations/libretro" \
    "$tree/release/receipts/v0.5.0"
  for path in version.txt CMakeLists.txt README.md tools/release/README.md \
      tools/release/RIGHTS.md integrations/libretro/admiral64_adapter.c \
      integrations/libretro/admiral64_libretro.info \
      release/receipts/v0.5.0/RELEASE-NOTES.md \
      tools/version.sh tools/set-version.sh tools/check-version.sh; do
    cp "$PROJECT_ROOT/$path" "$tree/$path"
  done
  chmod +x "$tree/tools/set-version.sh" "$tree/tools/check-version.sh"
  git init -q "$tree"
  git -C "$tree" add .
  "$tree/tools/set-version.sh" "$bump" > "$CASE/out" 2>&1 ||
    { cat "$CASE/out"; die 'the copied set-version failed'; }
  grep -qx "# admiral64 v$old (experimental prerelease)" \
    "$tree/release/receipts/v0.5.0/RELEASE-NOTES.md" ||
    die 'the historical receipt was rewritten'
  grep -qx "# admiral64 v$bump (experimental prerelease)" \
    "$tree/tools/release/README.md" ||
    die 'the current version site was not updated'
  "$tree/tools/check-version.sh" "$tree" > /dev/null ||
    die 'the bumped tree is refused'
  edit "$tree/tools/set-version.sh" "s| ':(exclude)release/receipts/'||"
  "$tree/tools/set-version.sh" "$next" > /dev/null 2>&1 || true
  grep -q "v$next" "$tree/release/receipts/v0.5.0/RELEASE-NOTES.md" ||
    die 'the planted no-exclusion copy did not rewrite the receipt'
}

# A scratch tree of the gate constant, the checker and the checklist, then one
# disagreement between the quoted floor and the gate's floor.
case_speed_floor() {
  tree=$CASE/tree
  mkdir -p "$tree/tools" "$tree/docs"
  for path in tools/check-speed.sh tools/check-speed-floor.sh \
      docs/release-checklist.md; do
    cp "$PROJECT_ROOT/$path" "$tree/$path"
  done
  "$PROJECT_ROOT/tools/check-speed-floor.sh" "$tree" > /dev/null ||
    die 'the unchanged pair is refused'
  edit "$tree/docs/release-checklist.md" \
    's/rt_floor_percent=[0-9][0-9]*/rt_floor_percent=80/'
  PROFILE=$tree
  refuses 1 'rt_floor_percent=80 but the gate uses' \
    "$PROJECT_ROOT/tools/check-speed-floor.sh" "$tree"
}

case_doc_runbook() {
  [ -s "$RUNBOOK" ] || die 'docs/deck-qualification.md is missing'
  for needle in --core-dir --content-dir --core-info-dir install.sh rollback.sh \
      'sha256sum -c' sha1sum 'Commodore 64 Games System' Beacon.crt \
      'check-receipt deck' 'invalidates both'; do
    grep -qF -- "$needle" "$RUNBOOK" || die "the runbook lacks $needle"
  done
  keys=$(sed -n "s/^COMMON_KEYS='\(.*\)'$/\1/p; s/^STOCK_KEYS='\(.*\)'$/\1/p; s/^DECK_KEYS='\(.*\)'$/\1/p" "$GATE")
  for key in $keys; do
    case "$key" in
      frontend_image|rom_*) continue ;;
    esac
    grep -qF "\`$key\`" "$RUNBOOK" || die "the runbook does not name $key"
  done
  # The runbook's carry list and the gate's CARRY_PATHS must agree, so read the
  # multi-line list out of the gate and require every path in the runbook.
  carry=$(sed -n "/^CARRY_PATHS='/,/'/p" "$GATE" | tr '\n' ' ' |
    sed "s/^CARRY_PATHS='//; s/'//g")
  for path in $carry; do
    grep -qF -- "$path" "$RUNBOOK" || die "the runbook does not name the carry path $path"
  done
  grep -qF rom_390852_01_u4_sha1 "$RUNBOOK" || die 'the runbook does not name the stock ROM key'
  confirm=$(line_of '## 2. Confirm the entry' "$RUNBOOK")
  install=$(line_of '## 3. Install' "$RUNBOOK")
  ident=$(line_of '## 4. Check the firmware identities' "$RUNBOOK")
  [ -n "$confirm" ] && [ -n "$install" ] && [ -n "$ident" ] || die 'a step heading is missing'
  [ "$confirm" -lt "$install" ] || die 'the entry is confirmed after the install'
  [ "$install" -lt "$ident" ] || die 'the identities are checked before the install'
}

case_doc_checklist() {
  [ -s "$CHECKLIST" ] || die 'docs/release-checklist.md is missing'
  for needle in 'tools/check-public-tree.sh --history' tools/check-release-scripts.sh \
      tools/prepare-release.sh check-receipt 'tools/check-promotion.sh dist/' \
      tar.gz.sha256 'diff -r' admiral64_libretro.info tools/check-speed-floor.sh \
      'check-speed-floor: ok 60'; do
    grep -qF -- "$needle" "$CHECKLIST" || die "the checklist lacks $needle"
  done
  [ "$(grep '^#' "$CHECKLIST" | tail -n 1)" = '## Authorize publication' ] ||
    die 'the checklist does not end at Authorize publication'
  if grep -nE 'git[[:space:]]+(push|tag)|gh[[:space:]]+(release|api|pr)|curl[[:space:]]' \
      "$CHECKLIST" "$RUNBOOK"; then
    die 'a publication action is in the documents'
  fi
}

# The releasing doc states how the release PR number is parsed, the prs_created
# guard and the receipt exclusion. A scratch copy with the parsed-PR line deleted
# must fail the same needles.
case_doc_releasing() {
  [ -s "$RELEASING" ] || die 'docs/releasing.md is missing'
  present() {
    grep -qF -- 'parses the release PR number' "$1" &&
      grep -qF -- 'prs_created' "$1" &&
      grep -qF -- 'release/receipts/' "$1" &&
      grep -qF -- 'mode=frozen' "$1"
  }
  present "$RELEASING" || die 'the releasing doc is missing a fact'
  tree=$CASE/tree
  mkdir -p "$tree/docs"
  cp "$RELEASING" "$tree/docs/releasing.md"
  edit "$tree/docs/releasing.md" '/parses the release PR number/d'
  if present "$tree/docs/releasing.md"; then
    die 'the scratch releasing doc still passes'
  fi
}

case_doc_maintainer() {
  [ -x "$PROJECT_ROOT/tools/check-fast.sh" ] || die 'tools/check-fast.sh is not an executable script'
  for needle in tools/check-fast.sh --case --list --serial --shard A64_DOCKER_CACHE_DIR \
      'docker buildx create' 'docker buildx rm' docker-container 'not a substitute'; do
    grep -qF -- "$needle" "$MAINTAINER" || die "the maintainer workflow lacks $needle"
  done
}

case_doc_paths() {
  [ -s "$RUNBOOK" ] && [ -s "$CHECKLIST" ] || die 'a document is missing'
  if grep -nE '/Users/|/home/' "$RUNBOOK" "$CHECKLIST" "$MAINTAINER" \
      "$PROJECT_ROOT/tools/release/deck-receipt.txt"; then
    die 'a private path is in the public documents'
  fi
  for doc in "$RUNBOOK" "$CHECKLIST" "$MAINTAINER"; do
    for tool in $(grep -o 'tools/[a-z0-9-]*\.sh' "$doc" | sort -u); do
      [ -x "$PROJECT_ROOT/$tool" ] || die "$tool named in ${doc##*/} is not an executable script"
    done
  done
}

case_doc_links() {
  for doc in "$RUNBOOK" "$CHECKLIST" "$PROJECT_ROOT/docs/maintainer-workflow.md" \
      "$PROJECT_ROOT/README.md"; do
    dir=${doc%/*}
    for target in $(grep -o ']([^)]*)' "$doc" | sed 's/^](//; s/)$//; s/#.*//'); do
      case "$target" in
        http*|'') continue ;;
      esac
      [ -e "$dir/$target" ] || die "broken link in ${doc##*/}: $target"
    done
  done
  for doc in docs/maintainer-workflow.md README.md; do
    for target in deck-qualification.md release-checklist.md; do
      grep -qF "$target" "$PROJECT_ROOT/$doc" || die "$doc does not link $target"
    done
  done
}

# The shipped bundle README states the release claim and its limits, and no
# document reintroduces the two disproven claims about sprite DMA and bad lines.
case_doc_claims() {
  readme="$PROJECT_ROOT/tools/release/README.md"
  [ -s "$readme" ] || die 'tools/release/README.md is missing'
  grep -qF -- 'audible, not chip-faithful' "$readme" ||
    die 'the bundle README lacks the audible-not-chip-faithful claim'
  for phrase in 'three-voice SID' 'pinned noise vector' 'BA/AEC' \
      'frame-latched DEN' 'raster line $30' 'sprite DMA'; do
    grep -qF -- "$phrase" "$readme" || die "the bundle README lacks $phrase"
  done
  for limit in 'unexpanded single-colour sprites' \
      'sprite collisions are latched in $D01E' 'raise no interrupt' \
      '$D01F is not modelled' 'no SID filter' 'combined waveforms unmodelled' \
      'simplified envelope'; do
    grep -qF -- "$limit" "$readme" || die "the bundle README lacks the limit: $limit"
  done
  if grep -rniE 'sprite DMA (stops|stopping|stop) the CPU|bad lines? (ignore|ignores|ignored|ignoring) display' \
      "$PROJECT_ROOT/docs" "$PROJECT_ROOT/README.md" "$PROJECT_ROOT/tools/release"; then
    die 'a disproven claim about sprite DMA or bad lines is in the documents'
  fi
}

# The play doc states both new layouts, the $DE00 latch and every remaining
# refusal group, and names the full sweep core revision, so the public claim
# cannot silently widen or narrow. It names no private corpus path.
# Pins the play doc's layout, latch, refusal and revision facts against a given
# file. Taking the path lets case_doc_play prove a planted deletion fails the
# same check rather than trusting the committed text.
check_play_doc() {
  file=$1
  [ -s "$file" ] || { printf '%s\n' 'docs/c64gs-play.md is missing' >&2; return 1; }
  for needle in 'one 16384-byte ROM CHIP at' \
      'two 8 KiB ROM CHIP packets in bank 0 at' 'ROMH at `$A000`' \
      '| layout | first fault | count |' 'Ultimax' 'bank-switched' '$DE00' \
      'Magic Desk' 'open bus' 'HIRAM' 'reset selects bank 0' \
      'LORAM and CHAREN do not matter' 'Dinamic (hardware type 17)' \
      'Zaxxon (hardware type 18)' '$DE00-$DE0F' 'address bit 12' \
      'Ocean type 1 (hardware type 5)' \
      'C64 Game System System 3 (hardware type 15)' 'non-refused' \
      'other CRT versions' 'malformed shapes' \
      'three 8 KiB images that also carry GAME low' \
      'single 8 KiB Ultimax-pair image' \
      'ROML vector or autostart signature'; do
    grep -qF -- "$needle" "$file" ||
      { printf '%s\n' "the play doc lacks $needle" >&2; return 1; }
  done
  grep -qE '[0-9a-f]{40}' "$file" ||
    { printf '%s\n' 'the play doc names no full 40-hex core revision' >&2; return 1; }
  if grep -nE 'retail-corpus|inventory\.tsv|sweep-out|sweep-counts' "$file"; then
    printf '%s\n' 'the play doc names a private corpus path' >&2
    return 1
  fi
}

# The real doc must satisfy the pin, and a scratch copy with the Dinamic layout
# line deleted must fail the same check.
case_doc_play() {
  check_play_doc "$PROJECT_ROOT/docs/c64gs-play.md" ||
    die 'the play doc does not satisfy its needles'
  mkdir -p "$CASE/tree/docs"
  cp "$PROJECT_ROOT/docs/c64gs-play.md" "$CASE/tree/docs/c64gs-play.md"
  edit "$CASE/tree/docs/c64gs-play.md" '/Dinamic (hardware type 17)/d'
  if check_play_doc "$CASE/tree/docs/c64gs-play.md"; then
    die 'a scratch play doc with the Dinamic layout deleted still passes'
  fi
}

# The play doc's counts table and rung block are the committed sweep fixture,
# not a hand transcription, so a changed count fails the suite. A planted
# scratch copy with one count changed must fail the same comparison.
case_sweep_counts() {
  compare() {
    root=$1
    fixture="$root/tests/fixtures/cartridge_sweep_counts.txt"
    doc="$root/docs/c64gs-play.md"
    [ -s "$fixture" ] || return 1
    [ -s "$doc" ] || return 1
    sed -n 's/^layout \(.*\) fault \(.*\): \([0-9][0-9]*\)$/\1\t\2\t\3/p' \
      "$fixture" > "$CASE/fixture-rows"
    awk -F'|' '
      /^\|/ {
        layout = $2; fault = $3; count = $4
        gsub(/^[ \t]+|[ \t]+$/, "", layout)
        gsub(/^[ \t]+|[ \t]+$/, "", fault)
        gsub(/^[ \t]+|[ \t]+$/, "", count)
        if (layout == "layout" || layout ~ /^-+$/) next
        printf "%s\t%s\t%s\n", layout, fault, count
      }' "$doc" > "$CASE/doc-rows"
    LC_ALL=C sort "$CASE/fixture-rows" > "$CASE/fixture-rows.sorted"
    LC_ALL=C sort "$CASE/doc-rows" > "$CASE/doc-rows.sorted"
    diff -u "$CASE/fixture-rows.sorted" "$CASE/doc-rows.sorted" || return 1
    grep -E '^(cartridges: [0-9]+|rung [a-z-]+: [0-9]+)$' "$fixture" \
      > "$CASE/fixture-block"
    sed -n '/^```text$/,/^```$/p' "$doc" |
      grep -E '^(cartridges: [0-9]+|rung [a-z-]+: [0-9]+)$' > "$CASE/doc-block"
    diff -u "$CASE/fixture-block" "$CASE/doc-block" || return 1
  }
  compare "$PROJECT_ROOT" || die 'the play doc does not match the sweep fixture'
  tree=$CASE/tree
  mkdir -p "$tree/tests/fixtures" "$tree/docs"
  cp "$PROJECT_ROOT/tests/fixtures/cartridge_sweep_counts.txt" \
    "$tree/tests/fixtures/cartridge_sweep_counts.txt"
  cp "$PROJECT_ROOT/docs/c64gs-play.md" "$tree/docs/c64gs-play.md"
  edit "$tree/tests/fixtures/cartridge_sweep_counts.txt" \
    's/: [0-9][0-9]*$/: 999/'
  if compare "$tree"; then
    die 'a scratch fixture with a changed count still passes'
  fi
}

# The shipped bundle README must carry both exact three-target commands, and a
# scratch copy with the third target deleted must fail the same check. A missing
# or empty README fails rather than passing vacuously.
case_bundle_readme() {
  check_readme() {
    [ -s "$1" ] || return 1
    grep -qF -- './install.sh --core-dir DIR --content-dir DIR --core-info-dir DIR' \
      "$1" || return 1
    grep -qF -- './rollback.sh --core-dir DIR --content-dir DIR --core-info-dir DIR' \
      "$1" || return 1
  }
  readme="$PROJECT_ROOT/tools/release/README.md"
  check_readme "$readme" ||
    die 'the bundle README lacks an exact three-target command'
  tree=$CASE/tree
  mkdir -p "$tree"
  cp "$readme" "$tree/README.md"
  edit "$tree/README.md" 's/ --core-info-dir DIR//g'
  if check_readme "$tree/README.md"; then
    die 'a scratch README without --core-info-dir DIR still passes'
  fi
}

# ---- The c64gs halt smoke wiring ----

# The halt smoke is only evidence if every link in its chain stays wired: the
# mode whitelist, the cartridge emitter, the exact core-log assertion, and the
# CI invocation. Removing any one must fail this case.
case_c64gs_halt_mode() {
  c64gs="$PROJECT_ROOT/tools/check-c64gs.sh"
  run="$PROJECT_ROOT/tools/c64gs/run.sh"
  frontend="$PROJECT_ROOT/tools/c64gs/frontend.py"
  beacon="$PROJECT_ROOT/tools/check-beacon.sh"
  grep -qF -- '--halt' "$c64gs" || die 'check-c64gs.sh usage does not list --halt'
  grep -qF -- 'emit-halting-cartridge' "$run" ||
    die 'run.sh does not emit the halting cartridge'
  grep -qF -- 'CPU halted on undocumented opcode $02 at $8035' "$frontend" ||
    die 'frontend.py lacks the exact halt log assertion'
  grep -qF -- 'check-c64gs.sh --halt' "$beacon" ||
    die 'check-beacon.sh does not invoke the halt smoke'
  PROFILE="$CASE/profile"
  mkdir -p "$PROFILE"
  refuses 2 'Usage:' "$c64gs" --halt
}

cases=0
failures=0
matches=0
selected=0
ran=0
SETUP_DONE=0

# Scratch root, the synthetic candidate and its staged bundle, made just before
# the first case that runs, so listing and empty slices do no work.
setup_master() {
  [ "$SETUP_DONE" -eq 0 ] || return 0
  SETUP_DONE=1
  ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-release-test.XXXXXX")
  ROOT=$(CDPATH='' cd -- "$ROOT" && pwd -P)
  HEAD_REVISION=$(git -C "$PROJECT_ROOT" rev-parse HEAD)
  mkdir "$ROOT/master"
  make_candidate "$ROOT/master" "$HEAD_REVISION"
  MASTER_CANDIDATE=$CANDIDATE
  "$PACKAGE" --stage-only "$MASTER_CANDIDATE" "$ROOT/master/stage" > "$ROOT/master/log" 2>&1 || {
    sed 's/^/# /' "$ROOT/master/log"
    fail 'could not stage the synthetic candidate'
  }
  MASTER_BUNDLE="$ROOT/master/stage/$NAME"
}

inject_fail() {
  die 'injected fault'
}

inject_kill() {
  kill -KILL $$
}

# Selects, lists or runs one case in its own directory and shell, with errexit in force.
check() {
  title=$1
  shift
  cases=$((cases + 1))
  if [ "$HAVE_CASE" -eq 1 ]; then
    printf '%s\n' "$title" | grep -E -e "$PATTERN" > /dev/null 2>&1 || return 0
  fi
  matches=$((matches + 1))
  if [ -n "$SHARD" ] && [ $(((matches - 1) % SHARD_N)) -ne $((SHARD_I - 1)) ]; then
    return 0
  fi
  selected=$((selected + 1))
  if [ "$LIST" -eq 1 ]; then
    printf '%s\t%s\n' "$cases" "$title"
    return 0
  fi
  if [ "$FAULT_NUM" = "$cases" ]; then
    case "$FAULT_KIND" in
      drop) return 0 ;;
      fail) set -- inject_fail ;;
      kill) set -- inject_kill ;;
    esac
  fi
  setup_master
  ran=$((ran + 1))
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

[ "$LIST" -eq 1 ] || printf 'TAP version 13\n'

check 'staged bundle holds exactly the named files' case_bundle_layout
check 'rights review names every bundle file' case_rights_coverage
check 'round trip over previous files' case_round_trip_present
check 'round trip from empty directories' case_round_trip_absent
check 'round trip with only a previous core' case_round_trip_core_only
check 'round trip through symlinked and relative directories' case_round_trip_symlinked
check 'reinstall changes nothing' case_reinstall
check 'reinstall refuses a missing or altered installed .info' case_reinstall_info

for script in install.sh rollback.sh; do
  check "$script refuses bad arguments" case_usage "$script"
  check "$script refuses a missing directory" case_missing_directory "$script"
  check "$script refuses a newline in a directory path" case_newline "$script"
  check "$script refuses a held lock and keeps it" case_held_lock "$script"
done
if [ "$(id -u)" = 0 ]; then
  [ "$LIST" -eq 1 ] || printf '# unwritable-directory case skipped: running as uid 0\n'
else
  check 'install refuses an unwritable directory' case_unwritable_directory
fi

check 'install refuses a missing bundle file' \
  case_bundle missing 'bundle file is missing: candidate/beacon.crt'
check 'install refuses a missing core info file' \
  case_bundle info-missing 'bundle file is missing: candidate/admiral64_libretro.info'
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
  case_package_refuses extra 'must hold exactly its nine files'
check 'packaging refuses an extra dotfile' \
  case_package_refuses extra-dotfile 'must hold exactly its nine files'
check 'packaging refuses an altered core' \
  case_package_refuses altered 'CORE-SHA256 differs'
check 'packaging refuses an unlicensed source revision' \
  case_package_refuses unlicensed 'has no root LICENSE'
check 'packaging refuses an existing stage directory' \
  case_package_refuses existing 'stage directory already exists'

check 'gate accepts matching stock, Deck and platforms receipts' case_promotion_accepts
check 'gate refuses without receipts' case_promotion_missing none
check 'gate refuses a stock receipt alone' case_promotion_missing stock
check 'gate refuses a Deck receipt alone' case_promotion_missing deck
check 'gate refuses without a platforms receipt' case_promotion_missing platforms
check 'gate refuses a failed platforms receipt' \
  case_promotion_platforms 's/^result=.*/result=fail/' 'platforms receipt needs result=pass'
check 'gate refuses a platforms receipt for another revision' \
  case_promotion_platforms "s/^source_revision=.*/source_revision=$(printf '%040d' 0)/" \
  'platforms receipt source_revision differs from the archive PROVENANCE.txt'
check 'gate refuses a platforms receipt of another type' \
  case_promotion_platforms 's/^receipt=.*/receipt=deck/' 'platforms receipt needs receipt=platforms'
check 'gate refuses a platforms receipt without a run' \
  case_promotion_platforms '/^run_id=/d' 'platforms receipt needs a numeric run_id'
check 'platform gate accepts a run that passed both, and the gate takes its receipt' \
  case_platform_gate_accepts
for conclusion in skipped failure cancelled absent; do
  check "platform gate refuses a $conclusion macOS job" \
    case_platform_gate_job "$conclusion" success
  check "platform gate refuses a $conclusion Windows job" \
    case_platform_gate_job success "$conclusion"
done
check 'platform gate refuses a revision without runs' case_platform_gate_run ''
check 'platform gate refuses a run of another revision' \
  case_platform_gate_run "7 $(printf '%040d' 0) schedule"
check 'platform gate refuses a pull request run' case_platform_gate_pull_request
check 'platform gate refuses gh failures and bad arguments' case_platform_gate_errors
for conclusion in failure skipped absent; do
  check "platform gate refuses a $conclusion Linux ci-required job" \
    case_platform_gate_linux_job "$conclusion"
done
check 'platform gate refuses a revision without public-history runs' \
  case_platform_gate_linux_run ''
check 'platform gate refuses a public-history run of another revision' \
  case_platform_gate_linux_run "9 $(printf '%040d' 0) push"
check 'platform gate refuses a public-history pull request run' \
  case_platform_gate_linux_pull_request
check 'platform gate refuses gh failures on the public-history runs' \
  case_platform_gate_linux_errors
check 'ci-required needs every job of public-history.yml' case_ci_required_real
check 'ci-required check refuses a planted job outside needs' \
  case_ci_required_planted new-job 'job planted-job is missing'
check 'ci-required check refuses a job dropped from needs' \
  case_ci_required_planted dropped 'job pal-native is missing'
check 'ci-required check refuses a gate without needs' \
  case_ci_required_planted no-needs 'job private-paths is missing'
check 'ci-required check refuses a workflow without the gate' \
  case_ci_required_planted no-gate 'no ci-required job'
check 'ci-required check refuses a job line it cannot read' \
  case_ci_required_planted odd-job 'cannot read'
check 'ci-required check reads a block needs list' case_ci_required_block_list
check 'the CI needs list gates libfuturo and speed before pal-native' case_ci_needs_order
check 'gate refuses an absent receipt file' case_promotion_missing absent-file
for kind in stock deck; do
  check "gate refuses authored firmware in the $kind receipt" \
    case_promotion_receipt "$kind" 's/^firmware=.*/firmware=authored/' \
    "$kind receipt needs firmware=stock"
  check "gate refuses a pending $kind result" \
    case_promotion_receipt "$kind" 's/^result=.*/result=pending/' \
    "$kind receipt needs result=pass"
  check "gate refuses a wrong $kind receipt type" \
    case_promotion_receipt "$kind" 's/^receipt=.*/receipt=authored/' \
    "$kind receipt needs receipt=$kind"
  check "gate refuses a changed core digest in the $kind receipt" \
    case_promotion_digit "$kind" core_sha256
  check "gate refuses a changed cartridge digest in the $kind receipt" \
    case_promotion_digit "$kind" beacon_crt_sha256
  check "gate refuses a duplicate key in the $kind receipt" \
    case_promotion_appended "$kind" result=pass "$kind receipt repeats key result"
  check "gate refuses a missing key in the $kind receipt" \
    case_promotion_receipt "$kind" '/^source_revision=/d' \
    "$kind receipt is missing key source_revision"
  check "gate refuses an empty value in the $kind receipt" \
    case_promotion_receipt "$kind" 's/^candidate_manifest=.*/candidate_manifest=/' \
    "$kind receipt is missing key candidate_manifest"
  check "gate refuses a malformed revision in the $kind receipt" \
    case_promotion_receipt "$kind" 's/^source_revision=.*/source_revision=HEAD/' \
    "$kind receipt source_revision is not a commit ID"
  check "gate refuses a malformed manifest in the $kind receipt" \
    case_promotion_receipt "$kind" 's/^candidate_manifest=.*/candidate_manifest=abc/' \
    "$kind receipt candidate_manifest is not a digest"
done
for key in rom_390852_01_u4_sha1 rom_901225_01_u5_sha1; do
  check "gate refuses a wrong $key" \
    case_promotion_receipt stock "s/^$key=./$key=0/" "stock receipt needs $key="
done
check 'gate refuses a stock receipt without a frontend image' \
  case_promotion_receipt stock '/^frontend_image=/d' \
  'stock receipt is missing key frontend_image'
for key in host mode launch xbox_input win_cue; do
  check "gate refuses a Deck receipt with another $key" \
    case_promotion_receipt deck "s/^$key=.*/$key=fail/" "deck receipt needs $key="
done
for key in entry esde_version retroarch_version date; do
  check "gate refuses a Deck receipt without $key" \
    case_promotion_receipt deck "/^$key=/d" "deck receipt is missing key $key"
done
check 'gate refuses swapped stock and Deck receipts' case_promotion_swapped
check 'gate refuses the unfilled Deck form' case_promotion_blank_form
check 'gate runs nothing from an accepted value' case_promotion_injection accepted-value
check 'gate runs nothing from a compared value' case_promotion_injection compared-value
check 'gate runs nothing from a bare command line' case_promotion_injection bare-command
check 'gate refuses bad arguments' case_promotion_usage

check 'gate refuses an archive without its digest' \
  case_promotion_archive no-digest 'archive digest file is missing'
check 'gate refuses a mismatched archive digest' \
  case_promotion_archive wrong-digest 'archive digest differs'
check 'gate refuses a truncated archive with the old digest' \
  case_promotion_archive truncated-old 'archive digest differs'
check 'gate refuses a truncated archive with a new digest' \
  case_promotion_archive truncated 'archive cannot be listed'
check 'gate refuses an altered inner file' \
  case_promotion_archive altered 'bundle file digest differs: candidate/beacon.crt'
check 'gate refuses an unlisted inner file' \
  case_promotion_archive unlisted 'SHA256SUMS does not list exactly the bundle files'
check 'gate refuses an extra file that the bundle lists' \
  case_promotion_archive listed 'bundle is not exactly the expected file set'
check 'gate refuses a bundle missing a listed expected file' \
  case_promotion_archive dropped 'bundle is not exactly the expected file set'
check 'gate refuses a member outside the bundle' \
  case_promotion_archive outside 'archive member is outside'
check 'gate refuses a member that climbs out' \
  case_promotion_archive climbing 'archive member name climbs out'
check 'gate refuses an absolute member' \
  case_promotion_archive absolute 'archive member has an absolute name'
check 'gate refuses a symlinked member' \
  case_promotion_archive symlink 'archive holds a link or special file'

check 'gate accepts through the shared decision' case_decide_accepts gate
check 'helper accepts a matching stock and Deck receipt' case_decide_accepts helper
each_edit register_edit
check 'gate names the source of the expected revision and the way forward' \
  case_edit_advice gate source_revision "$HEX40" 'the archive PROVENANCE.txt'
check 'helper names the source of the expected revision and the way forward' \
  case_edit_advice helper source_revision "$HEX40" 'the candidate'
check 'gate names the source of the expected manifest and the way forward' \
  case_edit_advice gate candidate_manifest "$HEX64" 'the archive PROVENANCE.txt'
check 'helper names the source of the expected manifest and the way forward' \
  case_edit_advice helper candidate_manifest "$HEX64" 'the candidate'
check 'helper refuses bad arguments' case_helper_usage
check 'helper refuses the unfilled Deck form' case_helper_form
check 'helper refuses an absent receipt and an absent candidate' case_helper_absent
check 'helper refuses swapped receipt kinds' case_helper_swapped
check 'helper refuses a candidate that does not verify' case_helper_candidate
check 'helper runs nothing from a receipt' case_helper_injection
for key in candidate_manifest candidate_source_revision core_sha256 beacon_crt_sha256; do
  check "gate refuses a forged $key in PROVENANCE.txt" \
    case_promotion_provenance "$key" "the archive PROVENANCE.txt does not match its candidate: $key"
done
check 'gate refuses a PROVENANCE.txt without a key' \
  case_promotion_provenance missing 'PROVENANCE.txt lacks or repeats key core_sha256'
check 'gate refuses a PROVENANCE.txt that repeats a key' \
  case_promotion_provenance repeated 'PROVENANCE.txt lacks or repeats key core_sha256'
check 'gate refuses a PROVENANCE.txt with an empty key' \
  case_promotion_provenance empty 'PROVENANCE.txt lacks or repeats key beacon_crt_sha256'
check 'gate compares no receipt with a forged PROVENANCE.txt' case_promotion_provenance_receipts

check 'replay writes a receipt the gate accepts' case_replay_written
check 'replay off a Deck writes a receipt the gate refuses' case_replay_other_host
check 'replay leaves no pass when the harness fails' \
  case_replay_refuses "$WIN; exit 1" none 'the harness failed'
check 'replay leaves no pass without the win line' \
  case_replay_refuses 'echo PASS: something else' none 'did not report the win'
check 'replay leaves no pass for an altered candidate' \
  case_replay_refuses "$WIN" core 'differs from SHA256SUMS'
check 'replay leaves no pass with another ROM' \
  case_replay_refuses "$WIN" rom 'differs from the reference C64GS firmware'
check 'replay leaves no pass without a ROM' \
  case_replay_refuses "$WIN" no-rom 'supply owner firmware'
check 'replay keeps a file that is not a replay receipt' case_replay_keeps_other_file
check 'replay waits for a line the harness prints' case_replay_line

check 'gate carries a physical receipt past a docs change' case_carry_accepts docs/c64gs-play.md
check 'gate takes an exact Deck receipt beside a replay' case_carry_exact
for path in src/sid.c src/machine_internal.h src/machine.c src/cpu6510.c \
    integrations/libretro/admiral64_adapter.c integrations/libretro/libretro.exports \
    tools/release/install.sh tools/release/rollback.sh tools/release/members.txt \
    tools/libretro-builder/Dockerfile games/beacon/build.py; do
  check "gate refuses to carry a physical receipt past $path" case_carry_path "$path"
done
check 'gate refuses an earlier Deck receipt without a replay' case_carry_without_replay
check 'gate refuses an absent replay receipt' case_carry_absent_replay
for key in core_sha256 beacon_crt_sha256 source_revision candidate_manifest; do
  case "$key" in
    source_revision) other=$HEX40 ;;
    *) other=$HEX64 ;;
  esac
  check "gate refuses a replay for another $key" \
    case_carry_receipt replay "s/^$key=.*/$key=$other/" "replay receipt $key differs"
done
check 'gate refuses a failed replay' \
  case_carry_receipt replay 's/^result=.*/result=fail/' 'replay receipt needs result=pass'
check 'gate refuses a replay off a Deck' \
  case_carry_receipt replay 's/^host=.*/host=other/' 'replay receipt needs host=steamdeck'
check 'gate refuses a stock receipt as a replay' \
  case_carry_receipt replay 's/^receipt=.*/receipt=stock/' 'replay receipt needs receipt=replay'
check 'gate refuses a failed physical receipt beside a replay' \
  case_carry_receipt deck 's/^win_cue=.*/win_cue=fail/' 'deck receipt needs win_cue=pass'
check 'gate refuses to carry from a revision git does not know' \
  case_carry_receipt deck "s/^source_revision=.*/source_revision=$HEX40/" \
  'git does not know the physical receipt revision'
check 'gate refuses to carry from a malformed revision' \
  case_carry_receipt deck 's/^source_revision=.*/source_revision=HEAD/' \
  'deck receipt source_revision is not a commit ID'
check 'gate refuses a carried receipt with a foreign core digest' \
  case_carry_receipt deck "s/^core_sha256=.*/core_sha256=$HEX64/" \
  'carried deck receipt core_sha256 differs from the archive core'
check 'gate refuses a carried receipt with a foreign cartridge digest' \
  case_carry_receipt deck "s/^beacon_crt_sha256=.*/beacon_crt_sha256=$HEX64/" \
  'carried deck receipt beacon_crt_sha256 differs from the archive cartridge'
check 'gate refuses to carry when git fails' case_carry_git_fails

OTHER_VERSION=9.9.9
check 'the version check accepts the tree' case_version ''
check 'the version check refuses an archive name of another release' \
  case_version README.md "s/$NAME/admiral64-v${OTHER_VERSION}-linux-x86_64/" 'these differ from'
check 'the version check refuses a bumped source with stale documents' \
  case_version version.txt "s/^$VERSION$/$OTHER_VERSION/" 'these differ from'
check 'the version check refuses a rights review without its title' \
  case_version tools/release/RIGHTS.md '1d' 'RIGHTS.md lacks the line'
check 'the version check refuses a literal core version' \
  case_version integrations/libretro/admiral64_adapter.c \
    "s/= A64_VERSION;/= \"$OTHER_VERSION\";/" 'admiral64_adapter.c lacks the line'
check 'version sync leaves the historical receipts' case_version_receipts
check 'release-please parses the pr JSON to a number' case_release_please_pr
check 'the speed floor matches the gate' case_speed_floor
check 'the Deck runbook names the steps, the keys and the order' case_doc_runbook
check 'the checklist holds the gates and ends at authorization' case_doc_checklist
check 'the releasing doc names the parsed PR and the receipt exclusion' case_doc_releasing
check 'the maintainer workflow documents the fast check, --case and the Docker cache' \
  case_doc_maintainer
check 'the documents name no private path and only real scripts' case_doc_paths
check 'every relative link in the documents resolves' case_doc_links
check 'release notes state the claim and limits' case_doc_claims
check 'the bundle README pins the three-target install' case_bundle_readme
check 'c64gs play doc states the 16 KiB layout and its limits' case_doc_play
check 'the counts table matches the sweep fixture' case_sweep_counts
check 'the c64gs halt smoke stays wired and refuses a missing candidate' \
  case_c64gs_halt_mode

check 'writer records every key the gate requires' case_writer_keys
check 'authored run writes an authored receipt the gate refuses' case_receipt_written authored
check 'stubbed stock run writes a receipt the gate accepts' case_receipt_written stock
check 'altered core leaves no authored pass receipt' case_receipt_cleared core
check 'altered manifest leaves no authored pass receipt' case_receipt_cleared manifest
check 'renamed candidate leaves no authored pass receipt' case_receipt_cleared renamed
check 'absent candidate leaves no authored pass receipt' case_receipt_cleared absent
check 'stock run without firmware leaves no stock pass receipt' case_stock_receipt_cleared

if [ "$HAVE_CASE" -eq 1 ] && [ "$matches" -eq 0 ]; then
  printf 'check-release-scripts: no case matches %s\n' "$PATTERN" >&2
  exit 2
fi
[ "$LIST" -eq 0 ] || exit 0
[ "$ran" -eq "$selected" ] || fail "executed $ran of $selected selected cases"
if [ -n "$SHARD" ]; then
  printf '# shard %s: ran %s of %s selected\n' "$SHARD" "$ran" "$selected"
  [ "$failures" -eq 0 ] || fail "shard $SHARD failed $failures of $ran cases"
  printf 'check-release-scripts: shard %s passed %s cases\n' "$SHARD" "$ran"
else
  printf '1..%s\n' "$ran"
  [ "$failures" -eq 0 ] || fail "failed $failures of $ran cases"
  printf 'check-release-scripts: passed %s cases\n' "$ran"
fi
