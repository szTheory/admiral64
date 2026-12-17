#ifndef ADMIRAL64_PAL_DIAGNOSTIC_H
#define ADMIRAL64_PAL_DIAGNOSTIC_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define A64_DIAGNOSTIC_HEADER_BYTES ((size_t)8U)
#define A64_DIAGNOSTIC_PAYLOAD_BYTES \
  (A64_DIAGNOSTIC_HEADER_BYTES + (size_t)8192U + (size_t)8192U + (size_t)4096U)
#define A64_DIAGNOSTIC_VERSION UINT16_C(1)
#define A64_DIAGNOSTIC_BORDER_RED UINT8_C(0x88)
#define A64_DIAGNOSTIC_BORDER_GREEN UINT8_C(0x00)
#define A64_DIAGNOSTIC_BORDER_BLUE UINT8_C(0x00)

static inline void a64_diagnostic_emit(uint8_t *kernal, size_t *cursor,
                                       uint8_t value) {
  kernal[(*cursor)++] = value;
}

static inline void a64_diagnostic_emit_imm(uint8_t *kernal, size_t *cursor,
                                           uint8_t value) {
  a64_diagnostic_emit(kernal, cursor, UINT8_C(0xA9));
  a64_diagnostic_emit(kernal, cursor, value);
}

static inline void a64_diagnostic_emit_store(uint8_t *kernal, size_t *cursor,
                                             uint16_t address) {
  a64_diagnostic_emit(kernal, cursor, UINT8_C(0x8D));
  a64_diagnostic_emit(kernal, cursor, (uint8_t)address);
  a64_diagnostic_emit(kernal, cursor, (uint8_t)(address >> 8U));
}

static inline void a64_diagnostic_emit_load(uint8_t *kernal, size_t *cursor,
                                            uint16_t address) {
  a64_diagnostic_emit(kernal, cursor, UINT8_C(0xAD));
  a64_diagnostic_emit(kernal, cursor, (uint8_t)address);
  a64_diagnostic_emit(kernal, cursor, (uint8_t)(address >> 8U));
}

static inline void a64_diagnostic_emit_imm_store(uint8_t *kernal,
                                                 size_t *cursor,
                                                 uint8_t value,
                                                 uint16_t address) {
  a64_diagnostic_emit_imm(kernal, cursor, value);
  a64_diagnostic_emit_store(kernal, cursor, address);
}

/* Produce an original, authored payload. It boots through KERNAL-mapped reset
 * code, polls both joystick lines and one keyboard row, runs both CIA timer
 * paths, and drives a gated digital SID triangle tone. */
static inline int a64_pal_diagnostic_generate(uint8_t *destination,
                                              size_t capacity_bytes,
                                              size_t *written_bytes) {
  uint8_t kernal[8192] = {0};
  uint8_t basic[8192] = {0};
  uint8_t character[4096] = {0};
  size_t cursor = 0U;
  size_t input_branch;
  size_t input_pressed;
  size_t input_join;
  size_t input_jump_operand;
  size_t loop_address;
  size_t offset = A64_DIAGNOSTIC_HEADER_BYTES;

  if (destination == NULL || written_bytes == NULL) {
    return 0;
  }
  if (capacity_bytes < A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return 0;
  }

  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x02),
                                UINT16_C(0xD020));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x10),
                                UINT16_C(0xD011));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x14),
                                UINT16_C(0xD018));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x3F),
                                UINT16_C(0xDC04));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x00),
                                UINT16_C(0xDC05));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x81),
                                UINT16_C(0xDC0D));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x01),
                                UINT16_C(0xDC0E));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x03),
                                UINT16_C(0xDD04));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x00),
                                UINT16_C(0xDD05));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x81),
                                UINT16_C(0xDD0D));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x09),
                                UINT16_C(0xDD0E));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x44),
                                UINT16_C(0xD400));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x1D),
                                UINT16_C(0xD401));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x00),
                                UINT16_C(0xD405));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0xF0),
                                UINT16_C(0xD406));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x0F),
                                UINT16_C(0xD418));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x11),
                                UINT16_C(0xD404));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x01),
                                UINT16_C(0x0400));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x05),
                                UINT16_C(0xD800));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x40),
                                UINT16_C(0xD012));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x01),
                                UINT16_C(0xD01A));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x58)); /* CLI */

  loop_address = cursor;
  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0xDC01));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x29)); /* AND #1 */
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x01));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0xF0)); /* BEQ pressed */
  input_branch = cursor;
  a64_diagnostic_emit(kernal, &cursor, 0U);
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x02),
                                UINT16_C(0xD020));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x4C)); /* JMP join */
  input_jump_operand = cursor;
  a64_diagnostic_emit(kernal, &cursor, 0U);
  a64_diagnostic_emit(kernal, &cursor, 0U);
  input_pressed = cursor;
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x05),
                                UINT16_C(0xD020));
  input_join = cursor;
  kernal[input_branch] = (uint8_t)(input_pressed - (input_branch + 1U));
  kernal[input_jump_operand] = (uint8_t)(UINT16_C(0xE000) +
                                         (uint16_t)input_join);
  kernal[input_jump_operand + 1U] = (uint8_t)((UINT16_C(0xE000) +
                                               (uint16_t)input_join) >> 8U);

  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0xDC00));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x01),
                                UINT16_C(0xDC02));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0xFE),
                                UINT16_C(0xDC00));
  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0xDC01));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x00),
                                UINT16_C(0xDC02));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0xFF),
                                UINT16_C(0xDC00));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x4C)); /* JMP loop */
  a64_diagnostic_emit(kernal, &cursor,
                      (uint8_t)(UINT16_C(0xE000) + (uint16_t)loop_address));
  a64_diagnostic_emit(kernal, &cursor,
                      (uint8_t)((UINT16_C(0xE000) + (uint16_t)loop_address) >>
                                8U));

  /* Preserve the interrupted color/input computation. NMI has a separate
   * save slot so it can interrupt the IRQ handler. RTI restores flags. */
  cursor = 0x100U;
  a64_diagnostic_emit_store(kernal, &cursor, UINT16_C(0x0002));
  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0xDC0D));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x01),
                               UINT16_C(0xD019));
  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0x0002));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x40)); /* RTI */
  cursor = 0x120U;
  a64_diagnostic_emit_store(kernal, &cursor, UINT16_C(0x0003));
  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0xDD0D));
  a64_diagnostic_emit_load(kernal, &cursor, UINT16_C(0x0003));
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x40)); /* RTI */
  kernal[0x1FFAU] = UINT8_C(0x20);
  kernal[0x1FFBU] = UINT8_C(0xE1);
  kernal[0x1FFCU] = UINT8_C(0x00);
  kernal[0x1FFDU] = UINT8_C(0xE0);
  kernal[0x1FFEU] = UINT8_C(0x00);
  kernal[0x1FFFU] = UINT8_C(0xE1);

  character[8U] = UINT8_C(0x81);
  character[9U] = UINT8_C(0x42);
  character[10U] = UINT8_C(0x24);
  character[11U] = UINT8_C(0x18);
  character[12U] = UINT8_C(0x18);
  character[13U] = UINT8_C(0x24);
  character[14U] = UINT8_C(0x42);
  character[15U] = UINT8_C(0x81);

  destination[0] = (uint8_t)'A';
  destination[1] = (uint8_t)'6';
  destination[2] = (uint8_t)'4';
  destination[3] = (uint8_t)'D';
  destination[4] = (uint8_t)(A64_DIAGNOSTIC_VERSION & UINT16_C(0xFF));
  destination[5] = (uint8_t)(A64_DIAGNOSTIC_VERSION >> 8U);
  destination[6] = 0U;
  destination[7] = 0U;
  memcpy(destination + offset, basic, sizeof(basic));
  offset += sizeof(basic);
  memcpy(destination + offset, kernal, sizeof(kernal));
  offset += sizeof(kernal);
  memcpy(destination + offset, character, sizeof(character));
  offset += sizeof(character);
  if (offset != A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return 0;
  }
  *written_bytes = offset;
  return 1;
}

static inline int a64_pal_diagnostic_matches(const uint8_t *payload,
                                              size_t size_bytes) {
  uint8_t expected[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  if (payload == NULL || size_bytes != A64_DIAGNOSTIC_PAYLOAD_BYTES ||
      !a64_pal_diagnostic_generate(expected, sizeof(expected), &written)) {
    return 0;
  }
  return written == size_bytes && memcmp(payload, expected, size_bytes) == 0;
}

/* An idle KERNAL: JMP $E000 plus reset, IRQ and NMI vectors all pointing at
 * $E000. Basic and character are blank. It makes no SID writes, so a caller
 * owns the register state it observes. */
static inline int a64_sid_idle_generate(uint8_t *destination,
                                        size_t capacity_bytes,
                                        size_t *written_bytes) {
  const size_t offset_basic = A64_DIAGNOSTIC_HEADER_BYTES;
  const size_t offset_kernal = offset_basic + (size_t)8192U;
  const size_t offset_character = offset_kernal + (size_t)8192U;
  uint8_t *kernal;
  if (destination == NULL || written_bytes == NULL ||
      capacity_bytes < A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return 0;
  }
  destination[0] = (uint8_t)'A';
  destination[1] = (uint8_t)'6';
  destination[2] = (uint8_t)'4';
  destination[3] = (uint8_t)'D';
  destination[4] = (uint8_t)(A64_DIAGNOSTIC_VERSION & UINT16_C(0xFF));
  destination[5] = (uint8_t)(A64_DIAGNOSTIC_VERSION >> 8U);
  destination[6] = 0U;
  destination[7] = 0U;
  memset(destination + offset_basic, 0, (size_t)8192U);
  memset(destination + offset_kernal, 0, (size_t)8192U);
  memset(destination + offset_character, 0, (size_t)4096U);
  kernal = destination + offset_kernal;
  kernal[0] = UINT8_C(0x4C); /* JMP $E000 */
  kernal[1] = UINT8_C(0x00);
  kernal[2] = UINT8_C(0xE0);
  kernal[0x1FFAU] = UINT8_C(0x00);
  kernal[0x1FFBU] = UINT8_C(0xE0);
  kernal[0x1FFCU] = UINT8_C(0x00);
  kernal[0x1FFDU] = UINT8_C(0xE0);
  kernal[0x1FFEU] = UINT8_C(0x00);
  kernal[0x1FFFU] = UINT8_C(0xE0);
  *written_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES;
  return 1;
}

/* The idle payload plus a short program that gates one SID voice with a
 * fast-attack, full-sustain sawtooth at about 440 Hz and then spins. Voice
 * index 1 is the SID's second voice (base $D407); index 2 is the third
 * ($D40E). */
static inline int a64_sid_voices_generate(uint8_t *destination,
                                          size_t capacity_bytes,
                                          size_t *written_bytes,
                                          unsigned voice) {
  uint8_t *kernal;
  size_t cursor = 0U;
  size_t loop_address;
  uint16_t base;
  if (voice != 1U && voice != 2U) {
    return 0;
  }
  if (!a64_sid_idle_generate(destination, capacity_bytes, written_bytes)) {
    return 0;
  }
  base = (uint16_t)(UINT16_C(0xD400) + 7U * voice);
  kernal = destination + A64_DIAGNOSTIC_HEADER_BYTES + (size_t)8192U;
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x0F),
                                UINT16_C(0xD418));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x44),
                                (uint16_t)(base + 0U));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x1D),
                                (uint16_t)(base + 1U));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x00),
                                (uint16_t)(base + 2U));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x08),
                                (uint16_t)(base + 3U));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x0F),
                                (uint16_t)(base + 5U));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0xF0),
                                (uint16_t)(base + 6U));
  a64_diagnostic_emit_imm_store(kernal, &cursor, UINT8_C(0x21),
                                (uint16_t)(base + 4U));
  loop_address = cursor;
  a64_diagnostic_emit(kernal, &cursor, UINT8_C(0x4C)); /* JMP itself */
  a64_diagnostic_emit(kernal, &cursor,
                      (uint8_t)(UINT16_C(0xE000) + (uint16_t)loop_address));
  a64_diagnostic_emit(kernal, &cursor,
                      (uint8_t)((UINT16_C(0xE000) + (uint16_t)loop_address) >>
                                8U));
  return 1;
}

#endif
