#!/bin/sh
# Refuse a release-please workflow that lets the v5 `pr` output reach gh as raw
# JSON, drops the prs_created guard, or invokes the parse helper before the
# helper scripts are checked out. Reads the job and step blocks, so a stray line
# in another job cannot satisfy an assertion.
#
# Usage: tools/check-release-please.sh WORKFLOW
set -eu
LC_ALL=C
export LC_ALL

[ "$#" -eq 1 ] || {
  printf '%s\n' 'Usage: tools/check-release-please.sh WORKFLOW' >&2
  exit 2
}
[ -f "$1" ] || {
  printf 'check-release-please: %s is missing\n' "$1" >&2
  exit 1
}

failed=
report=$(awk '
  function bad(message) {
    print "check-release-please: " message
    failed = 1
  }
  {
    sub(/\r$/, "")
    if ($0 ~ /^[ \t]*#/) next
    if ($0 ~ /^[ \t]*$/) next

    # A gh command in the sync job must never carry the raw pr JSON.
    if (job == "sync" && $0 ~ /gh pr (view|merge)/ &&
        $0 ~ /needs\.release-please\.outputs\.pr/)
      bad("the sync job passes the raw pr output to gh")

    if ($0 ~ /^[^ ]/) {
      in_jobs = ($0 == "jobs:")
      job = ""
      step = ""
      in_run = 0
      in_outputs = 0
      next
    }
    if (!in_jobs) next

    if ($0 ~ /^  [A-Za-z_][A-Za-z0-9_-]*:$/) {
      job = substr($0, 3, length($0) - 3)
      if (job == "release-please") seen_rp = 1
      if (job == "sync") seen_sync = 1
      step = ""
      in_run = 0
      in_outputs = 0
      next
    }

    if ($0 ~ /^    [A-Za-z_][A-Za-z0-9_-]*:/) {
      key = $0
      sub(/^    /, "", key)
      sub(/:.*/, "", key)
      in_run = 0
      in_outputs = 0
      if (job == "release-please" && key == "outputs") in_outputs = 1
      if (job == "sync" && key == "if") {
        sync_if = 1
        if ($0 !~ /prs_created[ ]*==[ ]*.true./)
          bad("the sync job if: does not name prs_created == true")
      }
      next
    }

    if (in_outputs && $0 ~ /^      [A-Za-z_][A-Za-z0-9_-]*:/) {
      key = $0
      sub(/^      /, "", key)
      sub(/:.*/, "", key)
      if (key == "prs_created") rp_prs = 1
      next
    }

    if ($0 ~ /^      - /) {
      step = $0
      sub(/^      - /, "", step)
      step_name = ""
      in_run = 0
      if (step ~ /^name: /) {
        step_name = step
        sub(/^name: /, "", step_name)
      }
      if (step ~ /^uses: / && job == "sync" && $0 ~ /actions\/checkout/) {
        if (checkout_line == 0) checkout_line = NR
      }
      next
    }

    if ($0 ~ /^        [A-Za-z_][A-Za-z0-9_-]*:/) {
      key = $0
      sub(/^        /, "", key)
      sub(/:.*/, "", key)
      if (key == "name") {
        step_name = $0
        sub(/^        name: /, "", step_name)
      }
      if (key == "uses" && job == "sync" && $0 ~ /actions\/checkout/) {
        if (checkout_line == 0) checkout_line = NR
      }
      in_run = (key == "run")
      next
    }

    if (in_run && job == "sync") {
      if (step_name == "Read the release PR branch and version" &&
          $0 ~ /tools\/release-please-pr\.sh/ && helper_line == 0)
        helper_line = NR
      next
    }

    if ($0 ~ /^          [A-Za-z_][A-Za-z0-9_-]*:/) {
      key = $0
      sub(/^          /, "", key)
      sub(/:.*/, "", key)
      if (job == "sync" && step_name == "Read the release PR branch and version" &&
          key == "PR_JSON") {
        read_pr_json = 1
        if ($0 !~ /needs\.release-please\.outputs\.pr/)
          bad("the read step PR_JSON is not the release-please pr output")
      }
      if (job == "sync" && step_name == "" && key == "persist-credentials" &&
          $0 ~ /persist-credentials:[ \t]*false/)
        bad("the sync branch checkout cannot push without persisted credentials")
      if (job == "sync" && key == "PR") {
        if ($0 ~ /needs\.release-please\.outputs\.pr/)
          bad("a PR environment value is the raw pr output")
        if (step_name == "Arm the release PR to merge itself") {
          value = $0
          sub(/^          PR:[ \t]*/, "", value)
          sub(/[ \t]+$/, "", value)
          if (value == "${{ steps.pr.outputs.number }}") arm_pr = 1
        }
      }
      next
    }
  }
  END {
    if (!seen_rp) bad("there is no release-please job")
    else if (!rp_prs) bad("the release-please job outputs no prs_created")
    if (!seen_sync) bad("there is no sync job")
    else {
      if (!sync_if) bad("the sync job has no if: guard")
      if (!read_pr_json) bad("the sync read step does not set PR_JSON from the pr output")
      if (helper_line == 0) bad("the sync job does not invoke tools/release-please-pr.sh")
      if (checkout_line == 0) bad("the sync job has no actions/checkout")
      else if (helper_line != 0 && checkout_line > helper_line)
        bad("the sync job invokes the helper before any actions/checkout")
      if (!arm_pr) bad("the arm step PR is not steps.pr.outputs.number")
    }
    exit(failed ? 1 : 0)
  }
' "$1" 2>&1) || failed=1
[ -z "$report" ] || printf '%s\n' "$report" >&2
[ -z "$failed" ] || exit 1
printf 'check-release-please: ok %s\n' "$1"
