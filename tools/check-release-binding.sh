#!/bin/sh
# Assert a release tag, its archive and the archive's PROVENANCE agree.
#
# Usage: tools/check-release-binding.sh TAG ARCHIVE
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)

fail() {
  printf 'check-release-binding: %s\n' "$*" >&2
  exit 1
}

[ "$#" -eq 2 ] || {
  printf '%s\n' 'Usage: tools/check-release-binding.sh TAG ARCHIVE' >&2
  exit 2
}
tag=$1
archive=$2

version=$("$SCRIPT_DIR/version.sh" "$PROJECT_ROOT")
[ "$tag" = "v$version" ] ||
  fail "the tag $tag does not equal v$version"
case "$tag" in
  v[0-9]*.[0-9]*.[0-9]*) ;;
  *) fail "the tag $tag is not a vX.Y.Z release tag" ;;
esac

tag_commit=$(git -C "$PROJECT_ROOT" rev-parse -q --verify "$tag^{commit}") ||
  fail "the tag $tag is not present in this checkout"

work=$(mktemp -d "${TMPDIR:-/tmp}/a64-binding.XXXXXX")
cleanup() { rm -rf "$work"; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

tar -xzf "$archive" -C "$work" ||
  fail "the archive $archive could not be extracted"
bundle=$(find "$work" -mindepth 1 -maxdepth 1 -type d | head -n 1)
[ -n "$bundle" ] || fail 'the archive has no top-level directory'
[ -f "$bundle/PROVENANCE.txt" ] || fail 'the archive has no PROVENANCE.txt'

value() { sed -n "s/^$1=//p" "$bundle/PROVENANCE.txt"; }
packaging=$(value packaging_revision)
source=$(value candidate_source_revision)
[ -n "$packaging" ] || fail 'PROVENANCE.txt has no packaging_revision'
[ -n "$source" ] || fail 'PROVENANCE.txt has no candidate_source_revision'
[ "$packaging" = "$source" ] ||
  fail "packaging_revision $packaging differs from candidate_source_revision $source"
[ "$source" = "$tag_commit" ] ||
  fail "candidate_source_revision $source differs from the tag commit $tag_commit"

printf 'check-release-binding: ok tag=%s commit=%s\n' "$tag" "$tag_commit"
