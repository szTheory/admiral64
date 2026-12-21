#!/bin/sh
# Re-derives the pinned VICE 3.9 C64 Game System System 3 (hardware type 15)
# $DE00 bank decode table and emits tests/fixtures/cartridge_decode_gs3.h.
# With --check it compares a fresh capture against the committed header. Only
# open-roms assets are staged; the receipts print counts, repo-relative names
# and digests, never an owner path or a retail filename.
set -eu
LC_ALL=C
export LC_ALL

USAGE='usage: tools/capture-cartridge-decode-gs3.sh [--check]'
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
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridge_decode_gs3.h"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-decode-gs3.XXXXXX")
WORK="$TASK_ROOT/work"
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'capture-cartridge-decode-gs3: failed to remove task root\n' >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'capture-cartridge-decode-gs3: %s\n' "$*" >&2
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

# The authored probe: a 525376-byte hardware type 15 CRT carrying sixty-four
# 8208-byte CHIP packets at $8000 declaring banks 0..63. Bank 0's payload
# carries the cold/warm vectors at $8000-$8003 pointing to $8009, CBM80 at
# $8004 and a ROML->RAM copy loop at $8009 that copies the 235-byte routine
# from $8100 to $C000. The routine runs from RAM because a bank switch changes
# the bytes at the fetch address. Banks 1..63 carry 0x40 + bank at offset 0, so
# bank 63 reads 0x7F and bank 0 reads 0x09 (its vector low byte).
#
# The routine sets the CPU-port DDR ($00=$2F) and $01=$37 so I/O is visible
# before every latch write, paints $AA into $D020/$D400, then records nine rows
# of $8000, $A000, $D020 and $DE00 into $C100 + row*4 + column. The $DE00 read
# column is not read on rows 0-7: a GS3 I/O read resets the bank to 0, so a
# per-row read would destroy the row-6 "no latch, bank stays 63" witness. The
# column is normalized at emit and never asserted. The rows are: no trigger;
# write $DE00 (bank 0); write $DE3F (bank 63); write $DE01 with value $FF
# (bank 1, value ignored); write $DE40 (alias bank 0); write $DE7F (alias bank
# 63); write $DF00 (outside the device, no latch, bank stays 63); write $DE3F
# (bank 63); write $DE3F then read $DE00 (reset to bank 0). The routine writes
# the $5A/$A5 sentinels at $C124/$C125 and jumps to $C0F0, where the monitor
# breakpoint saves 38 bytes.
BANK0="$WORK/bank0.bin"

dd if=/dev/zero of="$BANK0" bs=8192 count=1 2>/dev/null
printf '\011\200\011\200\303\302\315\070\060' |
  dd of="$BANK0" bs=1 seek=0 conv=notrunc 2>/dev/null
# Copy loop: LDX #$00; LDA $8100,X; STA $C000,X; INX; CPX #$EB; BNE; JMP $C000
printf '\242\000\275\000\201\235\000\300\350\340\353\320\365\114\000\300' |
  dd of="$BANK0" bs=1 seek=9 conv=notrunc 2>/dev/null
{
  # SEI; LDA #$2F; STA $00; LDA #$37; STA $01; LDA #$AA; STA $D020; STA $D400
  printf '\170\251\057\205\000\251\067\205\001\251\252\215\040\320\215\000\324'
  # Row 0 (no trigger): read $8000/$A000/$D020 into $C100-$C102
  printf '\255\000\200\215\000\301\255\000\240\215\001\301\255\040\320\215\002\301'
  # Row 1: $DE00 (bank 0); read into $C104-$C106
  printf '\251\000\215\000\336'
  printf '\255\000\200\215\004\301\255\000\240\215\005\301\255\040\320\215\006\301'
  # Row 2: $DE3F (bank 63); read into $C108-$C10A
  printf '\251\077\215\077\336'
  printf '\255\000\200\215\010\301\255\000\240\215\011\301\255\040\320\215\012\301'
  # Row 3: $DE01 value $FF (bank 1, value ignored); read into $C10C-$C10E
  printf '\251\377\215\001\336'
  printf '\255\000\200\215\014\301\255\000\240\215\015\301\255\040\320\215\016\301'
  # Row 4: $DE40 (alias bank 0); read into $C110-$C112
  printf '\251\000\215\100\336'
  printf '\255\000\200\215\020\301\255\000\240\215\021\301\255\040\320\215\022\301'
  # Row 5: $DE7F (alias bank 63); read into $C114-$C116
  printf '\251\000\215\177\336'
  printf '\255\000\200\215\024\301\255\000\240\215\025\301\255\040\320\215\026\301'
  # Row 6: $DF00 (outside the device, no latch); read into $C118-$C11A
  printf '\251\000\215\000\337'
  printf '\255\000\200\215\030\301\255\000\240\215\031\301\255\040\320\215\032\301'
  # Row 7: $DE3F (bank 63); read into $C11C-$C11E
  printf '\251\077\215\077\336'
  printf '\255\000\200\215\034\301\255\000\240\215\035\301\255\040\320\215\036\301'
  # Row 8: $DE3F (bank 63), then read $DE00 (reset to bank 0); read into
  # $C120-$C122
  printf '\251\077\215\077\336'
  printf '\255\000\336'
  printf '\255\000\200\215\040\301\255\000\240\215\041\301\255\040\320\215\042\301'
  # $5A/$A5 sentinels at $C124/$C125, then JMP $C0F0
  printf '\251\132\215\044\301\251\245\215\045\301\114\360\300'
} | dd of="$BANK0" bs=1 seek=256 conv=notrunc 2>/dev/null

PROBE="$WORK/probe.crt"
: >"$PROBE"
{
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\017\000\001\000\000\000\000\000\000ADMIRAL64'
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
  bank=0
  while [ "$bank" -lt 64 ]; do
    printf '%b' "CHIP\\000\\000\\040\\020\\000\\000\\000\\$(printf '%03o' "$bank")\\200\\000\\040\\000"
    if [ "$bank" -eq 0 ]; then
      cat "$BANK0"
    else
      dd if=/dev/zero bs=8192 count=1 2>/dev/null |
        { printf '%b' "\\$(printf '%03o' $((0x40 + bank)))"; dd bs=1 skip=1 2>/dev/null; }
    fi
    bank=$((bank + 1))
  done
} >>"$PROBE"

PROBE_BYTES=$(wc -c <"$PROBE" | tr -d '[:space:]')
[ "$PROBE_BYTES" = 525376 ] ||
  fail "the probe is $PROBE_BYTES bytes; expected 525376"

cat >"$WORK/mon.txt" <<'EOF'
break $C0F0
g
bsave "/work/table.bin" 0 C100 C125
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
    printf 'capture-cartridge-decode-gs3: %s attempt %s produced no table; retrying\n' \
      "$label" "$attempt" >&2
    attempt=$((attempt + 1))
  done
  cat "$TASK_ROOT/$label.log" >&2 2>/dev/null || :
  return 1
}

# validate_table RAW LABEL: the saved 38 bytes carry the 36-byte table plus the
# $5A/$A5 sentinels at offset 36.
validate_table() {
  raw=$1
  label=$2
  bytes=$(wc -c <"$raw" | tr -d '[:space:]')
  [ "$bytes" = 38 ] || fail "$label captured $bytes bytes; expected 38"
  sentinels=$(dd if="$raw" bs=1 skip=36 count=2 2>/dev/null |
    od -An -v -tx1 | tr -d '[:space:]')
  [ "$sentinels" = '5aa5' ] ||
    fail "$label is missing the \$5A/\$A5 sentinels"
}

# assert_facts TABLE LABEL: the captured table must show the classification the
# owner decision makes decisive. A wrong decode fails the capture here rather
# than being committed as a false witness. Row `row` is the write sequence
# described above; the columns are $8000, $A000, $D020 and $DE00. The $DE00
# column is recorded but never asserted: VICE returns 0 on a read while the
# machine returns open bus, so the witness is the post-read bank.
assert_facts() {
  table=$1
  label=$2
  od -An -v -tu1 "$table" | awk '
    { for (i = 1; i <= NF; i++) b[n++] = $i }
    END {
      if (n != 36) {
        printf "the captured table is %d bytes; expected 36\n", n > "/dev/stderr"
        exit 1
      }
      ok = 1
      want[0] = 9
      want[1] = 9
      want[2] = 127
      want[3] = 65
      want[4] = 9
      want[5] = 127
      want[6] = 127
      want[7] = 127
      want[8] = 9
      for (row = 0; row < 9; row++) {
        base = row * 4
        if (b[base] != want[row]) {
          printf "row %d: $8000 is 0x%02x; expected bank marker 0x%02x\n", row, b[base], want[row] > "/dev/stderr"
          ok = 0
        }
        if (b[base + 1] != 148) {
          printf "row %d: $A000 is 0x%02x; expected BASIC[0] 0x94\n", row, b[base + 1] > "/dev/stderr"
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
      }
      if (want[8] != 9) {
        printf "the read-reset row does not show bank 0\n" > "/dev/stderr"
        ok = 0
      }
      exit(ok ? 0 : 1)
    }
  ' || fail "$label violates a captured GS3 decode fact"
}

RAW="$TASK_ROOT/table-gs3.bin"
capture "$RAW" gs3 || fail 'the GS3 capture failed'
validate_table "$RAW" 'GS3'

TABLE="$TASK_ROOT/table.bytes"
dd if="$RAW" of="$TABLE" bs=1 count=36 2>/dev/null
assert_facts "$TABLE" 'GS3'

# The $DE00 column is not evidence: VICE's gs_io1_read returns 0 while the
# machine's I/O open bus is $FF, and a read resets the bank. Zero the column —
# at offsets 3, 7, 11, 15, 19, 23, 27, 31 and 35 — so the committed table stays
# deterministic; assert_facts never reads it, and the header comment states the
# column carries no measurement.
normalise_de00_column() {
  file=$1
  for offset in 3 7 11 15 19 23 27 31 35; do
    printf '\000' |
      dd of="$file" bs=1 seek="$offset" count=1 conv=notrunc 2>/dev/null ||
      fail 'could not normalise the DE00 column'
  done
}
normalise_de00_column "$TABLE"

TABLE_SHA=$(sha256_file "$TABLE")
[ "${#TABLE_SHA}" -eq 64 ] || fail 'the table digest is not 64 hex characters'
case "$TABLE_SHA" in
  *[!0-9a-f]*) fail 'the table digest is not lowercase hex' ;;
esac

emit_table() {
  file=$1
  printf 'static const uint8_t a64_cartridge_decode_gs3[36] = {\n'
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
#ifndef ADMIRAL64_CARTRIDGE_DECODE_GS3_H
#define ADMIRAL64_CARTRIDGE_DECODE_GS3_H

#include <stdint.h>

/*
 * 36-byte C64 Game System System 3 (hardware type 15) bank-select decode
 * table, captured from pinned VICE 3.9. The nine rows are: no trigger; $DE00
 * (bank 0); $DE3F (bank 63); $DE01 value $FF (bank 1, value ignored); $DE40
 * (alias bank 0); $DE7F (alias bank 63); $DF00 (outside the device, no latch,
 * bank stays 63); $DE3F (bank 63); $DE3F then a $DE00 read (reset to bank 0).
 * The four columns, in order, are the reads at $8000, $A000, $D020 and $DE00.
 *
 * Witnesses: the $8000 column is 09, 09, 7F, 41, 09, 7F, 7F, 7F, 09, the first
 * byte of bank 0, bank 0, bank 63, bank 1, bank 0, bank 63, bank 63, bank 63
 * and bank 0 after the read reset. A write selects by address, not value: $DE01
 * with value $FF selects bank 1, and the $DE40/$DE7F aliases mask to banks 0
 * and 63. The $DF00 row proves an address outside the device does not latch,
 * leaving bank 63 selected. The final row proves a $DE00 read resets to bank 0
 * (VICE 3.9.0 behavior; VICE main 3.10-dev latches the address instead and is
 * not the pin). Every row's $A000 column is 94 (BASIC[0]): GS3 is ROML-only, so
 * $A000-$BFFF is never a cartridge bank. Every row's $D020 column carries the
 * written border value's low nibble (the probe wrote $AA). The $DE00 column is
 * recorded but never asserted: VICE returns 0 on a read while the machine's I/O
 * open bus is $FF, so the witness is the post-read bank, not the byte.
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-21 with a
 * 525376-byte hardware type 15 -cartcrt probe: sixty-four 8208-byte CHIP
 * packets at $8000 declaring banks 0..63. Bank 0 carries CBM80, a cold vector
 * to $8009 and a copy loop; the probe routine runs from RAM at $C000 because a
 * bank switch changes the bytes at the fetch address. The table is at $C100
 * with $5A/$A5 sentinels at $C124/$C125. Command shape:
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cartcrt probe.crt -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`, image ID
 * `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
 * Provenance, the probe layout and the digests are in
 * tests/fixtures/NOTICE-CARTRIDGE-DECODE-GS3.md. The table is re-derivable:
 * tools/capture-cartridge-decode-gs3.sh emits this header and `--check`
 * compares a fresh capture against it.
 */
#define A64_CARTRIDGE_DECODE_GS3_PRESENT 1

HEADER
  emit_table "$TABLE"
  printf '\n#endif\n'
}

printf 'capture-cartridge-decode-gs3: probe_bytes=%s probe_sha256=%s\n' \
  "$PROBE_BYTES" "$(sha256_file "$PROBE")" >&2
printf 'capture-cartridge-decode-gs3: table=%s\n' \
  "$(od -An -v -tx1 "$TABLE" | tr -d '[:space:]')" >&2

if [ "$MODE" = '--check' ]; then
  FRESH="$TASK_ROOT/cartridge_decode_gs3.h"
  emit_header >"$FRESH"
  if ! cmp -s "$FRESH" "$COMMITTED"; then
    # Relative labels only: the diff is a diagnostic, and a maintainer's
    # absolute checkout path must not reach a log.
    diff -u --label tests/fixtures/cartridge_decode_gs3.h \
      --label 'fresh capture' "$COMMITTED" "$FRESH" >&2 || :
    fail 'the fresh capture differs from tests/fixtures/cartridge_decode_gs3.h'
  fi
  printf 'cartridge_decode_gs3=pass\n'
  printf 'table_sha256=%s\n' "$TABLE_SHA"
else
  emit_header
fi
