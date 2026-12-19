#!/bin/sh
# From a clean checkout: authored gate, archive, and an install/rollback exercise.
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
VERSION=$("$SCRIPT_DIR/version.sh")
NAME=admiral64-v$VERSION-linux-x86_64
WORK_ROOT=

fail() {
  printf 'prepare-release: %s\n' "$*" >&2
  exit 1
}

cleanup() {
  if [ -n "$WORK_ROOT" ] && [ -s "$WORK_ROOT/container" ]; then
    docker rm -f "$(cat "$WORK_ROOT/container")" >/dev/null 2>&1 || :
  fi
  [ -z "$WORK_ROOT" ] || rm -rf "$WORK_ROOT"
}

if [ "$#" -ne 0 ]; then
  printf '%s\n' 'Usage: tools/prepare-release.sh' >&2
  exit 2
fi
for tool in docker git; do
  command -v "$tool" >/dev/null 2>&1 || fail "$tool is required"
done

require_clean_tree() {
  changes=$(git -C "$PROJECT_ROOT" status --porcelain --untracked-files=normal) ||
    fail 'could not read Git status'
  [ -z "$changes" ] || fail 'commit or stash local changes before preparing a release'
}
require_clean_tree
started_at=$(git -C "$PROJECT_ROOT" rev-parse HEAD)

WORK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-release.XXXXXX")
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 1' HUP TERM
WORK_ROOT=$(CDPATH='' cd -- "$WORK_ROOT" && pwd -P)

# Stream the gate output. A marker file keeps the exit status across the pipe.
{
  "$PROJECT_ROOT/tools/check-beacon.sh" || : > "$WORK_ROOT/gate.failed"
} | tee "$WORK_ROOT/gate.log"
[ ! -e "$WORK_ROOT/gate.failed" ] || fail 'the authored Beacon gate failed'
candidate=$(sed -n 's/^check-beacon: candidate=//p' "$WORK_ROOT/gate.log")
[ -d "$candidate" ] || fail 'the gate printed no candidate directory'
candidate=$(CDPATH='' cd -- "$candidate" && pwd -P)
builder=$(sed -n 's/^check-beacon: builder_image=//p' "$WORK_ROOT/gate.log")
[ -n "$builder" ] || fail 'the gate printed no builder image'

dist="$PROJECT_ROOT/dist"
rm -rf "$dist/deck-replay"
A64_LIBRETRO_IMAGE=$builder "$PROJECT_ROOT/tools/package-release.sh" "$candidate"
first=$(cat "$dist/$NAME.tar.gz.sha256")
A64_LIBRETRO_IMAGE=$builder "$PROJECT_ROOT/tools/package-release.sh" "$candidate"
[ "$(cat "$dist/$NAME.tar.gz.sha256")" = "$first" ] || fail 'archive did not reproduce'

# The container sees committed source only, never the checkout.
mkdir "$WORK_ROOT/source"
git -C "$PROJECT_ROOT" archive "$started_at" > "$WORK_ROOT/source.tar"
tar -xf "$WORK_ROOT/source.tar" -C "$WORK_ROOT/source"
mkdir "$WORK_ROOT/out"

docker run --rm --init --cidfile "$WORK_ROOT/container" --interactive --pull=never \
  --platform linux/amd64 --network none --read-only --tmpfs /tmp:exec,size=768m \
  --user "$(id -u):$(id -g)" --entrypoint sh \
  -v "$WORK_ROOT/source:/src:ro" -v "$dist:/dist:ro" -v "$candidate:/candidate:ro" \
  -v "$WORK_ROOT/out:/out" \
  "$builder" -seu <<'LINUX'
export LC_ALL=C
name=admiral64-v$(/src/tools/version.sh)-linux-x86_64
fail() {
  printf 'prepare-release: %s\n' "$*" >&2
  exit 1
}

cmake -S /src -B /tmp/build -DCMAKE_BUILD_TYPE=Release -DA64_BUILD_LIBRETRO=ON
cmake --build /tmp/build --target libretro_abi_test --parallel 2
abi=/tmp/build/libretro_abi_test
mkdir /tmp/system /tmp/extract
"$abi" emit-cartridge-firmware /tmp/system

(cd /dist && sha256sum -c "$name.tar.gz.sha256")
tar -xzf "/dist/$name.tar.gz" -C /tmp/extract
bundle="/tmp/extract/$name"
(cd "$bundle" && sha256sum -c SHA256SUMS)

# The complete member set of the archive, from the one shared list.
{
  printf '%s\n' "$name/" "$name/candidate/"
  while IFS= read -r member; do
    printf '%s/%s\n' "$name" "$member"
  done < /src/tools/release/members.txt
} | sort > /tmp/expected-members
tar -tzf "/dist/$name.tar.gz" | sort > /tmp/members
diff /tmp/expected-members /tmp/members || fail 'the archive member set differs'
# Every file that ships has a row in the rights review that ships with it.
sed -n "s|^$name/||; /[^/]$/p" /tmp/members | while IFS= read -r member; do
  grep -qF "\`$member\`" "$bundle/RIGHTS.md" || fail "RIGHTS.md omits $member"
done
for file in admiral64_libretro.so relay.prg BUILD.txt LIBRETRO-LICENSE.txt SHA256SUMS \
    CORE-SHA256 beacon.crt BEACON-LICENSE.txt admiral64_libretro.info; do
  cmp "/candidate/$file" "$bundle/candidate/$file" ||
    fail "the bundled $file differs from the candidate"
done

exercise() {
  profile=$1
  core_dir="/tmp/$profile/core dir"
  content_dir="/tmp/$profile/content dir"
  info_dir="/tmp/$profile/core info dir"
  mkdir -p "$core_dir" "$content_dir" "$info_dir"
  if [ "$profile" = previous-present ]; then
    printf 'previous core\n' > "$core_dir/admiral64_libretro.so"
    printf 'previous cartridge\n' > "$content_dir/Beacon.crt"
    printf 'previous info\n' > "$info_dir/admiral64_libretro.info"
  fi
  (cd "/tmp/$profile" && find . -mindepth 1 | sort) > "/tmp/$profile.before"
  "$bundle/install.sh" --core-dir "$core_dir" --content-dir "$content_dir" \
    --core-info-dir "$info_dir"
  cmp "/candidate/admiral64_libretro.info" "$info_dir/admiral64_libretro.info" ||
    fail 'the installed .info differs from the candidate'
  timeout 45s "$abi" cartridge "$core_dir/admiral64_libretro.so" /tmp/system \
    "$content_dir/Beacon.crt"
  "$bundle/rollback.sh" --core-dir "$core_dir" --content-dir "$content_dir" \
    --core-info-dir "$info_dir"
  (cd "/tmp/$profile" && find . -mindepth 1 | sort) > "/tmp/$profile.after"
  diff "/tmp/$profile.before" "/tmp/$profile.after" ||
    fail "rollback left the $profile profile with different entries"
  if [ "$profile" = previous-present ]; then
    printf 'previous core\n' | cmp - "$core_dir/admiral64_libretro.so" ||
      fail 'rollback did not restore the previous core'
    printf 'previous cartridge\n' | cmp - "$content_dir/Beacon.crt" ||
      fail 'rollback did not restore the previous cartridge'
    printf 'previous info\n' | cmp - "$info_dir/admiral64_libretro.info" ||
      fail 'rollback did not restore the previous .info'
  else
    [ ! -e "$info_dir/admiral64_libretro.info" ] ||
      fail 'rollback did not remove the installed .info'
  fi
  printf 'prepare-release: exercise profile=%s result=restored\n' "$profile"
}
exercise previous-present
exercise previous-absent
# The same harness, for tools/deck-replay.sh on the Deck. It does not ship.
cp "$abi" /out/libretro_abi_test
LINUX

require_clean_tree
[ "$(git -C "$PROJECT_ROOT" rev-parse HEAD)" = "$started_at" ] ||
  fail 'HEAD moved while the release was being prepared'
mkdir "$dist/deck-replay"
cp "$WORK_ROOT/out/libretro_abi_test" "$WORK_ROOT/source/tools/deck-replay.sh" "$dist/deck-replay/"
printf 'prepare-release: deck_replay=%s\n' "$dist/deck-replay"
printf 'prepare-release: candidate=%s\n' "$candidate"
printf 'prepare-release: archive=%s\n' "$dist/$NAME.tar.gz"
printf 'prepare-release: archive_sha256=%s\n' "${first%% *}"
printf '%s\n' 'prepare-release: unqualified candidate; stock-firmware and Deck evidence pending; nothing published'
