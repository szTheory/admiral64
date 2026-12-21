#!/bin/sh
# Prove the committed cartridge fixtures equal the generator's output, so the
# committed bytes and the one authority cannot drift.
#
# Usage: tools/check-cartridge-fixtures.sh
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridges"

fail() {
  printf 'check-cartridge-fixtures: %s\n' "$*" >&2
  exit 1
}

[ -d "$COMMITTED" ] || fail 'tests/fixtures/cartridges is missing'

work=$(mktemp -d "${TMPDIR:-/tmp}/a64-fixture-check.XXXXXX")
cleanup() { rm -rf "$work"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

"$PROJECT_ROOT/tools/make-cartridge-fixtures.sh" "$work"

for name in normal-8k.crt normal-16k.crt normal-16k-single.crt \
  normal-ultimax.crt normal-magic-desk.crt normal-ocean.crt normal-gs3.crt \
  normal-dinamic.crt normal-zaxxon.crt; do
  [ -f "$COMMITTED/$name" ] || fail "the committed fixture $name is missing"
  cmp -s "$work/$name" "$COMMITTED/$name" ||
    fail "the committed $name differs from the generator output"
done

printf 'check-cartridge-fixtures: ok 9 fixtures\n'
