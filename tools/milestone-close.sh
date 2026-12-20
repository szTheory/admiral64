#!/bin/sh
# Check that a milestone can close: main is clean and at the remote head, its
# ci-required check is green, no release PR is pending, and the expected
# release is published with the exact assets and a matching archive digest.
#
# Usage: tools/milestone-close.sh [TAG]
#   TAG defaults to the newest release. Exit 0 when every row is ok, 1 when a
#   row is off, 2 when no row is off but one could not be read.
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
cd "$PROJECT_ROOT"

n_off=0
n_unknown=0
row() {
  case "$2" in
    off) n_off=$((n_off + 1)) ;;
    unknown) n_unknown=$((n_unknown + 1)) ;;
  esac
  printf '%-11s  %s  %s\n' "$1" "$2" "$3"
}
short() { printf '%s' "$1" | cut -c1-7; }

command -v gh >/dev/null 2>&1 || {
  printf 'milestone-close: gh is required\n' >&2
  exit 2
}
gh auth status >/dev/null 2>&1 || {
  printf 'milestone-close: gh is not authenticated\n' >&2
  exit 2
}

repo=$(gh repo view --json nameWithOwner --jq .nameWithOwner) || repo=unknown
main=$(gh api "repos/$repo/commits/main" --jq .sha) || main=unknown
branch=$(git symbolic-ref --short -q HEAD) || branch=detached
dirty=$(git status --porcelain)
head=$(git rev-parse HEAD)

if [ "$branch" = "main" ] && [ -z "$dirty" ] && [ "$head" = "$main" ]; then
  row tree ok "main clean at $(short "$head")"
else
  row tree off "branch=$branch dirty=$([ -n "$dirty" ] && echo yes || echo no) head=$(short "$head") main=$(short "$main")"
fi

if [ "$main" = unknown ]; then
  row main-ci unknown "remote main unknown"
else
  conclusion=$(gh api "repos/$repo/commits/$main/check-runs?check_name=ci-required" \
    --jq '.check_runs[0].conclusion // empty') || conclusion=unknown
  case "$conclusion" in
    success) row main-ci ok "ci-required success at $(short "$main")" ;;
    failure|cancelled|timed_out) row main-ci off "ci-required $conclusion at $(short "$main")" ;;
    *) row main-ci unknown "ci-required ${conclusion:-missing} at $(short "$main")" ;;
  esac
fi

pending=$(gh pr list --repo "$repo" --state open \
  --search 'head:release-please--branches--main' --json number --jq length) ||
  pending=unknown
case "$pending" in
  0) row release-pr ok "no release PR pending" ;;
  ''|*[!0-9]*) row release-pr unknown "release PR state unreadable" ;;
  *) row release-pr off "$pending release PR(s) pending" ;;
esac

tag=${1:-}
if [ -z "$tag" ]; then
  tag=$(gh release list --repo "$repo" --limit 1 --json tagName --jq '.[0].tagName') ||
    tag=unknown
fi
if [ "$tag" = unknown ] || [ -z "$tag" ]; then
  row release unknown "no release found"
  row assets unknown "no release found"
  [ "$n_off" -eq 0 ] && exit 2
  exit 1
fi

release=$(gh release view "$tag" --repo "$repo" \
  --json isDraft,isPrerelease,tagName,assets) || release=unknown
if [ "$release" = unknown ]; then
  row release unknown "$tag unreadable"
  row assets unknown "$tag unreadable"
  [ "$n_off" -eq 0 ] && exit 2
  exit 1
fi
draft=$(printf '%s\n' "$release" | jq -r '.isDraft')
prerelease=$(printf '%s\n' "$release" | jq -r '.isPrerelease')
if [ "$draft" = false ] && [ "$prerelease" = true ]; then
  row release ok "$tag published as a prerelease"
elif [ "$draft" = false ]; then
  row release off "$tag is not a prerelease"
else
  row release off "$tag is still a draft"
fi

version=${tag#v}
archive="admiral64-v$version-linux-x86_64.tar.gz"
expected=$(printf '%s\n' "$archive" "$archive.sha256" SHA256SUMS stock.txt deck.txt \
  platforms.txt EVIDENCE.md | sort)
names=$(printf '%s\n' "$release" | jq -r '.assets[].name' | sort)
if [ "$names" != "$expected" ]; then
  row assets off "asset set differs from the expected 7"
else
  tmp=$(mktemp -d "${TMPDIR:-/tmp}/a64-close.XXXXXX")
  trap 'rm -rf "$tmp"' EXIT
  if ! gh release download "$tag" --repo "$repo" --pattern '*.sha256' \
    --dir "$tmp" --clobber >/dev/null 2>&1; then
    row assets unknown "could not download the .sha256 asset"
  else
    recorded=$(awk 'NR == 1 { print $1 }' "$tmp/$archive.sha256")
    actual=$(printf '%s\n' "$release" |
      jq -r --arg n "$archive" '.assets[] | select(.name == $n) | .digest' |
      sed 's/^sha256://')
    if [ -n "$recorded" ] && [ "$recorded" = "$actual" ]; then
      row assets ok "7 assets; archive digest matches"
    else
      row assets off "archive digest differs from its .sha256 asset"
    fi
  fi
fi

if [ "$n_off" -gt 0 ]; then
  exit 1
fi
[ "$n_unknown" -eq 0 ] || exit 2
exit 0
