/* Differential matrix: the extracted decoder and the sweep classifier are fed
 * the same synthetic CRT bytes and must agree on acceptance, layout and
 * refusal category. Two independent implementations, one CTest binary.
 *
 * Every case is authored in memory here. The matrix reads no corpus file and
 * shares no helper or string with either implementation; the only place the
 * two vocabularies meet is decoder_reason_to_category below. */
#include <admiral64/machine.h>

#include "cartridge_classify.h"
#include "crt_decode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MATRIX_HEADER_BYTES 64U
#define MATRIX_CHIP_HEADER_BYTES 16U
#define MATRIX_CHIP_PACKET_BYTES (MATRIX_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES)
#define MATRIX_16K_SINGLE_PACKET_BYTES \
  (MATRIX_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES)
/* Sized for the largest case the matrix builds: 65 Ocean/GS3 CHIP packets, one
 * more than GS3's accepted 64, so the 65-bank refusal is built from real bytes
 * rather than a forged size. The builder itself is static in main; a 512 KiB
 * buffer must never be a stack local. */
#define MATRIX_MAX_BYTES \
  (MATRIX_HEADER_BYTES + 65U * MATRIX_CHIP_PACKET_BYTES + 1U)

/* A synthetic CRT under construction. The builder owns every header and CHIP
 * field and the exact file length, so a truncation case is just a smaller
 * size, never a second hand-written byte array. */
typedef struct {
  uint8_t bytes[MATRIX_MAX_BYTES];
  size_t size;
} crt_builder;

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

/* Zero the builder and leave only the 64-byte CRT header present. */
static void crt_reset(crt_builder *builder) {
  memset(builder, 0, sizeof(*builder));
  builder->size = MATRIX_HEADER_BYTES;
}

/* Write the standard CRT header: signature, header size, version, hardware
 * type, EXROM/GAME and zeroed reserved bytes. */
static void crt_set_header(crt_builder *builder, uint16_t hardware_type,
                           uint8_t exrom, uint8_t game) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  memcpy(builder->bytes, signature, sizeof(signature));
  put_be32(builder->bytes + 0x10U, MATRIX_HEADER_BYTES);
  put_be16(builder->bytes + 0x14U, UINT16_C(0x0100));
  put_be16(builder->bytes + 0x16U, hardware_type);
  builder->bytes[0x18U] = exrom;
  builder->bytes[0x19U] = game;
}

/* Header knobs used by the refusal cases. */
static void crt_set_header_size(crt_builder *builder, uint32_t value) {
  put_be32(builder->bytes + 0x10U, value);
}

static void crt_set_version(crt_builder *builder, uint16_t value) {
  put_be16(builder->bytes + 0x14U, value);
}

static void crt_set_reserved_byte(crt_builder *builder, size_t index,
                                  uint8_t value) {
  builder->bytes[0x1AU + index] = value;
}

/* Append one CHIP packet. DECLARED_SIZE is the packet's declared byte count,
 * IMAGE_SIZE its declared ROM size and PAYLOAD_BYTES how many bytes actually
 * follow the 16-byte header. A full 8 KiB packet is the normal case. */
static void crt_add_chip(crt_builder *builder, uint32_t declared_size,
                         uint16_t bank, uint16_t load, uint16_t image_size,
                         size_t payload_bytes, uint8_t fill) {
  uint8_t *chip;
  if (builder->size + MATRIX_CHIP_HEADER_BYTES > MATRIX_MAX_BYTES ||
      payload_bytes >
          MATRIX_MAX_BYTES - builder->size - MATRIX_CHIP_HEADER_BYTES) {
    (void)fprintf(stderr, "FAIL: MATRIX_BUILDER_OVERFLOW\n");
    exit(1);
  }
  chip = builder->bytes + builder->size;
  memcpy(chip, "CHIP", 4U);
  put_be32(chip + 4U, declared_size);
  put_be16(chip + 8U, 0U);
  put_be16(chip + 10U, bank);
  put_be16(chip + 12U, load);
  put_be16(chip + 14U, image_size);
  memset(chip + MATRIX_CHIP_HEADER_BYTES, fill, payload_bytes);
  builder->size += MATRIX_CHIP_HEADER_BYTES + payload_bytes;
}

/* A declared-length knob for the CHIP packet at OFFSET. */
static void crt_set_chip_declared_size(crt_builder *builder, size_t offset,
                                       uint32_t value) {
  put_be32(builder->bytes + offset + 4U, value);
}

/* Field knobs for the CHIP packet at OFFSET: ROM type, declared bank and load
 * address. Each mirrors the header layout the decoder reads. */
static void crt_set_chip_rom_type(crt_builder *builder, size_t offset,
                                  uint16_t value) {
  put_be16(builder->bytes + offset + 8U, value);
}

static void crt_set_chip_bank(crt_builder *builder, size_t offset,
                              uint16_t value) {
  put_be16(builder->bytes + offset + 10U, value);
}

static void crt_set_chip_load(crt_builder *builder, size_t offset,
                              uint16_t value) {
  put_be16(builder->bytes + offset + 12U, value);
}

/* A signature knob for the CHIP packet at OFFSET, so a broken packet header
 * can be authored without rewriting the whole case. */
static void crt_set_chip_signature(crt_builder *builder, size_t offset,
                                   const char *signature) {
  memcpy(builder->bytes + offset, signature, 4U);
}

/* An image-size knob for the CHIP packet at OFFSET. */
static void crt_set_chip_image_size(crt_builder *builder, size_t offset,
                                    uint16_t value) {
  put_be16(builder->bytes + offset + 14U, value);
}

/* A hardware-type knob for the header's type field. */
static void crt_set_hardware_type(crt_builder *builder, uint16_t value) {
  put_be16(builder->bytes + 0x16U, value);
}

/* The exact file length and the trailing-byte knob. */
static void crt_set_size(crt_builder *builder, size_t size) {
  builder->size = size;
}

static void crt_append_trailing(crt_builder *builder, uint8_t value) {
  builder->bytes[builder->size] = value;
  builder->size += 1U;
}

/* Stamp the CBM80 cold-start signature and reset vector into the first ROM
 * payload, matching the retail shape the decoder expects. */
static void crt_stamp_boot(crt_builder *builder) {
  uint8_t *payload =
      builder->bytes + MATRIX_HEADER_BYTES + MATRIX_CHIP_HEADER_BYTES;
  payload[0U] = 0x09U;
  payload[1U] = 0x80U;
  payload[2U] = 0x09U;
  payload[3U] = 0x80U;
  payload[4U] = 0xC3U; /* CBM80 */
  payload[5U] = 0xC2U;
  payload[6U] = 0xCDU;
  payload[7U] = 0x38U;
  payload[8U] = 0x30U;
}

/* An 8 KiB-shaped image: one 8 KiB ROM CHIP packet at $8000 in bank 0. */
static void build_8k(crt_builder *builder, uint16_t hardware_type,
                     uint8_t exrom, uint8_t game) {
  crt_reset(builder);
  crt_set_header(builder, hardware_type, exrom, game);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 0U,
               UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0U);
  crt_stamp_boot(builder);
}

/* Magic Desk: one 8 KiB packet per declared bank, in the given packet order.
 * The order is independent of the bank numbers the packets declare. */
static void build_magic_desk(crt_builder *builder, const uint16_t *banks,
                             size_t count, uint8_t exrom, uint8_t game) {
  size_t index;
  crt_reset(builder);
  crt_set_header(builder, 19U, exrom, game);
  for (index = 0U; index < count; ++index) {
    crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, banks[index],
                 UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
                 A64_ROML_ROM_BYTES, (uint8_t)(0x10U + banks[index]));
  }
  crt_stamp_boot(builder);
}

/* Ocean: one 8 KiB packet per declared bank, in the given packet order, at
 * $8000. The order is independent of the bank numbers the packets declare. */
static void build_ocean_banks(crt_builder *builder, const uint16_t *banks,
                              size_t count, uint8_t exrom, uint8_t game) {
  size_t index;
  crt_reset(builder);
  crt_set_header(builder, 5U, exrom, game);
  for (index = 0U; index < count; ++index) {
    crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, banks[index],
                 UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
                 A64_ROML_ROM_BYTES, (uint8_t)(0x10U + banks[index]));
  }
  crt_stamp_boot(builder);
}

/* Ocean with contiguous banks 0..count-1. */
static void build_ocean(crt_builder *builder, size_t count, uint8_t exrom,
                        uint8_t game) {
  uint16_t banks[A64_CARTRIDGE_MAX_BANKS];
  size_t index;
  for (index = 0U; index < count; ++index) {
    banks[index] = (uint16_t)index;
  }
  build_ocean_banks(builder, banks, count, exrom, game);
}

/* GS3: one 8 KiB packet per declared bank, in the given packet order, at
 * $8000. */
static void build_gs3_banks(crt_builder *builder, const uint16_t *banks,
                            size_t count, uint8_t exrom, uint8_t game) {
  size_t index;
  crt_reset(builder);
  crt_set_header(builder, 15U, exrom, game);
  for (index = 0U; index < count; ++index) {
    crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, banks[index],
                 UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
                 A64_ROML_ROM_BYTES, (uint8_t)(0x10U + banks[index]));
  }
  crt_stamp_boot(builder);
}

/* GS3 with the accepted 64 contiguous banks 0..63. */
static void build_gs3(crt_builder *builder, uint8_t exrom, uint8_t game) {
  uint16_t banks[A64_CARTRIDGE_MAX_BANKS];
  size_t index;
  for (index = 0U; index < A64_CARTRIDGE_MAX_BANKS; ++index) {
    banks[index] = (uint16_t)index;
  }
  build_gs3_banks(builder, banks, A64_CARTRIDGE_MAX_BANKS, exrom, game);
}

/* Dinamic: one 8 KiB packet per declared bank, in the given packet order, at
 * $8000. The accepted shape is exactly 16 contiguous banks 0..15. */
static void build_dinamic_banks(crt_builder *builder, const uint16_t *banks,
                                size_t count, uint8_t exrom, uint8_t game) {
  size_t index;
  crt_reset(builder);
  crt_set_header(builder, 17U, exrom, game);
  for (index = 0U; index < count; ++index) {
    crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, banks[index],
                 UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
                 A64_ROML_ROM_BYTES, (uint8_t)(0x10U + banks[index]));
  }
  crt_stamp_boot(builder);
}

/* Dinamic with the accepted 16 contiguous banks 0..15. */
static void build_dinamic(crt_builder *builder, uint8_t exrom, uint8_t game) {
  uint16_t banks[16];
  size_t index;
  for (index = 0U; index < 16U; ++index) {
    banks[index] = (uint16_t)index;
  }
  build_dinamic_banks(builder, banks, 16U, exrom, game);
}

/* Zaxxon: one 4 KiB ROML packet at $8000 (bank 0) plus two 8 KiB ROMH packets
 * at $A000 (banks 0 and 1). */
static void build_zaxxon(crt_builder *builder, uint8_t exrom, uint8_t game) {
  crt_reset(builder);
  crt_set_header(builder, 18U, exrom, game);
  crt_add_chip(builder, (uint32_t)(MATRIX_CHIP_HEADER_BYTES + 4096U), 0U,
               UINT16_C(0x8000), 4096U, 4096U, 0x60U);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 0U,
               UINT16_C(0xA000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0x70U);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 1U,
               UINT16_C(0xA000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0x71U);
  crt_stamp_boot(builder);
}

/* A 16 KiB two-packet image: ROML at $8000 and ROMH at $A000. */
static void build_16k_two(crt_builder *builder) {
  crt_reset(builder);
  crt_set_header(builder, 0U, 0U, 0U);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 0U,
               UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0x11U);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 0U,
               UINT16_C(0xA000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0x22U);
  crt_stamp_boot(builder);
}

/* A 16 KiB single-packet image: one CHIP declaring 16 + 16384 bytes. */
static void build_16k_single(crt_builder *builder) {
  crt_reset(builder);
  crt_set_header(builder, 0U, 0U, 0U);
  crt_add_chip(builder, (uint32_t)MATRIX_16K_SINGLE_PACKET_BYTES, 0U,
               UINT16_C(0x8000), (uint16_t)(2U * A64_ROML_ROM_BYTES),
               2U * A64_ROML_ROM_BYTES, 0x33U);
  crt_stamp_boot(builder);
}

/* Ultimax: ROML at $8000 and ROMH at $E000. */
static void build_ultimax(crt_builder *builder) {
  crt_reset(builder);
  crt_set_header(builder, 0U, 1U, 0U);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 0U,
               UINT16_C(0x8000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0x44U);
  crt_add_chip(builder, (uint32_t)MATRIX_CHIP_PACKET_BYTES, 0U,
               UINT16_C(0xE000), (uint16_t)A64_ROML_ROM_BYTES,
               A64_ROML_ROM_BYTES, 0x55U);
  crt_stamp_boot(builder);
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

/* The test-local layout table: a decoded layout must name the same tag the
 * classifier reports. */
static int layout_matches_tag(a64_cartridge_layout layout, const char *tag) {
  return strcmp(layout_name(layout), tag) == 0;
}

/* The only place the decoder's refusal strings meet the classifier's category
 * vocabulary; this function calls no decoder or classifier helper. Only the
 * strings a matrix case can reach are named here. Every other refusal,
 * including the Dinamic and Zaxxon shape strings, falls through to refused-chip,
 * which is the tag the classifier reports for those bytes. A CHIP-level
 * truncation is a refused-chip case, not a refused-header one, so the 79-byte
 * 8 KiB case agrees. */
static const char *decoder_reason_to_category(const char *reason) {
  if (strcmp(reason, "header is truncated") == 0 ||
      strcmp(reason, "header signature is invalid") == 0 ||
      strcmp(reason, "header size must be 64 bytes") == 0) {
    return "refused-header";
  }
  if (strcmp(reason, "only CRT version 1.0 is supported") == 0) {
    return "refused-version";
  }
  /* The decoder reaches its Ultimax parser on the (1,0) pair before it names a
   * non-zero hardware type; the classifier calls that same header
   * bank-switched, so the two vocabularies must agree. */
  if (strcmp(reason, "Ultimax mode requires hardware type 0") == 0) {
    return "bank-switched";
  }
  if (strcmp(reason,
             "normal 8 KiB mode requires EXROM low and GAME high") == 0) {
    return "refused-mode";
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
    if (!layout_matches_tag(spans.layout, tag)) {
      (void)fprintf(
          stderr, "FAIL: MATRIX_LAYOUT_DIVERGENCE %s (decoder=%s tag=%s)\n",
          name, layout_name(spans.layout), tag);
      return 0;
    }
  } else {
    const char *category = decoder_reason_to_category(error);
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

/* A named-reason refusal case: the decoder must return exactly EXPECTED_REASON
 * and the classifier must tag the same bytes refused-chip. Pinning the reason
 * (not just the category) means removing or reordering a guard fails at the
 * case name instead of silently falling through to another refusal. */
static int matrix_case_reason(const char *name, const uint8_t *bytes,
                              size_t size, const char *expected_reason) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  if (error == NULL) {
    (void)fprintf(stderr, "FAIL: MATRIX_EXPECTED_REFUSAL %s (decoder=accepted)\n",
                  name);
    return 0;
  }
  if (strcmp(error, expected_reason) != 0) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_REFUSAL_REASON %s (decoder=%s expected=%s)\n",
                  name, error, expected_reason);
    return 0;
  }
  if (strcmp(tag, "refused-chip") != 0) {
    (void)fprintf(stderr, "FAIL: MATRIX_REFUSAL_TAG %s (decoder=%s tag=%s)\n",
                  name, error, tag);
    return 0;
  }
  return 1;
}

/* Run matrix_case on an exactly-sized heap block so a sanitizer sees any read
 * past the declared length. EXPECT_DECODED is the decoder verdict the case
 * asserts, so a truncation boundary that silently decodes still fails. */
static int matrix_case_exact(const char *name, const crt_builder *builder,
                             size_t size, int expect_decoded) {
  const size_t alloc = size == 0U ? 1U : size;
  uint8_t *block = malloc(alloc);
  a64_crt_spans spans = {0};
  const char *error;
  int passed;
  if (block == NULL) {
    (void)fprintf(stderr, "FAIL: MATRIX_EXACT_ALLOC %s\n", name);
    exit(1);
  }
  memcpy(block, builder->bytes, size);
  error = a64_parse_crt(block, size, &spans);
  passed = matrix_case(name, block, size);
  if (((error == NULL) ? 1 : 0) != expect_decoded) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_EXACT_VERDICT %s (decoder=%s expected=%s)\n",
                  name, error == NULL ? "accepted" : error,
                  expect_decoded ? "accepted" : "refused");
    passed = 0;
  }
  free(block);
  return passed;
}

/* The type arm must precede the EXROM/GAME pair: a type-19 image declaring
 * (0,1) is Magic Desk even though the pair alone selects the 8 KiB route. */
static int type_first_magic_desk_pair_high(const char *name,
                                           const uint8_t *bytes, size_t size) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  if (error != NULL || spans.layout != A64_CARTRIDGE_LAYOUT_MAGIC_DESK ||
      strcmp(tag, "magic-desk") != 0) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_TYPE_FIRST_MAGIC_DESK_PAIR_HIGH %s "
                  "(decoder=%s layout=%s tag=%s)\n",
                  name, error == NULL ? "accepted" : error,
                  layout_name(spans.layout), tag);
    return 0;
  }
  return 1;
}

/* The type arm must precede the EXROM/GAME pair: a type-5 image declaring
 * (0,1) is Ocean even though the pair alone selects the 8 KiB route. */
static int type_first_ocean_pair_high(const char *name, const uint8_t *bytes,
                                      size_t size) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  if (error != NULL || spans.layout != A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1 ||
      strcmp(tag, "ocean") != 0) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_TYPE_FIRST_OCEAN_PAIR_HIGH %s "
                  "(decoder=%s layout=%s tag=%s)\n",
                  name, error == NULL ? "accepted" : error,
                  layout_name(spans.layout), tag);
    return 0;
  }
  return 1;
}

/* A type-15 image declaring (0,1) is GS3, not the 8 KiB route. */
static int type_first_gs3_pair_high(const char *name, const uint8_t *bytes,
                                    size_t size) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  if (error != NULL || spans.layout != A64_CARTRIDGE_LAYOUT_GS3 ||
      strcmp(tag, "gs3") != 0) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_TYPE_FIRST_GS3_PAIR_HIGH %s "
                  "(decoder=%s layout=%s tag=%s)\n",
                  name, error == NULL ? "accepted" : error,
                  layout_name(spans.layout), tag);
    return 0;
  }
  return 1;
}

/* A type-17 image declaring (0,1) is Dinamic, not the 8 KiB route. */
static int type_first_dinamic_pair_high(const char *name,
                                        const uint8_t *bytes, size_t size) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  if (error != NULL || spans.layout != A64_CARTRIDGE_LAYOUT_DINAMIC ||
      strcmp(tag, "dinamic") != 0) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_TYPE_FIRST_DINAMIC_PAIR_HIGH %s "
                  "(decoder=%s layout=%s tag=%s)\n",
                  name, error == NULL ? "accepted" : error,
                  layout_name(spans.layout), tag);
    return 0;
  }
  return 1;
}

/* A type-18 image declaring (0,0) is Zaxxon, not the 16 KiB route. */
static int type_first_zaxxon_pair_low(const char *name, const uint8_t *bytes,
                                      size_t size) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  const char *tag = a64_classify_crt_bytes(bytes, size);
  if (error != NULL || spans.layout != A64_CARTRIDGE_LAYOUT_ZAXXON ||
      strcmp(tag, "zaxxon") != 0) {
    (void)fprintf(stderr,
                  "FAIL: MATRIX_TYPE_FIRST_ZAXXON_PAIR_LOW %s "
                  "(decoder=%s layout=%s tag=%s)\n",
                  name, error == NULL ? "accepted" : error,
                  layout_name(spans.layout), tag);
    return 0;
  }
  return 1;
}

int main(void) {
  static const uint16_t banked_types[] = {5U, 15U, 17U, 18U};
  static const uint16_t magic_two[] = {0U, 1U};
  static const uint16_t magic_three[] = {0U, 1U, 2U};
  static const uint16_t magic_three_out_of_order[] = {2U, 0U, 1U};
  static const uint16_t magic_four_out_of_order[] = {3U, 1U, 0U, 2U};
  static const uint16_t magic_duplicate[] = {0U, 0U, 1U};
  static const uint16_t magic_gap[] = {0U, 2U};
  static const uint16_t magic_bank_64[] = {0U, 64U};
  static const uint16_t ocean_duplicate[] = {0U, 0U, 1U, 2U};
  static const uint16_t ocean_gap[] = {0U, 1U, 3U, 4U};
  /* Sixteen Dinamic packets with bank 0 twice and bank 15 missing, and a
   * gapped sequence that skips bank 15 and includes bank 16. */
  static const uint16_t dinamic_duplicate[] = {
      0U, 0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U, 12U, 13U, 14U};
  static const uint16_t dinamic_gap[] = {
      0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U, 12U, 13U, 14U, 16U};
  /* The boundary just above the accepted 0..15 run, and the first bank past
   * the 64-entry seen[]/banks[] cap. */
  static const uint16_t dinamic_bank_17[] = {
      0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U, 12U, 13U, 14U, 17U};
  static const uint16_t dinamic_bank_64[] = {
      0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U, 10U, 11U, 12U, 13U, 14U, 64U};
  /* A 512 KiB builder is static, never a stack local. */
  static crt_builder builder;
  int passed = 1;

  /* Truncation and header refusals. */
  crt_reset(&builder);
  crt_set_size(&builder, 0U);
  passed &= matrix_case("size-0", builder.bytes, builder.size);
  crt_reset(&builder);
  crt_set_size(&builder, 1U);
  passed &= matrix_case("size-1", builder.bytes, builder.size);
  crt_reset(&builder);
  crt_set_size(&builder, 63U);
  passed &= matrix_case("size-63", builder.bytes, builder.size);
  crt_reset(&builder);
  crt_set_size(&builder, 64U); /* zeroed header: bad signature */
  passed &= matrix_case("bad-signature-64", builder.bytes, builder.size);

  build_8k(&builder, 0U, 0U, 1U);
  crt_set_header_size(&builder, 65U);
  passed &= matrix_case("header-size-65", builder.bytes, builder.size);

  build_8k(&builder, 0U, 0U, 1U);
  crt_set_version(&builder, UINT16_C(0x0200));
  passed &= matrix_case("version-2.0", builder.bytes, builder.size);

  /* 79, 80 and 8271 bytes are shorter than the accepted 8272-byte 8 KiB
   * boundary; 8272 with a non-zero reserved header byte is refused too. */
  build_8k(&builder, 0U, 0U, 1U);
  crt_set_size(&builder, 79U);
  passed &= matrix_case("size-79", builder.bytes, builder.size);
  build_8k(&builder, 0U, 0U, 1U);
  crt_set_size(&builder, 80U);
  passed &= matrix_case("size-80", builder.bytes, builder.size);
  build_8k(&builder, 0U, 0U, 1U);
  crt_set_size(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES - 1U);
  passed &= matrix_case("size-8271", builder.bytes, builder.size);
  build_8k(&builder, 0U, 0U, 1U);
  crt_set_reserved_byte(&builder, 0U, 1U);
  passed &= matrix_case("reserved-nonzero", builder.bytes, builder.size);

  /* Declared-length refusals: a packet declaring 8209 bytes and a 8208-byte
   * packet with one trailing byte are distinct cases. */
  build_8k(&builder, 0U, 0U, 1U);
  crt_set_chip_declared_size(&builder, MATRIX_HEADER_BYTES,
                             (uint32_t)MATRIX_CHIP_PACKET_BYTES + 1U);
  passed &= matrix_case("declared-8209", builder.bytes, builder.size);
  build_8k(&builder, 0U, 0U, 1U);
  crt_append_trailing(&builder, 0xAAU);
  passed &= matrix_case("trailing-byte", builder.bytes, builder.size);

  /* Types 5, 15, 17 and 18 reach their own parsers on every pair value, so a
   * one-CHIP image of any of them is refused by that parser's reason and
   * tagged refused-chip. A one-CHIP type-17 shape is refused by the Dinamic
   * count reason; a one-CHIP type-18 shape declares an 8208-byte ROML, so it
   * is refused by the Zaxxon 8 KiB-ROML-variant reason before the shape fields
   * are read. The loop itself is unchanged. */
  {
    size_t index;
    for (index = 0U; index < sizeof(banked_types) / sizeof(banked_types[0]);
         ++index) {
      char name[32];
      build_8k(&builder, banked_types[index], 0U, 1U);
      (void)snprintf(name, sizeof(name), "type%u-(0,1)",
                     (unsigned)banked_types[index]);
      passed &= matrix_case(name, builder.bytes, builder.size);
      build_8k(&builder, banked_types[index], 0U, 0U);
      (void)snprintf(name, sizeof(name), "type%u-(0,0)",
                     (unsigned)banked_types[index]);
      passed &= matrix_case(name, builder.bytes, builder.size);
      build_8k(&builder, banked_types[index], 1U, 0U);
      (void)snprintf(name, sizeof(name), "type%u-(1,0)",
                     (unsigned)banked_types[index]);
      passed &= matrix_case(name, builder.bytes, builder.size);
    }
  }

  /* Every existing accepted layout. */
  build_8k(&builder, 0U, 0U, 1U);
  passed &= matrix_case("valid-8k", builder.bytes, builder.size);

  build_16k_two(&builder);
  passed &= matrix_case("valid-16k-two", builder.bytes, builder.size);

  build_16k_single(&builder);
  passed &= matrix_case("valid-16k-single", builder.bytes, builder.size);

  build_ultimax(&builder);
  passed &= matrix_case("valid-ultimax", builder.bytes, builder.size);

  /* Magic Desk accepts 2, 3 and 4 contiguous banks in any packet order. */
  build_magic_desk(&builder, magic_two, 2U, 0U, 1U);
  passed &= matrix_case("magic-desk-2", builder.bytes, builder.size);

  build_magic_desk(&builder, magic_three, 3U, 0U, 1U);
  passed &= matrix_case("magic-desk-3", builder.bytes, builder.size);

  build_magic_desk(&builder, magic_three_out_of_order, 3U, 0U, 1U);
  passed &= matrix_case("magic-desk-3-out-of-order", builder.bytes,
                        builder.size);

  build_magic_desk(&builder, magic_four_out_of_order, 4U, 0U, 1U);
  passed &= matrix_case("magic-desk-4-out-of-order", builder.bytes,
                        builder.size);

  /* A duplicate bank, a gapped sequence and bank 64 are refused by both. */
  build_magic_desk(&builder, magic_duplicate, 3U, 0U, 1U);
  passed &= matrix_case("magic-desk-duplicate", builder.bytes, builder.size);

  build_magic_desk(&builder, magic_gap, 2U, 0U, 1U);
  passed &= matrix_case("magic-desk-gap", builder.bytes, builder.size);

  build_magic_desk(&builder, magic_bank_64, 2U, 0U, 1U);
  passed &= matrix_case("magic-desk-bank-64", builder.bytes, builder.size);

  /* Type-first dispatch: a type-19 image declaring pair (0,1) is Magic Desk,
   * not the 8 KiB route the pair alone would select. */
  build_magic_desk(&builder, magic_three, 3U, 0U, 1U);
  passed &= type_first_magic_desk_pair_high("type19-(0,1)", builder.bytes,
                                            builder.size);

  /* Ocean accepts 4, 8 and 16 contiguous banks on both pair values; the pair
   * is ignored because the type arm runs first. */
  build_ocean(&builder, 4U, 0U, 1U);
  passed &= matrix_case("ocean-4-(0,1)", builder.bytes, builder.size);
  build_ocean(&builder, 4U, 0U, 0U);
  passed &= matrix_case("ocean-4-(0,0)", builder.bytes, builder.size);
  build_ocean(&builder, 8U, 0U, 1U);
  passed &= matrix_case("ocean-8-(0,1)", builder.bytes, builder.size);
  build_ocean(&builder, 8U, 0U, 0U);
  passed &= matrix_case("ocean-8-(0,0)", builder.bytes, builder.size);
  build_ocean(&builder, 16U, 0U, 1U);
  passed &= matrix_case("ocean-16-(0,1)", builder.bytes, builder.size);
  build_ocean(&builder, 16U, 0U, 0U);
  passed &= matrix_case("ocean-16-(0,0)", builder.bytes, builder.size);

  /* GS3 accepts exactly 64 contiguous banks on both pair values. */
  build_gs3(&builder, 0U, 1U);
  passed &= matrix_case("gs3-64-(0,1)", builder.bytes, builder.size);
  build_gs3(&builder, 0U, 0U);
  passed &= matrix_case("gs3-64-(0,0)", builder.bytes, builder.size);

  /* Dinamic and Zaxxon accept their authored shape on every pair value: the
   * type arm precedes the EXROM/GAME pair, so the declared pair is ignored. */
  build_dinamic(&builder, 0U, 1U);
  passed &= matrix_case("dinamic-(0,1)", builder.bytes, builder.size);
  build_dinamic(&builder, 0U, 0U);
  passed &= matrix_case("dinamic-(0,0)", builder.bytes, builder.size);
  build_dinamic(&builder, 1U, 0U);
  passed &= matrix_case("dinamic-(1,0)", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 1U);
  passed &= matrix_case("zaxxon-(0,1)", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  passed &= matrix_case("zaxxon-(0,0)", builder.bytes, builder.size);
  build_zaxxon(&builder, 1U, 0U);
  passed &= matrix_case("zaxxon-(1,0)", builder.bytes, builder.size);

  /* Ocean count refusals: 1, 2, 3, 5 and the 64-bank 512 KiB form. */
  build_ocean(&builder, 1U, 0U, 1U);
  passed &= matrix_case("ocean-1", builder.bytes, builder.size);
  build_ocean(&builder, 2U, 0U, 1U);
  passed &= matrix_case("ocean-2", builder.bytes, builder.size);
  build_ocean(&builder, 3U, 0U, 1U);
  passed &= matrix_case("ocean-3", builder.bytes, builder.size);
  build_ocean(&builder, 5U, 0U, 1U);
  passed &= matrix_case("ocean-5", builder.bytes, builder.size);
  build_ocean(&builder, 64U, 0U, 1U);
  passed &= matrix_case("ocean-64", builder.bytes, builder.size);

  /* GS3 count refusals: 63 and 65 banks. */
  {
    uint16_t gs3_63[A64_CARTRIDGE_MAX_BANKS];
    uint16_t gs3_65[A64_CARTRIDGE_MAX_BANKS + 1U];
    size_t index;
    for (index = 0U; index < A64_CARTRIDGE_MAX_BANKS; ++index) {
      gs3_63[index] = (uint16_t)index;
      gs3_65[index] = (uint16_t)index;
    }
    gs3_65[A64_CARTRIDGE_MAX_BANKS] = (uint16_t)A64_CARTRIDGE_MAX_BANKS;
    build_gs3_banks(&builder, gs3_63, A64_CARTRIDGE_MAX_BANKS - 1U, 0U, 1U);
    passed &= matrix_case("gs3-63", builder.bytes, builder.size);
    build_gs3_banks(&builder, gs3_65, A64_CARTRIDGE_MAX_BANKS + 1U, 0U, 1U);
    passed &= matrix_case("gs3-65", builder.bytes, builder.size);
  }

  /* Packet-level refusals: a wrong load, a wrong declared size, a wrong ROM
   * type, a duplicate bank, a gapped sequence, a non-zero reserved byte and a
   * trailing byte. */
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_chip_load(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                    UINT16_C(0x9000));
  passed &= matrix_case("ocean-wrong-load", builder.bytes, builder.size);
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_chip_declared_size(&builder, MATRIX_HEADER_BYTES,
                             (uint32_t)MATRIX_CHIP_PACKET_BYTES + 1U);
  passed &= matrix_case("ocean-wrong-declared-size", builder.bytes,
                        builder.size);
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_chip_rom_type(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                        UINT16_C(1));
  passed &= matrix_case("ocean-wrong-rom-type", builder.bytes, builder.size);
  build_ocean_banks(&builder, ocean_duplicate, 4U, 0U, 1U);
  passed &= matrix_case("ocean-duplicate", builder.bytes, builder.size);
  build_ocean_banks(&builder, ocean_gap, 4U, 0U, 1U);
  passed &= matrix_case("ocean-gap", builder.bytes, builder.size);
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_reserved_byte(&builder, 0U, 1U);
  passed &= matrix_case("ocean-reserved-nonzero", builder.bytes, builder.size);
  build_ocean(&builder, 4U, 0U, 1U);
  crt_append_trailing(&builder, 0xAAU);
  passed &= matrix_case("ocean-trailing-byte", builder.bytes, builder.size);

  build_gs3(&builder, 0U, 1U);
  crt_set_chip_load(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                    UINT16_C(0x9000));
  passed &= matrix_case("gs3-wrong-load", builder.bytes, builder.size);
  build_gs3(&builder, 0U, 1U);
  crt_set_chip_rom_type(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                        UINT16_C(1));
  passed &= matrix_case("gs3-wrong-rom-type", builder.bytes, builder.size);
  build_gs3(&builder, 0U, 1U);
  crt_set_reserved_byte(&builder, 0U, 1U);
  passed &= matrix_case("gs3-reserved-nonzero", builder.bytes, builder.size);
  build_gs3(&builder, 0U, 1U);
  crt_append_trailing(&builder, 0xAAU);
  passed &= matrix_case("gs3-trailing-byte", builder.bytes, builder.size);

  /* Dinamic refusals: 15 and 17 banks, a duplicate bank, a gap, a wrong load,
   * a wrong declared size, a wrong image size, a non-zero ROM type, a reserved
   * byte and a trailing byte. */
  {
    uint16_t dinamic_15[16];
    uint16_t dinamic_17[17];
    size_t index;
    for (index = 0U; index < 15U; ++index) {
      dinamic_15[index] = (uint16_t)index;
    }
    for (index = 0U; index < 17U; ++index) {
      dinamic_17[index] = (uint16_t)index;
    }
    build_dinamic_banks(&builder, dinamic_15, 15U, 0U, 1U);
    passed &= matrix_case("dinamic-15-banks", builder.bytes, builder.size);
    build_dinamic_banks(&builder, dinamic_17, 17U, 0U, 1U);
    passed &= matrix_case("dinamic-17-banks", builder.bytes, builder.size);
  }
  build_dinamic_banks(&builder, dinamic_duplicate, 16U, 0U, 1U);
  passed &= matrix_case("dinamic-duplicate-bank", builder.bytes, builder.size);
  build_dinamic_banks(&builder, dinamic_gap, 16U, 0U, 1U);
  passed &= matrix_case("dinamic-gap", builder.bytes, builder.size);
  /* Bank 17 is in range but outside the accepted run (a gap); bank 64 is the
   * first value past the 64-entry array cap and must be refused by name before
   * the parser indexes seen[] or banks[]. */
  build_dinamic_banks(&builder, dinamic_bank_17, 16U, 0U, 1U);
  passed &= matrix_case_reason("dinamic-bank-17", builder.bytes, builder.size,
                               "Dinamic ROM CHIP bank sequence has a gap");
  build_dinamic_banks(&builder, dinamic_bank_64, 16U, 0U, 1U);
  passed &= matrix_case_reason("dinamic-bank-64", builder.bytes, builder.size,
                               "Dinamic ROM CHIP bank must be below 64");
  build_dinamic(&builder, 0U, 1U);
  crt_set_chip_load(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                    UINT16_C(0x9000));
  passed &= matrix_case("dinamic-wrong-load", builder.bytes, builder.size);
  build_dinamic(&builder, 0U, 1U);
  crt_set_chip_declared_size(&builder, MATRIX_HEADER_BYTES,
                             (uint32_t)MATRIX_CHIP_PACKET_BYTES + 1U);
  passed &=
      matrix_case("dinamic-wrong-declared-size", builder.bytes, builder.size);
  build_dinamic(&builder, 0U, 1U);
  /* No image-size knob: patch the first packet's image-size field directly. */
  put_be16(builder.bytes + MATRIX_HEADER_BYTES + 14U,
           (uint16_t)(A64_ROML_ROM_BYTES - 1U));
  passed &= matrix_case("dinamic-wrong-image-size", builder.bytes, builder.size);
  build_dinamic(&builder, 0U, 1U);
  crt_set_chip_rom_type(&builder, MATRIX_HEADER_BYTES, UINT16_C(1));
  passed &= matrix_case("dinamic-wrong-rom-type", builder.bytes, builder.size);
  build_dinamic(&builder, 0U, 1U);
  crt_set_reserved_byte(&builder, 0U, 1U);
  passed &= matrix_case("dinamic-reserved-nonzero", builder.bytes,
                        builder.size);
  build_dinamic(&builder, 0U, 1U);
  crt_append_trailing(&builder, 0xAAU);
  passed &= matrix_case("dinamic-trailing-byte", builder.bytes, builder.size);

  /* Zaxxon refusals: the 8 KiB-ROML variant, a wrong first-chip load, declared
   * size, image size and bank, a ROMH bank above 1, a duplicate ROMH bank, a
   * reserved byte and a trailing byte. */
  build_zaxxon(&builder, 0U, 0U);
  crt_set_chip_declared_size(&builder, MATRIX_HEADER_BYTES,
                             (uint32_t)MATRIX_CHIP_PACKET_BYTES);
  put_be16(builder.bytes + MATRIX_HEADER_BYTES + 14U,
           (uint16_t)A64_ROML_ROM_BYTES);
  passed &= matrix_case("zaxxon-8k-roml-variant", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_set_chip_load(&builder, MATRIX_HEADER_BYTES, UINT16_C(0x9000));
  passed &= matrix_case("zaxxon-wrong-first-load", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_set_chip_declared_size(&builder, MATRIX_HEADER_BYTES, 4111U);
  passed &= matrix_case("zaxxon-wrong-declared-size", builder.bytes,
                        builder.size);
  build_zaxxon(&builder, 0U, 0U);
  put_be16(builder.bytes + MATRIX_HEADER_BYTES + 14U, 4095U);
  passed &= matrix_case("zaxxon-wrong-image-size", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_set_chip_bank(&builder, MATRIX_HEADER_BYTES, 1U);
  passed &= matrix_case("zaxxon-first-bank-1", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_set_chip_bank(&builder, MATRIX_HEADER_BYTES +
                                  (MATRIX_CHIP_HEADER_BYTES + 4096U) +
                                  MATRIX_CHIP_PACKET_BYTES,
                    2U);
  passed &= matrix_case("zaxxon-romh-bank-2", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_set_chip_bank(&builder, MATRIX_HEADER_BYTES +
                                  (MATRIX_CHIP_HEADER_BYTES + 4096U) +
                                  MATRIX_CHIP_PACKET_BYTES,
                    0U);
  passed &= matrix_case("zaxxon-romh-duplicate", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_set_reserved_byte(&builder, 0U, 1U);
  passed &= matrix_case("zaxxon-reserved-nonzero", builder.bytes, builder.size);
  build_zaxxon(&builder, 0U, 0U);
  crt_append_trailing(&builder, 0xAAU);
  passed &= matrix_case("zaxxon-trailing-byte", builder.bytes, builder.size);

  /* Each ROMH packet field has its own named witness. Mutating the second
   * ROMH packet leaves the first one valid, so the parser reaches the guard
   * under test instead of an earlier ROML or first-ROMH refusal. */
  {
    const size_t romh_second = MATRIX_HEADER_BYTES +
                               (MATRIX_CHIP_HEADER_BYTES + 4096U) +
                               MATRIX_CHIP_PACKET_BYTES;
    build_zaxxon(&builder, 0U, 0U);
    crt_set_chip_signature(&builder, romh_second, "XHIP");
    passed &= matrix_case_reason("zaxxon-romh-signature", builder.bytes,
                                 builder.size,
                                 "Zaxxon ROMH ROM CHIP packet is missing");
    build_zaxxon(&builder, 0U, 0U);
    crt_set_chip_declared_size(&builder, romh_second,
                               (uint32_t)MATRIX_CHIP_PACKET_BYTES + 1U);
    passed &= matrix_case_reason(
        "zaxxon-romh-declared-size", builder.bytes, builder.size,
        "Zaxxon ROMH ROM CHIP packet must declare 8192 bytes");
    build_zaxxon(&builder, 0U, 0U);
    crt_set_chip_rom_type(&builder, romh_second, UINT16_C(1));
    passed &= matrix_case_reason(
        "zaxxon-romh-rom-type", builder.bytes, builder.size,
        "Zaxxon ROMH ROM CHIP packet must use ROM type");
    build_zaxxon(&builder, 0U, 0U);
    crt_set_chip_load(&builder, romh_second, UINT16_C(0x9000));
    passed &= matrix_case_reason(
        "zaxxon-romh-load", builder.bytes, builder.size,
        "Zaxxon ROMH ROM CHIP packet must load at $A000");
    build_zaxxon(&builder, 0U, 0U);
    crt_set_chip_image_size(&builder, romh_second,
                            (uint16_t)(A64_ROML_ROM_BYTES - 1U));
    passed &= matrix_case_reason(
        "zaxxon-romh-image-size", builder.bytes, builder.size,
        "Zaxxon ROMH ROM CHIP packet must hold 8192 bytes");
  }

  /* Exact-size truncation boundaries. The full lengths decode; every shorter
   * length is refused. matrix_case_exact copies the first SIZE bytes into an
   * exactly-sized heap block so a sanitizer sees any read past the length. */
  {
    static const size_t dinamic_truncations[] = {0U, 1U, 63U, 64U,
                                                 79U, 80U, 131391U};
    static const size_t zaxxon_truncations[] = {0U, 1U, 63U, 64U,
                                                79U, 80U, 20591U};
    size_t index;
    build_dinamic(&builder, 0U, 1U);
    for (index = 0U;
         index < sizeof(dinamic_truncations) / sizeof(dinamic_truncations[0]);
         ++index) {
      char name[40];
      (void)snprintf(name, sizeof(name), "dinamic-truncated-%zu",
                     dinamic_truncations[index]);
      passed &=
          matrix_case_exact(name, &builder, dinamic_truncations[index], 0);
    }
    passed &= matrix_case_exact("dinamic-exact-131392", &builder, 131392U, 1);
    build_zaxxon(&builder, 0U, 0U);
    for (index = 0U;
         index < sizeof(zaxxon_truncations) / sizeof(zaxxon_truncations[0]);
         ++index) {
      char name[40];
      (void)snprintf(name, sizeof(name), "zaxxon-truncated-%zu",
                     zaxxon_truncations[index]);
      passed &= matrix_case_exact(name, &builder, zaxxon_truncations[index], 0);
    }
    passed &= matrix_case_exact("zaxxon-exact-20592", &builder, 20592U, 1);
  }

  /* Truncation boundaries: a type-5 image cut inside the first CHIP header and
   * a type-15 image one byte short of the exact 64-bank length. */
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_size(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_HEADER_BYTES);
  passed &= matrix_case("ocean-truncated-80", builder.bytes, builder.size);
  build_gs3(&builder, 0U, 1U);
  crt_set_size(&builder, 525375U);
  passed &= matrix_case("gs3-truncated-525375", builder.bytes, builder.size);

  /* An Ocean packet at $A000 is refused: the project accepts $8000 only. */
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_chip_load(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                    UINT16_C(0xA000));
  passed &= matrix_case("ocean-load-a000", builder.bytes, builder.size);

  /* One declared packet size of 8193 in a four-bank Ocean image is refused. */
  build_ocean(&builder, 4U, 0U, 1U);
  crt_set_chip_declared_size(&builder, MATRIX_HEADER_BYTES,
                             (uint32_t)MATRIX_CHIP_PACKET_BYTES + 1U);
  passed &= matrix_case("ocean-declared-8193", builder.bytes, builder.size);

  /* A type-15 image declaring bank 64 indexes past the 64-bank cap and is
   * refused before the parser writes the fixed array. */
  build_gs3(&builder, 0U, 1U);
  crt_set_chip_bank(&builder, MATRIX_HEADER_BYTES + MATRIX_CHIP_PACKET_BYTES,
                    (uint16_t)A64_CARTRIDGE_MAX_BANKS);
  passed &= matrix_case("gs3-bank-64", builder.bytes, builder.size);

  /* Legacy type-5 anchors: a 16 KiB two-packet base and an Ultimax base
   * mutated to hardware type 5 both reach the Ocean parser, which refuses the
   * two-bank count, and the classifier tags refused-chip. */
  build_16k_two(&builder);
  crt_set_hardware_type(&builder, 5U);
  passed &= matrix_case("legacy-16k-as-type5", builder.bytes, builder.size);
  build_ultimax(&builder);
  crt_set_hardware_type(&builder, 5U);
  passed &= matrix_case("legacy-ultimax-as-type5", builder.bytes, builder.size);

  /* Type-first dispatch for the two new arms: a type-5 or type-15 image
   * declaring pair (0,1) is Ocean or GS3, not the 8 KiB route. */
  build_ocean(&builder, 4U, 0U, 1U);
  passed &= type_first_ocean_pair_high("type5-(0,1)", builder.bytes,
                                       builder.size);
  build_gs3(&builder, 0U, 1U);
  passed &= type_first_gs3_pair_high("type15-(0,1)", builder.bytes,
                                     builder.size);

  /* Type-first dispatch for the Dinamic and Zaxxon arms: a type-17 image
   * declaring (0,1) is Dinamic and a type-18 image declaring (0,0) is Zaxxon,
   * not the 8 KiB or 16 KiB route. */
  build_dinamic(&builder, 0U, 1U);
  passed &= type_first_dinamic_pair_high("type17-(0,1)", builder.bytes,
                                         builder.size);
  build_zaxxon(&builder, 0U, 0U);
  passed &= type_first_zaxxon_pair_low("type18-(0,0)", builder.bytes,
                                       builder.size);

  return passed ? 0 : 1;
}
