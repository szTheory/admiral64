#!/bin/sh
# Re-derives the pinned VICE 3.9 Zaxxon (hardware type 18) ROMH select decode
# table and emits tests/fixtures/cartridge_decode_zaxxon.h. With --check it
# compares a fresh capture against the committed header. Only open-roms assets
# are staged; the receipts print counts, repo-relative names and digests, never
# an owner path or a retail filename.
set -eu
LC_ALL=C
export LC_ALL

USAGE='usage: tools/capture-cartridge-decode-zaxxon.sh [--check]'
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
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridge_decode_zaxxon.h"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-decode-zaxxon.XXXXXX")
WORK="$TASK_ROOT/work"
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'capture-cartridge-decode-zaxxon: failed to remove task root\n' >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'capture-cartridge-decode-zaxxon: %s\n' "$*" >&2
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

# The authored probe: a 20592-byte hardware type 18 CRT carrying one 4112-byte
# CHIP packet at $8000 (bank 0, image 4096) followed by two 8208-byte CHIP
# packets at $A000 (banks 0 and 1, image 8192). The 4 KiB ROML carries the
# cold/warm vectors at $8000-$8003 pointing to $8009, CBM80 at $8004 and a
# ROML->RAM copy loop at $8009 that copies the authored routine from $8100 to
# $C000; the copy count is the routine length. The routine runs from RAM
# because every opcode fetch from $8000-$8FFF would select ROMH bank 0. ROMH
# bank 0's first byte is 0x50 and bank 1's is 0x51.
#
# The routine sets the CPU-port DDR ($00=$2F) and $01=$37 so I/O is visible,
# paints $AA into $D020/$D400, then records six rows of four bytes at $C100:
# column 0 is the select-read return byte, column 1 is $A000, column 2 is
# $D020, column 3 is $01. The rows are: no trigger (read $A000 after reset,
# select column sentinel 0); read $8000 then $A000 (ROMH bank 0); read $9000
# then $A000 (ROMH bank 1); read $8FFF then $A000 (bank 0); read $9FFF then
# $A000 (bank 1); read $A000 with no $8000-$9FFF read (bank stays 1, select
# column sentinel 0). It writes the $5A/$A5 sentinels at $C118/$C119 and jumps
# to $C0F0, where the monitor breakpoint saves 26 bytes.
ROUTINE="$WORK/routine.bin"
{
  # SEI; LDA #$2F; STA $00; LDA #$37; STA $01; LDA #$AA; STA $D020; STA $D400
  printf '\170\251\057\205\000\251\067\205\001\251\252\215\040\320\215\000\324'
  # Row 0 (no trigger): sentinel column 0, then $A000/$D020/$01
  printf '\251\000\215\000\301'
  printf '\255\000\240\215\001\301'
  printf '\255\040\320\215\002\301'
  printf '\245\001\215\003\301'
  # Row 1: read $8000 (bit 12 clear, ROMH bank 0), then $A000
  printf '\255\000\200\215\004\301'
  printf '\255\000\240\215\005\301'
  printf '\255\040\320\215\006\301'
  printf '\245\001\215\007\301'
  # Row 2: read $9000 (bit 12 set, ROMH bank 1), then $A000
  printf '\255\000\220\215\010\301'
  printf '\255\000\240\215\011\301'
  printf '\255\040\320\215\012\301'
  printf '\245\001\215\013\301'
  # Row 3: read $8FFF (bit 12 clear, bank 0), then $A000
  printf '\255\377\217\215\014\301'
  printf '\255\000\240\215\015\301'
  printf '\255\040\320\215\016\301'
  printf '\245\001\215\017\301'
  # Row 4: read $9FFF (bit 12 set, bank 1), then $A000
  printf '\255\377\237\215\020\301'
  printf '\255\000\240\215\021\301'
  printf '\255\040\320\215\022\301'
  printf '\245\001\215\023\301'
  # Row 5: no select read, bank stays 1; sentinel column 0
  printf '\251\000\215\024\301'
  printf '\255\000\240\215\025\301'
  printf '\255\040\320\215\026\301'
  printf '\245\001\215\027\301'
  # $5A/$A5 sentinels at $C118/$C119, then JMP $C0F0
  printf '\251\132\215\030\301\251\245\215\031\301\114\360\300'
} >"$ROUTINE"

ROUTINE_BYTES=$(wc -c <"$ROUTINE" | tr -d '[:space:]')
[ "$ROUTINE_BYTES" -gt 0 ] && [ "$ROUTINE_BYTES" -lt 256 ] ||
  fail "the routine is $ROUTINE_BYTES bytes; expected 1..255"

ROML="$WORK/roml.bin"
dd if=/dev/zero of="$ROML" bs=4096 count=1 2>/dev/null
printf '\011\200\011\200\303\302\315\070\060' |
  dd of="$ROML" bs=1 seek=0 conv=notrunc 2>/dev/null
# Copy loop: LDX #$00; LDA $8100,X; STA $C000,X; INX; CPX #<routine>; BNE; JMP $C000
printf '%b' "\\242\\000\\275\\000\\201\\235\\000\\300\\350\\340\\$(printf '%03o' "$ROUTINE_BYTES")\\320\\365\\114\\000\\300" |
  dd of="$ROML" bs=1 seek=9 conv=notrunc 2>/dev/null
dd if="$ROUTINE" of="$ROML" bs=1 seek=256 conv=notrunc 2>/dev/null

ROMH0="$WORK/romh0.bin"
ROMH1="$WORK/romh1.bin"
dd if=/dev/zero of="$ROMH0" bs=8192 count=1 2>/dev/null
dd if=/dev/zero of="$ROMH1" bs=8192 count=1 2>/dev/null
printf '\120' | dd of="$ROMH0" bs=1 seek=0 conv=notrunc 2>/dev/null
printf '\121' | dd of="$ROMH1" bs=1 seek=0 conv=notrunc 2>/dev/null

PROBE="$WORK/probe.crt"
: >"$PROBE"
{
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\022\000\000\000\000\000\000\000\000ADMIRAL64'
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
  # 4 KiB ROML at $8000, bank 0.
  printf 'CHIP\000\000\020\020\000\000\000\000\200\000\020\000'
  cat "$ROML"
  # 8 KiB ROMH at $A000, bank 0.
  printf '%b' 'CHIP\000\000\040\020\000\000\000\000\240\000\040\000'
  cat "$ROMH0"
  # 8 KiB ROMH at $A000, bank 1.
  printf '%b' 'CHIP\000\000\040\020\000\000\000\001\240\000\040\000'
  cat "$ROMH1"
} >>"$PROBE"

PROBE_BYTES=$(wc -c <"$PROBE" | tr -d '[:space:]')
[ "$PROBE_BYTES" = 20592 ] ||
  fail "the probe is $PROBE_BYTES bytes; expected 20592"

cat >"$WORK/mon.txt" <<'EOF'
break $C0F0
g
bsave "/work/table.bin" 0 C100 C119
quit
EOF

# capture OUT LABEL: run one VICE at a time and retry once on a timeout or a
# missing table.
capture() {
  out=$1
  label=$2
  attempt=1
  while [ "$attempt" -le 2 ]; do
    rm -f "$WORK/table.bin"
    if docker run --rm --platform linux/amd64 \
      --user "$(id -u):$(id -g)" -e HOME=/work/home \
      -v "$WORK:/work" "$VICE_IMAGE" sh -c \
      "timeout -k 5s 120s xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent -model c64gs -sounddev dummy -cartcrt /work/probe.crt -moncommands /work/mon.txt" \
      >"$TASK_ROOT/$label.log" 2>&1; then
      if [ -f "$WORK/table.bin" ]; then
        cp "$WORK/table.bin" "$out"
        return 0
      fi
    fi
    printf 'capture-cartridge-decode-zaxxon: %s attempt %s produced no table; retrying\n' \
      "$label" "$attempt" >&2
    attempt=$((attempt + 1))
  done
  cat "$TASK_ROOT/$label.log" >&2 2>/dev/null || :
  return 1
}

# validate_table RAW LABEL: the saved 26 bytes carry the 24-byte table plus the
# $5A/$A5 sentinels at offset 24.
validate_table() {
  raw=$1
  label=$2
  bytes=$(wc -c <"$raw" | tr -d '[:space:]')
  [ "$bytes" = 26 ] || fail "$label captured $bytes bytes; expected 26"
  sentinels=$(dd if="$raw" bs=1 skip=24 count=2 2>/dev/null |
    od -An -v -tx1 | tr -d '[:space:]')
  [ "$sentinels" = '5aa5' ] ||
    fail "$label is missing the \$5A/\$A5 sentinels"
}

# assert_facts TABLE LABEL: the captured table must show the classification the
# owner decision makes decisive. A wrong decode fails the capture here rather
# than being committed as a false witness. Row `row` is the select sequence
# described above; the columns are the select-read return, $A000, $D020 and
# $01. The $A000 column proves the ROMH select; the equal row 1/2 and row 3/4
# select bytes prove the 4 KiB mirror. No cell is normalized: Zaxxon has no
# expected VICE/machine disagreement.
assert_facts() {
  table=$1
  label=$2
  od -An -v -tu1 "$table" | awk '
    { for (i = 1; i <= NF; i++) b[n++] = $i }
    END {
      if (n != 24) {
        printf "the captured table is %d bytes; expected 24\n", n > "/dev/stderr"
        exit 1
      }
      ok = 1
      want[0] = 80
      want[1] = 80
      want[2] = 81
      want[3] = 80
      want[4] = 81
      want[5] = 81
      for (row = 0; row < 6; row++) {
        base = row * 4
        if (b[base + 1] != want[row]) {
          printf "row %d: $A000 is 0x%02x; expected ROMH marker 0x%02x\n", row, b[base + 1], want[row] > "/dev/stderr"
          ok = 0
        }
        if (b[base + 2] == 124) {
          printf "row %d: $D020 is the character ROM byte 0x7C\n", row > "/dev/stderr"
          ok = 0
        }
        if (b[base + 2] % 16 != 10) {
          printf "row %d: $D020 low nibble is 0x%x; expected 0xA\n", row, b[base + 2] % 16 > "/dev/stderr"
          ok = 0
        }
        if (b[base + 3] != 55) {
          printf "row %d: $01 is 0x%02x; expected 0x37\n", row, b[base + 3] > "/dev/stderr"
          ok = 0
        }
      }
      if (b[4] != b[8]) {
        printf "row 1/2 select-read bytes differ (0x%02x/0x%02x); the 4 KiB mirror is broken\n", b[4], b[8] > "/dev/stderr"
        ok = 0
      }
      if (b[12] != b[16]) {
        printf "row 3/4 select-read bytes differ (0x%02x/0x%02x); the 4 KiB mirror is broken\n", b[12], b[16] > "/dev/stderr"
        ok = 0
      }
      exit(ok ? 0 : 1)
    }
  ' || fail "$label violates a captured Zaxxon decode fact"
}

RAW="$TASK_ROOT/table-zaxxon.bin"
capture "$RAW" zaxxon || fail 'the Zaxxon capture failed'
validate_table "$RAW" 'Zaxxon'

TABLE="$TASK_ROOT/table.bytes"
dd if="$RAW" of="$TABLE" bs=1 count=24 2>/dev/null
assert_facts "$TABLE" 'Zaxxon'

# Zaxxon has no expected VICE/machine disagreement, so no cell is normalized.

TABLE_SHA=$(sha256_file "$TABLE")
[ "${#TABLE_SHA}" -eq 64 ] || fail 'the table digest is not 64 hex characters'
case "$TABLE_SHA" in
  *[!0-9a-f]*) fail 'the table digest is not lowercase hex' ;;
esac

emit_table() {
  file=$1
  printf 'static const uint8_t a64_cartridge_decode_zaxxon[24] = {\n'
  od -An -v -tu1 "$file" |
    awk '
      { for (i = 1; i <= NF; i++) b[n++] = $i }
      END {
        for (i = 0; i < n; i++) {
          if (i % 8 == 0) printf "    "
          printf "0x%02X", b[i]
          if (i == n - 1) printf "\n"
          else if (i % 8 == 7) printf ",\n"
          else printf ", "
        }
      }
    '
  printf '};\n'
}

emit_header() {
  cat <<'HEADER'
#ifndef ADMIRAL64_CARTRIDGE_DECODE_ZAXXON_H
#define ADMIRAL64_CARTRIDGE_DECODE_ZAXXON_H

#include <stdint.h>

/*
 * 24-byte Zaxxon (hardware type 18) ROMH select decode table, captured from
 * pinned VICE 3.9. The six rows are: no trigger (read $A000 after reset,
 * select column sentinel 0); read $8000 then $A000 (ROMH bank 0); read $9000
 * then $A000 (ROMH bank 1); read $8FFF then $A000 (bank 0); read $9FFF then
 * $A000 (bank 1); read $A000 with no $8000-$9FFF read (bank stays 1, select
 * column sentinel 0). The four columns, in order, are the select-read return
 * byte, the $A000 read, $D020 and $01.
 *
 * Witnesses: the $A000 column is 50, 50, 51, 50, 51, 51, ROMH bank 0, bank 0,
 * bank 1, bank 0, bank 1 and bank 1. The select is by address bit 12: a read
 * of $8000/$8FFF selects bank 0 and a read of $9000/$9FFF selects bank 1. The
 * row 1 select byte equals the row 2 select byte and the row 3 select byte
 * equals the row 4 select byte, proving the 4 KiB ROML is mirrored at
 * $8000-$9FFF. Row 5 proves a read of $A000 alone does not change the selected
 * ROMH bank. Every row's $D020 column carries the written border value's low
 * nibble (the probe wrote $AA), so I/O is visible and CHAREN never selects the
 * character ROM byte $7C. Every row's $01 column is $37. No cell is
 * normalized: Zaxxon has no expected VICE/machine disagreement.
 *
 * The $A000 cold-vector refusal and the 8 KiB-ROML variant refusal are
 * machine/decoder policy witnesses, not VICE capture rows: VICE 3.9.0 accepts
 * both shapes. They stay in the native Zaxxon test and the differential
 * matrix.
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-21 with a
 * 20592-byte hardware type 18 -cartcrt probe: one 4112-byte CHIP packet at
 * $8000 (bank 0, image 4096) and two 8208-byte CHIP packets at $A000 (banks 0
 * and 1, image 8192). The 4 KiB ROML carries CBM80, a cold vector to $8009 and
 * a copy loop; the probe routine runs from RAM at $C000 because every opcode
 * fetch from $8000-$8FFF would select ROMH bank 0. ROMH bank 0's first byte is
 * $50 and bank 1's is $51. The table is at $C100 with $5A/$A5 sentinels at
 * $C118/$C119. Command shape:
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cartcrt probe.crt -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`. Provenance, the probe layout
 * and the digests are in tests/fixtures/NOTICE-CARTRIDGE-DECODE-ZAXXON.md.
 * The table is re-derivable: tools/capture-cartridge-decode-zaxxon.sh emits
 * this header and `--check` compares a fresh capture against it.
 */
#define A64_CARTRIDGE_DECODE_ZAXXON_PRESENT 1

HEADER
  emit_table "$TABLE"
  printf '\n#endif\n'
}

printf 'capture-cartridge-decode-zaxxon: probe_bytes=%s probe_sha256=%s\n' \
  "$PROBE_BYTES" "$(sha256_file "$PROBE")" >&2
printf 'capture-cartridge-decode-zaxxon: table=%s\n' \
  "$(od -An -v -tx1 "$TABLE" | tr -d '[:space:]')" >&2

if [ "$MODE" = '--check' ]; then
  FRESH="$TASK_ROOT/cartridge_decode_zaxxon.h"
  emit_header >"$FRESH"
  if ! cmp -s "$FRESH" "$COMMITTED"; then
    # Relative labels only: the diff is a diagnostic, and a maintainer's
    # absolute checkout path must not reach a log.
    diff -u --label tests/fixtures/cartridge_decode_zaxxon.h \
      --label 'fresh capture' "$COMMITTED" "$FRESH" >&2 || :
    fail 'the fresh capture differs from tests/fixtures/cartridge_decode_zaxxon.h'
  fi
  printf 'cartridge_decode_zaxxon=pass\n'
  printf 'table_sha256=%s\n' "$TABLE_SHA"
else
  emit_header
fi
