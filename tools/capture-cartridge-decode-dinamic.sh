#!/bin/sh
# Re-derives the pinned VICE 3.9 Dinamic (hardware type 17) $DE00-$DE0F read
# latch decode table and emits tests/fixtures/cartridge_decode_dinamic.h. With
# --check it compares a fresh capture against the committed header. Only
# open-roms assets are staged; the receipts print counts, repo-relative names
# and digests, never an owner path or a retail filename.
set -eu
LC_ALL=C
export LC_ALL

USAGE='usage: tools/capture-cartridge-decode-dinamic.sh [--check]'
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
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridge_decode_dinamic.h"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-decode-dinamic.XXXXXX")
WORK="$TASK_ROOT/work"
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'capture-cartridge-decode-dinamic: failed to remove task root\n' >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'capture-cartridge-decode-dinamic: %s\n' "$*" >&2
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

# The authored probe: a 131392-byte hardware type 17 CRT carrying sixteen
# 8208-byte CHIP packets at $8000 declaring banks 0..15. Bank 0's payload
# carries the cold/warm vectors at $8000-$8003 pointing to $8009, CBM80 at
# $8004 and a ROML->RAM copy loop at $8009 that copies the authored routine
# from $8100 to $C000; the copy count is the routine length. The routine runs
# from RAM because a $DE00-$DE0F read changes the bank at the fetch address.
# Banks 1..15 carry 0x40 + bank at offset 0, so bank 15 reads 0x4F and bank 3
# reads 0x43; bank 0's byte at $8000 is 0x09 (its vector low byte).
#
# The routine sets the CPU-port DDR ($00=$2F) and $01=$37 so I/O is visible,
# paints $AA into $D020/$D400, then records eight rows of four bytes at $C100:
# column 0 is the $8000 read, column 1 is $D020, column 2 is the trigger
# read-return byte, column 3 is $01. The rows are: no trigger; read $DE00
# (bank 0); read $DE0F (bank 15); read $DE03 (bank 3); read $DE10 (outside the
# latch range, bank stays 3); read $DF00 (outside the device, bank stays 3);
# write $DE00=15 (a write does not latch, bank stays 3); read $DE0F (bank 15).
# It writes the $5A/$A5 sentinels at $C120/$C121 and jumps to $C0F0, where the
# monitor breakpoint saves 34 bytes.
ROUTINE="$WORK/routine.bin"
{
  # SEI; LDA #$2F; STA $00; LDA #$37; STA $01; LDA #$AA; STA $D020; STA $D400
  printf '\170\251\057\205\000\251\067\205\001\251\252\215\040\320\215\000\324'
  # Row 0 (no trigger): sentinel column 2, then $8000/$D020/$01
  printf '\251\000\215\002\301'
  printf '\255\000\200\215\000\301'
  printf '\255\040\320\215\001\301'
  printf '\245\001\215\003\301'
  # Row 1: read $DE00 (bank 0); column 2 is the read return
  printf '\255\000\336\215\006\301'
  printf '\255\000\200\215\004\301'
  printf '\255\040\320\215\005\301'
  printf '\245\001\215\007\301'
  # Row 2: read $DE0F (bank 15)
  printf '\255\017\336\215\012\301'
  printf '\255\000\200\215\010\301'
  printf '\255\040\320\215\011\301'
  printf '\245\001\215\013\301'
  # Row 3: read $DE03 (bank 3)
  printf '\255\003\336\215\016\301'
  printf '\255\000\200\215\014\301'
  printf '\255\040\320\215\015\301'
  printf '\245\001\215\017\301'
  # Row 4: read $DE10 (outside $DE00-$DE0F, bank stays 3)
  printf '\255\020\336\215\022\301'
  printf '\255\000\200\215\020\301'
  printf '\255\040\320\215\021\301'
  printf '\245\001\215\023\301'
  # Row 5: read $DF00 (outside the device, bank stays 3)
  printf '\255\000\337\215\026\301'
  printf '\255\000\200\215\024\301'
  printf '\255\040\320\215\025\301'
  printf '\245\001\215\027\301'
  # Row 6: write $DE00=15 (a write does not latch); sentinel column 2
  printf '\251\017\215\000\336\251\000\215\032\301'
  printf '\255\000\200\215\030\301'
  printf '\255\040\320\215\031\301'
  printf '\245\001\215\033\301'
  # Row 7: read $DE0F (bank 15)
  printf '\255\017\336\215\036\301'
  printf '\255\000\200\215\034\301'
  printf '\255\040\320\215\035\301'
  printf '\245\001\215\037\301'
  # $5A/$A5 sentinels at $C120/$C121, then JMP $C0F0
  printf '\251\132\215\040\301\251\245\215\041\301\114\360\300'
} >"$ROUTINE"

ROUTINE_BYTES=$(wc -c <"$ROUTINE" | tr -d '[:space:]')
[ "$ROUTINE_BYTES" -gt 0 ] && [ "$ROUTINE_BYTES" -lt 256 ] ||
  fail "the routine is $ROUTINE_BYTES bytes; expected 1..255"

BANK0="$WORK/bank0.bin"
dd if=/dev/zero of="$BANK0" bs=8192 count=1 2>/dev/null
printf '\011\200\011\200\303\302\315\070\060' |
  dd of="$BANK0" bs=1 seek=0 conv=notrunc 2>/dev/null
# Copy loop: LDX #$00; LDA $8100,X; STA $C000,X; INX; CPX #<routine>; BNE; JMP $C000
printf '%b' "\\242\\000\\275\\000\\201\\235\\000\\300\\350\\340\\$(printf '%03o' "$ROUTINE_BYTES")\\320\\365\\114\\000\\300" |
  dd of="$BANK0" bs=1 seek=9 conv=notrunc 2>/dev/null
dd if="$ROUTINE" of="$BANK0" bs=1 seek=256 conv=notrunc 2>/dev/null

PROBE="$WORK/probe.crt"
: >"$PROBE"
{
  printf 'C64 CARTRIDGE   \000\000\000\100\001\000\000\021\000\001\000\000\000\000\000\000ADMIRAL64'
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
bsave "/work/table.bin" 0 C100 C121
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
    printf 'capture-cartridge-decode-dinamic: %s attempt %s produced no table; retrying\n' \
      "$label" "$attempt" >&2
    attempt=$((attempt + 1))
  done
  cat "$TASK_ROOT/$label.log" >&2 2>/dev/null || :
  return 1
}

# validate_table RAW LABEL: the saved 34 bytes carry the 32-byte table plus the
# $5A/$A5 sentinels at offset 32.
validate_table() {
  raw=$1
  label=$2
  bytes=$(wc -c <"$raw" | tr -d '[:space:]')
  [ "$bytes" = 34 ] || fail "$label captured $bytes bytes; expected 34"
  sentinels=$(dd if="$raw" bs=1 skip=32 count=2 2>/dev/null |
    od -An -v -tx1 | tr -d '[:space:]')
  [ "$sentinels" = '5aa5' ] ||
    fail "$label is missing the \$5A/\$A5 sentinels"
}

# assert_facts TABLE LABEL: the captured table must show the classification the
# owner decision makes decisive. A wrong decode fails the capture here rather
# than being committed as a false witness. Row `row` is the trigger sequence
# described above; the columns are $8000, $D020, the trigger read return and
# $01. The trigger read-return column is recorded but never asserted: the latch
# is a read side effect and VICE returns open bus there.
assert_facts() {
  table=$1
  label=$2
  od -An -v -tu1 "$table" | awk '
    { for (i = 1; i <= NF; i++) b[n++] = $i }
    END {
      if (n != 32) {
        printf "the captured table is %d bytes; expected 32\n", n > "/dev/stderr"
        exit 1
      }
      ok = 1
      want[0] = 9
      want[1] = 9
      want[2] = 79
      want[3] = 67
      want[4] = 67
      want[5] = 67
      want[6] = 67
      want[7] = 79
      for (row = 0; row < 8; row++) {
        base = row * 4
        if (b[base] != want[row]) {
          printf "row %d: $8000 is 0x%02x; expected bank marker 0x%02x\n", row, b[base], want[row] > "/dev/stderr"
          ok = 0
        }
        if (b[base + 1] == 124) {
          printf "row %d: $D020 is the character ROM byte 0x7C\n", row > "/dev/stderr"
          ok = 0
        }
        if (b[base + 1] % 16 != 10) {
          printf "row %d: $D020 low nibble is 0x%x; expected 0xA\n", row, b[base + 1] % 16 > "/dev/stderr"
          ok = 0
        }
        if (b[base + 3] != 55) {
          printf "row %d: $01 is 0x%02x; expected 0x37\n", row, b[base + 3] > "/dev/stderr"
          ok = 0
        }
      }
      exit(ok ? 0 : 1)
    }
  ' || fail "$label violates a captured Dinamic decode fact"
}

RAW="$TASK_ROOT/table-dinamic.bin"
capture "$RAW" dinamic || fail 'the Dinamic capture failed'
validate_table "$RAW" 'Dinamic'

TABLE="$TASK_ROOT/table.bytes"
dd if="$RAW" of="$TABLE" bs=1 count=32 2>/dev/null
assert_facts "$TABLE" 'Dinamic'

# The trigger read-return column is not evidence: the latch is a read side
# effect, so VICE returns open bus there and the value is not stable. Zero the
# column — at offsets 2, 6, 10, 14, 18, 22, 26 and 30 — so the committed table
# stays deterministic; assert_facts never reads it, and the header comment
# states the column carries no measurement.
normalise_read_column() {
  file=$1
  for offset in 2 6 10 14 18 22 26 30; do
    printf '\000' |
      dd of="$file" bs=1 seek="$offset" count=1 conv=notrunc 2>/dev/null ||
      fail 'could not normalise the trigger read-return column'
  done
}
normalise_read_column "$TABLE"

TABLE_SHA=$(sha256_file "$TABLE")
[ "${#TABLE_SHA}" -eq 64 ] || fail 'the table digest is not 64 hex characters'
case "$TABLE_SHA" in
  *[!0-9a-f]*) fail 'the table digest is not lowercase hex' ;;
esac

emit_table() {
  file=$1
  printf 'static const uint8_t a64_cartridge_decode_dinamic[32] = {\n'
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
#ifndef ADMIRAL64_CARTRIDGE_DECODE_DINAMIC_H
#define ADMIRAL64_CARTRIDGE_DECODE_DINAMIC_H

#include <stdint.h>

/*
 * 32-byte Dinamic (hardware type 17) $DE00-$DE0F read-latch decode table,
 * captured from pinned VICE 3.9. The eight rows are: no trigger; read $DE00
 * (bank 0); read $DE0F (bank 15); read $DE03 (bank 3); read $DE10 (outside
 * $DE00-$DE0F, no latch, bank stays 3); read $DF00 (outside the device, no
 * latch, bank stays 3); write $DE00=15 (a write does not latch, bank stays 3);
 * read $DE0F (bank 15). The four columns, in order, are the reads at $8000,
 * $D020, the trigger read return and $01.
 *
 * Witnesses: the $8000 column is 09, 09, 4F, 43, 43, 43, 43, 4F, the first
 * byte of bank 0, bank 0, bank 15, bank 3, bank 3, bank 3, bank 3 and bank 15.
 * A read of $DE00-$DE0F selects the address's low nibble, so $DE0F selects
 * bank 15 (0x40 + 15 = 0x4F) and $DE03 selects bank 3 (0x43). The $DE10 and
 * $DF00 rows prove the latch range ends at $DE0F; the write row proves a write
 * does not latch. Every row's $D020 column carries the written border value's
 * low nibble (the probe wrote $AA), so I/O is visible and CHAREN never selects
 * the character ROM byte $7C. Every row's $01 column is $37. The trigger
 * read-return column is recorded but never asserted: the latch is a read side
 * effect, VICE returns open bus there, and the machine returns its own open
 * bus value.
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-21 with a
 * 131392-byte hardware type 17 -cartcrt probe: sixteen 8208-byte CHIP packets
 * at $8000 declaring banks 0..15. Bank 0 carries CBM80, a cold vector to $8009
 * and a copy loop; the probe routine runs from RAM at $C000 because a latch
 * read changes the bank at the fetch address. The table is at $C100 with
 * $5A/$A5 sentinels at $C120/$C121. Command shape:
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cartcrt probe.crt -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`. Provenance, the probe layout
 * and the digests are in tests/fixtures/NOTICE-CARTRIDGE-DECODE-DINAMIC.md.
 * The table is re-derivable: tools/capture-cartridge-decode-dinamic.sh emits
 * this header and `--check` compares a fresh capture against it.
 */
#define A64_CARTRIDGE_DECODE_DINAMIC_PRESENT 1

HEADER
  emit_table "$TABLE"
  printf '\n#endif\n'
}

printf 'capture-cartridge-decode-dinamic: probe_bytes=%s probe_sha256=%s\n' \
  "$PROBE_BYTES" "$(sha256_file "$PROBE")" >&2
printf 'capture-cartridge-decode-dinamic: table=%s\n' \
  "$(od -An -v -tx1 "$TABLE" | tr -d '[:space:]')" >&2

if [ "$MODE" = '--check' ]; then
  FRESH="$TASK_ROOT/cartridge_decode_dinamic.h"
  emit_header >"$FRESH"
  if ! cmp -s "$FRESH" "$COMMITTED"; then
    # Relative labels only: the diff is a diagnostic, and a maintainer's
    # absolute checkout path must not reach a log.
    diff -u --label tests/fixtures/cartridge_decode_dinamic.h \
      --label 'fresh capture' "$COMMITTED" "$FRESH" >&2 || :
    fail 'the fresh capture differs from tests/fixtures/cartridge_decode_dinamic.h'
  fi
  printf 'cartridge_decode_dinamic=pass\n'
  printf 'table_sha256=%s\n' "$TABLE_SHA"
else
  emit_header
fi
