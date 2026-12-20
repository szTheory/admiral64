#!/bin/sh
# Refuse a receipt that carries an owner path or a line that is not key=value.
#
# Usage: tools/check-receipts-sanitized.sh FILE...
set -eu
LC_ALL=C
export LC_ALL

fail() {
  printf 'check-receipts-sanitized: %s\n' "$*" >&2
  exit 1
}

[ "$#" -ge 1 ] || {
  printf '%s\n' 'Usage: tools/check-receipts-sanitized.sh FILE...' >&2
  exit 2
}

for file in "$@"; do
  [ -f "$file" ] || fail "$file is missing"
  if grep -Ev '^(#.*)?$' "$file" | grep -Evq '^[a-z0-9_]+=[^=]*$'; then
    fail "$file has a line that is not key=value"
  fi
  if grep -Eq '(^|=)(/Users/|/home/|/Volumes/|/private/|[A-Za-z]:[\\/]|~/)' "$file"; then
    fail "$file names an owner path"
  fi
done

printf 'check-receipts-sanitized: ok %s file(s)\n' "$#"
