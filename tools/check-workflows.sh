#!/bin/sh
# Refuse a workflow that breaks the release invariants: an unpinned action, a
# missing job timeout, pull_request_target, a wildcard tag filter, a job-level
# continue-on-error, or a ci-required job without if: always().
#
# Usage: tools/check-workflows.sh [WORKFLOW...]
set -eu
LC_ALL=C
export LC_ALL

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
failed=

bad() {
  printf 'check-workflows: %s\n' "$*" >&2
  failed=1
}

check_uses() {
  file=$1
  grep -nE '^[[:space:]]+-?[[:space:]]*uses:' "$file" 2>/dev/null |
    while IFS= read -r line; do
      ref=${line#*@}
      ref=${ref%%[[:space:]]*}
      case "$ref" in
        *[!0-9a-f]*) printf '%s: action is not SHA-pinned: %s\n' "$file" "$line" >&2; exit 1 ;;
      esac
      [ "${#ref}" -eq 40 ] ||
        { printf '%s: action is not a full SHA: %s\n' "$file" "$line" >&2; exit 1; }
      case "$line" in
        *'# v'*) ;;
        *) printf '%s: pinned action has no version comment: %s\n' "$file" "$line" >&2; exit 1 ;;
      esac
    done || bad "$file has an action-pin problem"
}

check_jobs() {
  file=$1
  awk '
    /^jobs:/ { in_jobs = 1; next }
    /^[^ ]/ { in_jobs = 0 }
    in_jobs && /^  [A-Za-z_][A-Za-z0-9_-]*:$/ {
      if (job != "" && !timeout) {
        printf "job %s has no timeout-minutes\n", job > "/dev/stderr"
        failed = 1
      }
      job = substr($0, 3, length($0) - 3)
      timeout = 0
      next
    }
    in_jobs && /^    timeout-minutes:/ { timeout = 1 }
    END {
      if (job != "" && !timeout) {
        printf "job %s has no timeout-minutes\n", job > "/dev/stderr"
        failed = 1
      }
      exit(failed ? 1 : 0)
    }
  ' "$file" || bad "$file has a job without a timeout"
}

check_gate() {
  file=$1
  grep -q '^  ci-required:$' "$file" || return 0
  awk '
    /^  ci-required:$/ { gate = 1; next }
    gate && /^  [A-Za-z_][A-Za-z0-9_-]*:$/ { exit }
    gate && /^    if: always\(\)/ { ok = 1 }
    END { exit(ok ? 0 : 1) }
  ' "$file" || bad "$file has a ci-required job without if: always()"
}

if [ "$#" -gt 0 ]; then
  workflows=$*
else
  workflows=$(find "$PROJECT_ROOT/.github/workflows" -maxdepth 1 -name '*.yml' | sort)
fi

for file in $workflows; do
  [ -f "$file" ] || { bad "$file is missing"; continue; }
  check_uses "$file"
  check_jobs "$file"
  check_gate "$file"
  if grep -q 'pull_request_target' "$file"; then
    bad "$file uses pull_request_target"
  fi
  if grep -qE 'tags: \[[[:space:]]*"\*"[[:space:]]*\]' "$file"; then
    bad "$file has a wildcard tag filter"
  fi
  if grep -qE '^[[:space:]]+continue-on-error: true' "$file"; then
    bad "$file has a job-level continue-on-error"
  fi
done

[ -z "$failed" ] || exit 1
printf 'check-workflows: ok %s workflow(s)\n' "$(printf '%s\n' $workflows | wc -l | tr -d ' ')"
