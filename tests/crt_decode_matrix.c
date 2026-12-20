/* Differential matrix: the extracted decoder and the sweep classifier are fed
 * the same synthetic CRT bytes and must agree on acceptance, layout and
 * refusal category. Two independent implementations, one CTest binary. */
#include <admiral64/machine.h>

#include "cartridge_classify.h"
#include "crt_decode.h"

#include <stdio.h>
#include <string.h>

#define MATRIX_CHIP_BYTES (16U + A64_ROML_ROM_BYTES)
#define MATRIX_8K_BYTES (64U + MATRIX_CHIP_BYTES)
#define MATRIX_MAGIC_DESK_BYTES (64U + 3U * MATRIX_CHIP_BYTES)

static int require(int condition, const char *description) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s\n", description);
  }
  return condition;
}

static void put_be16(uint8_t *out, uint16_t value) {
  out[0] = (uint8_t)(value >> 8U);
  out[1] = (uint8_t)value;
}

static void put_be32(uint8_t *out, uint32_t value) {
  out[0] = (uint8_t)(value >> 24U);
  out[1] = (uint8_t)(value >> 16U);
  out[2] = (uint8_t)(value >> 8U);
  out[3] = (uint8_t)value;
}

static void write_header(uint8_t *out, uint16_t hardware_type, uint8_t exrom,
                         uint8_t game) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  memcpy(out, signature, sizeof(signature));
  put_be32(out + 0x10U, 64U);
  put_be16(out + 0x14U, UINT16_C(0x0100));
  put_be16(out + 0x16U, hardware_type);
  out[0x18U] = exrom;
  out[0x19U] = game;
}

static void write_chip(uint8_t *chip, uint16_t bank, uint16_t load) {
  memcpy(chip, "CHIP", 4U);
  put_be32(chip + 4U, (uint32_t)MATRIX_CHIP_BYTES);
  put_be16(chip + 8U, 0U);
  put_be16(chip + 10U, bank);
  put_be16(chip + 12U, load);
  put_be16(chip + 14U, (uint16_t)A64_ROML_ROM_BYTES);
}

/* An 8 KiB-shaped image with a chosen hardware type and EXROM/GAME pair. The
 * type-5 cases reach the pair routes and are refused there. */
static void build_pair_crt(uint8_t *out, uint16_t hardware_type, uint8_t exrom,
                           uint8_t game) {
  uint8_t *bank0;
  memset(out, 0, MATRIX_8K_BYTES);
  write_header(out, hardware_type, exrom, game);
  write_chip(out + 64U, 0U, UINT16_C(0x8000));
  bank0 = out + 64U + 16U;
  bank0[0U] = 0x09U;
  bank0[1U] = 0x80U;
  bank0[2U] = 0x09U;
  bank0[3U] = 0x80U;
  bank0[4U] = 0xC3U; /* CBM80 */
  bank0[5U] = 0xC2U;
  bank0[6U] = 0xCDU;
  bank0[7U] = 0x38U;
  bank0[8U] = 0x30U;
}

/* Hardware type 19 with the retail (0,1) pair: the type must select Magic Desk
 * before the pair is consulted. Three banks, in packet order 0, 1, 2. */
static void build_magic_desk_crt(uint8_t *out) {
  size_t bank;
  memset(out, 0, MATRIX_MAGIC_DESK_BYTES);
  write_header(out, 19U, 0U, 1U);
  for (bank = 0U; bank < 3U; ++bank) {
    write_chip(out + 64U + bank * MATRIX_CHIP_BYTES, (uint16_t)bank,
               UINT16_C(0x8000));
  }
  out[64U + 16U + 0U] = 0x09U;
  out[64U + 16U + 1U] = 0x80U;
  out[64U + 16U + 4U] = 0xC3U;
  out[64U + 16U + 5U] = 0xC2U;
  out[64U + 16U + 6U] = 0xCDU;
  out[64U + 16U + 7U] = 0x38U;
  out[64U + 16U + 8U] = 0x30U;
  out[64U + MATRIX_CHIP_BYTES + 16U] = 0x11U;
  out[64U + 2U * MATRIX_CHIP_BYTES + 16U] = 0x22U;
}

/* A tag is a refusal when it names a refused-* category or the legacy
 * bank-switched string the sweep still reports. */
static int tag_is_refusal(const char *tag) {
  return strncmp(tag, "refused-", 8U) == 0 || strcmp(tag, "bank-switched") == 0;
}

static const char *layout_name(a64_cartridge_layout layout) {
  switch (layout) {
    case A64_CARTRIDGE_LAYOUT_ROML_8K:
      return "roml-8k";
    case A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K:
      return "roml-romh-16k";
    case A64_CARTRIDGE_LAYOUT_ULTIMAX:
      return "ultimax";
    case A64_CARTRIDGE_LAYOUT_MAGIC_DESK:
      return "magic-desk";
    case A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1:
      return "ocean";
    case A64_CARTRIDGE_LAYOUT_GS3:
      return "gs3";
    case A64_CARTRIDGE_LAYOUT_DINAMIC:
      return "dinamic";
    case A64_CARTRIDGE_LAYOUT_ZAXXON:
      return "zaxxon";
  }
  return "unknown";
}

/* Map a decoder refusal string to the classifier's category vocabulary. The
 * reserved-header refusal is a chip-shape refusal, not a truncated header. */
static const char *decode_refusal_category(const char *error) {
  if (strstr(error, "reserved header bytes") != NULL) {
    return "refused-chip";
  }
  if (strstr(error, "hardware type") != NULL) {
    return "bank-switched";
  }
  if (strstr(error, "EXROM") != NULL) {
    return "refused-mode";
  }
  if (strstr(error, "CHIP") != NULL) {
    return "refused-chip";
  }
  if (strstr(error, "header") != NULL) {
    return "refused-header";
  }
  if (strstr(error, "version") != NULL) {
    return "refused-version";
  }
  return "refused-chip";
}

static int matrix_case(const char *name, const uint8_t *bytes, size_t size) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  const int decoded = error == NULL;
  const int refused = tag_is_refusal(tag);
  if (decoded == refused) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_ACCEPTANCE_DIVERGENCE %s (decoder=%s tag=%s)\n",
                  name, decoded ? "accepted" : error, tag);
    return 0;
  }
  if (decoded) {
    if (strcmp(layout_name(spans.layout), tag) != 0) {
      (void)fprintf(
          stderr, "FAIL: MATRIX_LAYOUT_DIVERGENCE %s (decoder=%s tag=%s)\n",
          name, layout_name(spans.layout), tag);
      return 0;
    }
  } else {
    const char *category = decode_refusal_category(error);
    if (strcmp(category, tag) != 0) {
      (void)fprintf(stderr,
                    "FAIL: MATRIX_REFUSAL_CATEGORY_DIVERGENCE %s "
                    "(decoder=%s category=%s tag=%s)\n",
                    name, error, category, tag);
      return 0;
    }
  }
  return 1;
}

int main(void) {
  uint8_t magic[MATRIX_MAGIC_DESK_BYTES];
  uint8_t pair[MATRIX_8K_BYTES];
  int passed = 1;
  build_magic_desk_crt(magic);
  passed &= require(matrix_case("type19-(0,1)", magic, sizeof(magic)),
                    "MATRIX_TYPE_FIRST_MAGIC_DESK_PAIR_HIGH");
  build_pair_crt(pair, 5U, 0U, 1U);
  passed &= require(matrix_case("type5-(0,1)", pair, sizeof(pair)),
                    "MATRIX_TYPE5_PAIR_HIGH");
  build_pair_crt(pair, 5U, 0U, 0U);
  passed &= require(matrix_case("type5-(0,0)", pair, sizeof(pair)),
                    "MATRIX_TYPE5_PAIR_LOW");
  return passed ? 0 : 1;
}
