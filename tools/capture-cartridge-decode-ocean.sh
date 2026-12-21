#!/bin/sh
# Re-derives the pinned VICE 3.9 Ocean type 1 (hardware type 5) $DE00 bank
# decode table and emits tests/fixtures/cartridge_decode_ocean.h. With
# --check it compares a fresh capture against the committed header. Only
# open-roms assets are staged; the receipts print counts, repo-relative names
# and digests, never an owner path or a retail filename.
set -eu
LC_ALL=C
export LC_ALL

USAGE='usage: tools/capture-cartridge-decode-ocean.sh [--check]'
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
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridge_decode_ocean.h"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-decode-ocean.XXXXXX")
WORK="$TASK_ROOT/work"
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'capture-cartridge-decode-ocean: failed to remove task root\n' >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'capture-cartridge-decode-ocean: %s\n' "$*" >&2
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

# The authored probe: a 131392-byte hardware type 5 CRT carrying sixteen
# 8208-byte CHIP packets at $8000 declaring banks 0..15. Bank 0's payload
# carries the cold/warm vectors at $8000-$8003 pointing to $8009, CBM80 at
# $8004 and a ROML->RAM copy loop at $8009 that copies the 199-byte routine
# from $8100 to $C000. The routine runs from RAM because a bank switch changes
# the bytes at the fetch address. Banks 1..15 carry 0x40 + bank at offset 0, so
# bank 15 reads 0x4F and bank 0 reads 0x09 (its vector low byte).
#
# The routine sets the CPU-port DDR ($00=$2F) and $01=$37 so I/O is visible
# before every latch write, paints $AA into $D020/$D400, then records six rows
# of $8000, $A000, $D020 and $DE00 into $C100 + row*4 + column. The rows are:
# no trigger; write 0 to $DE00; write 15 to $DE00; write $FF to $DE00 (masks to
# 15); write 0 to $DEFF (range top, bank 0); write 5 to $DF00 (outside
# $DE00-$DEFF, no latch, bank stays 0). It writes the $5A/$A5 sentinels at
# $C118/$C119 and jumps to $C0F0, where the monitor breakpoint saves 26 bytes.
# No 3-bank probe is authored: VICE 3.9.0's io1_mask for three banks is 2 while
# the machine's declared mask is 3, so a 3-bank table is not a shared claim.
BANK0="$WORK/bank0.bin"

dd if=/dev/zero of="$BANK0" bs=8192 count=1 2>/dev/null
printf '\011\200\011\200\303\302\315\070\060' |
  dd of="$BANK0" bs=1 seek=0 conv=notrunc 2>/dev/null
# Copy loop: LDX #$00; LDA $8100,X; STA $C000,X; INX; CPX #$C7; BNE; JMP $C000
printf '\242\000\275\000\201\235\000\300\350\340\307\320\365\114\000\300' |
  dd of="$BANK0" bs=1 seek=9 conv=notrunc 2>/dev/null
{
  # SEI; LDA #$2F; STA $00; LDA #$37; STA $01; LDA #$AA; STA $D020; STA $D400
  printf '\170\251\057\205\000\251\067\205\001\251\252\215\040\320\215\000\324'
  # Row 0 (no trigger): read $8000/$A000/$D020/$DE00 into $C100-$C103
  printf '\255\000\200\215\000\301\255\000\240\215\001\301'
  printf '\255\040\320\215\002\301\255\000\336\215\003\301'
  # Row 1: $DE00=0; read into $C104-$C107
  printf '\251\000\215\000\336'
  printf '\255\000\200\215\004\301\255\000\240\215\005\301'
  printf '\255\040\320\215\006\301\255\000\336\215\007\301'
  # Row 2: $DE00=15; read into $C108-$C10B
  printf '\251\017\215\000\336'
  printf '\255\000\200\215\010\301\255\000\240\215\011\301'
  printf '\255\040\320\215\012\301\255\000\336\215\013\301'
  # Row 3: $DE00=$FF (masks to 15); read into $C10C-$C10F
  printf '\251\377\215\000\336'
  printf '\255\000\200\215\014\301\255\000\240\215\015\301'
  printf '\255\040\320\215\016\301\255\000\336\215\017\301'
  # Row 4: $DEFF=0 (range top, bank 0); read into $C110-$C113
  printf '\251\000\215\377\336'
  printf '\255\000\200\215\020\301\255\000\240\215\021\301'
  printf '\255\040\320\215\022\301\255\000\336\215\023\301'
  # Row 5: $DF00=5 (outside range, no latch); read into $C114-$C117
  printf '\251\005\215\000\337'
  printf '\255\000\200\215\024\301\255\000\240\215\025\301'
  printf '\255\040\320\215\026\301\255\000\336\215\027\301'
  # $5A/$A5 sentinels at $C118/$C119, then JMP $C0F0
  printf '\251\132\215\030\301\251\245\215\031\301\114\360\300'
} | dd of="$BANK0" bs=1 seek=256 conv=notrunc 2>/dev/null

PROBE="$WORK/probe.crt"
: >"$PROBE"
{
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\005\000\000\000\000\000\000\000\000ADMIRAL64'
  printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
  bank=0
  while [ "$bank" -lt 16 ]; do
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
[ "$PROBE_BYTES" = 131392 ] ||
  fail "the probe is $PROBE_BYTES bytes; expected 131392"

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
    printf 'capture-cartridge-decode-ocean: %s attempt %s produced no table; retrying\n' \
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
# than being committed as a false witness. Row `row` is the $DE00 write
# sequence described above; the columns are $8000, $A000, $D020 and $DE00. The
# $DE00 column is recorded but never asserted: the latch is write-only and VICE
# returns open bus there.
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
      want[0] = 9
      want[1] = 9
      want[2] = 79
      want[3] = 79
      want[4] = 9
      want[5] = 9
      for (row = 0; row < 6; row++) {
        base = row * 4
        if (b[base] != want[row]) {
          printf "row %d: $8000 is 0x%02x; expected bank marker 0x%02x\n", row, b[base], want[row] > "/dev/stderr"
          ok = 0
        }
        if (b[base + 1] != want[row]) {
          printf "row %d: $A000 is 0x%02x; expected the mirrored bank marker 0x%02x\n", row, b[base + 1], want[row] > "/dev/stderr"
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
      exit(ok ? 0 : 1)
    }
  ' || fail "$label violates a captured Ocean decode fact"
}

RAW="$TASK_ROOT/table-ocean.bin"
capture "$RAW" ocean || fail 'the Ocean capture failed'
validate_table "$RAW" 'Ocean'

TABLE="$TASK_ROOT/table.bytes"
dd if="$RAW" of="$TABLE" bs=1 count=24 2>/dev/null
assert_facts "$TABLE" 'Ocean'

# The $DE00 column is not evidence: the latch is write-only, so the probe reads
# open bus there and VICE does not return a stable value. Zero the column — at
# offsets 3, 7, 11, 15, 19 and 23 — so the committed table stays deterministic;
# assert_facts never reads it, and the header comment states the column carries
# no measurement.
normalise_de00_column() {
  file=$1
  for offset in 3 7 11 15 19 23; do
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
  printf 'static const uint8_t a64_cartridge_decode_ocean[24] = {\n'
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
#ifndef ADMIRAL64_CARTRIDGE_DECODE_OCEAN_H
#define ADMIRAL64_CARTRIDGE_DECODE_OCEAN_H

#include <stdint.h>

/*
 * 24-byte Ocean type 1 (hardware type 5) bank-select decode table, captured
 * from pinned VICE 3.9. The six rows are: no trigger; $DE00=0; $DE00=15;
 * $DE00=$FF (masks to 15); $DEFF=0 (range top); $DF00=5 (outside $DE00-$DEFF,
 * no latch). The four columns, in order, are the reads at $8000, $A000, $D020
 * and $DE00.
 *
 * Witnesses: the $8000 column is 09, 09, 4F, 4F, 09, 09, the first byte of
 * bank 0, bank 0, bank 15, bank 15, bank 0 and bank 0. A write of 15 selects
 * bank 15 (0x40 + 15 = 0x4F) and a write of $FF masks to 15, so the table
 * proves the value mask and bank selection, not mere presence. Every row's
 * $A000 column equals its $8000 column: Ocean mirrors the selected bank at
 * both $8000 and $A000 in 16K config. Every row's $D020 column carries the
 * written border value's low nibble (the probe wrote $AA), so I/O is visible
 * and CHAREN never selects the character ROM byte $7C. The $DE00 column is
 * recorded but never asserted: the latch is write-only and VICE returns open
 * bus there.
 *
 * The $DEFF row proves the top of the declared $DE00-$DEFF range latches; the
 * $DF00 row proves an address outside that range does not, leaving the bank
 * unchanged. No 3-bank mask probe is part of this table: VICE 3.9.0's io1_mask
 * equals the project's mask only for the power-of-two counts the corpus has,
 * so the machine's 3-bank rule stays a native_mapper unit assertion
 * (MAPPER_BANKED_MASK_3_OPEN_BUS), not a shared VICE claim.
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-21 with a
 * 131392-byte hardware type 5 -cartcrt probe: sixteen 8208-byte CHIP packets at
 * $8000 declaring banks 0..15. Bank 0 carries CBM80, a cold vector to $8009 and
 * a copy loop; the probe routine runs from RAM at $C000 because a bank switch
 * changes the bytes at the fetch address. The table is at $C100 with $5A/$A5
 * sentinels at $C118/$C119. Command shape:
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cartcrt probe.crt -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`, image ID
 * `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
 * Provenance, the probe layout and the digests are in
 * tests/fixtures/NOTICE-CARTRIDGE-DECODE-OCEAN.md. The table is re-derivable:
 * tools/capture-cartridge-decode-ocean.sh emits this header and `--check`
 * compares a fresh capture against it.
 */
#define A64_CARTRIDGE_DECODE_OCEAN_PRESENT 1

HEADER
  emit_table "$TABLE"
  printf '\n#endif\n'
}

printf 'capture-cartridge-decode-ocean: probe_bytes=%s probe_sha256=%s\n' \
  "$PROBE_BYTES" "$(sha256_file "$PROBE")" >&2
printf 'capture-cartridge-decode-ocean: table=%s\n' \
  "$(od -An -v -tx1 "$TABLE" | tr -d '[:space:]')" >&2

if [ "$MODE" = '--check' ]; then
  FRESH="$TASK_ROOT/cartridge_decode_ocean.h"
  emit_header >"$FRESH"
  if ! cmp -s "$FRESH" "$COMMITTED"; then
    # Relative labels only: the diff is a diagnostic, and a maintainer's
    # absolute checkout path must not reach a log.
    diff -u --label tests/fixtures/cartridge_decode_ocean.h \
      --label 'fresh capture' "$COMMITTED" "$FRESH" >&2 || :
    fail 'the fresh capture differs from tests/fixtures/cartridge_decode_ocean.h'
  fi
  printf 'cartridge_decode_ocean=pass\n'
  printf 'table_sha256=%s\n' "$TABLE_SHA"
else
  emit_header
fi
