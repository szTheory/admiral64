#!/bin/sh
# Print the release version. Its one source is version.txt, which
# release-please updates and tools/set-version.sh propagates.
#
# Usage: tools/version.sh [ROOT]
set -eu

root=${1:-$(dirname -- "$0")/..}
version=$(sed -n 's/^\([0-9]*\.[0-9]*\.[0-9]*\)$/\1/p' "$root/version.txt")
[ -n "$version" ] || {
  printf '%s\n' 'version: version.txt has no X.Y.Z line' >&2
  exit 1
}
printf '%s\n' "$version"
