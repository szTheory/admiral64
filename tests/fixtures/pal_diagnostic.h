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

/* Produce an original, authored payload. The framed order is magic/version,
 * BASIC ROM, KERNAL ROM, then character ROM. The generator checks its whole
 * destination span before writing any byte. */
static inline int a64_pal_diagnostic_generate(uint8_t *destination,
                                              size_t capacity_bytes,
                                              size_t *written_bytes) {
  uint8_t kernal[8192] = {0};
  uint8_t basic[8192] = {0};
  uint8_t character[4096] = {0};
  size_t cursor = A64_DIAGNOSTIC_HEADER_BYTES;

  if (destination == NULL || written_bytes == NULL) {
    return 0;
  }
  if (capacity_bytes < A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return 0;
  }

  /* LDA #$02: select the authored red border color. */
  kernal[0] = UINT8_C(0xA9);
  kernal[1] = UINT8_C(0x02);
  /* STA $D020: perform a real absolute write through the mapped bus. */
  kernal[2] = UINT8_C(0x8D);
  kernal[3] = UINT8_C(0x20);
  kernal[4] = UINT8_C(0xD0);
  /* JMP $E005: remain in a deterministic self-loop. */
  kernal[5] = UINT8_C(0x4C);
  kernal[6] = UINT8_C(0x05);
  kernal[7] = UINT8_C(0xE0);
  /* Reset vector at $FFFC points to the program at $E000. */
  kernal[0x1FFC] = UINT8_C(0x00);
  kernal[0x1FFD] = UINT8_C(0xE0);

  destination[0] = (uint8_t)'A';
  destination[1] = (uint8_t)'6';
  destination[2] = (uint8_t)'4';
  destination[3] = (uint8_t)'D';
  destination[4] = (uint8_t)(A64_DIAGNOSTIC_VERSION & UINT16_C(0xFF));
  destination[5] = (uint8_t)(A64_DIAGNOSTIC_VERSION >> 8U);
  destination[6] = 0U;
  destination[7] = 0U;
  memcpy(destination + cursor, basic, sizeof(basic));
  cursor += sizeof(basic);
  memcpy(destination + cursor, kernal, sizeof(kernal));
  cursor += sizeof(kernal);
  memcpy(destination + cursor, character, sizeof(character));
  cursor += sizeof(character);
  if (cursor != A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return 0;
  }
  *written_bytes = cursor;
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

#endif
