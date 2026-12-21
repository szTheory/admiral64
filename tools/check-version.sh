#!/bin/sh
# Refuse a tracked file that states another release version than CMakeLists.txt,
# or a release document or core that no longer states it. The libfuturo and
# Nesturbator dependency versions are not release versions and are not read.
#
# Usage: tools/check-version.sh [ROOT]
set -eu
export LC_ALL=C

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
root=${1:-$SCRIPT_DIR/..}
version=$("$SCRIPT_DIR/version.sh" "$root")
failed=

bad() {
  printf 'check-version: %s\n' "$*" >&2
  failed=1
}

# Archive names, document titles and tags, as FILE:LINE:MATCH. A changelog
# records historical versions by design, and the version tool's self-test
# carries an example version, so neither is a version site.
named=$(git -C "$root" grep -noIE 'admiral64[- ]v[0-9]+\.[0-9]+\.[0-9]+' \
  -- . ':(exclude)CHANGELOG.md' ':(exclude)tools/set-version.sh' \
       ':(exclude)release/receipts/') || named=
wrong=$(printf '%s\n' "$named" | awk -v want="v$version" '
  NF && substr($0, length($0) - length(want) + 1) != want')
[ -z "$wrong" ] || bad "these differ from $version:
$wrong"

# require FILE LINE
require() {
  grep -qxF -- "$2" "$root/$1" || bad "$1 lacks the line: $2"
}
require version.txt "$version"
require tools/release/README.md "# admiral64 v$version (experimental prerelease)"
require tools/release/RIGHTS.md "# Rights review for admiral64 v$version"
require integrations/libretro/admiral64_adapter.c '  info->library_version = A64_VERSION;'
require integrations/libretro/admiral64_libretro.info "display_version = \"$version\""
# shellcheck disable=SC2016 # the CMake variable is literal text
require CMakeLists.txt '  target_compile_definitions(admiral64_libretro PRIVATE A64_VERSION="${PROJECT_VERSION}")'

[ -z "$failed" ] || exit 1
printf 'check-version: ok %s\n' "$version"
