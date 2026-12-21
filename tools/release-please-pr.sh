#!/bin/sh
# Print the release PR number from release-please's `pr` JSON output. The v5
# action serializes the PullRequest object to a JSON string; this helper
# extracts `.number` and refuses anything that is not a plain integer, so the
# raw JSON never reaches a gh command.
#
# Usage: tools/release-please-pr.sh JSON
set -eu
LC_ALL=C
export LC_ALL

[ "$#" -eq 1 ] || {
  printf '%s\n' 'usage: tools/release-please-pr.sh JSON' >&2
  exit 2
}

json=$1
number=$(printf '%s\n' "$json" | jq -r '.number // empty' 2>/dev/null) || number=
case "$number" in
  ''|*[!0-9]*)
    printf '%s\n' 'release-please-pr: no numeric .number in the pr JSON' >&2
    exit 1
    ;;
esac
printf '%s\n' "$number"
