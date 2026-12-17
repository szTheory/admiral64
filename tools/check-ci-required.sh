#!/bin/sh
# Refuse a workflow with a job that its ci-required job does not need: branch
# protection and the release gate read only ci-required, so such a job could
# fail unnoticed. Reads the block layout used here (job keys indented two
# spaces, needs inline or as a list) and refuses a job line it cannot read.
#
# Usage: tools/check-ci-required.sh WORKFLOW
set -eu
export LC_ALL=C

[ "$#" -eq 1 ] || {
  printf '%s\n' 'Usage: tools/check-ci-required.sh WORKFLOW' >&2
  exit 2
}

awk '
  function bad(message) {
    print "check-ci-required: " message
    failed = 1
  }
  function need(name) {
    gsub(/[ \t]/, "", name)
    if (name != "") needed[name] = 1
  }
  { sub(/\r$/, ""); sub(/[ \t]+#.*$/, "") }
  /^[ \t]*(#.*)?$/ { next }
  /^[^ ]/ { in_jobs = ($0 == "jobs:"); job = ""; next }
  !in_jobs { next }
  /^  [^ ]/ {
    listing = 0
    if ($0 !~ /^  [A-Za-z_][A-Za-z0-9_-]*:$/) {
      bad("cannot read the job line: " $0)
      next
    }
    job = substr($0, 3, length($0) - 3)
    jobs[++count] = job
    if (job == "ci-required") gate = 1
    next
  }
  job != "ci-required" { next }
  /^    needs:/ {
    value = substr($0, 11)
    gsub(/[][ \t]/, "", value)
    listing = (value == "")
    parts = split(value, names, ",")
    for (i = 1; i <= parts; i++) need(names[i])
    next
  }
  listing && /^ +- / { sub(/^ +- /, ""); need($0); next }
  { listing = 0 }
  END {
    if (!gate) bad("there is no ci-required job")
    else for (i = 1; i <= count; i++)
      if (jobs[i] != "ci-required" && !(jobs[i] in needed))
        bad("job " jobs[i] " is missing from the needs list of ci-required")
    exit failed
  }
' "$1" >&2
