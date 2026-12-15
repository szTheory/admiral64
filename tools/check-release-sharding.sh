#!/bin/sh
# Proves the shard driver of tools/check-release-scripts.sh: serial and sharded
# runs cover the same cases, and a failing, killed or silently dropped case
# fails the whole run. It uses small subsets chosen with --case, so it stays
# fast, and a private TMPDIR, so a killed shard cannot leave debris behind.
# Last line on success: check-release-sharding: ok N checks
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
SUITE="$SCRIPT_DIR/check-release-scripts.sh"
[ -x "$SUITE" ] || { printf 'check-release-sharding: %s is not executable\n' "$SUITE" >&2; exit 1; }

T=$(mktemp -d)
T=$(CDPATH='' cd -- "$T" && pwd -P)
cleanup() {
  chmod -R u+w "$T" 2>/dev/null || :
  rm -rf "$T"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM
PRIVATE_TMP="$T/tmp"
mkdir "$PRIVATE_TMP"
TMPDIR=$PRIVATE_TMP
export TMPDIR
unset A64_RELEASE_SCRIPTS_FAULT

checks=0
ok() {
  checks=$((checks + 1))
}
bad() {
  printf 'check-release-sharding: FAILED: %s\n' "$*" >&2
  if [ -s "$T/out" ]; then
    sed 's/^/# /' "$T/out" | tail -n 30 >&2
  fi
  exit 1
}

# run ARGS...: output in $T/out, status in $st. FAULT, when set, is injected.
FAULT=
run() {
  set +e
  if [ -n "$FAULT" ]; then
    env A64_RELEASE_SCRIPTS_FAULT="$FAULT" "$SUITE" "$@" > "$T/out" 2>&1
  else
    "$SUITE" "$@" > "$T/out" 2>&1
  fi
  st=$?
  set -e
}

empty_tmp() {
  [ -z "$(ls -A "$PRIVATE_TMP")" ] || bad "$1 left $(ls -A "$PRIVATE_TMP" | tr '\n' ' ') in TMPDIR"
}

# ---- --list ----
run --list
[ "$st" -eq 0 ] || bad '--list failed'
cp "$T/out" "$T/list"
total=$(wc -l < "$T/list" | tr -d ' ')
[ "$total" -ge 2 ] || bad '--list printed fewer than two cases'
n=0
while IFS='	' read -r num title; do
  n=$((n + 1))
  [ "$num" = "$n" ] || bad "--list numbers are not contiguous at $n"
  [ -n "$title" ] || bad "--list has no title for case $n"
done < "$T/list"
ok
run --list
cmp -s "$T/out" "$T/list" || bad '--list differs between two runs'
ok
empty_tmp '--list'
ok

# ---- shards partition the list ----
for n in 2 3 7; do
  : > "$T/union"
  i=1
  while [ "$i" -le "$n" ]; do
    run --list --shard "$i/$n"
    [ "$st" -eq 0 ] || bad "--list --shard $i/$n failed"
    cat "$T/out" >> "$T/union"
    i=$((i + 1))
  done
  [ "$(wc -l < "$T/union" | tr -d ' ')" = "$total" ] || bad "shards of $n overlap or drop a case"
  LC_ALL=C sort -n "$T/union" | cmp -s - "$T/list" || bad "shards of $n do not add up to the list"
  ok
done
empty_tmp '--list --shard'
ok

# ---- --case ----
run --list --case 'refuses a held lock'
[ "$st" -eq 0 ] || bad '--list --case failed'
[ "$(wc -l < "$T/out" | tr -d ' ')" -ge 2 ] || bad '--case did not list the two held-lock cases'
ok
run --case 'zz no such case zz'
[ "$st" -eq 2 ] || bad "no match exited $st, wanted 2"
grep -F 'no case matches' "$T/out" > /dev/null || bad 'no match did not say so'
empty_tmp 'a no-match run'
ok
run --list --case 'zz no such case zz'
[ "$st" -eq 2 ] || bad "--list with no match exited $st, wanted 2"
ok

# ---- usage errors run nothing ----
usage_error() {
  run "$@"
  [ "$st" -eq 2 ] || bad "$* exited $st, wanted 2"
  grep -F 'Usage:' "$T/out" > /dev/null || bad "$* did not print Usage:"
  if grep -E '^(ok|not ok) ' "$T/out" > /dev/null; then bad "$* ran a case"; fi
  empty_tmp "$*"
}
usage_error --bogus
usage_error positional
usage_error --shard 0/2
usage_error --shard 3/2
usage_error --shard 1/0
usage_error --shard a/2
usage_error --shard 1/b
usage_error --shard 1/2/3
usage_error --shard 12
usage_error --shard ''
usage_error --shard
usage_error --jobs 0
usage_error --jobs x
usage_error --jobs
usage_error --case
usage_error --serial --shard 1/2
usage_error --serial --jobs 2
ok

# ---- serial and sharded runs cover the same cases ----
SUBSET='refuses a (missing|held|stray)'
run --list --case "$SUBSET"
cp "$T/out" "$T/subset.list"
subset=$(wc -l < "$T/subset.list" | tr -d ' ')
[ "$subset" -ge 4 ] || bad "the subset has only $subset cases"
run --serial --case "$SUBSET"
[ "$st" -eq 0 ] || bad 'the serial subset failed'
cp "$T/out" "$T/serial.out"
run --jobs 3 --case "$SUBSET"
[ "$st" -eq 0 ] || bad 'the sharded subset failed'
cp "$T/out" "$T/sharded.out"
for mode in serial sharded; do
  sed -n 's/^ok \([0-9][0-9]*\) - \(.*\)$/\1	\2/p' "$T/$mode.out" | LC_ALL=C sort -n > "$T/$mode.cases"
  cmp -s "$T/$mode.cases" "$T/subset.list" || bad "the $mode run did not execute exactly the listed cases"
  grep -qx "check-release-scripts: passed $subset cases" "$T/$mode.out" ||
    bad "the $mode run did not end with passed $subset cases"
  if grep '^not ok ' "$T/$mode.out" > /dev/null; then bad "the $mode run has a failing case"; fi
done
grep -q '^# shard ' "$T/sharded.out" || bad 'the sharded run does not show its shards'
grep -Eq '^# shards: [0-9]+ jobs, cases per shard:( [0-9]+)+$' "$T/sharded.out" || bad 'the sharded run does not state its shard sizes'
ok
empty_tmp 'the subset runs'
ok

# ---- a failing, killed or dropped case fails the whole run ----
FAULT_SET='refuses a held lock|install refuses a stray backup'
run --list --case "$FAULT_SET"
cp "$T/out" "$T/fault.list"
[ "$(wc -l < "$T/fault.list" | tr -d ' ')" -ge 3 ] || bad 'the fault subset has fewer than three cases'
second=$(sed -n '2s/	.*//p' "$T/fault.list")
last=$(sed -n '$s/	.*//p' "$T/fault.list")
second_title=$(sed -n '2s/^[0-9]*	//p' "$T/fault.list")
[ "$second" != "$last" ] || bad 'the fault targets are the same case'

FAULT=
run --jobs 3 --case "$FAULT_SET"
[ "$st" -eq 0 ] || bad 'the fault subset fails without a fault'
grep -qx 'check-release-scripts: passed 3 cases' "$T/out" || bad 'the clean fault subset did not pass 3 cases'
ok

must_fail() {
  [ "$st" -ne 0 ] || bad "$FAULT exited 0"
  if grep '^check-release-scripts: passed' "$T/out" > /dev/null; then bad "$FAULT still printed passed"; fi
}

FAULT="fail:$second"
run --jobs 3 --case "$FAULT_SET"
must_fail
grep -F "not ok $second - $second_title" "$T/out" > /dev/null || bad 'fail: did not name the case'
grep -F 'injected fault' "$T/out" > /dev/null || bad 'fail: lost the diagnostic'
ok
run --serial --case "$FAULT_SET"
must_fail
grep -F "not ok $second - $second_title" "$T/out" > /dev/null || bad 'serial fail: did not name the case'
ok

FAULT="kill:$last"
run --jobs 3 --case "$FAULT_SET"
must_fail
grep -F 'killed by a signal' "$T/out" > /dev/null || bad 'kill: did not say a shard was killed'
grep -F 'shard' "$T/out" > /dev/null || bad 'kill: did not name a shard'
ok

FAULT="drop:$last"
run --jobs 3 --case "$FAULT_SET"
must_fail
grep -F 'executed cases differ from the list' "$T/out" > /dev/null || bad 'drop: did not report the difference'
grep -E "^check-release-scripts: missing: $last	" "$T/out" > /dev/null || bad 'drop: did not name the missing case'
ok
run --serial --case "$FAULT_SET"
must_fail
grep -F 'executed 2 of 3 selected cases' "$T/out" > /dev/null || bad 'serial drop: did not count the cases'
ok

# a fault outside the selection changes nothing, and a bad value is a usage error
FAULT="fail:$total"
run --jobs 3 --case "$FAULT_SET"
[ "$st" -eq 0 ] || bad 'a fault on an unselected case failed the run'
ok
for value in fail kill:x drop:0 pass:3 fail: ':3' 'fail:3:4'; do
  FAULT=$value
  run --list
  [ "$st" -eq 2 ] || bad "fault value '$value' exited $st, wanted 2"
done
FAULT=
ok
empty_tmp 'the fault runs'
ok

# ---- an interrupt stops every shard and removes the scratch directories ----
"$SUITE" > "$T/interrupt.out" 2>&1 &
pid=$!
waited=0
while [ -z "$(ls -A "$PRIVATE_TMP")" ] && [ "$waited" -lt 100 ]; do
  sleep 0.1
  waited=$((waited + 1))
done
[ -n "$(ls -A "$PRIVATE_TMP")" ] || { kill "$pid" 2>/dev/null || :; bad 'the full run made no scratch directory in 10 s'; }
sleep 1
kill -TERM "$pid"
set +e
wait "$pid"
st=$?
set -e
[ "$st" -ne 0 ] || bad 'an interrupted run exited 0'
waited=0
while [ -n "$(ls -A "$PRIVATE_TMP")" ] && [ "$waited" -lt 50 ]; do
  sleep 0.1
  waited=$((waited + 1))
done
if [ -n "$(ls -A "$PRIVATE_TMP")" ]; then
  bad "an interrupted run left $(ls -A "$PRIVATE_TMP" | tr '\n' ' ')"
fi
ok

printf 'check-release-sharding: ok %s checks\n' "$checks"
