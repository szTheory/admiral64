#!/bin/sh
# Refuse a release checklist that quotes another speed floor than the one the
# speed gate applies. The gate's RT_FLOOR_PERCENT assignment is authoritative;
# the checklist quotes the value in its result line. A missing, repeated or
# non-numeric value on either side fails rather than reading as agreement.
#
# Usage: tools/check-speed-floor.sh [ROOT]
set -eu
export LC_ALL=C

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
root=${1:-$SCRIPT_DIR/..}
failed=

bad() {
  printf 'check-speed-floor: %s\n' "$*" >&2
  failed=1
}

gate="$root/tools/check-speed.sh"
checklist="$root/docs/release-checklist.md"

# The gate's assignment: exactly one numeric RT_FLOOR_PERCENT line.
gate_value=$(sed -n 's/^RT_FLOOR_PERCENT=\([0-9][0-9]*\)$/\1/p' "$gate")
gate_count=$(printf '%s\n' "$gate_value" | grep -c . || :)
[ "$gate_count" = 1 ] ||
  bad "tools/check-speed.sh must assign a numeric RT_FLOOR_PERCENT exactly once"

# The checklist must quote rt_floor_percent exactly once, digits only: a second
# contradictory quote is the stale-value failure this check exists to catch.
quoted_values=$(grep -oE 'rt_floor_percent=[^[:space:]]*' "$checklist" |
  sed 's/^rt_floor_percent=//' || :)
quoted_count=$(printf '%s\n' "$quoted_values" | grep -c . || :)
[ "$quoted_count" = 1 ] ||
  bad "docs/release-checklist.md must quote rt_floor_percent exactly once"
quoted=$(printf '%s\n' "$quoted_values" | sed -n '1p')
case "$quoted" in
  '' | *[!0-9]*) bad 'docs/release-checklist.md does not quote a numeric rt_floor_percent' ;;
esac

[ -z "$failed" ] || exit 1
[ "$gate_value" = "$quoted" ] ||
  bad "the checklist quotes rt_floor_percent=$quoted but the gate uses $gate_value"
[ -z "$failed" ] || exit 1

printf 'check-speed-floor: ok %s\n' "$gate_value"
