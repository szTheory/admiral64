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

static const uint8_t a64_cartridge_decode_ocean[24] = {
    0x09, 0x09, 0xFA, 0x00, 0x09, 0x09, 0xFA, 0x00,
    0x4F, 0x4F, 0xFA, 0x00, 0x4F, 0x4F, 0xFA, 0x00,
    0x09, 0x09, 0xFA, 0x00, 0x09, 0x09, 0xFA, 0x00
};

#endif
