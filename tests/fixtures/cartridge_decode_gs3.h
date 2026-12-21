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

static const uint8_t a64_cartridge_decode_gs3[36] = {
    0x09, 0x94, 0xFA, 0x00, 0x09, 0x94, 0xFA, 0x00,
    0x7F, 0x94, 0xFA, 0x00, 0x41, 0x94, 0xFA, 0x00,
    0x09, 0x94, 0xFA, 0x00, 0x7F, 0x94, 0xFA, 0x00,
    0x7F, 0x94, 0xFA, 0x00, 0x7F, 0x94, 0xFA, 0x00,
    0x09, 0x94, 0xFA, 0x00
};

#endif
