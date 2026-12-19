#ifndef ADMIRAL64_CARTRIDGE_DECODE_MAGIC_DESK_H
#define ADMIRAL64_CARTRIDGE_DECODE_MAGIC_DESK_H

#include <stdint.h>

/*
 * 16-byte Magic Desk (hardware type 19) bank-select decode table, captured from
 * pinned VICE 3.9. Row `row` is the $DE00 write sequence 0, 1, 2, 0. The four
 * columns, in order, are the reads at $8000, $A000, $D020 and $DE00.
 *
 * Witnesses: the $8000 column is 09, 11, 12, 09, the first byte of bank 0,
 * bank 1, bank 2 and bank 0 again. A write selects a bank and the next $8000
 * read is that bank's content, so the table proves bank selection, not mere
 * presence. Every row's $A000 column is 94 (BASIC[0]): per the owner decision
 * of 2026-12-19 the pinned capture is the authority, and $A000-$BFFF stays
 * BASIC, never a cartridge bank. Every row's $D020 column carries the written
 * border value's low nibble (the probe wrote $AA), so I/O is visible and
 * CHAREN never selects the character ROM byte $7C. The $DE00 column is
 * recorded but never asserted: the latch is write-only and VICE returns open
 * bus there.
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-19 with a
 * 24688-byte hardware type 19 -cartcrt probe: three 8208-byte CHIP packets at
 * $8000 declaring banks 1, 0, 2 in that order. Bank 0 carries CBM80, a cold
 * vector to $8009 and a copy loop; the probe routine runs from RAM at $C000
 * because a bank switch changes the bytes at the fetch address. The table is
 * at $C100 with $5A/$A5 sentinels at $C110/$C111. Command shape:
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cartcrt probe.crt -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`, image ID
 * `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
 * Provenance, the probe layout and the digests are in
 * tests/fixtures/NOTICE-CARTRIDGE-DECODE-MAGIC-DESK.md. The table is
 * re-derivable: tools/capture-cartridge-decode-magic-desk.sh emits this header
 * and `--check` compares a fresh capture against it.
 */
#define A64_CARTRIDGE_DECODE_MAGIC_DESK_PRESENT 1

static const uint8_t a64_cartridge_decode_magic_desk[16] = {
    0x09, 0x94, 0xFA, 0x00, 0x11, 0x94, 0xFA, 0x00,
    0x12, 0x94, 0xFA, 0x00, 0x09, 0x94, 0xFA, 0x00
};

#endif
