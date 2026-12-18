#!/bin/sh
# The speed gate. It builds one same-host baseline and HEAD in Release, runs a
# fixed 600-frame authored-firmware workload on each, and gates the HEAD
# real-time multiple against the live baseline and the HEAD instructions per
# frame against the accepted value in tools/speed-baseline.txt.
#
# The recorded values are provenance, not a cross-host oracle: the real-time
# reference is the live baseline build on this host. Thresholds are named
# constants and printed in the result line.
#
# Usage: tools/check-speed.sh [--self-test | --record-baseline | --record-head]
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
BASELINE_FILE="$PROJECT_ROOT/tools/speed-baseline.txt"
FRAMES=600
RT_FLOOR_PERCENT=80
IPF_TOLERANCE_PERCENT=10
DEFAULT_BASELINE_REVISION=38c78d7e48bac74c71dd72760b69787d46f26ee5
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-speed.XXXXXX")

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'check-speed: failed to remove task root %s\n' "$TASK_ROOT" >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'check-speed: %s\n' "$*" >&2
  exit 1
}

case "$(uname -s)" in
  Darwin) PLATFORM_DEFINE=-D_DARWIN_C_SOURCE ;;
  *) PLATFORM_DEFINE=-D_POSIX_C_SOURCE=200809L ;;
esac

usage() {
  printf '%s\n' \
    'usage: tools/check-speed.sh [--self-test | --record-baseline | --record-head]' >&2
  exit 2
}

# The value of one key on a core_speed result line.
metric_value() {
  sed -n 's/^core_speed: //p' "$1" | tr ' ' '\n' | sed -n "s/^$2=//p" |
    head -n 1
}

# The value of one key from a key=value baseline file.
baseline_value() {
  sed -n "s/^$2=//p" "$1" | head -n 1
}

# thresholds_check BASELINE_RT HEAD_RT HEAD_IPF_MILLI ACCEPTED_IPF_MILLI
# Returns 0 when HEAD clears the real-time floor and stays inside the
# instructions-per-frame tolerance. Prints the single witness for the failure.
thresholds_check() {
  baseline_rt=$1
  head_rt=$2
  head_ipf=$3
  accepted_ipf=$4
  if [ "$baseline_rt" -le 0 ]; then
    printf 'check-speed: baseline real-time multiple is zero\n' >&2
    return 1
  fi
  if [ $((head_rt * 100)) -lt $((baseline_rt * RT_FLOOR_PERCENT)) ]; then
    printf 'check-speed: real-time multiple below floor\n' >&2
    return 1
  fi
  if [ $((head_ipf * 100)) -lt $((accepted_ipf * (100 - IPF_TOLERANCE_PERCENT))) ] ||
     [ $((head_ipf * 100)) -gt $((accepted_ipf * (100 + IPF_TOLERANCE_PERCENT))) ]; then
    printf 'check-speed: instructions per frame outside tolerance\n' >&2
    return 1
  fi
  return 0
}

# load_baseline FILE: required keys present, values assigned to globals.
load_baseline() {
  file=$1
  [ -f "$file" ] || {
    printf 'check-speed: speed baseline is missing: %s\n' "$file" >&2
    return 1
  }
  for key in baseline_revision frames baseline_instructions_per_frame \
      baseline_rt_multiple accepted_revision accepted_instructions_per_frame \
      accepted_rt_multiple host recorded; do
    value=$(baseline_value "$file" "$key")
    if [ -z "$value" ]; then
      printf 'check-speed: speed baseline is missing key %s\n' "$key" >&2
      return 1
    fi
  done
  BASE_REVISION=$(baseline_value "$file" baseline_revision)
  BASE_FRAMES=$(baseline_value "$file" frames)
  ACCEPTED_IPF=$(baseline_value "$file" accepted_instructions_per_frame)
  return 0
}

# compile_source ROOT OUTPUT LOG DEFINE...: compile the harness and the core
# sources at ROOT directly, Release, no CMake. src/sid.c is included only when
# it exists, because the merge base keeps SID inside machine.c.
compile_source() {
  root=$1
  output=$2
  log=$3
  shift 3
  set -- -std=c17 -O2 -DNDEBUG "$@" -I"$root/include" -I"$root/src" \
    -I"$root/tests" "$root/tests/core_speed.c" "$root/src/machine.c" \
    "$root/src/cpu6510.c"
  if [ -f "$root/src/sid.c" ]; then
    set -- "$@" "$root/src/sid.c"
  fi
  if ! cc "$@" -o "$output" > "$log" 2>&1; then
    sed 's/^/  /' "$log" >&2
    return 1
  fi
  return 0
}

run_harness() {
  if ! "$1" > "$2" 2>&1; then
    sed 's/^/  /' "$2" >&2
    return 1
  fi
  [ "$(metric_value "$2" result)" = pass ] || return 1
  return 0
}

require_integer() {
  case "$2" in
    ''|*[!0-9]*)
      printf 'check-speed: %s is not an integer: %s\n' "$1" "$2" >&2
      return 1 ;;
  esac
  return 0
}

# instrument_tree ROOT: apply the four anchored counter insertion points to a
# staged merge-base checkout, exactly as the HEAD source carries them.
instrument_tree() {
  root=$1
  for path in src/machine_internal.h src/cpu6510.c src/machine.c; do
    [ -f "$root/$path" ] || fail "staged baseline lacks $path"
  done
  awk '
    /^  uint64_t guest_cycles;$/ {
      print
      print "  uint64_t instructions_retired;"
      next
    }
    /^size_t a64_machine_test_trace_count\(const a64_machine \*machine\);$/ {
      print
      print "uint64_t a64_machine_test_instructions_retired(const a64_machine *machine);"
      next
    }
    { print }
  ' "$root/src/machine_internal.h" > "$root/src/machine_internal.h.next" &&
    mv "$root/src/machine_internal.h.next" "$root/src/machine_internal.h" ||
    fail 'could not instrument the staged private header'
  awk '
    /^      decode_opcode\(cpu\);$/ {
      print
      print "      ++machine->instructions_retired;"
      next
    }
    { print }
  ' "$root/src/cpu6510.c" > "$root/src/cpu6510.c.next" &&
    mv "$root/src/cpu6510.c.next" "$root/src/cpu6510.c" ||
    fail 'could not instrument the staged fetch site'
  awk '
    /^  machine->guest_cycles = 0U;$/ {
      print
      print "  machine->instructions_retired = 0U;"
      next
    }
    { print }
  ' "$root/src/machine.c" > "$root/src/machine.c.next" &&
    mv "$root/src/machine.c.next" "$root/src/machine.c" ||
    fail 'could not instrument the staged reset'
  {
    printf '\n'
    printf 'uint64_t a64_machine_test_instructions_retired(const a64_machine *machine) {\n'
    printf '  return machine == NULL ? 0U : machine->instructions_retired;\n'
    printf '}\n'
  } >> "$root/src/machine.c"
  [ "$(grep -c 'instructions_retired' "$root/src/machine_internal.h")" -eq 2 ] ||
    fail 'the staged private header has the wrong number of counter edits'
  [ "$(grep -c 'instructions_retired' "$root/src/cpu6510.c")" -eq 1 ] ||
    fail 'the staged fetch site has the wrong number of counter edits'
  [ "$(grep -c 'instructions_retired' "$root/src/machine.c")" -eq 3 ] ||
    fail 'the staged machine.c has the wrong number of counter edits'
}

stage_revision() {
  revision=$1
  destination=$2
  mkdir -p "$destination"
  git -C "$PROJECT_ROOT" archive "$revision" | tar -x -C "$destination" ||
    fail "could not stage revision $revision"
  cp "$PROJECT_ROOT/tests/core_speed.c" "$destination/tests/core_speed.c" ||
    fail 'could not place the harness in the staged revision'
}

land_file() {
  source_file=$1
  target_file=$2
  mv "$source_file" "$target_file" ||
    fail "could not replace $target_file"
}

host_provenance() {
  printf '%s %s' "$(uname -s)" "$(uname -m)"
}

record_baseline() {
  revision=$DEFAULT_BASELINE_REVISION
  if [ -f "$BASELINE_FILE" ]; then
    existing=$(baseline_value "$BASELINE_FILE" baseline_revision)
    [ -n "$existing" ] ||
      fail 'speed baseline exists but has no baseline_revision'
    [ "$existing" = "$revision" ] ||
      fail "speed baseline names baseline_revision=$existing, not $revision"
    [ "${A64_SPEED_RECORD_FORCE:-0}" = 1 ] ||
      fail 'speed baseline already records the baseline; set A64_SPEED_RECORD_FORCE=1 to overwrite'
  fi
  source_root="$TASK_ROOT/baseline-source"
  stage_revision "$revision" "$source_root"
  instrument_tree "$source_root"
  executable="$TASK_ROOT/baseline-core_speed"
  compile_source "$source_root" "$executable" "$TASK_ROOT/compile.log" \
    "$PLATFORM_DEFINE" || fail 'baseline harness failed to compile'
  run_harness "$executable" "$TASK_ROOT/baseline.out" ||
    fail 'baseline harness did not pass'
  instructions=$(metric_value "$TASK_ROOT/baseline.out" instructions)
  rt=$(metric_value "$TASK_ROOT/baseline.out" rt_milli)
  require_integer baseline_instructions_per_frame "$instructions" || exit 1
  require_integer baseline_rt_multiple "$rt" || exit 1
  ipf=$((instructions / FRAMES))
  tmp="$BASELINE_FILE.tmp.$$"
  {
    printf '# admiral64 speed baseline. rt_multiple values are milli-units: guest_us * 1000 / wall_us.\n'
    printf 'baseline_revision=%s\n' "$revision"
    printf 'frames=%s\n' "$FRAMES"
    printf 'baseline_instructions_per_frame=%s\n' "$ipf"
    printf 'baseline_rt_multiple=%s\n' "$rt"
    if [ -f "$BASELINE_FILE" ]; then
      grep -E '^accepted_(revision|instructions_per_frame|rt_multiple)=' \
        "$BASELINE_FILE" || true
    fi
    printf 'host=%s\n' "$(host_provenance)"
    printf 'recorded=%s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  } > "$tmp"
  land_file "$tmp" "$BASELINE_FILE"
  printf 'check-speed: recorded baseline_revision=%s frames=%s baseline_instructions_per_frame=%s baseline_rt_milli=%s\n' \
    "$revision" "$FRAMES" "$ipf" "$rt"
}

record_head() {
  [ -f "$BASELINE_FILE" ] ||
    fail 'record the baseline before the accepted values'
  existing=$(baseline_value "$BASELINE_FILE" accepted_revision)
  if [ -n "$existing" ] && [ "${A64_SPEED_RECORD_FORCE:-0}" != 1 ]; then
    fail 'speed baseline already records accepted values; set A64_SPEED_RECORD_FORCE=1 to overwrite'
  fi
  source_root=${A64_SPEED_SOURCE_ROOT:-$PROJECT_ROOT}
  [ -f "$source_root/tests/core_speed.c" ] ||
    fail "source root $source_root lacks tests/core_speed.c"
  executable="$TASK_ROOT/head-core_speed"
  compile_source "$source_root" "$executable" "$TASK_ROOT/compile.log" \
    "$PLATFORM_DEFINE" || fail 'head harness failed to compile'
  run_harness "$executable" "$TASK_ROOT/head.out" ||
    fail 'head harness did not pass'
  revision=$(git -C "$PROJECT_ROOT" rev-parse HEAD)
  instructions=$(metric_value "$TASK_ROOT/head.out" instructions)
  rt=$(metric_value "$TASK_ROOT/head.out" rt_milli)
  require_integer accepted_instructions_per_frame "$instructions" || exit 1
  require_integer accepted_rt_multiple "$rt" || exit 1
  ipf=$((instructions / FRAMES))
  tmp="$BASELINE_FILE.tmp.$$"
  grep -v -E '^accepted_(revision|instructions_per_frame|rt_multiple)=' \
    "$BASELINE_FILE" > "$tmp" || true
  {
    printf 'accepted_revision=%s\n' "$revision"
    printf 'accepted_instructions_per_frame=%s\n' "$ipf"
    printf 'accepted_rt_multiple=%s\n' "$rt"
  } >> "$tmp"
  land_file "$tmp" "$BASELINE_FILE"
  printf 'check-speed: recorded accepted_revision=%s frames=%s accepted_instructions_per_frame=%s accepted_rt_milli=%s\n' \
    "$revision" "$FRAMES" "$ipf" "$rt"
}

self_test() {
  thresholds_check 1000 1000 1000000 1000000 ||
    fail 'self-test refused the trusted metric set'

  slow_output=$(thresholds_check 1000 790 1000000 1000000 2>&1) &&
    fail 'self-test accepted a slow metric set'
  printf '%s\n' "$slow_output" |
    grep -F 'check-speed: real-time multiple below floor' > /dev/null ||
    fail 'self-test slow set lacked the real-time witness'

  drift_output=$(thresholds_check 1000 1000 1200000 1000000 2>&1) &&
    fail 'self-test accepted an IPF-drift metric set'
  printf '%s\n' "$drift_output" |
    grep -F 'check-speed: instructions per frame outside tolerance' > /dev/null ||
    fail 'self-test IPF-drift set lacked the tolerance witness'

  missing="$TASK_ROOT/self-test-baseline.txt"
  printf '%s\n' 'baseline_revision=x' 'frames=600' > "$missing"
  if load_baseline "$missing" > /dev/null 2>&1; then
    fail 'self-test accepted a baseline missing a required key'
  fi
  printf 'check-speed: self_test=pass\n'
}

run_gate() {
  load_baseline "$BASELINE_FILE" || exit 1
  [ "$BASE_FRAMES" = "$FRAMES" ] ||
    fail "speed baseline frames=$BASE_FRAMES differ from the gate workload $FRAMES"
  require_integer accepted_instructions_per_frame "$ACCEPTED_IPF" || exit 1
  git -C "$PROJECT_ROOT" cat-file -e "$BASE_REVISION^{commit}" 2>/dev/null ||
    fail "speed baseline revision $BASE_REVISION is not a commit in this checkout"

  base_source="$TASK_ROOT/baseline-source"
  stage_revision "$BASE_REVISION" "$base_source"
  head_source=${A64_SPEED_SOURCE_ROOT:-$PROJECT_ROOT}
  [ -f "$head_source/tests/core_speed.c" ] ||
    fail "source root $head_source lacks tests/core_speed.c"

  base_exe="$TASK_ROOT/baseline-core_speed"
  head_exe="$TASK_ROOT/head-core_speed"
  compile_source "$base_source" "$base_exe" "$TASK_ROOT/baseline-compile.log" \
    "$PLATFORM_DEFINE" -DA64_SPEED_NO_COUNTER ||
    fail 'baseline harness failed to compile'
  compile_source "$head_source" "$head_exe" "$TASK_ROOT/head-compile.log" \
    "$PLATFORM_DEFINE" || fail 'head harness failed to compile'

  base_out="$TASK_ROOT/baseline.out"
  head_out="$TASK_ROOT/head.out"
  run_harness "$base_exe" "$base_out" || fail 'baseline harness did not pass'
  run_harness "$head_exe" "$head_out" || fail 'head harness did not pass'

  base_rt=$(metric_value "$base_out" rt_milli)
  head_rt=$(metric_value "$head_out" rt_milli)
  head_ipf=$(metric_value "$head_out" instructions_per_frame_milli)
  require_integer baseline_rt_milli "$base_rt" || exit 1
  require_integer head_rt_milli "$head_rt" || exit 1
  require_integer head_instructions_per_frame_milli "$head_ipf" || exit 1

  thresholds_check "$base_rt" "$head_rt" "$head_ipf" \
    $((ACCEPTED_IPF * 1000)) || exit 1

  printf 'check-speed: baseline_revision=%s frames=%s baseline_rt_milli=%s head_rt_milli=%s baseline_ipf=unavailable head_ipf_milli=%s rt_floor_percent=%s ipf_tolerance_percent=%s result=pass\n' \
    "$BASE_REVISION" "$FRAMES" "$base_rt" "$head_rt" "$head_ipf" \
    "$RT_FLOOR_PERCENT" "$IPF_TOLERANCE_PERCENT"
}

if [ "$#" -gt 1 ]; then
  usage
fi
if [ "$#" -eq 1 ]; then
  case "$1" in
    --self-test) self_test; exit 0 ;;
    --record-baseline) record_baseline; exit 0 ;;
    --record-head) record_head; exit 0 ;;
    *) usage ;;
  esac
fi
run_gate
