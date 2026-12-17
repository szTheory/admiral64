#!/bin/sh
# Ask GitHub whether macOS, Windows and Linux (ci-required in
# public-history.yml) passed for one revision, and print the receipt that
# tools/check-promotion.sh takes. run_id names the platforms run. Read only: it
# starts no run and publishes nothing. Needs an authenticated gh.
#
# Usage: tools/check-platform-gate.sh REVISION > RECEIPT
#   REVISION is the full 40-character commit ID.
set -eu
export LC_ALL=C

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)

fail() {
  printf 'check-platform-gate: %s\n' "$*" >&2
  exit 1
}

usage() {
  printf '%s\n' 'Usage: tools/check-platform-gate.sh REVISION' >&2
  exit 2
}

[ "$#" -eq 1 ] || usage
revision=$1
case "$revision" in
  ''|*[!0-9a-f]*) usage ;;
esac
[ "${#revision}" -eq 40 ] || usage
command -v gh >/dev/null 2>&1 || fail 'install and authenticate gh'
# gh fills {owner}/{repo} from the checkout it runs in.
cd "$SCRIPT_DIR/.."

# passing_run WORKFLOW_FILE JOB...: set run_id to a run of the workflow for
# the revision, not a pull request run, in which every JOB succeeded; leave it
# empty when there is none.
passing_run() {
  workflow=$1
  shift
  run_id=
  runs=$(gh api --paginate \
    "repos/{owner}/{repo}/actions/workflows/$workflow.yml/runs?head_sha=$revision&per_page=100" \
    --jq '.workflow_runs[] | "\(.id) \(.head_sha) \(.event)"') ||
    fail "could not list the $workflow runs"

  # A pull request run tests a merge with the base branch, not the revision.
  ids=$(printf '%s\n' "$runs" |
    awk -v revision="$revision" '$2 == revision && $3 != "pull_request" { print $1 }')

  for id in $ids; do
    case "$id" in
      *[!0-9]*) fail 'GitHub returned a run ID that is not a number' ;;
    esac
    jobs=$(gh api --paginate \
      "repos/{owner}/{repo}/actions/runs/$id/jobs?per_page=100" \
      --jq '.jobs[] | "\(.name) \(.conclusion)"') ||
      fail "could not list the jobs of run $id"
    passed=1
    for job; do
      conclusion=$(printf '%s\n' "$jobs" | sed -n "s/^$job //p")
      if [ "$conclusion" != success ]; then
        printf 'check-platform-gate: run %s: %s is %s\n' \
          "$id" "$job" "${conclusion:-absent}" >&2
        passed=
      fi
    done
    if [ -n "$passed" ]; then
      run_id=$id
      return 0
    fi
  done
}

passing_run platforms platforms-macos platforms-windows
[ -n "$run_id" ] ||
  fail "no platforms run passed on both macOS and Windows for $revision"
platforms_run_id=$run_id

passing_run public-history ci-required
[ -n "$run_id" ] ||
  fail "no public-history run passed ci-required (Linux) for $revision"

printf '%s\n' 'receipt=platforms' 'result=pass'
printf 'source_revision=%s\n' "$revision"
printf 'run_id=%s\n' "$platforms_run_id"
