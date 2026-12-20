#!/bin/sh
# Re-derives the pinned VICE 3.9 $01 decode table and emits
# tests/fixtures/cartridge_decode.h. With --check it compares a fresh capture
# against the committed header. Only open-roms assets are staged; the receipts
# print counts, repo-relative names and digests, never an owner path or a retail
# filename.
set -eu
LC_ALL=C
export LC_ALL

USAGE='usage: tools/capture-cartridge-decode.sh [--check]'
if [ "$#" -gt 1 ]; then
  printf '%s\n' "$USAGE" >&2
  exit 2
fi
MODE=${1:-}
case "$MODE" in
  ''|--check) ;;
  *) printf '%s\n' "$USAGE" >&2; exit 2 ;;
esac

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
PROJECT_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridge_decode.h"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-decode.XXXXXX")
WORK="$TASK_ROOT/work"
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'capture-cartridge-decode: failed to remove task root\n' >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'capture-cartridge-decode: %s\n' "$*" >&2
  exit 1
}

sha256_file() {
  if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$1" | awk '{ print $1 }'
  elif command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | awk '{ print $1 }'
  else
    fail 'neither shasum nor sha256sum is available'
  fi
}

command -v docker >/dev/null 2>&1 ||
  fail 'docker is required for the pinned VICE 3.9 capture'
docker image inspect "$VICE_IMAGE" >/dev/null 2>&1 ||
  fail "the pinned image $VICE_IMAGE is not present"

ROM_DIR="$WORK/home/.local/share/vice/C64"
mkdir -p "$ROM_DIR"

# Use the caller's open-roms directory, or stage the pinned rights-cleared
# assets with the existing fetch script.
if [ -n "${A64_OPEN_ROMS_DIR:-}" ] && [ -d "${A64_OPEN_ROMS_DIR:-}" ]; then
  SOURCE_ROMS=$A64_OPEN_ROMS_DIR
else
  SOURCE_ROMS="$TASK_ROOT/open-roms"
  "$PROJECT_ROOT/tools/check-open-inputs.sh" --stage "$SOURCE_ROMS" >&2
fi
for role in basic_generic.rom kernal_generic.rom chargen_openroms.rom; do
  [ -f "$SOURCE_ROMS/$role" ] || fail "the open-roms role $role is missing"
done
cp "$SOURCE_ROMS/basic_generic.rom" "$ROM_DIR/basic-901226-01.bin"
cp "$SOURCE_ROMS/kernal_generic.rom" "$ROM_DIR/kernal-390852-01.bin"
cp "$SOURCE_ROMS/chargen_openroms.rom" "$ROM_DIR/chargen-901225-01.bin"
chmod -R a+rwX "$WORK/home"

# The authored probe: cold/warm vectors at $8009 and CBM80 at $8004, a
# ROML->RAM copy loop at $8009, then the sweep routine at $8100. The sweep
# sets the CPU-port DDR, writes the RAM sentinels, records $8000/$A000 for
# $01 = 0..7 at $C100-$C10F, writes the $5A/$A5 sentinels at $C110/$C111 and
# jumps to $C080, where the monitor breakpoint saves the table.
PROBE8="$WORK/probe8.bin"
PROBE16="$WORK/probe16.bin"
dd if=/dev/zero of="$PROBE8" bs=8192 count=1 2>/dev/null
printf '\011\200\011\200\303\302\315\070\060' |
  dd of="$PROBE8" bs=1 seek=0 conv=notrunc 2>/dev/null
printf '\242\000\275\000\201\235\000\300\350\340\204\320\365\114\000\300' |
  dd of="$PROBE8" bs=1 seek=9 conv=notrunc 2>/dev/null
{
  printf '\251\057\205\000\251\054\205\001\251\252\215\000\200\251\273\215\000\240'
  printf '\206\001\212\012\250\255\000\200\231\000\301\255\000\240\231\001\301\350\340\010\320\352'
  printf '\251\132\215\020\301\251\245\215\021\301'
  dd if=/dev/zero bs=1 count=78 2>/dev/null | tr '\000' '\352'
  printf '\114\200\300\352'
} | dd of="$PROBE8" bs=1 seek=256 conv=notrunc 2>/dev/null
dd if=/dev/zero of="$PROBE16" bs=16384 count=1 2>/dev/null
dd if="$PROBE8" of="$PROBE16" bs=8192 count=1 conv=notrunc 2>/dev/null
printf '\302' | dd of="$PROBE16" bs=1 seek=8192 conv=notrunc 2>/dev/null

cat >"$WORK/mon.txt" <<'EOF'
break $C080
g
bsave "/work/table.bin" 0 C100 C11F
quit
EOF

# capture CART PROBE OUT LABEL: run one VICE at a time and retry once on a
# timeout or an OpenGL hang.
capture() {
  cart=$1
  probe=$2
  out=$3
  label=$4
  attempt=1
  while [ "$attempt" -le 2 ]; do
    rm -f "$WORK/table.bin"
    if docker run --rm --platform linux/amd64 \
      --user "$(id -u):$(id -g)" -e HOME=/work/home \
      -v "$WORK:/work" "$VICE_IMAGE" sh -c \
      "timeout -k 5s 120s xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent -model c64gs -sounddev dummy $cart /work/$probe -moncommands /work/mon.txt" \
      >"$TASK_ROOT/$label.log" 2>&1; then
      if [ -f "$WORK/table.bin" ]; then
        cp "$WORK/table.bin" "$out"
        return 0
      fi
    fi
    printf 'capture-cartridge-decode: %s attempt %s produced no table; retrying\n' \
      "$label" "$attempt" >&2
    attempt=$((attempt + 1))
  done
  cat "$TASK_ROOT/$label.log" >&2 2>/dev/null || :
  return 1
}

# validate_table RAW LABEL: the saved 32 bytes carry the $5A/$A5 sentinels.
validate_table() {
  raw=$1
  label=$2
  bytes=$(wc -c < "$raw" | tr -d '[:space:]')
  [ "$bytes" = 32 ] || fail "$label captured $bytes bytes; expected 32"
  sentinels=$(dd if="$raw" bs=1 skip=16 count=2 2>/dev/null |
    od -An -v -tx1 | tr -d '[:space:]')
  [ "$sentinels" = '5aa5' ] ||
    fail "$label is missing the \$5A/\$A5 sentinels"
}

RAW8="$TASK_ROOT/table-8k.bin"
RAW16="$TASK_ROOT/table-16k.bin"
capture -cart8 probe8.bin "$RAW8" 8k || fail 'the 8 KiB capture failed'
validate_table "$RAW8" '8 KiB'
capture -cart16 probe16.bin "$RAW16" 16k || fail 'the 16 KiB capture failed'
validate_table "$RAW16" '16 KiB'

T8="$TASK_ROOT/table8.bytes"
T16="$TASK_ROOT/table16.bytes"
dd if="$RAW8" of="$T8" bs=1 count=16 2>/dev/null
dd if="$RAW16" of="$T16" bs=1 count=16 2>/dev/null

emit_table() {
  name=$1
  file=$2
  printf 'static const uint8_t %s[16] = {\n' "$name"
  od -An -v -tx1 "$file" | tr 'a-f' 'A-F' |
    awk 'BEGIN { printf "    " } {
      for (i = 1; i <= NF; i++) {
        printf "0x%s", $i
        n++
        if (n % 8 == 0) { printf ",\n"; if (i < NF) printf "    " }
        else printf ", "
      }
    }'
  printf '};\n'
}

emit_header() {
  cat <<'HEADER'
#ifndef ADMIRAL64_CARTRIDGE_DECODE_H
#define ADMIRAL64_CARTRIDGE_DECODE_H

#include <stdint.h>

/*
 * 16-byte $01 memory-configuration decode tables captured from pinned VICE 3.9.
 * Row `port` is `$01` = 0..7; within a row the first byte is the read at
 * $8000 and the second byte is the read at $A000. AA and BB are the probe's
 * RAM sentinels, 09 is ROML[0], C2 is ROMH[0] and 94 is BASIC[0].
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-18 with raw
 * -cart8 / -cart16 probe images (never -cartcrt) under
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cart8|-cart16 probe.bin -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`, image ID
 * `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
 * Provenance, the probe bytes and the digests are in
 * tests/fixtures/NOTICE-CARTRIDGE-DECODE.md. The table is re-derivable:
 * tools/capture-cartridge-decode.sh emits this header and `--check` compares a
 * fresh capture against it.
 *
 * A build without this captured table must fail closed: tests/native_cartridge.c
 * emits a named compile-time error when the fixture is absent.
 */
#define A64_CARTRIDGE_DECODE_PRESENT 1

HEADER
  emit_table a64_cartridge_decode_8k "$T8"
  printf '\n'
  emit_table a64_cartridge_decode_16k "$T16"
  printf '\n#endif\n'
}

TABLES="$TASK_ROOT/tables.bin"
cat "$T8" "$T16" >"$TABLES"
TABLE_SHA=$(sha256_file "$TABLES")
[ "${#TABLE_SHA}" -eq 64 ] || fail 'the table digest is not 64 hex characters'
case "$TABLE_SHA" in
  *[!0-9a-f]*) fail 'the table digest is not lowercase hex' ;;
esac
printf 'capture-cartridge-decode: probe8_bytes=8192 probe8_sha256=%s\n' \
  "$(sha256_file "$PROBE8")" >&2
printf 'capture-cartridge-decode: probe16_bytes=16384 probe16_sha256=%s\n' \
  "$(sha256_file "$PROBE16")" >&2
printf 'capture-cartridge-decode: table8k=%s\n' \
  "$(od -An -v -tx1 "$T8" | tr -d '[:space:]')" >&2
printf 'capture-cartridge-decode: table16k=%s\n' \
  "$(od -An -v -tx1 "$T16" | tr -d '[:space:]')" >&2

if [ "$MODE" = '--check' ]; then
  FRESH="$TASK_ROOT/cartridge_decode.h"
  emit_header >"$FRESH"
  if ! cmp -s "$FRESH" "$COMMITTED"; then
    # Relative labels only: the diff is a diagnostic, and a maintainer's
    # absolute checkout path must not reach a log.
    diff -u --label tests/fixtures/cartridge_decode.h \
      --label 'fresh capture' "$COMMITTED" "$FRESH" >&2 || :
    fail 'the fresh capture differs from tests/fixtures/cartridge_decode.h'
  fi
  printf 'cartridge_decode=pass\n'
  printf 'table_sha256=%s\n' "$TABLE_SHA"
else
  emit_header
fi
