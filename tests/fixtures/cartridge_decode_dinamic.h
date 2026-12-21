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

static const uint8_t a64_cartridge_decode_dinamic[32] = {
    0x09, 0xFA, 0x00, 0x37, 0x09, 0xFA, 0x00, 0x37,
    0x4F, 0xFA, 0x00, 0x37, 0x43, 0xFA, 0x00, 0x37,
    0x43, 0xFA, 0x00, 0x37, 0x43, 0xFA, 0x00, 0x37,
    0x43, 0xFA, 0x00, 0x37, 0x4F, 0xFA, 0x00, 0x37
};

#endif
