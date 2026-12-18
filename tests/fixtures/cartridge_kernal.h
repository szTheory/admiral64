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

/* Authored text-output KERNAL ABI. The reset witness above stays byte-identical;
 * this second initializer adds IOINIT, CINT, CHROUT through $0326, the $FD30
 * vector table and the glyphs the fixture's first screen samples. */
static inline void a64_cartridge_firmware_initialize_text(uint8_t *system,
                                                          uint8_t *character) {
  static const uint8_t chrout[] = {
      0x48U,                   /* PHA */
      0xA5U, 0x02U,            /* LDA $02 */
      0xA8U,                   /* TAY */
      0xADU, 0x88U, 0x02U,     /* LDA $0288 */
      0x85U, 0x05U,            /* STA $05 */
      0xA9U, 0x00U,            /* LDA #$00 */
      0x85U, 0x04U,            /* STA $04 */
      0x68U,                   /* PLA */
      0xC9U, 0x40U,            /* CMP #$40 */
      0x90U, 0x03U,            /* BCC past SEC/SBC to STA ($04),Y */
      0x38U,                   /* SEC */
      0xE9U, 0x40U,            /* SBC #$40 */
      0x91U, 0x04U,            /* STA ($04),Y */
      0xA9U, 0x01U,            /* LDA #$01 */
      0x99U, 0x00U, 0xD8U,     /* STA $D800,Y */
      0xE6U, 0x02U,            /* INC $02 */
      0x60U,                   /* RTS */
  };
  static const uint8_t cint[] = {
      0xA9U, 0x00U, 0x85U, 0x02U, 0x60U, /* LDA #$00; STA $02; RTS */
  };
  uint8_t *kernal;
  unsigned index;
  a64_cartridge_firmware_initialize(system, character);
  kernal = system + A64_BASIC_ROM_BYTES;
  memcpy(kernal + 0x1F00U, chrout, sizeof(chrout));
  kernal[0x1F81U] = 0x4CU; /* JMP $FF90 (CINT) */
  kernal[0x1F82U] = 0x90U;
  kernal[0x1F83U] = 0xFFU;
  kernal[0x1F84U] = 0x4CU; /* JMP $FFA0 (IOINIT) */
  kernal[0x1F85U] = 0xA0U;
  kernal[0x1F86U] = 0xFFU;
  memcpy(kernal + 0x1F90U, cint, sizeof(cint));
  kernal[0x1FA0U] = 0x60U; /* IOINIT: RTS */
  kernal[0x1FD2U] = 0x6CU; /* JMP ($0326) */
  kernal[0x1FD3U] = 0x26U;
  kernal[0x1FD4U] = 0x03U;
  for (index = 0U; index < 32U; index += 2U) {
    kernal[0x1D30U + index] = 0xA0U;     /* vector word -> $FFA0 */
    kernal[0x1D31U + index] = 0xFFU;
  }
  kernal[0x1D30U + 0x12U] = 0x00U; /* CHROUT word -> $FF00 */
  kernal[0x1D30U + 0x13U] = 0xFFU;
  character[(size_t)0x31U * 8U + 2U] = 0x10U;
  character[(size_t)0x36U * 8U + 2U] = 0x10U;
  character[(size_t)0x0BU * 8U + 2U] = 0x10U;
  character[(size_t)0x0FU * 8U + 2U] = 0x10U;
}

#endif
