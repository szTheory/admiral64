#ifndef A64_TEST_CARTRIDGE_KERNAL_H
#define A64_TEST_CARTRIDGE_KERNAL_H

#include <admiral64/machine.h>

#include <string.h>

/* Authored reset witness. BASIC and character data are blank. The program
 * at $E000 reads the five CBM80 bytes and jumps indirect through $8000.
 * A mismatched signature halts on an NMOS JAM instruction. */
static void a64_cartridge_firmware_initialize(uint8_t *system,
                                              uint8_t *character) {
  static const uint8_t program[] = {
      /* LDA address, CMP #expected, BEQ +1, JAM */
      0xADU, 0x04U, 0x80U, 0xC9U, 0xC3U, 0xF0U, 0x01U, 0x02U,
      0xADU, 0x05U, 0x80U, 0xC9U, 0xC2U, 0xF0U, 0x01U, 0x02U,
      0xADU, 0x06U, 0x80U, 0xC9U, 0xCDU, 0xF0U, 0x01U, 0x02U,
      0xADU, 0x07U, 0x80U, 0xC9U, 0x38U, 0xF0U, 0x01U, 0x02U,
      0xADU, 0x08U, 0x80U, 0xC9U, 0x30U, 0xF0U, 0x01U, 0x02U,
      0x6CU, 0x00U, 0x80U, /* JMP ($8000) */
  };
  uint8_t *kernal = system + A64_BASIC_ROM_BYTES;
  memset(system, 0, A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  memcpy(kernal, program, sizeof(program));
  kernal[0x1FFCU] = 0x00U;
  kernal[0x1FFDU] = 0xE0U;
}

#endif
