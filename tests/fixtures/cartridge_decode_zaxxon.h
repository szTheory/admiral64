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

static const uint8_t a64_cartridge_decode_zaxxon[24] = {
    0x00, 0x50, 0xFA, 0x37, 0x09, 0x50, 0xFA, 0x37,
    0x09, 0x51, 0xFA, 0x37, 0x00, 0x50, 0xFA, 0x37,
    0x00, 0x51, 0xFA, 0x37, 0x00, 0x51, 0xFA, 0x37
};

#endif
