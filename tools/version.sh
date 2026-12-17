#!/bin/sh
# Print the release version. Its one source is project(VERSION) in CMakeLists.txt.
#
# Usage: tools/version.sh [ROOT]
set -eu

root=${1:-$(dirname -- "$0")/..}
version=$(sed -n 's/^project(admiral64 VERSION \([0-9]*\.[0-9]*\.[0-9]*\) .*/\1/p' \
  "$root/CMakeLists.txt")
[ -n "$version" ] || {
  printf '%s\n' 'version: CMakeLists.txt has no project(admiral64 VERSION X.Y.Z)' >&2
  exit 1
}
printf '%s\n' "$version"
