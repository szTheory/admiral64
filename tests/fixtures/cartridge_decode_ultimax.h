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

static const uint8_t a64_cartridge_decode_ultimax[64] = {
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00,
    0x09, 0x00, 0x78, 0x00, 0xFA, 0xAA, 0xFA, 0x00
};

#endif
