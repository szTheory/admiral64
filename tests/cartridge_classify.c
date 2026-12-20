/* The sweep's pure CRT tag decision, kept independent of the decoder.
 *
 * This translation unit owns its own byte helpers and constants: it must not
 * include crt_decode.h or share a helper or string with the decoder, so the
 * differential matrix compares two genuinely separate implementations. */
#include "cartridge_classify.h"

#include <admiral64/machine.h>

#include <string.h>

#define CRT_CHIP_HEADER_BYTES 16U
#define CRT_BYTES (64U + CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES)
#define SECOND_CHIP_OFFSET (64U + CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES)
#define CRT_16K_BYTES \
  (64U + 2U * (CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES))
#define CRT_16K_SINGLE_BYTES \
  (64U + CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES)

static uint16_t read_be16(const uint8_t *bytes) {
  return (uint16_t)(((uint16_t)bytes[0] << 8U) | (uint16_t)bytes[1]);
}

static uint32_t read_be32(const uint8_t *bytes) {
  return ((uint32_t)bytes[0] << 24U) | ((uint32_t)bytes[1] << 16U) |
         ((uint32_t)bytes[2] << 8U) | (uint32_t)bytes[3];
}

/* One CHIP packet header at OFFSET matches the authored shape and loads at
 * LOAD. Every field is checked against the file length before it is read. */
static int chip_matches(const uint8_t *bytes, size_t size, size_t offset,
                        uint16_t load) {
  const uint8_t *chip;
  if (size < offset + CRT_CHIP_HEADER_BYTES) {
    return 0;
  }
  chip = bytes + offset;
  return memcmp(chip, "CHIP", 4U) == 0 &&
         read_be32(chip + 4U) ==
             (uint32_t)(CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES) &&
         read_be16(chip + 8U) == 0U && read_be16(chip + 10U) == 0U &&
         read_be16(chip + 12U) == load &&
         read_be16(chip + 14U) == (uint16_t)A64_ROML_ROM_BYTES;
}

/* One 16 KiB ROM CHIP packet at OFFSET: it declares 16 + 16384 bytes, uses
 * ROM type 0 and bank 0, loads at $8000 and holds both 8192-byte halves. */
static int chip_matches_16k_single(const uint8_t *bytes, size_t size) {
  const uint8_t *chip;
  if (size < 64U + CRT_CHIP_HEADER_BYTES) {
    return 0;
  }
  chip = bytes + 64U;
  return memcmp(chip, "CHIP", 4U) == 0 &&
         read_be32(chip + 4U) ==
             (uint32_t)(CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES) &&
         read_be16(chip + 8U) == 0U && read_be16(chip + 10U) == 0U &&
         read_be16(chip + 12U) == UINT16_C(0x8000) &&
         read_be16(chip + 14U) == (uint16_t)(2U * A64_ROML_ROM_BYTES);
}

/* True when every one of the COUNT bytes at BYTES is zero. */
static int bytes_are_zero(const uint8_t *bytes, size_t count) {
  for (size_t i = 0U; i < count; ++i) {
    if (bytes[i] != 0U) {
      return 0;
    }
  }
  return 1;
}

/* The exact accepted Ultimax shape: 16480 bytes with one CHIP at $8000 and a
 * second at $E000. A single 16 KiB CHIP or any other layout is not Ultimax. */
static int chip_matches_ultimax(const uint8_t *bytes, size_t size) {
  return size == CRT_16K_BYTES &&
         chip_matches(bytes, size, 64U, UINT16_C(0x8000)) &&
         chip_matches(bytes, size, SECOND_CHIP_OFFSET, UINT16_C(0xE000));
}

/* Mirror the decoder's acceptance: hardware type 19 selects Magic Desk and the
 * EXROM/GAME pair is ignored, matching VICE. Zero reserved header bytes and a
 * contiguous run of distinct 8208-byte ROM CHIP packets declaring banks 0..N-1
 * for 2 <= N <= 64, in any packet order and at any load address, are required.
 * Keeping this in step with a64_parse_crt_magic_desk is what lets the sweep
 * name the layout the core actually plays; an exact-shape-only match would
 * report a playable 2-bank or 4-bank cartridge as `refused-chip`. */
static int magic_desk_shape_matches(const uint8_t *bytes, size_t size) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t chip = CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  unsigned seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset = 64U;
  size_t highest = 0U;
  unsigned count = 0U;
  if (read_be16(bytes + 0x16U) != UINT16_C(19) ||
      !bytes_are_zero(bytes + 0x1AU, 6U)) {
    return 0;
  }
  memset(seen, 0, sizeof(seen));
  while (offset + chip <= size) {
    const uint16_t bank = read_be16(bytes + offset + 10U);
    if (memcmp(bytes + offset, chip_signature, sizeof(chip_signature)) != 0 ||
        read_be32(bytes + offset + 4U) !=
            (uint32_t)(CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES) ||
        read_be16(bytes + offset + 8U) != 0U ||
        (size_t)bank >= A64_CARTRIDGE_MAX_BANKS || seen[bank] != 0U ||
        read_be16(bytes + offset + 14U) != (uint16_t)A64_ROML_ROM_BYTES) {
      return 0;
    }
    seen[bank] = 1U;
    count += 1U;
    if ((size_t)bank > highest) {
      highest = (size_t)bank;
    }
    offset += chip;
  }
  if (offset != size || count < 2U) {
    return 0;
  }
  for (size_t index = 0U; index <= highest; ++index) {
    if (seen[index] == 0U) {
      return 0;
    }
  }
  return 1;
}

/* Classify a cartridge from its raw header, never from the core log or a
 * child, so a killed child cannot erase or forge the layout. The order matches
 * the decoder's precedence. */
const char *a64_classify_crt_bytes(const uint8_t *bytes, size_t size) {
  static const char signature[] = "C64 CARTRIDGE   ";
  const char *tag = "refused-header";
  if (bytes == NULL || size < 64U || memcmp(bytes, signature, 16U) != 0 ||
      read_be32(bytes + 0x10U) != 64U) {
    return tag;
  }
  {
    const uint8_t exrom = bytes[0x18U];
    const uint8_t game = bytes[0x19U];
    if (read_be16(bytes + 0x14U) != UINT16_C(0x0100)) {
      tag = "refused-version";
    } else if (read_be16(bytes + 0x16U) == UINT16_C(19)) {
      tag = magic_desk_shape_matches(bytes, size) ? "magic-desk" : "refused-chip";
    } else if (exrom == 1U && game == 0U) {
      if (read_be16(bytes + 0x16U) != 0U) {
        tag = "bank-switched";
      } else {
        tag = size == CRT_16K_BYTES && bytes_are_zero(bytes + 0x1AU, 6U) &&
                      chip_matches_ultimax(bytes, size)
                  ? "ultimax"
                  : "refused-chip";
      }
    } else if (!((exrom == 0U && game == 1U) || (exrom == 0U && game == 0U))) {
      tag = "refused-mode";
    } else if (read_be16(bytes + 0x16U) != 0U) {
      tag = "bank-switched";
    } else if (exrom == 0U && game == 1U) {
      tag = size == CRT_BYTES && bytes_are_zero(bytes + 0x1AU, 6U) &&
                    chip_matches(bytes, size, 64U, UINT16_C(0x8000))
                ? "roml-8k"
                : "refused-chip";
    } else {
      tag = bytes_are_zero(bytes + 0x1AU, 6U) &&
                    ((size == CRT_16K_BYTES &&
                      chip_matches(bytes, size, 64U, UINT16_C(0x8000)) &&
                      chip_matches(bytes, size, SECOND_CHIP_OFFSET,
                                   UINT16_C(0xA000))) ||
                     (size == CRT_16K_SINGLE_BYTES &&
                      chip_matches_16k_single(bytes, size)))
                ? "roml-romh-16k"
                : "refused-chip";
    }
  }
  return tag;
}
