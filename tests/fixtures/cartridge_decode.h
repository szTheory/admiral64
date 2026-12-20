#ifndef ADMIRAL64_CARTRIDGE_DECODE_H
#define ADMIRAL64_CARTRIDGE_DECODE_H

#include <stdint.h>

/*
 * 16-byte $01 memory-configuration decode tables captured from pinned VICE 3.9.
 * Row `port` is `$01` = 0..7; within a row the first byte is the read at
 * $8000 and the second byte is the read at $A000. AA and BB are the probe's
 * RAM sentinels, 09 is ROML[0], C2 is ROMH[0] and 94 is BASIC[0].
 *
 * Captured from pinned VICE 3.9 (x64sc, c64gs, PAL) on 2026-12-18 with raw
 * -cart8 / -cart16 probe images (never -cartcrt) under
 * `xvfb-run -a -s '-screen 0 1024x768x24' x64sc -default -warp -silent
 *  -model c64gs -sounddev dummy -cart8|-cart16 probe.bin -moncommands mon.txt`.
 * Container image `admiral64-p10-vice:research`, image ID
 * `sha256:27d007485c4cf2c95e1cc1f1afbdc1cffa2381ae8dcc6209635d6366d864b7b9`.
 * Provenance, the probe bytes and the digests are in
 * tests/fixtures/NOTICE-CARTRIDGE-DECODE.md. The table is re-derivable:
 * tools/capture-cartridge-decode.sh emits this header and `--check` compares a
 * fresh capture against it.
 *
 * A build without this captured table must fail closed: tests/native_cartridge.c
 * emits a named compile-time error when the fixture is absent.
 */
#define A64_CARTRIDGE_DECODE_PRESENT 1

static const uint8_t a64_cartridge_decode_8k[16] = {
    0xAA, 0xBB, 0xAA, 0xBB, 0xAA, 0xBB, 0x09, 0x94,
    0xAA, 0xBB, 0xAA, 0xBB, 0xAA, 0xBB, 0x09, 0x94,
};

static const uint8_t a64_cartridge_decode_16k[16] = {
    0xAA, 0xBB, 0xAA, 0xBB, 0xAA, 0xC2, 0x09, 0xC2,
    0xAA, 0xBB, 0xAA, 0xBB, 0xAA, 0xC2, 0x09, 0xC2,
};

#endif
