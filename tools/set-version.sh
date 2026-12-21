#!/bin/sh
# Set the release version everywhere it is enforced, then prove it. version.txt
# is the source; this script propagates it. The archive-name rewrite stops at
# the patch number, so "-linux-x86_64" survives.
#
# Usage: tools/set-version.sh X.Y.Z
#        tools/set-version.sh --self-test
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)

fail() {
  printf 'set-version: %s\n' "$*" >&2
  exit 1
}

rewrite_archive_names() {
  file=$1
  version=$2
  perl -pi -e "s/admiral64(-| )v[0-9]+\.[0-9]+\.[0-9]+/admiral64\$1v$version/g" "$file"
}

if [ "${1:-}" = '--self-test' ]; then
  [ "$#" -eq 1 ] || fail 'usage: tools/set-version.sh --self-test'
  work=$(mktemp -d "${TMPDIR:-/tmp}/a64-set-version.XXXXXX")
  trap 'rm -rf "$work"' EXIT
  printf '%s\n' \
    'admiral64-v0.5.0-linux-x86_64.tar.gz' \
    '# admiral64 v0.5.0 (experimental prerelease)' \
    '# Rights review for admiral64 v0.5.0' \
    'sha256sum -c admiral64-v0.5.0-linux-x86_64.tar.gz.sha256' \
    > "$work/lines"
  rewrite_archive_names "$work/lines" 0.6.0
  expected=$(printf '%s\n' \
    'admiral64-v0.6.0-linux-x86_64.tar.gz' \
    '# admiral64 v0.6.0 (experimental prerelease)' \
    '# Rights review for admiral64 v0.6.0' \
    'sha256sum -c admiral64-v0.6.0-linux-x86_64.tar.gz.sha256')
  [ "$(cat "$work/lines")" = "$expected" ] ||
    fail 'the self-test rewrite lost the archive suffix or a title'
  printf 'set-version: self-test ok\n'
  exit 0
fi

[ "$#" -eq 1 ] || fail 'usage: tools/set-version.sh X.Y.Z'
version=$1
case "$version" in
  *[!0-9.]*|.*|*.|*..*) fail "not a release version: $version" ;;
esac
case "$version" in
  *.*.*) ;;
  *) fail "not a release version: $version" ;;
esac

printf '%s\n' "$version" > "$PROJECT_ROOT/version.txt"

perl -pi -e "s/^display_version = \"[0-9]+\.[0-9]+\.[0-9]+\"$/display_version = \"$version\"/" \
  "$PROJECT_ROOT/integrations/libretro/admiral64_libretro.info"

git -C "$PROJECT_ROOT" grep -lIE 'admiral64(-| )v[0-9]+\.[0-9]+\.[0-9]+' \
  -- . ':(exclude)CHANGELOG.md' ':(exclude)tools/set-version.sh' \
       ':(exclude)release/receipts/' |
  while IFS= read -r file; do
    rewrite_archive_names "$PROJECT_ROOT/$file" "$version"
  done

"$PROJECT_ROOT/tools/check-version.sh" "$PROJECT_ROOT"
