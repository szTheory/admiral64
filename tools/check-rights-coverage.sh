#!/bin/sh
# Assert the bundle's RIGHTS.md covers exactly the members.txt file set and
# names no placeholder terms.
#
# Usage: tools/check-rights-coverage.sh BUNDLE_DIR
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
MEMBERS="$PROJECT_ROOT/tools/release/members.txt"

fail() {
  printf 'check-rights-coverage: %s\n' "$*" >&2
  exit 1
}

[ "$#" -eq 1 ] || {
  printf '%s\n' 'Usage: tools/check-rights-coverage.sh BUNDLE_DIR' >&2
  exit 2
}
bundle=$1
[ -d "$bundle" ] || fail "the bundle directory $bundle is missing"
[ -f "$bundle/RIGHTS.md" ] || fail 'the bundle has no RIGHTS.md'
[ -f "$MEMBERS" ] || fail 'tools/release/members.txt is missing'

head -n 1 "$bundle/RIGHTS.md" |
  grep -Eq '^# Rights review for admiral64 v[0-9]+\.[0-9]+\.[0-9]+$' ||
  fail 'RIGHTS.md does not start with the versioned review title'

listed=$(sed -n 's/^| `\([^`]*\)` .*/\1/p' "$bundle/RIGHTS.md" | sort)
expected=$(sort "$MEMBERS")
[ "$listed" = "$expected" ] || {
  printf '%s\n' 'the RIGHTS.md paths differ from tools/release/members.txt' >&2
  printf '%s\n' '--- listed ---' >&2
  printf '%s\n' "$listed" >&2
  printf '%s\n' '--- expected ---' >&2
  printf '%s\n' "$expected" >&2
  fail 'RIGHTS.md coverage does not match the bundle members'
}

if sed -n '/^| `/p' "$bundle/RIGHTS.md" |
  grep -Eiq '\| *(pending|todo|tbd|unknown|n/a|none) *\|'; then
  fail 'RIGHTS.md still carries a placeholder term'
fi

while IFS= read -r member; do
  [ -n "$member" ] || continue
  [ -f "$bundle/$member" ] || fail "the bundle lacks $member"
done < "$MEMBERS"

printf 'check-rights-coverage: ok %s files\n' "$(wc -l < "$MEMBERS" | tr -d ' ')"
