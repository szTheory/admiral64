#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
WORK_ROOT=

fail() {
  printf 'check-beacon: %s\n' "$*" >&2
  exit 1
}

cleanup() {
  [ -z "$WORK_ROOT" ] || rm -rf "$WORK_ROOT"
}

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/check-beacon.sh' >&2
  exit 2
fi
for tool in docker git curl; do
  command -v "$tool" >/dev/null 2>&1 || fail "$tool is required"
done

# The gate builds committed HEAD but reads the smoke scripts from the working tree.
require_clean_tree() {
  changes=$(git -C "$PROJECT_ROOT" status --porcelain --untracked-files=normal) ||
    fail 'could not read Git status'
  [ -z "$changes" ] || fail 'commit or stash local changes before running the gate'
}
require_clean_tree
started_at=$(git -C "$PROJECT_ROOT" rev-parse HEAD)

WORK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-beacon.XXXXXX")
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM

# CI sets A64_DOCKER_CACHE_DIR to reuse image layers across runs; unset means a plain build.
cache_args=
if [ -n "${A64_DOCKER_CACHE_DIR:-}" ]; then
  cache_args="--load --cache-from type=local,src=$A64_DOCKER_CACHE_DIR/libretro-builder --cache-to type=local,dest=$A64_DOCKER_CACHE_DIR/libretro-builder,mode=max"
fi
# shellcheck disable=SC2086 # cache_args is a deliberate word list
docker build $cache_args --platform linux/amd64 --iidfile "$WORK_ROOT/builder" \
  "$PROJECT_ROOT/tools/libretro-builder"
builder=$(cat "$WORK_ROOT/builder")

# Stream staging output. A marker file keeps the exit status across the pipe.
{
  A64_LIBRETRO_IMAGE=$builder "$PROJECT_ROOT/tools/check-libretro.sh" --stage ||
    : > "$WORK_ROOT/stage.failed"
} | tee "$WORK_ROOT/stage.log"
[ ! -e "$WORK_ROOT/stage.failed" ] || fail 'candidate staging failed'
candidate=$(tail -n 1 "$WORK_ROOT/stage.log")
[ -d "$candidate" ] || fail 'staging printed no candidate directory'

"$PROJECT_ROOT/tools/check-c64gs.sh" --authored "$candidate"
( cd "$PROJECT_ROOT" && tools/check-c64gs.sh --halt "$candidate" )
printf '%s\n' 'check-beacon: halt_smoke=pass'

require_clean_tree
revision=$(sed -n 's/^source_revision=//p' "$candidate/BUILD.txt")
[ "$revision" = "$started_at" ] &&
  [ "$(git -C "$PROJECT_ROOT" rev-parse HEAD)" = "$started_at" ] ||
  fail 'HEAD moved while the gate was running'
core_digest=$(awk '$2 == "admiral64_libretro.so" { print $1 }' "$candidate/SHA256SUMS")
crt_digest=$(awk '$2 == "beacon.crt" { print $1 }' "$candidate/SHA256SUMS")
printf 'check-beacon: source_revision=%s\n' "$revision"
printf 'check-beacon: candidate=%s\n' "$candidate"
printf 'check-beacon: core_sha256=%s\n' "$core_digest"
printf 'check-beacon: beacon_crt_sha256=%s\n' "$crt_digest"
printf 'check-beacon: builder_image=%s\n' "$builder"
printf '%s\n' 'check-beacon: development evidence with authored firmware; GS-01, GS-02 and HOST-02 remain pending'
