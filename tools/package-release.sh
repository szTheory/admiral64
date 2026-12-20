#!/bin/sh
# Wrap one verified candidate into the release bundle. Never rebuild.
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
VERSION=$("$PROJECT_ROOT/tools/version.sh")
NAME=admiral64-v$VERSION-linux-x86_64
CORE=admiral64_libretro.so
WORK_ROOT=
NEW_STAGE=
ARCHIVE_PART=
DIGEST_PART=

fail() {
  printf 'package-release: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: tools/package-release.sh CANDIDATE_DIR' \
    '       tools/package-release.sh --stage-only CANDIDATE_DIR NEW_DIR' >&2
  exit 2
}

cleanup() {
  if [ -n "$WORK_ROOT" ] && [ -s "$WORK_ROOT/container" ]; then
    docker rm -f "$(cat "$WORK_ROOT/container")" >/dev/null 2>&1 || :
  fi
  [ -z "$ARCHIVE_PART" ] || rm -f "$ARCHIVE_PART"
  [ -z "$DIGEST_PART" ] || rm -f "$DIGEST_PART"
  [ -z "$NEW_STAGE" ] || rm -rf "$NEW_STAGE"
  [ -z "$WORK_ROOT" ] || rm -rf "$WORK_ROOT"
}

sha256_file() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum < "$1" | awk '{ print $1 }'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 < "$1" | awk '{ print $1 }'
  else
    fail 'install sha256sum or shasum to check digests'
  fi
}

stage_only=
new_dir=
case "${1:-}" in
  --stage-only)
    [ "$#" -eq 3 ] || usage
    stage_only=1
    candidate_argument=$2
    new_dir=$3
    ;;
  ''|-*) usage ;;
  *)
    [ "$#" -eq 1 ] || usage
    candidate_argument=$1
    ;;
esac

trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

# Every input check comes before the first copy.
candidate=$(CDPATH='' cd -- "$candidate_argument" && pwd -P) ||
  fail 'candidate directory is unavailable'
"$PROJECT_ROOT/tools/check-libretro.sh" --verify-candidate "$candidate"
manifest=$(sha256_file "$candidate/SHA256SUMS")
[ "${candidate##*/}" = "$manifest" ] ||
  fail 'candidate directory must be named by its manifest digest'
grep -qx 'abi_cartridge_authored=pass' "$candidate/BUILD.txt" ||
  fail 'candidate has no cartridge ABI receipt'
[ -f "$candidate/beacon.crt" ] || fail 'candidate has no beacon.crt'
revision=$(sed -n 's/^source_revision=//p' "$candidate/BUILD.txt")
case "$revision" in
  ''|*[!0-9a-f]*) fail 'candidate has no valid source revision' ;;
esac
[ "${#revision}" -eq 40 ] || fail 'candidate source revision must be a full Git commit ID'
git -C "$PROJECT_ROOT" cat-file -e "$revision:LICENSE" 2>/dev/null ||
  fail "candidate source revision has no root LICENSE: $revision"
entries=$(find "$candidate/." -mindepth 1 | wc -l | tr -d '[:space:]')
[ "$entries" = 9 ] || fail 'candidate must hold exactly its nine files'
for file in "$CORE" relay.prg BUILD.txt LIBRETRO-LICENSE.txt SHA256SUMS CORE-SHA256 \
    beacon.crt BEACON-LICENSE.txt admiral64_libretro.info; do
  [ -f "$candidate/$file" ] && [ ! -L "$candidate/$file" ] && [ -s "$candidate/$file" ] ||
    fail "candidate is missing a regular $file"
done
packaging_revision=$(git -C "$PROJECT_ROOT" rev-parse HEAD)

if [ -z "$stage_only" ]; then
  changes=$(git -C "$PROJECT_ROOT" status --porcelain --untracked-files=normal) ||
    fail 'could not read Git status'
  [ -z "$changes" ] || fail 'commit or stash local changes before packaging'
  command -v docker >/dev/null 2>&1 || fail 'Docker is required to write the archive'
  [ -n "${A64_LIBRETRO_IMAGE:-}" ] || fail 'set A64_LIBRETRO_IMAGE to a local Linux amd64 builder'
  image=$(docker image inspect --format '{{.Id}} {{.Os}}/{{.Architecture}}' "$A64_LIBRETRO_IMAGE") ||
    fail 'could not inspect the configured local builder'
  case "$image" in
    sha256:*' linux/amd64') image_id=${image% *} ;;
    *) fail "expected a Linux amd64 image, got $image" ;;
  esac
  WORK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-package.XXXXXX")
  WORK_ROOT=$(CDPATH='' cd -- "$WORK_ROOT" && pwd -P)
  mkdir "$WORK_ROOT/stage" "$WORK_ROOT/out"
  parent="$WORK_ROOT/stage"
else
  if [ -e "$new_dir" ] || [ -L "$new_dir" ]; then
    fail "stage directory already exists: $new_dir"
  fi
  mkdir -- "$new_dir" || fail "could not create the stage directory: $new_dir"
  NEW_STAGE=$new_dir
  parent=$new_dir
fi

# Copy by explicit name only, so nothing else can enter the bundle.
stage="$parent/$NAME"
mkdir -- "$stage" "$stage/candidate"
cp -- "$PROJECT_ROOT/LICENSE" "$stage/LICENSE"
cp -- "$PROJECT_ROOT/NOTICE" "$stage/NOTICE"
cp -- "$PROJECT_ROOT/tools/release/README.md" "$stage/README.md"
cp -- "$PROJECT_ROOT/tools/release/RIGHTS.md" "$stage/RIGHTS.md"
cp -- "$PROJECT_ROOT/tools/release/install.sh" "$stage/install.sh"
cp -- "$PROJECT_ROOT/tools/release/rollback.sh" "$stage/rollback.sh"
cp -- "$candidate/$CORE" "$stage/candidate/$CORE"
cp -- "$candidate/relay.prg" "$stage/candidate/relay.prg"
cp -- "$candidate/BUILD.txt" "$stage/candidate/BUILD.txt"
cp -- "$candidate/LIBRETRO-LICENSE.txt" "$stage/candidate/LIBRETRO-LICENSE.txt"
cp -- "$candidate/SHA256SUMS" "$stage/candidate/SHA256SUMS"
cp -- "$candidate/CORE-SHA256" "$stage/candidate/CORE-SHA256"
cp -- "$candidate/beacon.crt" "$stage/candidate/beacon.crt"
cp -- "$candidate/BEACON-LICENSE.txt" "$stage/candidate/BEACON-LICENSE.txt"
cp -- "$candidate/admiral64_libretro.info" "$stage/candidate/admiral64_libretro.info"

{
  printf 'packaging_revision=%s\n' "$packaging_revision"
  printf 'candidate_manifest=%s\n' "$manifest"
  printf 'candidate_source_revision=%s\n' "$revision"
  printf 'core_sha256=%s\n' "$(sha256_file "$stage/candidate/$CORE")"
  printf 'beacon_crt_sha256=%s\n' "$(sha256_file "$stage/candidate/beacon.crt")"
} > "$stage/PROVENANCE.txt"
(cd "$stage" && find . -type f ! -path ./SHA256SUMS | sed 's|^\./||' | LC_ALL=C sort) |
  while IFS= read -r file; do
    printf '%s  %s\n' "$(sha256_file "$stage/$file")" "$file"
  done > "$stage/SHA256SUMS"
find "$stage" -type d -exec chmod 755 {} +
find "$stage" -type f -exec chmod 644 {} +
chmod 755 "$stage/install.sh" "$stage/rollback.sh"

if [ -n "$stage_only" ]; then
  NEW_STAGE=
  printf 'package-release: stage=%s\n' "$stage"
  exit 0
fi

epoch=$(git -C "$PROJECT_ROOT" log -1 --format=%ct "$packaging_revision")
# tar writes a file first so that its failure is not hidden behind a pipe.
docker run --rm --init --cidfile "$WORK_ROOT/container" --pull=never \
  --platform linux/amd64 --network none \
  --user "$(id -u):$(id -g)" --entrypoint sh \
  -v "$parent:/stage:ro" -v "$WORK_ROOT/out:/out" "$image_id" -euc '
    tar --sort=name --format=ustar --mtime="@$1" --owner=0 --group=0 --numeric-owner \
      --mode=u+rwX,go+rX,go-w -C /stage -cf "/out/$2.tar" "$2"
    gzip -9 -n "/out/$2.tar"
  ' sh "$epoch" "$NAME"

dist="$PROJECT_ROOT/dist"
archive="$dist/$NAME.tar.gz"
mkdir -p "$dist"
ARCHIVE_PART="$archive.part.$$"
DIGEST_PART="$archive.sha256.part.$$"
cp -- "$WORK_ROOT/out/$NAME.tar.gz" "$ARCHIVE_PART"
digest=$(sha256_file "$ARCHIVE_PART")
printf '%s  %s\n' "$digest" "$NAME.tar.gz" > "$DIGEST_PART"
# Drop the old digest first so a stale pair never remains.
rm -f "$archive.sha256"
mv -f "$ARCHIVE_PART" "$archive"
mv -f "$DIGEST_PART" "$archive.sha256"
printf 'package-release: archive=%s\n' "$archive"
printf 'package-release: archive_sha256=%s\n' "$digest"
