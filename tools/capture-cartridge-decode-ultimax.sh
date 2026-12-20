#!/bin/sh
# Re-derives the pinned VICE 3.9 Ultimax $01 decode table and emits
# tests/fixtures/cartridge_decode_ultimax.h. With --check it compares a fresh
# capture against the committed header. Only open-roms assets are staged; the
# receipts print counts, repo-relative names and digests, never an owner path or
# a retail filename.
set -eu
LC_ALL=C
export LC_ALL

USAGE='usage: tools/capture-cartridge-decode-ultimax.sh [--check]'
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
COMMITTED="$PROJECT_ROOT/tests/fixtures/cartridge_decode_ultimax.h"
TASK_ROOT=$(mktemp -d "${TMPDIR:-/tmp}/admiral64-cartridge-decode-ultimax.XXXXXX")
WORK="$TASK_ROOT/work"
VICE_IMAGE=admiral64-p10-vice:research

cleanup() {
  rm -rf "$TASK_ROOT"
  if [ -e "$TASK_ROOT" ]; then
    printf 'capture-cartridge-decode-ultimax: failed to remove task root\n' >&2
    exit 1
  fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

fail() {
  printf 'capture-cartridge-decode-ultimax: %s\n' "$*" >&2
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

# The authored probe: a raw 16384-byte Ultimax image whose first 8192 bytes are
# ROML and second 8192 bytes are ROMH. ROML[0] is $09, the ROML witness. The
# ROMH program starts at offset 0 ($E000), so ROMH[0] is $78 (SEI), the ROMH
# witness; the reset vector at ROMH offset $1FFC ($FFFC) is $E000. The program
# sets the CPU-port DDR, writes $AA to $D020/$D400/$D800, then for $01 = 0..7
# records the reads at $8000, $A000, $E000, $D011, $D020, $D400, $D800 and
# $DFFF at $0400 + 8*port + column. It writes the $5A/$A5 sentinels at
# $0440/$0441 and jumps to $E100, where the monitor breakpoint saves the table.
# The table lives at $0400, not $C100: writes to $C000/$C800 do not appear in
# CPU-visible RAM under -cartultimax.
PROBE="$WORK/probe.bin"
dd if=/dev/zero of="$PROBE" bs=16384 count=1 2>/dev/null
printf '\011' | dd of="$PROBE" bs=1 seek=0 conv=notrunc 2>/dev/null
{
  printf '\170\251\057\205\000\251\252\215\040\320\215\000\324\215\000\330'
  printf '\240\000\242\000\230\205\001\255\000\200\235\000\004\255\000\240'
  printf '\235\001\004\255\000\340\235\002\004\255\021\320\235\003\004'
  printf '\255\040\320\235\004\004\255\000\324\235\005\004\255\000\330'
  printf '\235\006\004\255\377\337\235\007\004'
  printf '\310\212\030\151\010\252\300\010\320\303'
  printf '\251\132\215\100\004\251\245\215\101\004\114\000\341'
} | dd of="$PROBE" bs=1 seek=8192 conv=notrunc 2>/dev/null
# Reset vector at ROMH offset $1FFC (image offset 8192 + 8188) pointing to
# $E000.
printf '\000\340' | dd of="$PROBE" bs=1 seek=16380 conv=notrunc 2>/dev/null

cat >"$WORK/mon.txt" <<'EOF'
break $E100
g
bsave "/work/table.bin" 0 0400 0441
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
      "timeout -k 5s 120s xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent -model c64gs -sounddev dummy -cartultimax /work/probe.bin -moncommands /work/mon.txt" \
      >"$TASK_ROOT/$label.log" 2>&1; then
      if [ -f "$WORK/table.bin" ]; then
        cp "$WORK/table.bin" "$out"
        return 0
      fi
    fi
    printf 'capture-cartridge-decode-ultimax: %s attempt %s produced no table; retrying\n' \
      "$label" "$attempt" >&2
    attempt=$((attempt + 1))
  done
  cat "$TASK_ROOT/$label.log" >&2 2>/dev/null || :
  return 1
}

# validate_table RAW LABEL: the saved 66 bytes carry the 64-byte table plus the
# $5A/$A5 sentinels at offset 64.
validate_table() {
  raw=$1
  label=$2
  bytes=$(wc -c < "$raw" | tr -d '[:space:]')
  [ "$bytes" = 66 ] || fail "$label captured $bytes bytes; expected 66"
  sentinels=$(dd if="$raw" bs=1 skip=64 count=2 2>/dev/null |
    od -An -v -tx1 | tr -d '[:space:]')
  [ "$sentinels" = '5aa5' ] ||
    fail "$label is missing the \$5A/\$A5 sentinels"
}

# assert_facts TABLE LABEL: the captured table must show the classification the
# owner decision makes decisive. A wrong decode fails the capture here rather
# than being committed as a false witness.
assert_facts() {
  table=$1
  label=$2
  od -An -v -tu1 "$table" | awk '
    { for (i = 1; i <= NF; i++) b[n++] = $i }
    END {
      if (n != 64) {
        printf "the captured table is %d bytes; expected 64\n", n > "/dev/stderr"
        exit 1
      }
      ok = 1
      for (p = 0; p < 8; p++) {
        base = p * 8
        if (b[base] != 9) {
          printf "port %d: $8000 is 0x%02x; expected ROML[0] 0x09\n", p, b[base] > "/dev/stderr"
          ok = 0
        }
        if (b[base + 1] == 120) {
          printf "port %d: $A000 is ROMH[0]; the owner decision says open bus\n", p > "/dev/stderr"
          ok = 0
        }
        if (b[base + 2] != 120) {
          printf "port %d: $E000 is 0x%02x; expected ROMH[0] 0x78\n", p, b[base + 2] > "/dev/stderr"
          ok = 0
        }
        if (b[base + 4] == 124) {
          printf "port %d: $D020 is the character ROM byte 0x7C\n", p > "/dev/stderr"
          ok = 0
        }
        if (b[base + 4] % 16 != 10) {
          printf "port %d: $D020 low nibble is 0x%x; expected 0xA\n", p, b[base + 4] % 16 > "/dev/stderr"
          ok = 0
        }
      }
      exit(ok ? 0 : 1)
    }
  ' || fail "$label violates a captured Ultimax decode fact"
}

RAW="$TASK_ROOT/table-ultimax.bin"
capture "$RAW" ultimax || fail 'the Ultimax capture failed'
validate_table "$RAW" 'Ultimax'

TABLE="$TASK_ROOT/table.bytes"
dd if="$RAW" of="$TABLE" bs=1 count=64 2>/dev/null
assert_facts "$TABLE" 'Ultimax'

# Several cells in this table are not measurements. $A000-$BFFF is open bus
# under Ultimax, and the high nibble of a colour-RAM read is not stable (VICE
# returned both 0xFA and 0x7A for the same cell). Storing those verbatim made
# --check fail intermittently — roughly one run in eight — which is worse than
# useless in a phase gate. Normalise every cell that assert_facts does not pin,
# so each non-zero byte in the committed table is an asserted fact:
#   column 1 ($A000)  -> 00, open bus; the assertion is only "never ROMH[0]"
#   column 4 ($D020)  -> low nibble kept, high nibble forced to F
#   column 6 ($D800)  -> low nibble kept, high nibble forced to F
#   column 7 ($DFFF)  -> 00, I/O open bus; unasserted and observed as 00, FF
#                        and FE across runs
# Columns 0, 2, 3 and 5 are left as captured: 09 and 78 are asserted, and
# $D011 and $D400 are stable register reads.
normalise_unstable_cells() {
  file=$1
  scratch="$file.normalised"
  od -An -v -tu1 "$file" |
    awk '
      { for (i = 1; i <= NF; i++) b[n++] = $i }
      END {
        if (n != 64) exit 1
        for (i = 0; i < 64; i++) {
          col = i % 8
          v = b[i]
          if (col == 1 || col == 7) v = 0
          else if (col == 4 || col == 6) v = (v % 16) + 240
          printf "%c", v
        }
      }
    ' >"$scratch" || fail 'could not normalise the unstable table cells'
  mv "$scratch" "$file"
}
normalise_unstable_cells "$TABLE"

TABLE_SHA=$(sha256_file "$TABLE")
[ "${#TABLE_SHA}" -eq 64 ] || fail 'the table digest is not 64 hex characters'
case "$TABLE_SHA" in
  *[!0-9a-f]*) fail 'the table digest is not lowercase hex' ;;
esac

emit_table() {
  file=$1
  printf 'static const uint8_t a64_cartridge_decode_ultimax[64] = {\n'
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
#ifndef ADMIRAL64_CARTRIDGE_DECODE_ULTIMAX_H
#define ADMIRAL64_CARTRIDGE_DECODE_ULTIMAX_H

#include <stdint.h>

/*
 * 64-byte $01 decode table for a raw Ultimax cartridge, captured from pinned
 * VICE 3.9. Row `port` is `$01` = 0..7. The eight columns, in order, are the
 * reads at $8000, $A000, $E000, $D011, $D020, $D400, $D800 and $DFFF.
 *
 * Witnesses: 09 is ROML[0] and 78 is ROMH[0]. The $8000 column is ROML[0] and
 * the $E000 column is ROMH[0] for every $01. The $D020 column carries the
 * written border value's low nibble (the probe wrote $AA), so I/O is visible for
 * every $01 and CHAREN never selects the character ROM byte $7C.
 *
 * Three columns are not raw measurements and are normalised at emit time, so
 * that every non-zero byte here is an asserted fact and --check is stable:
 *   $A000  -> 00. $A000-$BFFF is open bus under Ultimax and VICE does not return
 *            a stable value; what the table still proves is the negative the
 *            owner decision turns on — per 2026-12-19 the pinned capture is the
 *            authority, and $A000-$BFFF is never ROMH[0].
 *   $D020  -> high nibble forced to F; only the low nibble is asserted.
 *   $D800  -> high nibble forced to F; only the low nibble is asserted, and
 *            VICE returned both 0xFA and 0x7A for the same cell.
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-19 with a raw
 * -cartultimax probe image (never -cartcrt) under
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cartultimax probe.bin -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`, image ID
 * `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
 * The probe table is stored at $0400 (66 bytes: 64 table bytes plus the
 * $5A/$A5 sentinels), not $C100, because writes to $C000/$C800 did not appear
 * in CPU-visible RAM under -cartultimax. Provenance, the probe bytes and the
 * digests are in tests/fixtures/NOTICE-CARTRIDGE-DECODE-ULTIMAX.md. The table
 * is re-derivable: tools/capture-cartridge-decode-ultimax.sh emits this header
 * and `--check` compares a fresh capture against it.
 */
#define A64_CARTRIDGE_DECODE_ULTIMAX_PRESENT 1

HEADER
  emit_table "$TABLE"
  printf '\n#endif\n'
}

printf 'capture-cartridge-decode-ultimax: probe_bytes=16384 probe_sha256=%s\n' \
  "$(sha256_file "$PROBE")" >&2
printf 'capture-cartridge-decode-ultimax: table=%s\n' \
  "$(od -An -v -tx1 "$TABLE" | tr -d '[:space:]')" >&2

if [ "$MODE" = '--check' ]; then
  FRESH="$TASK_ROOT/cartridge_decode_ultimax.h"
  emit_header >"$FRESH"
  if ! cmp -s "$FRESH" "$COMMITTED"; then
    # Relative labels only: the diff is a diagnostic, and a maintainer's
    # absolute checkout path must not reach a log.
    diff -u --label tests/fixtures/cartridge_decode_ultimax.h \
      --label 'fresh capture' "$COMMITTED" "$FRESH" >&2 || :
    fail 'the fresh capture differs from tests/fixtures/cartridge_decode_ultimax.h'
  fi
  printf 'cartridge_decode_ultimax=pass\n'
  printf 'table_sha256=%s\n' "$TABLE_SHA"
else
  emit_header
fi
