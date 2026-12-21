#include "crt_decode.h"

#include <string.h>

#define A64_LIBRETRO_CRT_HEADER_BYTES 64U
#define A64_LIBRETRO_CRT_CHIP_HEADER_BYTES 16U
#define A64_LIBRETRO_CRT_8K_BYTES \
  (A64_LIBRETRO_CRT_HEADER_BYTES + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + \
   A64_ROML_ROM_BYTES)
#define A64_LIBRETRO_CRT_16K_BYTES                          \
  (A64_LIBRETRO_CRT_HEADER_BYTES +                          \
   2U * (A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES))
#define A64_LIBRETRO_CRT_16K_SINGLE_BYTES                  \
  (A64_LIBRETRO_CRT_HEADER_BYTES +                         \
   A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES)
#define A64_LIBRETRO_CRT_DINAMIC_BANK_COUNT 16U
#define A64_LIBRETRO_CRT_ZAXXON_ROML_BYTES 4096U
#define A64_LIBRETRO_CRT_ZAXXON_BYTES                                    \
  (A64_LIBRETRO_CRT_HEADER_BYTES +                                       \
   A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_LIBRETRO_CRT_ZAXXON_ROML_BYTES + \
   2U * (A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES))

static uint16_t a64_read_be16(const uint8_t *bytes) {
  return (uint16_t)(((uint16_t)bytes[0] << 8U) | (uint16_t)bytes[1]);
}

static uint32_t a64_read_be32(const uint8_t *bytes) {
  return ((uint32_t)bytes[0] << 24U) | ((uint32_t)bytes[1] << 16U) |
         ((uint32_t)bytes[2] << 8U) | (uint32_t)bytes[3];
}

static int a64_bytes_are_zero(const uint8_t *bytes, size_t size) {
  size_t index;
  for (index = 0U; index < size; ++index) {
    if (bytes[index] != 0U) {
      return 0;
    }
  }
  return 1;
}

/* EXROM low / GAME high: one 8 KiB ROML packet at $8000 in bank 0. */
static const char *a64_parse_crt_8k(const uint8_t *data, size_t size,
                                    a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t second_chip = A64_LIBRETRO_CRT_HEADER_BYTES +
                             A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                             A64_ROML_ROM_BYTES;
  uint32_t chip_packet_size;
  uint16_t rom_size;
  if (a64_read_be16(data + 0x16U) != 0U) {
    return "only normal hardware type 0 is supported";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "reserved header bytes must be zero";
  }
  if (size < A64_LIBRETRO_CRT_HEADER_BYTES +
                 A64_LIBRETRO_CRT_CHIP_HEADER_BYTES) {
    return "ROM CHIP header is truncated";
  }
  if (memcmp(data + A64_LIBRETRO_CRT_HEADER_BYTES, chip_signature,
             sizeof(chip_signature)) != 0) {
    return "single ROM CHIP packet is missing";
  }
  chip_packet_size =
      a64_read_be32(data + A64_LIBRETRO_CRT_HEADER_BYTES + 4U);
  if (chip_packet_size != A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                              A64_ROML_ROM_BYTES) {
    return "ROM CHIP packet must contain exactly 8192 bytes";
  }
  if (a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 8U) != 0U) {
    return "ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 10U) != 0U) {
    return "only ROM bank 0 is supported";
  }
  if (a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 12U) !=
      UINT16_C(0x8000)) {
    return "ROM CHIP packet must load at $8000";
  }
  rom_size = a64_read_be16(data + A64_LIBRETRO_CRT_HEADER_BYTES + 14U);
  if ((size_t)rom_size != A64_ROML_ROM_BYTES) {
    return "ROM CHIP image size must be 8192 bytes";
  }
  /* A second CHIP header in the high slot means the file is a 16 KiB image:
   * report the GAME-high cause rather than the trailing-data string. */
  if (size >= second_chip + sizeof(chip_signature) &&
      memcmp(data + second_chip, chip_signature, sizeof(chip_signature)) == 0) {
    return "16 KiB mode requires EXROM low and GAME low";
  }
  if (size != A64_LIBRETRO_CRT_8K_BYTES) {
    return "expected one ROM CHIP packet and no trailing data";
  }
  out->roml = data + A64_LIBRETRO_CRT_HEADER_BYTES +
              A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_ROML_8K;
  return NULL;
}

/* EXROM low / GAME low: one 16 KiB ROM CHIP packet at $8000. The first half
 * is ROML and the second half is ROMH. The declared packet size, never the
 * packet count, is what selects this shape: an 8 KiB GAME-low image declares
 * 8208 bytes and stays refused by the two-packet branch. */
static const char *a64_parse_crt_16k_single(const uint8_t *data, size_t size,
                                            a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t chip = A64_LIBRETRO_CRT_HEADER_BYTES;
  const uint32_t packet_size =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES;
  if (size < A64_LIBRETRO_CRT_16K_SINGLE_BYTES) {
    return "16 KiB single ROM CHIP packet is truncated";
  }
  if (memcmp(data + chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + chip + 4U) != packet_size) {
    return "16 KiB single ROM CHIP packet is truncated";
  }
  if (a64_read_be16(data + chip + 8U) != 0U) {
    return "ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + chip + 10U) != 0U) {
    return "only ROM bank 0 is supported";
  }
  if (a64_read_be16(data + chip + 12U) != UINT16_C(0x8000)) {
    return "16 KiB mode requires the single ROM CHIP at $8000";
  }
  if ((size_t)a64_read_be16(data + chip + 14U) !=
      2U * A64_ROML_ROM_BYTES) {
    return "16 KiB mode requires the single ROM CHIP to hold 16384 bytes";
  }
  if (size != A64_LIBRETRO_CRT_16K_SINGLE_BYTES) {
    return "expected one 16 KiB ROM CHIP packet and no trailing data";
  }
  out->roml = data + chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh = out->roml + A64_ROML_ROM_BYTES;
  out->layout = A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K;
  return NULL;
}

/* Magic Desk: hardware type 19 selects this layout and the EXROM/GAME pair is
 * ignored, matching VICE. The ROM CHIP packets are assembled into an ordered
 * bank array indexed by the declared bank number, never by packet order. Every bound is checked before the fixed
 * banks[] and seen[] arrays are touched: the machine's 64-bank cap runs only
 * after the image exists, so this parser's own check is the load-bearing one.
 * A declared bank of 63 is the highest accepted; 64 and above are refused. */
static const char *a64_parse_crt_magic_desk(const uint8_t *data, size_t size,
                                            a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t header = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t chip_header = A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  const uint32_t packet_bytes =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  uint8_t seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset = header;
  size_t highest = 0U;
  size_t bank_count;
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Magic Desk reserved header bytes must be zero";
  }
  if (size < header + chip_header) {
    return "Magic Desk cartridge is truncated";
  }
  memset(seen, 0, sizeof(seen));
  while (offset + chip_header <= size) {
    uint16_t bank;
    if (memcmp(data + offset, chip_signature, sizeof(chip_signature)) != 0) {
      return "Magic Desk ROM CHIP packet is missing";
    }
    if (a64_read_be32(data + offset + 4U) != packet_bytes) {
      return "Magic Desk ROM CHIP packet must declare 8192 bytes";
    }
    if (a64_read_be16(data + offset + 8U) != 0U) {
      return "Magic Desk ROM CHIP packet must use ROM type";
    }
    bank = a64_read_be16(data + offset + 10U);
    /* Check the declared bank before indexing the fixed arrays: a file could
     * otherwise select seen[65535] or banks[65535]. */
    if ((size_t)bank >= A64_CARTRIDGE_MAX_BANKS) {
      return "Magic Desk ROM CHIP bank must be below 64";
    }
    if (seen[bank] != 0U) {
      return "Magic Desk ROM CHIP bank appears more than once";
    }
    if ((size_t)a64_read_be16(data + offset + 14U) != A64_ROML_ROM_BYTES ||
        offset + chip_header + A64_ROML_ROM_BYTES > size) {
      return "Magic Desk ROM CHIP packet must hold 8192 bytes";
    }
    banks[bank].data = data + offset + chip_header;
    banks[bank].size_bytes = A64_ROML_ROM_BYTES;
    seen[bank] = 1U;
    if ((size_t)bank > highest) {
      highest = (size_t)bank;
    }
    offset += chip_header + A64_ROML_ROM_BYTES;
  }
  if (offset != size) {
    return "expected Magic Desk ROM CHIP packets and no trailing data";
  }
  bank_count = highest + 1U;
  if (bank_count < 2U) {
    return "Magic Desk requires at least two ROM CHIP banks";
  }
  {
    size_t index;
    for (index = 0U; index < bank_count; ++index) {
      if (seen[index] == 0U) {
        return "Magic Desk ROM CHIP bank sequence has a gap";
      }
    }
  }
  out->roml = banks[0].data;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_MAGIC_DESK;
  out->bank_count = bank_count;
  {
    size_t index;
    for (index = 0U; index < bank_count; ++index) {
      out->banks[index] = banks[index];
    }
  }
  return NULL;
}

/* Ocean type 1: hardware type 5 selects this layout and the EXROM/GAME pair is
 * ignored, matching VICE. The project accepts exactly 4, 8 or 16 contiguous
 * 8 KiB ROM CHIP banks at $8000; the 64-CHIP 512 KiB form and every other
 * shape are refused by name. VICE itself accepts any chip count, so this is a
 * deliberate stricter acceptance boundary. The count is derived from the exact
 * file length before any packet is read, and every field is checked before it
 * is used. */
static const char *a64_parse_crt_ocean(const uint8_t *data, size_t size,
                                       a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t header = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t chip_header = A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  const size_t packet_bytes =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  uint8_t seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset;
  size_t bank_count;
  size_t index;

  if (size < header) {
    return "Ocean cartridge is truncated";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Ocean reserved header bytes must be zero";
  }
  if ((size - header) % packet_bytes != 0U) {
    return "expected Ocean ROM CHIP packets and no trailing data";
  }
  bank_count = (size - header) / packet_bytes;
  if (bank_count == 64U) {
    return "Ocean 512 KiB form is not supported";
  }
  if (bank_count != 4U && bank_count != 8U && bank_count != 16U) {
    return "Ocean requires 4, 8 or 16 ROM CHIP banks";
  }
  memset(seen, 0, sizeof(seen));
  offset = header;
  while (offset < size) {
    uint16_t bank;
    if (memcmp(data + offset, chip_signature, sizeof(chip_signature)) != 0) {
      return "Ocean ROM CHIP packet is missing";
    }
    if (a64_read_be32(data + offset + 4U) != (uint32_t)packet_bytes) {
      return "Ocean ROM CHIP packet must declare 8192 bytes";
    }
    if (a64_read_be16(data + offset + 8U) != 0U) {
      return "Ocean ROM CHIP packet must use ROM type";
    }
    bank = a64_read_be16(data + offset + 10U);
    /* Check the declared bank before indexing the fixed arrays: a file could
     * otherwise select seen[65535] or banks[65535]. */
    if ((size_t)bank >= A64_CARTRIDGE_MAX_BANKS) {
      return "Ocean ROM CHIP bank must be below 64";
    }
    if (seen[bank] != 0U) {
      return "Ocean ROM CHIP bank appears more than once";
    }
    if (a64_read_be16(data + offset + 12U) != UINT16_C(0x8000)) {
      return "Ocean ROM CHIP packet must load at $8000";
    }
    if ((size_t)a64_read_be16(data + offset + 14U) != A64_ROML_ROM_BYTES) {
      return "Ocean ROM CHIP packet must hold 8192 bytes";
    }
    banks[bank].data = data + offset + chip_header;
    banks[bank].size_bytes = A64_ROML_ROM_BYTES;
    seen[bank] = 1U;
    offset += packet_bytes;
  }
  for (index = 0U; index < bank_count; ++index) {
    if (seen[index] == 0U) {
      return "Ocean ROM CHIP bank sequence has a gap";
    }
  }
  out->roml = banks[0].data;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1;
  out->bank_count = bank_count;
  for (index = 0U; index < bank_count; ++index) {
    out->banks[index] = banks[index];
  }
  return NULL;
}

/* GS3: hardware type 15 selects this layout and the EXROM/GAME pair is
 * ignored, matching VICE. The project accepts exactly 64 contiguous 8 KiB ROM
 * CHIP banks at $8000; VICE itself accepts any chip count at $8000, so the
 * exact-64 and contiguous-bank policy is a deliberate stricter acceptance
 * boundary. The count is derived from the exact file length before any packet
 * is read, so a 63- or 65-bank image is refused by the count reason before a
 * per-packet check, and every field is checked before it is used. */
static const char *a64_parse_crt_gs3(const uint8_t *data, size_t size,
                                     a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t header = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t chip_header = A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  const size_t packet_bytes =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  uint8_t seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset;
  size_t bank_count;
  size_t index;

  if (size < header) {
    return "GS3 cartridge is truncated";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "GS3 reserved header bytes must be zero";
  }
  if ((size - header) % packet_bytes != 0U) {
    return "expected GS3 ROM CHIP packets and no trailing data";
  }
  bank_count = (size - header) / packet_bytes;
  if (bank_count != 64U) {
    return "GS3 requires exactly 64 ROM CHIP banks";
  }
  memset(seen, 0, sizeof(seen));
  offset = header;
  while (offset < size) {
    uint16_t bank;
    if (memcmp(data + offset, chip_signature, sizeof(chip_signature)) != 0) {
      return "GS3 ROM CHIP packet is missing";
    }
    if (a64_read_be32(data + offset + 4U) != (uint32_t)packet_bytes) {
      return "GS3 ROM CHIP packet must declare 8192 bytes";
    }
    if (a64_read_be16(data + offset + 8U) != 0U) {
      return "GS3 ROM CHIP packet must use ROM type";
    }
    bank = a64_read_be16(data + offset + 10U);
    /* Check the declared bank before indexing the fixed arrays: a file could
     * otherwise select seen[65535] or banks[65535]. */
    if ((size_t)bank >= A64_CARTRIDGE_MAX_BANKS) {
      return "GS3 ROM CHIP bank must be below 64";
    }
    if (seen[bank] != 0U) {
      return "GS3 ROM CHIP bank appears more than once";
    }
    if (a64_read_be16(data + offset + 12U) != UINT16_C(0x8000)) {
      return "GS3 ROM CHIP packet must load at $8000";
    }
    if ((size_t)a64_read_be16(data + offset + 14U) != A64_ROML_ROM_BYTES) {
      return "GS3 ROM CHIP packet must hold 8192 bytes";
    }
    banks[bank].data = data + offset + chip_header;
    banks[bank].size_bytes = A64_ROML_ROM_BYTES;
    seen[bank] = 1U;
    offset += packet_bytes;
  }
  /* Defence in depth: unreachable while the exact-64 and distinct-bank rules
   * above both hold, since 64 distinct values drawn from {0..63} cover every
   * bank. Kept so a future relaxation of either rule still refuses a gap. */
  for (index = 0U; index < bank_count; ++index) {
    if (seen[index] == 0U) {
      return "GS3 ROM CHIP bank sequence has a gap";
    }
  }
  out->roml = banks[0].data;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_GS3;
  out->bank_count = bank_count;
  for (index = 0U; index < bank_count; ++index) {
    out->banks[index] = banks[index];
  }
  return NULL;
}

/* Dinamic: hardware type 17 selects this layout and the EXROM/GAME pair is
 * ignored, matching VICE. The project accepts exactly 16 contiguous 8 KiB ROM
 * CHIP banks at $8000; VICE itself accepts any chip count with bank <= 15, so
 * the exact-16 and contiguous-bank policy is a deliberate stricter acceptance
 * boundary. The count is derived from the exact file length before any packet
 * is read, so a 15- or 17-bank image is refused by the count reason before a
 * per-packet check, and every field is checked before it is used. */
static const char *a64_parse_crt_dinamic(const uint8_t *data, size_t size,
                                         a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t header = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t chip_header = A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  const size_t packet_bytes =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  uint8_t seen[A64_CARTRIDGE_MAX_BANKS];
  size_t offset;
  size_t bank_count;
  size_t index;

  if (size < header) {
    return "Dinamic cartridge is truncated";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Dinamic reserved header bytes must be zero";
  }
  if ((size - header) % packet_bytes != 0U) {
    return "expected Dinamic ROM CHIP packets and no trailing data";
  }
  bank_count = (size - header) / packet_bytes;
  if (bank_count != A64_LIBRETRO_CRT_DINAMIC_BANK_COUNT) {
    return "Dinamic requires exactly 16 ROM CHIP banks";
  }
  memset(seen, 0, sizeof(seen));
  offset = header;
  while (offset < size) {
    uint16_t bank;
    if (memcmp(data + offset, chip_signature, sizeof(chip_signature)) != 0) {
      return "Dinamic ROM CHIP packet is missing";
    }
    if (a64_read_be32(data + offset + 4U) != (uint32_t)packet_bytes) {
      return "Dinamic ROM CHIP packet must declare 8192 bytes";
    }
    if (a64_read_be16(data + offset + 8U) != 0U) {
      return "Dinamic ROM CHIP packet must use ROM type";
    }
    bank = a64_read_be16(data + offset + 10U);
    /* Check the declared bank before indexing the fixed arrays: a file could
     * otherwise select seen[65535] or banks[65535]. */
    if ((size_t)bank >= A64_CARTRIDGE_MAX_BANKS) {
      return "Dinamic ROM CHIP bank must be below 64";
    }
    if (seen[bank] != 0U) {
      return "Dinamic ROM CHIP bank appears more than once";
    }
    if (a64_read_be16(data + offset + 12U) != UINT16_C(0x8000)) {
      return "Dinamic ROM CHIP packet must load at $8000";
    }
    if ((size_t)a64_read_be16(data + offset + 14U) != A64_ROML_ROM_BYTES) {
      return "Dinamic ROM CHIP packet must hold 8192 bytes";
    }
    banks[bank].data = data + offset + chip_header;
    banks[bank].size_bytes = A64_ROML_ROM_BYTES;
    seen[bank] = 1U;
    offset += packet_bytes;
  }
  for (index = 0U; index < bank_count; ++index) {
    if (seen[index] == 0U) {
      return "Dinamic ROM CHIP bank sequence has a gap";
    }
  }
  out->roml = banks[0].data;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_DINAMIC;
  out->bank_count = bank_count;
  for (index = 0U; index < bank_count; ++index) {
    out->banks[index] = banks[index];
  }
  return NULL;
}

/* Zaxxon: hardware type 18 selects this layout and the EXROM/GAME pair is
 * ignored, matching VICE. The project accepts exactly one 4 KiB ROML ROM CHIP
 * at $8000 (bank 0) plus two 8 KiB ROMH ROM CHIPs at $A000 (banks 0 and 1).
 * VICE itself accepts a 4 KiB or an 8 KiB first chip, so the exact 4 KiB plus
 * two 8 KiB policy is a deliberate stricter acceptance boundary; the 8 KiB
 * ROML variant is refused by name. Bank 0 legitimately appears in both arrays,
 * so the ROMH uniqueness set is separate from the ROML bank check. */
static const char *a64_parse_crt_zaxxon(const uint8_t *data, size_t size,
                                        a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t header = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t chip_header = A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  const size_t roml_packet =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_LIBRETRO_CRT_ZAXXON_ROML_BYTES;
  const size_t romh_packet =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  const size_t romh_first = header + roml_packet;
  const size_t romh_second = romh_first + romh_packet;
  uint8_t seen[A64_CARTRIDGE_MAX_BANKS];
  size_t index;

  if (size < header) {
    return "Zaxxon cartridge is truncated";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Zaxxon reserved header bytes must be zero";
  }
  /* Read the first CHIP header only once the 16-byte header is present, so a
   * 64-79-byte image never reads past the file. */
  if (size < header + chip_header) {
    return "Zaxxon cartridge is truncated";
  }
  if (memcmp(data + header, chip_signature, sizeof(chip_signature)) != 0) {
    return "Zaxxon ROML ROM CHIP packet is missing";
  }
  {
    const uint32_t roml_declared = a64_read_be32(data + header + 4U);
    if (roml_declared == (uint32_t)romh_packet) {
      return "Zaxxon 8 KiB ROML variant is not supported";
    }
    if (roml_declared != (uint32_t)roml_packet) {
      return "Zaxxon ROML ROM CHIP packet must declare 4096 bytes";
    }
  }
  if (size < A64_LIBRETRO_CRT_ZAXXON_BYTES) {
    return "Zaxxon cartridge is truncated";
  }
  if (size > A64_LIBRETRO_CRT_ZAXXON_BYTES) {
    return "expected Zaxxon ROM CHIP packets and no trailing data";
  }
  if (a64_read_be16(data + header + 8U) != 0U) {
    return "Zaxxon ROML ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + header + 10U) != 0U) {
    return "Zaxxon ROML ROM CHIP bank must be 0";
  }
  if (a64_read_be16(data + header + 12U) != UINT16_C(0x8000)) {
    return "Zaxxon ROML ROM CHIP packet must load at $8000";
  }
  if ((size_t)a64_read_be16(data + header + 14U) !=
      A64_LIBRETRO_CRT_ZAXXON_ROML_BYTES) {
    return "Zaxxon ROML ROM CHIP packet must hold 4096 bytes";
  }
  memset(seen, 0, sizeof(seen));
  for (index = 0U; index < 2U; ++index) {
    const size_t offset = index == 0U ? romh_first : romh_second;
    uint16_t bank;
    if (memcmp(data + offset, chip_signature, sizeof(chip_signature)) != 0) {
      return "Zaxxon ROMH ROM CHIP packet is missing";
    }
    if (a64_read_be32(data + offset + 4U) != (uint32_t)romh_packet) {
      return "Zaxxon ROMH ROM CHIP packet must declare 8192 bytes";
    }
    if (a64_read_be16(data + offset + 8U) != 0U) {
      return "Zaxxon ROMH ROM CHIP packet must use ROM type";
    }
    bank = a64_read_be16(data + offset + 10U);
    if (bank > 1U) {
      return "Zaxxon ROMH ROM CHIP bank must be 0 or 1";
    }
    if (seen[bank] != 0U) {
      return "Zaxxon ROMH ROM CHIP bank appears more than once";
    }
    if (a64_read_be16(data + offset + 12U) != UINT16_C(0xA000)) {
      return "Zaxxon ROMH ROM CHIP packet must load at $A000";
    }
    if ((size_t)a64_read_be16(data + offset + 14U) != A64_ROML_ROM_BYTES) {
      return "Zaxxon ROMH ROM CHIP packet must hold 8192 bytes";
    }
    seen[bank] = 1U;
    out->banks[bank] =
        (a64_rom_view){data + offset + chip_header, A64_ROML_ROM_BYTES};
  }
  out->roml = data + header + chip_header;
  out->romh = NULL;
  out->layout = A64_CARTRIDGE_LAYOUT_ZAXXON;
  out->bank_count = 2U;
  return NULL;
}
/* EXROM low / GAME low: two 8 KiB ROM CHIP packets at $8000 and $A000. */
static const char *a64_parse_crt_16k(const uint8_t *data, size_t size,
                                     a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t low_chip = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t high_chip = A64_LIBRETRO_CRT_HEADER_BYTES +
                           A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                           A64_ROML_ROM_BYTES;
  const char *const two_packets =
      "16 KiB mode requires exactly two ROM CHIP packets";
  if (a64_read_be16(data + 0x16U) != 0U) {
    return "bank-switched cartridge hardware types are not supported";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "reserved header bytes must be zero";
  }
  /* The declared packet size decides, and it is read only after the length
   * check, so a short file never supplies it. The two-packet path below is
   * untouched: an 8208-byte GAME-low image still reaches its refusal. */
  if (size >= low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES &&
      memcmp(data + low_chip, chip_signature, sizeof(chip_signature)) == 0 &&
      a64_read_be32(data + low_chip + 4U) ==
          A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES) {
    return a64_parse_crt_16k_single(data, size, out);
  }
  if (size < low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES ||
      memcmp(data + low_chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + low_chip + 4U) !=
          A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES ||
      a64_read_be16(data + low_chip + 8U) != 0U) {
    return two_packets;
  }
  if (a64_read_be16(data + low_chip + 10U) != 0U) {
    return "16 KiB mode requires ROM bank 0 on both ROM CHIP packets";
  }
  if (a64_read_be16(data + low_chip + 12U) != UINT16_C(0x8000)) {
    return "16 KiB mode requires the low ROM CHIP at $8000";
  }
  if ((size_t)a64_read_be16(data + low_chip + 14U) != A64_ROML_ROM_BYTES) {
    return two_packets;
  }
  if (size < high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES ||
      memcmp(data + high_chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + high_chip + 4U) !=
          A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES ||
      a64_read_be16(data + high_chip + 8U) != 0U) {
    return two_packets;
  }
  if (a64_read_be16(data + high_chip + 10U) != 0U) {
    return "16 KiB mode requires ROM bank 0 on both ROM CHIP packets";
  }
  if (a64_read_be16(data + high_chip + 12U) != UINT16_C(0xA000)) {
    return "16 KiB mode requires the high ROM CHIP at $A000";
  }
  if ((size_t)a64_read_be16(data + high_chip + 14U) != A64_ROML_ROM_BYTES) {
    return two_packets;
  }
  if (size != A64_LIBRETRO_CRT_16K_BYTES) {
    return "expected two ROM CHIP packets and no trailing data";
  }
  out->roml =
      data + low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh =
      data + high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->layout = A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K;
  return NULL;
}

/* EXROM high / GAME low: two 8 KiB ROM CHIP packets at $8000 (ROML) and
 * $E000 (ROMH), the shape VICE's -cartultimax writes. A single 16 KiB CHIP
 * encoding is refused by name. Every read is guarded by the length check that
 * precedes it, and the total is a fixed constant, never a product of the
 * file's declared sizes. */
static const char *a64_parse_crt_ultimax(const uint8_t *data, size_t size,
                                         a64_crt_spans *out) {
  static const uint8_t chip_signature[] = {'C', 'H', 'I', 'P'};
  const size_t low_chip = A64_LIBRETRO_CRT_HEADER_BYTES;
  const size_t high_chip = A64_LIBRETRO_CRT_HEADER_BYTES +
                           A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                           A64_ROML_ROM_BYTES;
  const uint32_t rom_packet =
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  if (a64_read_be16(data + 0x16U) != 0U) {
    return "Ultimax mode requires hardware type 0";
  }
  if (!a64_bytes_are_zero(data + 0x1AU, 6U)) {
    return "Ultimax reserved header bytes must be zero";
  }
  if (size < low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES) {
    return "Ultimax cartridge is truncated";
  }
  if (memcmp(data + low_chip, chip_signature, sizeof(chip_signature)) != 0) {
    return "Ultimax ROM CHIP packet is missing";
  }
  if (a64_read_be32(data + low_chip + 4U) ==
      A64_LIBRETRO_CRT_CHIP_HEADER_BYTES + 2U * A64_ROML_ROM_BYTES) {
    return "Ultimax requires two 8 KiB ROM CHIP packets, not one 16 KiB CHIP";
  }
  if (a64_read_be32(data + low_chip + 4U) != rom_packet) {
    return "Ultimax ROM CHIP packet must contain exactly 8192 bytes";
  }
  if (a64_read_be16(data + low_chip + 8U) != 0U) {
    return "Ultimax ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + low_chip + 10U) != 0U) {
    return "Ultimax ROM CHIP packets must use bank 0";
  }
  if (a64_read_be16(data + low_chip + 12U) != UINT16_C(0x8000)) {
    return "Ultimax ROM CHIP packet must load at $8000";
  }
  if ((size_t)a64_read_be16(data + low_chip + 14U) != A64_ROML_ROM_BYTES) {
    return "Ultimax ROM CHIP packet must contain exactly 8192 bytes";
  }
  if (size < high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES ||
      memcmp(data + high_chip, chip_signature, sizeof(chip_signature)) != 0 ||
      a64_read_be32(data + high_chip + 4U) != rom_packet) {
    return "Ultimax high ROM CHIP packet is missing or wrong-sized";
  }
  if (a64_read_be16(data + high_chip + 8U) != 0U) {
    return "Ultimax high ROM CHIP packet must use ROM type";
  }
  if (a64_read_be16(data + high_chip + 10U) != 0U) {
    return "Ultimax ROM CHIP packets must use bank 0";
  }
  if (a64_read_be16(data + high_chip + 12U) != UINT16_C(0xE000)) {
    return "Ultimax high ROM CHIP packet must load at $E000";
  }
  if ((size_t)a64_read_be16(data + high_chip + 14U) != A64_ROML_ROM_BYTES) {
    return "Ultimax high ROM CHIP packet is missing or wrong-sized";
  }
  if (size != A64_LIBRETRO_CRT_HEADER_BYTES +
                  2U * (A64_LIBRETRO_CRT_CHIP_HEADER_BYTES +
                        A64_ROML_ROM_BYTES)) {
    return "expected two Ultimax ROM CHIP packets and no trailing data";
  }
  out->roml = data + low_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->romh = data + high_chip + A64_LIBRETRO_CRT_CHIP_HEADER_BYTES;
  out->layout = A64_CARTRIDGE_LAYOUT_ULTIMAX;
  return NULL;
}

/* The one production source of the banked mapper constants. The adapter builds
 * banked images from this descriptor and the native tests compare their
 * independent descriptors against it field for field. The type-17 and type-18
 * arms select the Dinamic and Zaxxon descriptors. */
int a64_crt_descriptor_for_layout(a64_cartridge_layout layout,
                                  a64_cartridge_descriptor *out) {
  a64_cartridge_descriptor descriptor = {0};
  switch (layout) {
    case A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1:
      descriptor.latch_trigger = A64_CARTRIDGE_LATCH_WRITE_VALUE;
      descriptor.latch_space = A64_CARTRIDGE_LATCH_SPACE_IO1;
      descriptor.latch_first = UINT16_C(0xDE00);
      descriptor.latch_last = UINT16_C(0xDEFF);
      descriptor.window = A64_CARTRIDGE_WINDOW_ROML_ROMH_MIRROR;
      descriptor.roml_gate = (a64_cartridge_gate){1U, 1U, 0U};
      descriptor.romh_gate = (a64_cartridge_gate){0U, 1U, 0U};
      descriptor.exrom = 0U;
      descriptor.game = 0U;
      descriptor.roml_size_bytes = UINT16_C(8192);
      descriptor.select = A64_CARTRIDGE_SELECT_MASK;
      descriptor.reset_selectors = A64_CARTRIDGE_RESET_BANK;
      descriptor.io_read_resets_bank = 0U;
      break;
    case A64_CARTRIDGE_LAYOUT_GS3:
      descriptor.latch_trigger = A64_CARTRIDGE_LATCH_WRITE_ADDRESS;
      descriptor.latch_space = A64_CARTRIDGE_LATCH_SPACE_IO1;
      descriptor.latch_first = UINT16_C(0xDE00);
      descriptor.latch_last = UINT16_C(0xDEFF);
      descriptor.window = A64_CARTRIDGE_WINDOW_ROML_ONLY;
      descriptor.roml_gate = (a64_cartridge_gate){1U, 1U, 0U};
      descriptor.romh_gate = (a64_cartridge_gate){0U, 0U, 0U};
      descriptor.exrom = 0U;
      descriptor.game = 1U;
      descriptor.roml_size_bytes = UINT16_C(8192);
      descriptor.select = A64_CARTRIDGE_SELECT_MASK;
      descriptor.reset_selectors = A64_CARTRIDGE_RESET_BANK;
      descriptor.io_read_resets_bank = 1U;
      break;
    case A64_CARTRIDGE_LAYOUT_DINAMIC:
      descriptor.latch_trigger = A64_CARTRIDGE_LATCH_READ_ADDRESS;
      descriptor.latch_space = A64_CARTRIDGE_LATCH_SPACE_IO1;
      descriptor.latch_first = UINT16_C(0xDE00);
      descriptor.latch_last = UINT16_C(0xDE0F);
      descriptor.window = A64_CARTRIDGE_WINDOW_ROML_ONLY;
      descriptor.roml_gate = (a64_cartridge_gate){1U, 1U, 0U};
      descriptor.romh_gate = (a64_cartridge_gate){0U, 0U, 0U};
      descriptor.exrom = 0U;
      descriptor.game = 1U;
      descriptor.roml_size_bytes = UINT16_C(8192);
      descriptor.select = A64_CARTRIDGE_SELECT_MASK;
      descriptor.reset_selectors = A64_CARTRIDGE_RESET_BANK;
      descriptor.io_read_resets_bank = 0U;
      break;
    case A64_CARTRIDGE_LAYOUT_ZAXXON:
      descriptor.latch_trigger = A64_CARTRIDGE_LATCH_READ_ADDRESS;
      descriptor.latch_space = A64_CARTRIDGE_LATCH_SPACE_ROML;
      descriptor.latch_first = UINT16_C(0x8000);
      descriptor.latch_last = UINT16_C(0x9FFF);
      descriptor.window = A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH;
      descriptor.roml_gate = (a64_cartridge_gate){1U, 1U, 0U};
      descriptor.romh_gate = (a64_cartridge_gate){0U, 1U, 0U};
      descriptor.exrom = 0U;
      descriptor.game = 0U;
      descriptor.roml_size_bytes = UINT16_C(4096);
      descriptor.select = A64_CARTRIDGE_SELECT_ADDRESS_BIT;
      descriptor.select_bit = 12U;
      descriptor.reset_selectors =
          (uint8_t)(A64_CARTRIDGE_RESET_BANK | A64_CARTRIDGE_RESET_ROMH);
      descriptor.io_read_resets_bank = 0U;
      break;
    default:
      return 0;
  }
  if (out != NULL) {
    *out = descriptor;
  }
  return 1;
}

/* Every refusal names its own cause; hardware types 5, 15, 17, 18 and 19 are
 * resolved before the EXROM/GAME pair, and the remaining pair order keeps each
 * existing 8 KiB string reachable. */
const char *a64_parse_crt(const uint8_t *data, size_t size,
                          a64_crt_spans *out) {
  static const uint8_t signature[A64_LIBRETRO_CRT_HEADER_BYTES / 4U] = {
      'C', '6', '4', ' ', 'C', 'A', 'R', 'T', 'R', 'I', 'D', 'G', 'E', ' ',
      ' ', ' '};
  uint8_t exrom;
  uint8_t game;
  *out = (a64_crt_spans){0};
  if (data == NULL || size < A64_LIBRETRO_CRT_HEADER_BYTES) {
    return "header is truncated";
  }
  if (memcmp(data, signature, sizeof(signature)) != 0) {
    return "header signature is invalid";
  }
  if (a64_read_be32(data + 0x10U) != A64_LIBRETRO_CRT_HEADER_BYTES) {
    return "header size must be 64 bytes";
  }
  if (a64_read_be16(data + 0x14U) != UINT16_C(0x0100)) {
    return "only CRT version 1.0 is supported";
  }
  /* Retail Magic Desk images declare (0,1), and VICE ignores the pair for
   * hardware type 19, so the type must select the layout before the pair. */
  if (a64_read_be16(data + 0x16U) == 19U) {
    return a64_parse_crt_magic_desk(data, size, out);
  }
  /* Ocean images declare (0,1) too, and VICE ignores the pair for type 5, so
   * the type must select the layout before the pair read. */
  if (a64_read_be16(data + 0x16U) == 5U) {
    return a64_parse_crt_ocean(data, size, out);
  }
  /* GS3 images also declare (0,1), and VICE ignores the pair for type 15. */
  if (a64_read_be16(data + 0x16U) == 15U) {
    return a64_parse_crt_gs3(data, size, out);
  }
  /* Dinamic images declare (0,1) as well, and VICE ignores the pair for type
   * 17, so the type must select the layout before the pair read. */
  if (a64_read_be16(data + 0x16U) == 17U) {
    return a64_parse_crt_dinamic(data, size, out);
  }
  /* Zaxxon images declare (0,0), but VICE ignores the pair for type 18. */
  if (a64_read_be16(data + 0x16U) == 18U) {
    return a64_parse_crt_zaxxon(data, size, out);
  }
  exrom = data[0x18U];
  game = data[0x19U];
  if (exrom == 0U && game == 1U) {
    return a64_parse_crt_8k(data, size, out);
  }
  if (exrom == 0U && game == 0U) {
    return a64_parse_crt_16k(data, size, out);
  }
  if (exrom == 1U && game == 0U) {
    return a64_parse_crt_ultimax(data, size, out);
  }
  return "normal 8 KiB mode requires EXROM low and GAME high";
}
