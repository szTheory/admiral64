/* End-to-end synthetic CRT tracer: raw bytes enter the extracted decoder, the
 * decoded image boots the existing Magic Desk machine route, and a bank write
 * changes the byte read at $8000.
 *
 * usage: native_mapper_test --tracer
 */
#include <admiral64/machine.h>

#include "cartridge_classify.h"
#include "crt_decode.h"
#include "firmware_issue_names.h"
#include "fixtures/cartridge_kernal.h"
#include "../src/machine_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAPPER_CHIP_BYTES (16U + A64_ROML_ROM_BYTES)
#define MAPPER_CRT_BYTES (64U + 3U * MAPPER_CHIP_BYTES)

static int require(int condition, const char *description) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s\n", description);
  }
  return condition;
}

static int descriptor_is_all_none(const a64_cartridge_descriptor *descriptor) {
  return descriptor->latch_trigger == A64_CARTRIDGE_LATCH_NONE &&
         descriptor->latch_space == A64_CARTRIDGE_LATCH_SPACE_NONE &&
         descriptor->latch_first == 0U && descriptor->latch_last == 0U &&
         descriptor->window == A64_CARTRIDGE_WINDOW_NONE &&
         descriptor->roml_gate.loram == 0U &&
         descriptor->roml_gate.hiram == 0U &&
         descriptor->roml_gate.charen == 0U &&
         descriptor->romh_gate.loram == 0U &&
         descriptor->romh_gate.hiram == 0U &&
         descriptor->romh_gate.charen == 0U && descriptor->exrom == 0U &&
         descriptor->game == 0U && descriptor->roml_size_bytes == 0U &&
         descriptor->select == A64_CARTRIDGE_SELECT_NONE &&
         descriptor->select_bit == 0U && descriptor->reset_selectors == 0U &&
         descriptor->io_read_resets_bank == 0U;
}

static a64_cartridge_descriptor ocean_descriptor(void) {
  a64_cartridge_descriptor descriptor = {0};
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
  return descriptor;
}

static a64_cartridge_descriptor gs3_descriptor(void) {
  a64_cartridge_descriptor descriptor = {0};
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
  return descriptor;
}

static a64_cartridge_descriptor dinamic_descriptor(void) {
  a64_cartridge_descriptor descriptor = {0};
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
  return descriptor;
}

static a64_cartridge_descriptor zaxxon_descriptor(void) {
  a64_cartridge_descriptor descriptor = {0};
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
  return descriptor;
}

static void mapper_roml_initialize(uint8_t *roml, size_t size) {
  memset(roml, 0, size);
  if (size < 12U) {
    return;
  }
  roml[0U] = 0x09U; /* cold vector -> $8009 */
  roml[1U] = 0x80U;
  roml[2U] = 0x09U; /* warm vector */
  roml[3U] = 0x80U;
  roml[4U] = 0xC3U; /* CBM80 */
  roml[5U] = 0xC2U;
  roml[6U] = 0xCDU;
  roml[7U] = 0x38U;
  roml[8U] = 0x30U;
  roml[9U] = 0x4CU; /* JMP $8009 */
  roml[10U] = 0x09U;
  roml[11U] = 0x80U;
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

/* Three 8208-byte CHIP packets declaring banks 0, 1 and 2 under hardware type
 * 19 with the retail (0,1) pair. Bank 0 carries the cold vector, CBM80 and the
 * JMP loop the authored firmware dispatches through; banks 1 and 2 carry only
 * a distinct first byte. */
static void build_magic_desk_crt(uint8_t *out) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  uint8_t *bank0;
  size_t bank;
  memset(out, 0, MAPPER_CRT_BYTES);
  memcpy(out, signature, sizeof(signature));
  put_be32(out + 0x10U, 64U);
  put_be16(out + 0x14U, UINT16_C(0x0100));
  put_be16(out + 0x16U, 19U);
  out[0x18U] = 0U; /* EXROM low */
  out[0x19U] = 1U; /* GAME high */
  for (bank = 0U; bank < 3U; ++bank) {
    uint8_t *chip = out + 64U + bank * MAPPER_CHIP_BYTES;
    memcpy(chip, "CHIP", 4U);
    put_be32(chip + 4U, (uint32_t)MAPPER_CHIP_BYTES);
    put_be16(chip + 8U, 0U);
    put_be16(chip + 10U, (uint16_t)bank);
    put_be16(chip + 12U, UINT16_C(0x8000));
    put_be16(chip + 14U, (uint16_t)A64_ROML_ROM_BYTES);
  }
  bank0 = out + 64U + 16U;
  bank0[0U] = 0x09U; /* cold vector -> $8009 */
  bank0[1U] = 0x80U;
  bank0[2U] = 0x09U; /* warm vector */
  bank0[3U] = 0x80U;
  bank0[4U] = 0xC3U; /* CBM80 */
  bank0[5U] = 0xC2U;
  bank0[6U] = 0xCDU;
  bank0[7U] = 0x38U;
  bank0[8U] = 0x30U;
  bank0[9U] = 0x4CU; /* JMP $8009 */
  bank0[10U] = 0x09U;
  bank0[11U] = 0x80U;
  out[64U + MAPPER_CHIP_BYTES + 16U] = 0x11U;
  out[64U + 2U * MAPPER_CHIP_BYTES + 16U] = 0x22U;
}

static int tracer(void) {
  uint8_t crt[MAPPER_CRT_BYTES];
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_firmware_diagnostic diagnostic;
  a64_crt_spans spans = {0};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  const char *error;
  int passed = 0;
  build_magic_desk_crt(crt);
  error = a64_parse_crt(crt, sizeof(crt), &spans);
  if (!require(error == NULL, "TRACER_DECODE_TO_BANK") ||
      !require(spans.layout == A64_CARTRIDGE_LAYOUT_MAGIC_DESK,
               "TRACER_DECODE_TO_BANK") ||
      !require(spans.bank_count == 3U, "TRACER_DECODE_TO_BANK") ||
      !require(strcmp(a64_classify_crt_bytes(crt, sizeof(crt)), "magic-desk") ==
                   0,
               "TRACER_CLASSIFIER_MAGIC_DESK")) {
    goto done;
  }
  a64_cartridge_firmware_initialize(system, character);
  firmware.basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware.character =
      (a64_firmware_view){character, sizeof(character)};
  image = a64_cartridge_image_initialize(
      spans.layout, (a64_rom_view){spans.roml, A64_ROML_ROM_BYTES},
      (a64_rom_view){spans.romh,
                     spans.romh != NULL ? A64_ROMH_ROM_BYTES : 0U},
      spans.banks, spans.bank_count);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "TRACER_DECODE_TO_BANK")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  a64_bus_write_cpu(machine, 0xDE00U, 2U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x22U,
               "TRACER_DECODE_TO_BANK")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "TRACER_DECODE_TO_BANK")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* ---- Ocean type 5 end-to-end tracer ---- */

#define OCEAN_BANK_COUNT 4U
#define OCEAN_CRT_BYTES (64U + OCEAN_BANK_COUNT * MAPPER_CHIP_BYTES)

/* A 64-byte type-5 header with the retail (0,1) pair. The Ocean parser must
 * ignore the pair and derive the layout from the hardware type. */
static void ocean_header(uint8_t *out) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  memset(out, 0, 64U);
  memcpy(out, signature, sizeof(signature));
  put_be32(out + 0x10U, 64U);
  put_be16(out + 0x14U, UINT16_C(0x0100));
  put_be16(out + 0x16U, 5U);
  out[0x18U] = 0U; /* EXROM low */
  out[0x19U] = 1U; /* GAME high */
}

/* Four contiguous 8 KiB CHIP packets at $8000. Bank 0 carries the cold vector
 * and CBM80; every bank carries a distinct marker at offset $0200, so $8200
 * and $A200 both reveal the selected bank. */
static void build_ocean_crt(uint8_t *out) {
  size_t bank;
  ocean_header(out);
  memset(out + 64U, 0, OCEAN_CRT_BYTES - 64U);
  for (bank = 0U; bank < OCEAN_BANK_COUNT; ++bank) {
    uint8_t *chip = out + 64U + bank * MAPPER_CHIP_BYTES;
    memcpy(chip, "CHIP", 4U);
    put_be32(chip + 4U, (uint32_t)MAPPER_CHIP_BYTES);
    put_be16(chip + 8U, 0U);
    put_be16(chip + 10U, (uint16_t)bank);
    put_be16(chip + 12U, UINT16_C(0x8000));
    put_be16(chip + 14U, (uint16_t)A64_ROML_ROM_BYTES);
    out[64U + bank * MAPPER_CHIP_BYTES + 16U + 0x200U] =
        (uint8_t)(0x40U + bank);
  }
  out[64U + 16U + 0U] = 0x09U; /* cold vector -> $8009 */
  out[64U + 16U + 1U] = 0x80U;
  out[64U + 16U + 4U] = 0xC3U; /* CBM80 */
  out[64U + 16U + 5U] = 0xC2U;
  out[64U + 16U + 6U] = 0xCDU;
  out[64U + 16U + 7U] = 0x38U;
  out[64U + 16U + 8U] = 0x30U;
  out[64U + 16U + 9U] = 0x4CU; /* JMP $8009 */
  out[64U + 16U + 10U] = 0x09U;
  out[64U + 16U + 11U] = 0x80U;
}

/* Every Ocean refusal must name the cause and must never fall through to the
 * old pair-route string. */
static int expect_ocean_refusal(const uint8_t *bytes, size_t size,
                                const char *description) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  return require(error != NULL && strstr(error, "Ocean") != NULL &&
                     strstr(error, "bank-switched") == NULL,
                 description);
}

static int ocean_refusal_count(size_t chips, const char *description) {
  const size_t size = 64U + chips * MAPPER_CHIP_BYTES;
  uint8_t *bytes = (uint8_t *)calloc(size, 1U);
  int ok;
  if (bytes == NULL) {
    return require(0, description);
  }
  ocean_header(bytes);
  ok = expect_ocean_refusal(bytes, size, description);
  free(bytes);
  return ok;
}

static int ocean_refusals(void) {
  uint8_t base[OCEAN_CRT_BYTES];
  uint8_t scratch[OCEAN_CRT_BYTES + 1U];
  build_ocean_crt(base);
  if (!ocean_refusal_count(1U, "TRACER_OCEAN_DECODE") ||
      !ocean_refusal_count(2U, "TRACER_OCEAN_DECODE") ||
      !ocean_refusal_count(3U, "TRACER_OCEAN_DECODE") ||
      !ocean_refusal_count(5U, "TRACER_OCEAN_DECODE") ||
      !ocean_refusal_count(64U, "TRACER_OCEAN_DECODE")) {
    return 0;
  }
  memcpy(scratch, base, sizeof(base));
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 10U, 0U); /* duplicate bank 0 */
  if (!expect_ocean_refusal(scratch, sizeof(base), "TRACER_OCEAN_DECODE")) {
    return 0;
  }
  memcpy(scratch, base, sizeof(base));
  put_be16(scratch + 64U + 3U * MAPPER_CHIP_BYTES + 10U, 4U); /* gap at 3 */
  if (!expect_ocean_refusal(scratch, sizeof(base), "TRACER_OCEAN_DECODE")) {
    return 0;
  }
  memcpy(scratch, base, sizeof(base));
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 12U, UINT16_C(0xA000));
  if (!expect_ocean_refusal(scratch, sizeof(base), "TRACER_OCEAN_DECODE")) {
    return 0;
  }
  memcpy(scratch, base, sizeof(base));
  put_be32(scratch + 64U + MAPPER_CHIP_BYTES + 4U,
           (uint32_t)(MAPPER_CHIP_BYTES + 1U));
  if (!expect_ocean_refusal(scratch, sizeof(base), "TRACER_OCEAN_DECODE")) {
    return 0;
  }
  memcpy(scratch, base, sizeof(base));
  scratch[0x1AU] = 1U; /* non-zero reserved header byte */
  if (!expect_ocean_refusal(scratch, sizeof(base), "TRACER_OCEAN_DECODE")) {
    return 0;
  }
  memcpy(scratch, base, sizeof(base));
  return expect_ocean_refusal(scratch, sizeof(base) + 1U,
                              "TRACER_OCEAN_DECODE");
}

static int tracer_ocean(void) {
  uint8_t crt[OCEAN_CRT_BYTES];
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_cartridge_descriptor descriptor = {0};
  a64_crt_spans spans = {0};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  const char *error;
  int passed = 0;

  if (!ocean_refusals()) {
    return 0;
  }
  build_ocean_crt(crt);
  error = a64_parse_crt(crt, sizeof(crt), &spans);
  if (!require(error == NULL, "TRACER_OCEAN_DECODE") ||
      !require(spans.layout == A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1,
               "TRACER_OCEAN_DECODE") ||
      !require(spans.bank_count == OCEAN_BANK_COUNT, "TRACER_OCEAN_DECODE") ||
      !require(spans.romh == NULL, "TRACER_OCEAN_DECODE") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "TRACER_OCEAN_DECODE")) {
    goto done;
  }
  a64_cartridge_firmware_initialize(system, character);
  firmware.basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, A64_ROML_ROM_BYTES},
      spans.banks, spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "TRACER_OCEAN_BOOT")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  a64_bus_write_cpu(machine, 0xDE00U, 1U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x41U,
               "TRACER_OCEAN_MIRROR") ||
      !require(a64_bus_read_cpu(machine, 0xA200U) == 0x41U,
               "TRACER_OCEAN_MIRROR")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 3U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x43U,
               "TRACER_OCEAN_MIRROR") ||
      !require(a64_bus_read_cpu(machine, 0xA200U) == 0x43U,
               "TRACER_OCEAN_MIRROR")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x43U,
               "TRACER_OCEAN_MIRROR") ||
      !require(a64_bus_read_cpu(machine, 0xA200U) == 0x43U,
               "TRACER_OCEAN_MIRROR")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* ---- Dinamic type 17 end-to-end tracer ---- */

#define DINAMIC_BANK_COUNT 16U
#define DINAMIC_CRT_BYTES (64U + DINAMIC_BANK_COUNT * MAPPER_CHIP_BYTES)

/* The authored 16-bank image is 128 KiB, so it lives in static storage rather
 * than on the stack. */
static uint8_t dinamic_crt[DINAMIC_CRT_BYTES];

/* A 64-byte type-17 header with the retail (0,1) pair. The Dinamic parser must
 * ignore the pair and derive the layout from the hardware type. */
static void dinamic_header(uint8_t *out) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  memset(out, 0, 64U);
  memcpy(out, signature, sizeof(signature));
  put_be32(out + 0x10U, 64U);
  put_be16(out + 0x14U, UINT16_C(0x0100));
  put_be16(out + 0x16U, 17U);
  out[0x18U] = 0U; /* EXROM low */
  out[0x19U] = 1U; /* GAME high */
}

/* Exactly 16 contiguous 8 KiB CHIP packets at $8000. Bank 0 carries the cold
 * vector, CBM80 and the JMP loop; every bank carries 0x40 + bank at offset
 * $0200, so $8200 reveals the selected bank. */
static void build_dinamic_crt(uint8_t *out) {
  size_t bank;
  dinamic_header(out);
  memset(out + 64U, 0, DINAMIC_CRT_BYTES - 64U);
  for (bank = 0U; bank < DINAMIC_BANK_COUNT; ++bank) {
    uint8_t *chip = out + 64U + bank * MAPPER_CHIP_BYTES;
    memcpy(chip, "CHIP", 4U);
    put_be32(chip + 4U, (uint32_t)MAPPER_CHIP_BYTES);
    put_be16(chip + 8U, 0U);
    put_be16(chip + 10U, (uint16_t)bank);
    put_be16(chip + 12U, UINT16_C(0x8000));
    put_be16(chip + 14U, (uint16_t)A64_ROML_ROM_BYTES);
    out[64U + bank * MAPPER_CHIP_BYTES + 16U + 0x200U] =
        (uint8_t)(0x40U + bank);
  }
  out[64U + 16U + 0U] = 0x09U; /* cold vector -> $8009 */
  out[64U + 16U + 1U] = 0x80U;
  out[64U + 16U + 4U] = 0xC3U; /* CBM80 */
  out[64U + 16U + 5U] = 0xC2U;
  out[64U + 16U + 6U] = 0xCDU;
  out[64U + 16U + 7U] = 0x38U;
  out[64U + 16U + 8U] = 0x30U;
  out[64U + 16U + 9U] = 0x4CU; /* JMP $8009 */
  out[64U + 16U + 10U] = 0x09U;
  out[64U + 16U + 11U] = 0x80U;
}

/* Every Dinamic refusal must name the cause and must never fall through to the
 * old pair-route string. */
static int expect_dinamic_refusal(const uint8_t *bytes, size_t size,
                                  const char *description) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  return require(error != NULL && strstr(error, "Dinamic") != NULL &&
                     strstr(error, "bank-switched") == NULL,
                 description);
}

static int dinamic_refusal_count(size_t chips, const char *description) {
  const size_t size = 64U + chips * MAPPER_CHIP_BYTES;
  uint8_t *bytes = (uint8_t *)calloc(size, 1U);
  int ok;
  if (bytes == NULL) {
    return require(0, description);
  }
  dinamic_header(bytes);
  ok = expect_dinamic_refusal(bytes, size, description);
  free(bytes);
  return ok;
}

/* A truncation case reads an exactly-sized heap copy so a sanitizer sees any
 * over-read; size 0 still gets a one-byte allocation. */
static int dinamic_size_case(size_t size, const char *description) {
  uint8_t *bytes = (uint8_t *)malloc(size == 0U ? 1U : size);
  int ok;
  if (bytes == NULL) {
    return require(0, description);
  }
  memset(bytes, 0, size == 0U ? 1U : size);
  memcpy(bytes, dinamic_crt,
         size < DINAMIC_CRT_BYTES ? size : DINAMIC_CRT_BYTES);
  if (size == DINAMIC_CRT_BYTES) {
    a64_crt_spans spans = {0};
    ok = require(a64_parse_crt(bytes, size, &spans) == NULL, description);
  } else if (size < 64U) {
    a64_crt_spans spans = {0};
    const char *error = a64_parse_crt(bytes, size, &spans);
    ok = require(error != NULL && strcmp(error, "header is truncated") == 0,
                 description);
  } else {
    ok = expect_dinamic_refusal(bytes, size, description);
  }
  free(bytes);
  return ok;
}

static int dinamic_refusals(void) {
  uint8_t *scratch = (uint8_t *)malloc(DINAMIC_CRT_BYTES + 1U);
  int ok = 0;
  if (scratch == NULL) {
    return require(0, "TRACER_DINAMIC_REFUSAL");
  }
  build_dinamic_crt(dinamic_crt);
  if (!dinamic_refusal_count(15U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_refusal_count(17U, "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 10U, 0U); /* duplicate bank 0 */
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + 15U * MAPPER_CHIP_BYTES + 10U, 16U); /* gap at 15 */
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  /* Bank 17 is still inside the 64-entry array but outside the accepted
   * 0..15 run, so it is a gap rather than a cap failure. */
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + 15U * MAPPER_CHIP_BYTES + 10U, 17U); /* gap at 15/16 */
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  /* Bank 64 is the first value past the 64-entry seen[]/banks[] arrays: the
   * parser must refuse it by name before indexing either one. */
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + 15U * MAPPER_CHIP_BYTES + 10U, 64U);
  {
    a64_crt_spans spans = {0};
    const char *error = a64_parse_crt(scratch, DINAMIC_CRT_BYTES, &spans);
    if (!require(error != NULL &&
                     strcmp(error,
                            "Dinamic ROM CHIP bank must be below 64") == 0,
                 "TRACER_DINAMIC_BANK_CAP")) {
      goto done;
    }
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 12U, UINT16_C(0xA000));
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be32(scratch + 64U + MAPPER_CHIP_BYTES + 4U,
           (uint32_t)(MAPPER_CHIP_BYTES + 1U));
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 14U, 4096U);
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 8U, 1U);
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  scratch[0x1AU] = 1U; /* non-zero reserved header byte */
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, dinamic_crt, DINAMIC_CRT_BYTES);
  scratch[DINAMIC_CRT_BYTES] = 0U;
  if (!expect_dinamic_refusal(scratch, DINAMIC_CRT_BYTES + 1U,
                              "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  if (!dinamic_size_case(0U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(1U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(63U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(64U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(79U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(80U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(131391U, "TRACER_DINAMIC_REFUSAL") ||
      !dinamic_size_case(DINAMIC_CRT_BYTES, "TRACER_DINAMIC_REFUSAL")) {
    goto done;
  }
  ok = 1;
done:
  free(scratch);
  return ok;
}

static int tracer_dinamic(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_cartridge_descriptor descriptor = {0};
  a64_crt_spans spans = {0};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  const char *error;
  int passed = 0;

  if (!dinamic_refusals()) {
    return 0;
  }
  build_dinamic_crt(dinamic_crt);
  error = a64_parse_crt(dinamic_crt, sizeof(dinamic_crt), &spans);
  if (!require(error == NULL, "TRACER_DINAMIC_DECODE") ||
      !require(spans.layout == A64_CARTRIDGE_LAYOUT_DINAMIC,
               "TRACER_DINAMIC_DECODE") ||
      !require(spans.bank_count == DINAMIC_BANK_COUNT,
               "TRACER_DINAMIC_DECODE") ||
      !require(spans.romh == NULL, "TRACER_DINAMIC_DECODE") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "TRACER_DINAMIC_DECODE")) {
    goto done;
  }
  a64_cartridge_firmware_initialize(system, character);
  firmware.basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, descriptor.roml_size_bytes},
      spans.banks, spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "TRACER_DINAMIC_BOOT")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0xDE03U) == 0xFFU,
               "TRACER_DINAMIC_LATCH") ||
      !require(a64_bus_read_cpu(machine, 0x8200U) == 0x43U,
               "TRACER_DINAMIC_LATCH")) {
    goto done;
  }
  if (!require(a64_bus_read_cpu(machine, 0xDE0FU) == 0xFFU,
               "TRACER_DINAMIC_LATCH") ||
      !require(a64_bus_read_cpu(machine, 0x8200U) == 0x4FU,
               "TRACER_DINAMIC_LATCH")) {
    goto done;
  }
  /* $DE10 and $DF00 are outside the declared $DE00-$DE0F range; a write never
   * latches. The selected bank stays 15 throughout. */
  (void)a64_bus_read_cpu(machine, 0xDE10U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x4FU,
               "TRACER_DINAMIC_LATCH")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0xDF00U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x4FU,
               "TRACER_DINAMIC_LATCH")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE01U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x4FU,
               "TRACER_DINAMIC_LATCH")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* ---- GS3 type 15 end-to-end tracer ---- */

#define GS3_BANK_COUNT 64U
#define GS3_CRT_BYTES (64U + GS3_BANK_COUNT * MAPPER_CHIP_BYTES)

/* The authored 64-bank image is 512 KiB, so it lives in static storage rather
 * than on the stack. */
static uint8_t gs3_crt[GS3_CRT_BYTES];

/* A 64-byte type-15 header with the retail (0,1) pair. The GS3 parser must
 * ignore the pair and derive the layout from the hardware type. */
static void gs3_header(uint8_t *out) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  memset(out, 0, 64U);
  memcpy(out, signature, sizeof(signature));
  put_be32(out + 0x10U, 64U);
  put_be16(out + 0x14U, UINT16_C(0x0100));
  put_be16(out + 0x16U, 15U);
  out[0x18U] = 0U; /* EXROM low */
  out[0x19U] = 1U; /* GAME high */
}

/* Exactly 64 contiguous 8 KiB CHIP packets at $8000. Bank 0 carries the cold
 * vector, CBM80 and the JMP loop; every bank carries a distinct marker at
 * offset $0200, so $8200 reveals the selected bank. */
static void build_gs3_crt(uint8_t *out) {
  size_t bank;
  gs3_header(out);
  memset(out + 64U, 0, GS3_CRT_BYTES - 64U);
  for (bank = 0U; bank < GS3_BANK_COUNT; ++bank) {
    uint8_t *chip = out + 64U + bank * MAPPER_CHIP_BYTES;
    memcpy(chip, "CHIP", 4U);
    put_be32(chip + 4U, (uint32_t)MAPPER_CHIP_BYTES);
    put_be16(chip + 8U, 0U);
    put_be16(chip + 10U, (uint16_t)bank);
    put_be16(chip + 12U, UINT16_C(0x8000));
    put_be16(chip + 14U, (uint16_t)A64_ROML_ROM_BYTES);
    out[64U + bank * MAPPER_CHIP_BYTES + 16U + 0x200U] =
        (uint8_t)(0x40U + bank);
  }
  out[64U + 16U + 0U] = 0x09U; /* cold vector -> $8009 */
  out[64U + 16U + 1U] = 0x80U;
  out[64U + 16U + 4U] = 0xC3U; /* CBM80 */
  out[64U + 16U + 5U] = 0xC2U;
  out[64U + 16U + 6U] = 0xCDU;
  out[64U + 16U + 7U] = 0x38U;
  out[64U + 16U + 8U] = 0x30U;
  out[64U + 16U + 9U] = 0x4CU; /* JMP $8009 */
  out[64U + 16U + 10U] = 0x09U;
  out[64U + 16U + 11U] = 0x80U;
}

/* Every GS3 refusal must name the cause and must never fall through to the
 * old pair-route string. */
static int expect_gs3_refusal(const uint8_t *bytes, size_t size,
                              const char *description) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  return require(error != NULL && strstr(error, "GS3") != NULL &&
                     strstr(error, "bank-switched") == NULL,
                 description);
}

static int gs3_refusal_count(size_t chips, const char *description) {
  const size_t size = 64U + chips * MAPPER_CHIP_BYTES;
  uint8_t *bytes = (uint8_t *)calloc(size, 1U);
  int ok;
  if (bytes == NULL) {
    return require(0, description);
  }
  gs3_header(bytes);
  ok = expect_gs3_refusal(bytes, size, description);
  free(bytes);
  return ok;
}

static int gs3_refusals(void) {
  uint8_t *base = (uint8_t *)malloc(GS3_CRT_BYTES);
  uint8_t *scratch = (uint8_t *)malloc(GS3_CRT_BYTES + 1U);
  int ok = 0;
  if (base == NULL || scratch == NULL) {
    free(base);
    free(scratch);
    return require(0, "TRACER_GS3_DECODE");
  }
  build_gs3_crt(base);
  if (!gs3_refusal_count(63U, "TRACER_GS3_DECODE") ||
      !gs3_refusal_count(65U, "TRACER_GS3_DECODE")) {
    goto done;
  }
  memcpy(scratch, base, GS3_CRT_BYTES);
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 10U, 0U); /* duplicate bank 0 */
  if (!expect_gs3_refusal(scratch, GS3_CRT_BYTES, "TRACER_GS3_DECODE")) {
    goto done;
  }
  memcpy(scratch, base, GS3_CRT_BYTES);
  put_be16(scratch + 64U + MAPPER_CHIP_BYTES + 12U, UINT16_C(0xA000));
  if (!expect_gs3_refusal(scratch, GS3_CRT_BYTES, "TRACER_GS3_DECODE")) {
    goto done;
  }
  memcpy(scratch, base, GS3_CRT_BYTES);
  put_be32(scratch + 64U + MAPPER_CHIP_BYTES + 4U,
           (uint32_t)(MAPPER_CHIP_BYTES + 1U));
  if (!expect_gs3_refusal(scratch, GS3_CRT_BYTES, "TRACER_GS3_DECODE")) {
    goto done;
  }
  memcpy(scratch, base, GS3_CRT_BYTES);
  scratch[0x1AU] = 1U; /* non-zero reserved header byte */
  if (!expect_gs3_refusal(scratch, GS3_CRT_BYTES, "TRACER_GS3_DECODE")) {
    goto done;
  }
  memcpy(scratch, base, GS3_CRT_BYTES);
  if (!expect_gs3_refusal(scratch, GS3_CRT_BYTES + 1U,
                          "TRACER_GS3_DECODE")) {
    goto done;
  }
  ok = 1;
done:
  free(base);
  free(scratch);
  return ok;
}

static int tracer_gs3(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_cartridge_descriptor descriptor = {0};
  a64_crt_spans spans = {0};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  const char *error;
  int passed = 0;

  if (!gs3_refusals()) {
    return 0;
  }
  build_gs3_crt(gs3_crt);
  error = a64_parse_crt(gs3_crt, sizeof(gs3_crt), &spans);
  if (!require(error == NULL, "TRACER_GS3_DECODE") ||
      !require(spans.layout == A64_CARTRIDGE_LAYOUT_GS3,
               "TRACER_GS3_DECODE") ||
      !require(spans.bank_count == GS3_BANK_COUNT, "TRACER_GS3_DECODE") ||
      !require(spans.romh == NULL, "TRACER_GS3_DECODE") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "TRACER_GS3_DECODE")) {
    goto done;
  }
  a64_cartridge_firmware_initialize(system, character);
  firmware.basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, A64_ROML_ROM_BYTES},
      spans.banks, spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "TRACER_GS3_BOOT")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  a64_bus_write_cpu(machine, 0xDE05U, 0x00U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x45U,
               "TRACER_GS3_ADDRESS")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE05U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x45U,
               "TRACER_GS3_ADDRESS")) {
    goto done;
  }
  if (!require(a64_bus_read_cpu(machine, 0xA000U) == 0x00U,
               "TRACER_GS3_ADDRESS")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* ---- Zaxxon type 18 end-to-end tracer ---- */

#define ZAXXON_ROML_BYTES 4096U
#define ZAXXON_ROML_PACKET (16U + ZAXXON_ROML_BYTES)
#define ZAXXON_CRT_BYTES \
  (64U + ZAXXON_ROML_PACKET + 2U * MAPPER_CHIP_BYTES)

/* The authored image is 20592 bytes; a static block keeps it off the stack. */
static uint8_t zaxxon_crt[ZAXXON_CRT_BYTES];

/* A 64-byte type-18 header with the retail (0,0) pair. The Zaxxon parser must
 * ignore the pair and derive the layout from the hardware type. */
static void zaxxon_header(uint8_t *out) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R', 'T',
                                        'R', 'I', 'D', 'G', 'E', ' ', ' ', ' '};
  memset(out, 0, 64U);
  memcpy(out, signature, sizeof(signature));
  put_be32(out + 0x10U, 64U);
  put_be16(out + 0x14U, UINT16_C(0x0100));
  put_be16(out + 0x16U, 18U);
  out[0x18U] = 0U; /* EXROM low */
  out[0x19U] = 0U; /* GAME low */
}

/* One 4 KiB ROML CHIP at $8000 (bank 0) and two 8 KiB ROMH CHIPs at $A000
 * (banks 0 and 1). The ROML carries the cold vector and CBM80; each ROMH bank
 * carries a distinct first byte and a distinct marker at $A200. */
static void build_zaxxon_crt(uint8_t *out) {
  uint8_t *roml;
  uint8_t *romh0;
  uint8_t *romh1;
  zaxxon_header(out);
  memset(out + 64U, 0, ZAXXON_CRT_BYTES - 64U);
  roml = out + 64U;
  romh0 = out + 64U + ZAXXON_ROML_PACKET;
  romh1 = romh0 + MAPPER_CHIP_BYTES;
  memcpy(roml, "CHIP", 4U);
  put_be32(roml + 4U, (uint32_t)ZAXXON_ROML_PACKET);
  put_be16(roml + 8U, 0U);
  put_be16(roml + 10U, 0U);
  put_be16(roml + 12U, UINT16_C(0x8000));
  put_be16(roml + 14U, (uint16_t)ZAXXON_ROML_BYTES);
  roml[16U + 0U] = 0x09U; /* cold vector -> $8009 */
  roml[16U + 1U] = 0x80U;
  roml[16U + 4U] = 0xC3U; /* CBM80 */
  roml[16U + 5U] = 0xC2U;
  roml[16U + 6U] = 0xCDU;
  roml[16U + 7U] = 0x38U;
  roml[16U + 8U] = 0x30U;
  roml[16U + 9U] = 0x4CU; /* JMP $8009 */
  roml[16U + 10U] = 0x09U;
  roml[16U + 11U] = 0x80U;
  memcpy(romh0, "CHIP", 4U);
  put_be32(romh0 + 4U, (uint32_t)MAPPER_CHIP_BYTES);
  put_be16(romh0 + 8U, 0U);
  put_be16(romh0 + 10U, 0U);
  put_be16(romh0 + 12U, UINT16_C(0xA000));
  put_be16(romh0 + 14U, (uint16_t)A64_ROML_ROM_BYTES);
  romh0[16U] = 0x50U;
  romh0[16U + 0x200U] = 0x40U;
  memcpy(romh1, "CHIP", 4U);
  put_be32(romh1 + 4U, (uint32_t)MAPPER_CHIP_BYTES);
  put_be16(romh1 + 8U, 0U);
  put_be16(romh1 + 10U, 1U);
  put_be16(romh1 + 12U, UINT16_C(0xA000));
  put_be16(romh1 + 14U, (uint16_t)A64_ROML_ROM_BYTES);
  romh1[16U] = 0x51U;
  romh1[16U + 0x200U] = 0x41U;
}

/* Every Zaxxon refusal must name the cause and must never fall through to the
 * old pair-route string. */
static int expect_zaxxon_refusal(const uint8_t *bytes, size_t size,
                                 const char *description) {
  a64_crt_spans spans = {0};
  const char *error = a64_parse_crt(bytes, size, &spans);
  return require(error != NULL && strstr(error, "Zaxxon") != NULL &&
                     strstr(error, "bank-switched") == NULL,
                 description);
}

/* A truncation case reads an exactly-sized heap copy so a sanitizer sees any
 * over-read; size 0 still gets a one-byte allocation. */
static int zaxxon_size_case(size_t size, const char *description) {
  uint8_t *bytes = (uint8_t *)malloc(size == 0U ? 1U : size);
  int ok;
  if (bytes == NULL) {
    return require(0, description);
  }
  memset(bytes, 0, size == 0U ? 1U : size);
  memcpy(bytes, zaxxon_crt,
         size < ZAXXON_CRT_BYTES ? size : ZAXXON_CRT_BYTES);
  if (size == ZAXXON_CRT_BYTES) {
    a64_crt_spans spans = {0};
    ok = require(a64_parse_crt(bytes, size, &spans) == NULL, description);
  } else if (size < 64U) {
    a64_crt_spans spans = {0};
    const char *error = a64_parse_crt(bytes, size, &spans);
    ok = require(error != NULL && strcmp(error, "header is truncated") == 0,
                 description);
  } else {
    ok = expect_zaxxon_refusal(bytes, size, description);
  }
  free(bytes);
  return ok;
}

static int zaxxon_refusals(void) {
  uint8_t *scratch = (uint8_t *)malloc(ZAXXON_CRT_BYTES + 1U);
  int ok = 0;
  if (scratch == NULL) {
    return require(0, "TRACER_ZAXXON_REFUSAL");
  }
  build_zaxxon_crt(zaxxon_crt);
  /* The out-of-scope 8 KiB ROML variant: first CHIP declares 8208 / image 8192. */
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be32(scratch + 64U + 4U, (uint32_t)MAPPER_CHIP_BYTES);
  put_be16(scratch + 64U + 14U, (uint16_t)A64_ROML_ROM_BYTES);
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be16(scratch + 64U + 12U, UINT16_C(0xA000)); /* wrong ROML load */
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be32(scratch + 64U + 4U, (uint32_t)(ZAXXON_ROML_PACKET + 1U));
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be16(scratch + 64U + 14U, (uint16_t)A64_ROML_ROM_BYTES);
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be16(scratch + 64U + 10U, 1U); /* first-chip bank 1 */
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be16(scratch + 64U + ZAXXON_ROML_PACKET + MAPPER_CHIP_BYTES + 10U,
           2U); /* 0/2 ROMH pair */
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  put_be16(scratch + 64U + ZAXXON_ROML_PACKET + MAPPER_CHIP_BYTES + 10U,
           0U); /* duplicate ROMH bank 0 */
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  scratch[0x1AU] = 1U; /* non-zero reserved header byte */
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  memcpy(scratch, zaxxon_crt, ZAXXON_CRT_BYTES);
  scratch[ZAXXON_CRT_BYTES] = 0U;
  if (!expect_zaxxon_refusal(scratch, ZAXXON_CRT_BYTES + 1U,
                             "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  if (!zaxxon_size_case(0U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(1U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(63U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(64U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(79U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(80U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(20591U, "TRACER_ZAXXON_REFUSAL") ||
      !zaxxon_size_case(ZAXXON_CRT_BYTES, "TRACER_ZAXXON_REFUSAL")) {
    goto done;
  }
  ok = 1;
done:
  free(scratch);
  return ok;
}

static int tracer_zaxxon(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_cartridge_descriptor descriptor = {0};
  a64_crt_spans spans = {0};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  const char *error;
  uint8_t roml_byte;
  int passed = 0;

  if (!zaxxon_refusals()) {
    return 0;
  }
  build_zaxxon_crt(zaxxon_crt);
  error = a64_parse_crt(zaxxon_crt, sizeof(zaxxon_crt), &spans);
  if (!require(error == NULL, "TRACER_ZAXXON_DECODE") ||
      !require(spans.layout == A64_CARTRIDGE_LAYOUT_ZAXXON,
               "TRACER_ZAXXON_DECODE") ||
      !require(spans.bank_count == 2U, "TRACER_ZAXXON_DECODE") ||
      !require(spans.romh == NULL, "TRACER_ZAXXON_DECODE") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "TRACER_ZAXXON_DECODE") ||
      !require(descriptor.roml_size_bytes == ZAXXON_ROML_BYTES,
               "TRACER_ZAXXON_DECODE")) {
    goto done;
  }
  a64_cartridge_firmware_initialize(system, character);
  firmware.basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, descriptor.roml_size_bytes},
      spans.banks, spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "TRACER_ZAXXON_BOOT")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  roml_byte = a64_bus_read_cpu(machine, 0x8000U);
  if (!require(machine->bus.cartridge_romh_selected == 0U,
               "TRACER_ZAXXON_SELECT") ||
      !require(a64_bus_read_cpu(machine, 0x9000U) == roml_byte,
               "TRACER_ZAXXON_MIRROR") ||
      !require(machine->bus.cartridge_romh_selected == 1U,
               "TRACER_ZAXXON_SELECT") ||
      !require(a64_bus_read_cpu(machine, 0xA200U) == 0x41U,
               "TRACER_ZAXXON_SELECT")) {
    goto done;
  }
  /* A gated read ($01 = $30) does not select. */
  a64_bus_write_cpu(machine, 0x0001U, 0x30U);
  (void)a64_bus_read_cpu(machine, 0x8000U);
  if (!require(machine->bus.cartridge_romh_selected == 1U,
               "TRACER_ZAXXON_SELECT")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  (void)a64_bus_read_cpu(machine, 0x8FFFU); /* bit 12 clear -> bank 0 */
  if (!require(machine->bus.cartridge_romh_selected == 0U,
               "TRACER_ZAXXON_SELECT") ||
      !require(a64_bus_read_cpu(machine, 0xA200U) == 0x40U,
               "TRACER_ZAXXON_SELECT")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int descriptor_fields_match(const a64_cartridge_descriptor *left,
                                   const a64_cartridge_descriptor *right);

static int contract(void) {
  static const a64_cartridge_layout existing_layouts[] = {
      A64_CARTRIDGE_LAYOUT_ROML_8K, A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K,
      A64_CARTRIDGE_LAYOUT_ULTIMAX, A64_CARTRIDGE_LAYOUT_MAGIC_DESK};
  a64_cartridge_descriptor ocean = ocean_descriptor();
  a64_cartridge_descriptor gs3 = gs3_descriptor();
  a64_cartridge_descriptor dinamic = dinamic_descriptor();
  a64_cartridge_descriptor zaxxon = zaxxon_descriptor();
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t romh[A64_ROMH_ROM_BYTES];
  uint8_t bank_bytes[A64_ROML_ROM_BYTES];
  a64_rom_view banks[1];
  a64_cartridge_image image;
  size_t index;

  mapper_roml_initialize(roml, sizeof(roml));
  memset(romh, 0, sizeof(romh));
  memset(bank_bytes, 0, sizeof(bank_bytes));
  banks[0] = (a64_rom_view){bank_bytes, A64_ROML_ROM_BYTES};
  /* The initializer is production code, so these assertions can fail: every
   * existing layout must be stored and leave the descriptor all NONE. */
  for (index = 0U;
       index < sizeof(existing_layouts) / sizeof(existing_layouts[0]);
       ++index) {
    image = a64_cartridge_image_initialize(
        existing_layouts[index], (a64_rom_view){roml, sizeof(roml)},
        (a64_rom_view){romh, sizeof(romh)}, NULL, 0U);
    if (!require(image.layout == existing_layouts[index] &&
                     descriptor_is_all_none(&image.descriptor),
                 "the existing initializer stores the layout and leaves the "
                 "descriptor all NONE")) {
      return 0;
    }
  }
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      banks, 1U, &ocean);
  if (!require(image.layout == A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1 &&
                   image.exrom == 0U && image.game == 0U &&
                   image.romh.data == NULL && image.romh.size_bytes == 0U &&
                   image.banks == banks && image.bank_count == 1U,
               "the banked initializer stores banks, an empty ROMH view and "
               "the Ocean pair") ||
      !require(image.descriptor.latch_trigger == ocean.latch_trigger &&
                   image.descriptor.latch_space == ocean.latch_space &&
                   image.descriptor.latch_first == ocean.latch_first &&
                   image.descriptor.latch_last == ocean.latch_last &&
                   image.descriptor.window == ocean.window &&
                   image.descriptor.roml_size_bytes == ocean.roml_size_bytes &&
                   image.descriptor.select == ocean.select &&
                   image.descriptor.reset_selectors ==
                       ocean.reset_selectors,
               "the banked initializer stores the supplied descriptor")) {
    return 0;
  }
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_GS3, (a64_rom_view){roml, sizeof(roml)}, banks, 1U,
      &gs3);
  if (!require(image.exrom == 0U && image.game == 1U,
               "the banked initializer derives the GS3 pair")) {
    return 0;
  }
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_DINAMIC, (a64_rom_view){roml, sizeof(roml)}, banks,
      1U, &dinamic);
  if (!require(image.exrom == 0U && image.game == 1U,
               "the banked initializer derives the Dinamic pair")) {
    return 0;
  }
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml, sizeof(roml)}, banks,
      1U, &zaxxon);
  if (!require(image.exrom == 0U && image.game == 0U,
               "the banked initializer derives the Zaxxon pair")) {
    return 0;
  }
  /* The production helper is the single source of the mapper constants; the
   * test-local descriptors are the independent reference it must match. */
  {
    a64_cartridge_descriptor helper = {0};
    if (!require(a64_crt_descriptor_for_layout(
                         A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, &helper) == 1 &&
                     descriptor_fields_match(&helper, &ocean),
                 "the production helper matches the Ocean descriptor") ||
        !require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_GS3,
                                               &helper) == 1 &&
                     descriptor_fields_match(&helper, &gs3),
                 "the production helper matches the GS3 descriptor") ||
        !require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_DINAMIC,
                                               &helper) == 1 &&
                     descriptor_fields_match(&helper, &dinamic),
                 "the production helper matches the Dinamic descriptor") ||
        !require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_ZAXXON,
                                               &helper) == 1 &&
                     descriptor_fields_match(&helper, &zaxxon),
                 "the production helper matches the Zaxxon descriptor") ||
        !require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_ROML_8K,
                                               &helper) == 0,
                 "the production helper refuses a non-banked layout")) {
      return 0;
    }
  }
  return 1;
}

static int issue_name(void) {
  static const struct {
    a64_firmware_issue issue;
    const char *name;
  } expected[] = {
      {A64_FIRMWARE_ISSUE_MISSING, "missing"},
      {A64_FIRMWARE_ISSUE_BAD_SIZE, "wrong size"},
      {A64_FIRMWARE_ISSUE_ALLOCATION, "allocation failed"},
      {A64_FIRMWARE_ISSUE_HALTED, "CPU halted during boot"},
      {A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE, "READY screen was not visible"},
      {A64_FIRMWARE_ISSUE_READY_TIMEOUT, "READY screen timed out"},
      {A64_FIRMWARE_ISSUE_BAD_CARTRIDGE, "malformed cartridge ROM"},
      {A64_FIRMWARE_ISSUE_CARTRIDGE_ENTRY_TIMEOUT,
       "cartridge cold-start entry timed out"},
      {A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR,
       "Ultimax reset vector is outside cartridge ROM"},
      {A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR,
       "inconsistent banked-mapper descriptor"},
  };
  size_t index;

  for (index = 0U; index < sizeof(expected) / sizeof(expected[0]); ++index) {
    if (!require(strcmp(a64_firmware_issue_name(expected[index].issue),
                        expected[index].name) == 0,
                 "MAPPER_ISSUE_NAME")) {
      return 0;
    }
  }
  return 1;
}

/* Pointer-to-size table: the public deallocator callback is pointer-only, so
 * the table is how the witness learns the freed byte count. Copied from
 * tests/native_cartridge.c so the banked path uses the same witness. */
#define COUNTING_ALLOCATOR_SLOTS 32U

typedef struct counting_allocator {
  void *pointers[COUNTING_ALLOCATOR_SLOTS];
  size_t sizes[COUNTING_ALLOCATOR_SLOTS];
  size_t outstanding_bytes;
  size_t live_count;
  size_t allocations;
  size_t deallocations;
  int unmatched_free;
} counting_allocator;

static void *counting_allocate(void *context, size_t bytes) {
  counting_allocator *state = context;
  void *pointer = malloc(bytes);
  size_t slot;
  if (pointer == NULL) {
    return NULL;
  }
  for (slot = 0U; slot < COUNTING_ALLOCATOR_SLOTS; ++slot) {
    if (state->pointers[slot] == NULL) {
      break;
    }
  }
  if (slot == COUNTING_ALLOCATOR_SLOTS) {
    free(pointer);
    return NULL;
  }
  state->pointers[slot] = pointer;
  state->sizes[slot] = bytes;
  state->outstanding_bytes += bytes;
  ++state->live_count;
  ++state->allocations;
  return pointer;
}

static void counting_deallocate(void *context, void *allocation) {
  counting_allocator *state = context;
  size_t slot;
  for (slot = 0U; slot < COUNTING_ALLOCATOR_SLOTS; ++slot) {
    if (state->pointers[slot] == allocation) {
      break;
    }
  }
  if (slot == COUNTING_ALLOCATOR_SLOTS) {
    state->unmatched_free = 1;
    return;
  }
  state->outstanding_bytes -= state->sizes[slot];
  state->pointers[slot] = NULL;
  state->sizes[slot] = 0U;
  --state->live_count;
  ++state->deallocations;
  free(allocation);
}

static int expect_descriptor_refusal(a64_machine **machine,
                                     a64_machine *expected_machine,
                                     uint64_t expected_cycles,
                                     const a64_firmware_set *firmware,
                                     const a64_cartridge_image *image,
                                     const char *description) {
  a64_firmware_diagnostic diagnostic = {A64_FIRMWARE_ROLE_NONE,
                                        A64_FIRMWARE_ISSUE_NONE};
  const a64_status status = a64_machine_boot_cartridge_image(
      machine, firmware, image, &diagnostic);
  return require(status == A64_INVALID_ARGUMENT &&
                     diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR &&
                     *machine == expected_machine &&
                     a64_machine_guest_cycles(*machine) == expected_cycles,
                 description);
}

static int banked_allocator_balanced(const a64_firmware_set *firmware,
                                     const a64_cartridge_image *image,
                                     const char *description) {
  counting_allocator state = {0};
  const a64_allocator allocator = {
      .allocate = counting_allocate,
      .deallocate = counting_deallocate,
      .context = &state,
  };
  a64_machine *machine = NULL;
  int passed = 0;

  if (!require(a64_machine_create(&allocator, &machine) == A64_OK,
               "the counting allocator creates a machine") ||
      !require(a64_machine_boot_cartridge_image(&machine, firmware, image,
                                                NULL) == A64_OK,
               "the counting allocator boots a banked image")) {
    a64_machine_destroy(&machine);
    return 0;
  }
  a64_machine_destroy(&machine);
  passed =
      require(machine == NULL &&
                  state.allocations == state.deallocations &&
                  state.live_count == 0U && state.outstanding_bytes == 0U &&
                  state.unmatched_free == 0,
              description);
  return passed;
}

/* Prove a refused descriptor allocates nothing: no candidate is created, and
 * the live machine pointer and guest-cycle count are unchanged. */
static int descriptor_refusal_allocates_nothing(
    const a64_firmware_set *firmware, const a64_cartridge_image *valid,
    const a64_cartridge_image *bad, const char *description) {
  counting_allocator state = {0};
  const a64_allocator allocator = {
      .allocate = counting_allocate,
      .deallocate = counting_deallocate,
      .context = &state,
  };
  a64_machine *machine = NULL;
  a64_machine *booted;
  a64_firmware_diagnostic diagnostic = {A64_FIRMWARE_ROLE_NONE,
                                        A64_FIRMWARE_ISSUE_NONE};
  uint64_t cycles;
  size_t allocations;
  size_t deallocations;
  int passed;

  if (!require(a64_machine_create(&allocator, &machine) == A64_OK,
               "the counting allocator creates a machine") ||
      !require(a64_machine_boot_cartridge_image(&machine, firmware, valid,
                                                &diagnostic) == A64_OK,
               "the counting allocator boots a valid banked image")) {
    a64_machine_destroy(&machine);
    return 0;
  }
  booted = machine;
  cycles = a64_machine_guest_cycles(machine);
  allocations = state.allocations;
  deallocations = state.deallocations;
  passed = require(
      a64_machine_boot_cartridge_image(&machine, firmware, bad, &diagnostic) ==
                  A64_INVALID_ARGUMENT &&
              diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR &&
              machine == booted && a64_machine_guest_cycles(machine) == cycles &&
              state.allocations == allocations &&
              state.deallocations == deallocations,
          description);
  a64_machine_destroy(&machine);
  return passed;
}

static int descriptor(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t roml4[A64_ROML_ROM_BYTES];
  uint8_t romh[A64_ROMH_ROM_BYTES];
  uint8_t bank_bytes[4][A64_ROML_ROM_BYTES];
  uint8_t over_cap_bytes[A64_ROML_ROM_BYTES];
  a64_rom_view banks[4];
  a64_rom_view null_banks[4];
  a64_rom_view over_cap_banks[A64_CARTRIDGE_MAX_BANKS + 1U];
  const a64_cartridge_descriptor ocean = ocean_descriptor();
  const a64_cartridge_descriptor gs3 = gs3_descriptor();
  const a64_cartridge_descriptor dinamic = dinamic_descriptor();
  const a64_cartridge_descriptor zaxxon = zaxxon_descriptor();
  a64_firmware_set firmware;
  a64_firmware_diagnostic diagnostic = {A64_FIRMWARE_ROLE_NONE,
                                        A64_FIRMWARE_ISSUE_NONE};
  a64_cartridge_image image;
  a64_cartridge_image ocean_image;
  a64_cartridge_image gs3_image;
  a64_cartridge_image malformed;
  a64_machine *machine = NULL;
  a64_machine *booted;
  uint64_t cycles;
  size_t index;
  int passed = 0;

  a64_cartridge_firmware_initialize(system, character);
  firmware.basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  mapper_roml_initialize(roml, sizeof(roml));
  memset(roml4, 0, sizeof(roml4));
  mapper_roml_initialize(roml4, 4096U);
  memset(romh, 0, sizeof(romh));
  memset(over_cap_bytes, 0, sizeof(over_cap_bytes));
  mapper_roml_initialize(over_cap_bytes, sizeof(over_cap_bytes));
  for (index = 0U; index < 4U; ++index) {
    memset(bank_bytes[index], 0, sizeof(bank_bytes[index]));
    mapper_roml_initialize(bank_bytes[index], sizeof(bank_bytes[index]));
    bank_bytes[index][0x100U] = (uint8_t)(0x10U + index);
    banks[index] = (a64_rom_view){bank_bytes[index], A64_ROML_ROM_BYTES};
  }
  /* The boot view and bank 0 agree, as an assembled mapper image would. */
  memcpy(bank_bytes[0], roml, sizeof(roml));
  for (index = 0U; index < A64_CARTRIDGE_MAX_BANKS + 1U; ++index) {
    over_cap_banks[index] = (a64_rom_view){over_cap_bytes, A64_ROML_ROM_BYTES};
  }

  ocean_image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      banks, 4U, &ocean);
  gs3_image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_GS3, (a64_rom_view){roml, sizeof(roml)}, banks, 4U,
      &gs3);
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_DINAMIC, (a64_rom_view){roml, sizeof(roml)}, banks,
      4U, &dinamic);

  if (!require(ocean_image.exrom == 0U && ocean_image.game == 0U,
               "MAPPER_DESCRIPTOR_VALID_OCEAN") ||
      !require(a64_machine_boot_cartridge_image(&machine, &firmware,
                                                &ocean_image,
                                                &diagnostic) == A64_OK,
               "MAPPER_DESCRIPTOR_VALID_OCEAN") ||
      !require(gs3_image.exrom == 0U && gs3_image.game == 1U,
               "MAPPER_DESCRIPTOR_VALID_GS3") ||
      !require(a64_machine_boot_cartridge_image(&machine, &firmware,
                                                &gs3_image,
                                                &diagnostic) == A64_OK,
               "MAPPER_DESCRIPTOR_VALID_GS3") ||
      !require(image.exrom == 0U && image.game == 1U,
               "MAPPER_DESCRIPTOR_VALID_DINAMIC") ||
      !require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "MAPPER_DESCRIPTOR_VALID_DINAMIC")) {
    goto done;
  }
  /* The coherent Zaxxon image is built here only; --zaxxon owns the 4 KiB
   * plausibility check and the mirrored boot view. */
  malformed = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml4, 4096U}, banks, 4U,
      &zaxxon);
  if (!require(malformed.exrom == 0U && malformed.game == 0U &&
                   malformed.roml.size_bytes == 4096U,
               "a coherent Zaxxon descriptor builds a 4 KiB image")) {
    goto done;
  }
  if (!banked_allocator_balanced(
          &firmware, &ocean_image,
          "destroy frees the bank block and ROML with nothing outstanding")) {
    goto done;
  }

  booted = machine;
  cycles = a64_machine_guest_cycles(machine);

  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){NULL, 0U}, banks, 4U);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_NONE_REFUSED")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_8K, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){NULL, 0U}, NULL, 0U);
  malformed.descriptor = ocean;
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a non-NONE descriptor on an existing layout is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.latch_first = UINT16_C(0xDF00);
  malformed.descriptor.latch_last = UINT16_C(0xDE00);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_LATCH_RANGE_REFUSED")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.latch_last = UINT16_C(0xE000);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "an out-of-space latch range is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.latch_space = A64_CARTRIDGE_LATCH_SPACE_ROML;
  malformed.descriptor.latch_first = UINT16_C(0x8000);
  malformed.descriptor.latch_last = UINT16_C(0x9FFF);
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a write trigger in ROML space is refused")) {
    goto done;
  }
  malformed = gs3_image;
  malformed.descriptor.reset_selectors =
      (uint8_t)(A64_CARTRIDGE_RESET_BANK | A64_CARTRIDGE_RESET_ROMH);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_GATE_REFUSED")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.romh_gate = (a64_cartridge_gate){0U, 0U, 0U};
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_GATE_REFUSED")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.roml_gate.charen = 1U;
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_GATE_REFUSED")) {
    goto done;
  }
  malformed = gs3_image;
  malformed.descriptor.romh_gate = (a64_cartridge_gate){0U, 1U, 0U};
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a ROML-only window with a ROMH gate is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.roml_size_bytes = UINT16_C(4096);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "a ROML size mismatch is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.select = A64_CARTRIDGE_SELECT_NONE;
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "MAPPER_DESCRIPTOR_SELECT_NONE_REFUSED")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.select = A64_CARTRIDGE_SELECT_ADDRESS_BIT;
  malformed.descriptor.select_bit = 16U;
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "an address select bit outside the address is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.reset_selectors = 0U;
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a descriptor without RESET_BANK is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.reset_selectors =
      (uint8_t)(A64_CARTRIDGE_RESET_BANK | 0x80U);
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "an undeclared reset selector is refused")) {
    goto done;
  }
  /* The read-reset flag is GS3-only and must be present on GS3. */
  malformed = ocean_image;
  malformed.descriptor.io_read_resets_bank = 1U;
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "an Ocean descriptor with io_read_resets_bank is refused")) {
    goto done;
  }
  malformed = gs3_image;
  malformed.descriptor.io_read_resets_bank = 0U;
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a GS3 descriptor without io_read_resets_bank is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.game = 1U;
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_PAIR_REFUSED")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.exrom = 1U;
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_PAIR_REFUSED")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      NULL, 0U, &ocean);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "a banked image with no banks is refused")) {
    goto done;
  }
  memcpy(null_banks, banks, sizeof(banks));
  null_banks[1].data = NULL;
  malformed = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      null_banks, 4U, &ocean);
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a banked image with a NULL bank view is refused")) {
    goto done;
  }
  null_banks[1] = banks[1];
  null_banks[1].size_bytes = A64_ROML_ROM_BYTES - 1U;
  malformed = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      null_banks, 4U, &ocean);
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a banked image with a short bank view is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.romh = (a64_rom_view){romh, A64_ROMH_ROM_BYTES};
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "a banked image with a ROMH view is refused")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml, sizeof(roml)}, banks,
      4U, &zaxxon);
  if (!expect_descriptor_refusal(
          &machine, booted, cycles, &firmware, &malformed,
          "a Zaxxon image with an 8 KiB ROML view is refused")) {
    goto done;
  }
  malformed = ocean_image;
  malformed.descriptor.window = (a64_cartridge_bank_window)99;
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "an undeclared window value is refused")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      over_cap_banks, A64_CARTRIDGE_MAX_BANKS + 1U, &ocean);
  if (!expect_descriptor_refusal(&machine, booted, cycles, &firmware,
                                 &malformed,
                                 "MAPPER_DESCRIPTOR_BANK_CAP_REFUSED") ||
      !descriptor_refusal_allocates_nothing(
          &firmware, &ocean_image, &malformed,
          "MAPPER_DESCRIPTOR_BANK_CAP_REFUSED")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* ---- Banked machine path: descriptor, mirrored ROML, reset ---- */

#define MAPPER_TEST_MAX_BANKS 8U

static void initialize_test_firmware(a64_firmware_set *firmware,
                                     uint8_t *system, uint8_t *character) {
  a64_cartridge_firmware_initialize(system, character);
  firmware->basic = (a64_firmware_view){system, A64_BASIC_ROM_BYTES};
  firmware->kernal =
      (a64_firmware_view){system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES};
  firmware->character =
      (a64_firmware_view){character, A64_CHARACTER_ROM_BYTES};
}

/* Distinct first and last byte per bank so a selector change is observable. */
static void build_bank_bytes(uint8_t banks[][A64_ROML_ROM_BYTES],
                             a64_rom_view *views, size_t count) {
  size_t index;
  for (index = 0U; index < count; ++index) {
    memset(banks[index], 0, A64_ROML_ROM_BYTES);
    banks[index][0U] = (uint8_t)(0x40U + index);
    banks[index][A64_ROML_ROM_BYTES - 1U] = (uint8_t)(0x80U + index);
    views[index] = (a64_rom_view){banks[index], A64_ROML_ROM_BYTES};
  }
}

static int descriptor_fields_match(const a64_cartridge_descriptor *left,
                                   const a64_cartridge_descriptor *right) {
  return left->latch_trigger == right->latch_trigger &&
         left->latch_space == right->latch_space &&
         left->latch_first == right->latch_first &&
         left->latch_last == right->latch_last &&
         left->window == right->window &&
         left->roml_gate.loram == right->roml_gate.loram &&
         left->roml_gate.hiram == right->roml_gate.hiram &&
         left->roml_gate.charen == right->roml_gate.charen &&
         left->romh_gate.loram == right->romh_gate.loram &&
         left->romh_gate.hiram == right->romh_gate.hiram &&
         left->romh_gate.charen == right->romh_gate.charen &&
         left->exrom == right->exrom && left->game == right->game &&
         left->roml_size_bytes == right->roml_size_bytes &&
         left->select == right->select &&
         left->select_bit == right->select_bit &&
         left->reset_selectors == right->reset_selectors &&
         left->io_read_resets_bank == right->io_read_resets_bank;
}

static int banked(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t bank_bytes[3][A64_ROML_ROM_BYTES];
  a64_rom_view banks[3];
  const a64_cartridge_descriptor dinamic = dinamic_descriptor();
  a64_firmware_set firmware;
  a64_firmware_diagnostic diagnostic = {A64_FIRMWARE_ROLE_NONE,
                                        A64_FIRMWARE_ISSUE_NONE};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  size_t index;
  int passed = 0;

  initialize_test_firmware(&firmware, system, character);
  mapper_roml_initialize(roml, sizeof(roml));
  build_bank_bytes(bank_bytes, banks, 3U);
  memcpy(bank_bytes[0], roml, sizeof(roml)); /* boot view and bank 0 agree */

  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_DINAMIC, (a64_rom_view){roml, sizeof(roml)}, banks,
      3U, &dinamic);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "MAPPER_BANKED_BOOT")) {
    goto done;
  }
  if (!require(descriptor_fields_match(&machine->bus.cartridge_descriptor,
                                       &dinamic) &&
                   machine->bus.cartridge_bank_count == 3U &&
                   machine->bus.cartridge_banks != NULL,
               "MAPPER_BANKED_DESCRIPTOR")) {
    goto done;
  }
  if (!require(machine->bus.romh == NULL, "MAPPER_BANKED_ROMH_NULL")) {
    goto done;
  }
  /* Reset clears every selector and retains the bank bytes. */
  machine->bus.cartridge_bank_selected = 2U;
  machine->bus.cartridge_romh_selected = 1U;
  if (!require(a64_machine_reset(machine) == A64_OK,
               "MAPPER_BANKED_RESET_RETENTION") ||
      !require(machine->bus.cartridge_bank_selected == 0U &&
                   machine->bus.cartridge_romh_selected == 0U,
               "MAPPER_BANKED_RESET_RETENTION")) {
    goto done;
  }
  for (index = 0U; index < 3U; ++index) {
    if (!require(machine->bus.cartridge_banks[index * A64_ROML_ROM_BYTES] ==
                     banks[index].data[0],
                 "MAPPER_BANKED_RESET_RETENTION")) {
      goto done;
    }
  }
  if (!banked_allocator_balanced(
          &firmware, &image,
          "destroy frees the bank block and ROML with nothing outstanding")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int latch(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t bank_bytes[MAPPER_TEST_MAX_BANKS][A64_ROML_ROM_BYTES];
  a64_rom_view banks[MAPPER_TEST_MAX_BANKS];
  /* GS3 has exactly 64 banks; a 512 KiB block must not be a stack local. */
  static uint8_t gs3_bank_bytes[GS3_BANK_COUNT][A64_ROML_ROM_BYTES];
  a64_rom_view gs3_banks[GS3_BANK_COUNT];
  const a64_cartridge_descriptor ocean = ocean_descriptor();
  const a64_cartridge_descriptor gs3 = gs3_descriptor();
  const a64_cartridge_descriptor dinamic = dinamic_descriptor();
  static const uint8_t hidden_ports[] = {0x30U, 0x31U, 0x33U, 0x34U};
  a64_firmware_set firmware;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  size_t index;
  int passed = 0;

  initialize_test_firmware(&firmware, system, character);
  mapper_roml_initialize(roml, sizeof(roml));
  build_bank_bytes(bank_bytes, banks, MAPPER_TEST_MAX_BANKS);
  memcpy(bank_bytes[0], roml, sizeof(roml)); /* boot view and bank 0 agree */
  build_bank_bytes(gs3_bank_bytes, gs3_banks, GS3_BANK_COUNT);
  memcpy(gs3_bank_bytes[0], roml, sizeof(roml));

  /* Ocean: a write value selects through the VICE mask (3 banks). */
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      banks, 3U, &ocean);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "MAPPER_LATCH_OCEAN_VALUE")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "MAPPER_LATCH_OCEAN_VALUE")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 2U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x42U,
               "MAPPER_LATCH_OCEAN_VALUE")) {
    goto done;
  }
  /* A read of the I/O window does not latch a write-triggered descriptor. */
  (void)a64_bus_read_cpu(machine, 0xDE00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x42U,
               "MAPPER_LATCH_OCEAN_VALUE")) {
    goto done;
  }
  /* The machine's declared mask rule, not a VICE claim: cartridge_bank_mask(3)
   * is 3, so a write of 3 selects index 3 and reads $FF. VICE 3.9.0's Ocean
   * io1_mask for three banks is 2, which is why a 3-bank shape stays a native
   * unit assertion and never a shared capture row. */
  a64_bus_write_cpu(machine, 0xDE00U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0xFFU,
               "MAPPER_BANKED_MASK_3_OPEN_BUS")) {
    goto done;
  }
  /* A hidden $01 write does not latch; $37 is the visible control case. */
  if (!require(a64_machine_reset(machine) == A64_OK,
               "MAPPER_LATCH_HIDDEN_IO")) {
    goto done;
  }
  for (index = 0U; index < sizeof(hidden_ports); ++index) {
    a64_bus_write_cpu(machine, 0x0001U, hidden_ports[index]);
    a64_bus_write_cpu(machine, 0xDE00U, 1U);
    a64_bus_write_cpu(machine, 0x0001U, 0x37U);
    if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
                 "MAPPER_LATCH_HIDDEN_IO")) {
      goto done;
    }
  }
  a64_bus_write_cpu(machine, 0xDE00U, 1U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x41U,
               "MAPPER_LATCH_HIDDEN_IO")) {
    goto done;
  }
  a64_machine_destroy(&machine);

  /* GS3: the write address selects, not the value (64 banks). */
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_GS3, (a64_rom_view){roml, sizeof(roml)},
      gs3_banks, GS3_BANK_COUNT, &gs3);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "MAPPER_LATCH_GS3_ADDRESS")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  a64_bus_write_cpu(machine, 0xDE05U, 0x00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x45U,
               "MAPPER_LATCH_GS3_ADDRESS")) {
    goto done;
  }
  /* The written value is ignored: $FF still selects bank 5 by address. */
  a64_bus_write_cpu(machine, 0xDE45U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x45U,
               "MAPPER_LATCH_GS3_VALUE_IGNORED")) {
    goto done;
  }
  /* $DE40-$DEFF mirror the $DE00-$DE3F device through addr & 0x3f. */
  a64_bus_write_cpu(machine, 0xDE40U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "MAPPER_LATCH_GS3_MIRROR")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE7FU, 0x00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "MAPPER_LATCH_GS3_MIRROR")) {
    goto done;
  }
  /* $DF00 is outside the declared $DE00-$DEFF device and does not latch. */
  a64_bus_write_cpu(machine, 0xDF00U, 0x00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "MAPPER_LATCH_GS3_NO_LATCH")) {
    goto done;
  }
  /* $DE3F selects bank 63 through the same mirror mask as $DE7F. */
  a64_bus_write_cpu(machine, 0xDE3FU, 0x00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "MAPPER_LATCH_GS3_MIRROR")) {
    goto done;
  }
  /* $A000 stays BASIC: GS3 is ROML_ONLY and the test firmware zeroes BASIC. */
  if (!require(a64_bus_read_cpu(machine, 0xA000U) == 0x00U,
               "MAPPER_LATCH_GS3_ADDRESS")) {
    goto done;
  }
  /* A visible read of $DE00 clears the selected bank to 0, so $8000 answers
   * bank 0's boot byte. */
  (void)a64_bus_read_cpu(machine, 0xDE00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "MAPPER_LATCH_GS3_READ_RESET")) {
    goto done;
  }
  /* A read of $DE00 under a hidden $01 does not reset the selected bank. */
  a64_bus_write_cpu(machine, 0xDE3FU, 0x00U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "MAPPER_LATCH_GS3_READ_RESET")) {
    goto done;
  }
  for (index = 0U; index < sizeof(hidden_ports); ++index) {
    a64_bus_write_cpu(machine, 0x0001U, hidden_ports[index]);
    (void)a64_bus_read_cpu(machine, 0xDE00U);
    a64_bus_write_cpu(machine, 0x0001U, 0x37U);
    if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
                 "MAPPER_LATCH_GS3_READ_RESET")) {
      goto done;
    }
  }
  a64_machine_destroy(&machine);

  /* Dinamic: a read of $DE00-$DE0F selects and still returns open bus. */
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_DINAMIC, (a64_rom_view){roml, sizeof(roml)}, banks,
      8U, &dinamic);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "MAPPER_LATCH_DINAMIC_READ")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0xDE03U) == 0xFFU,
               "MAPPER_LATCH_DINAMIC_READ") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "MAPPER_LATCH_DINAMIC_READ")) {
    goto done;
  }
  /* $DE10 is outside the declared range and a write never latches. */
  (void)a64_bus_read_cpu(machine, 0xDE10U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "MAPPER_LATCH_DINAMIC_READ")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE01U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "MAPPER_LATCH_DINAMIC_READ")) {
    goto done;
  }
  /* Hidden $01 values do not latch a read; $37 does. */
  for (index = 0U; index < sizeof(hidden_ports); ++index) {
    a64_bus_write_cpu(machine, 0x0001U, hidden_ports[index]);
    (void)a64_bus_read_cpu(machine, 0xDE05U);
    a64_bus_write_cpu(machine, 0x0001U, 0x37U);
    if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
                 "MAPPER_LATCH_HIDDEN_IO")) {
      goto done;
    }
  }
  if (!require(a64_bus_read_cpu(machine, 0xDE05U) == 0xFFU,
               "MAPPER_LATCH_HIDDEN_IO") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x45U,
               "MAPPER_LATCH_HIDDEN_IO")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int preflight(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t bank_bytes[3][A64_ROML_ROM_BYTES];
  a64_rom_view banks[3];
  const a64_cartridge_descriptor ocean = ocean_descriptor();
  a64_firmware_set firmware;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int passed = 0;

  initialize_test_firmware(&firmware, system, character);
  mapper_roml_initialize(roml, sizeof(roml));
  build_bank_bytes(bank_bytes, banks, 3U);
  memcpy(bank_bytes[0], roml, sizeof(roml));

  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, (a64_rom_view){roml, sizeof(roml)},
      banks, 3U, &ocean);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                NULL) == A64_OK,
               "MAPPER_BANKED_MASK_3_OPEN_BUS")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "MAPPER_BANKED_RESET_BANK_0")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 2U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x42U,
               "MAPPER_BANKED_MASK_3_OPEN_BUS")) {
    goto done;
  }
  /* Index count (3) and a 0xFF-masked value both read open bus. */
  a64_bus_write_cpu(machine, 0xDE00U, 3U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0xFFU,
               "MAPPER_BANKED_MASK_3_OPEN_BUS")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0xFFU,
               "MAPPER_BANKED_MASK_3_OPEN_BUS")) {
    goto done;
  }
  /* Reset returns to bank 0 and retains the bank bytes. */
  a64_bus_write_cpu(machine, 0xDE00U, 2U);
  if (!require(a64_machine_reset(machine) == A64_OK,
               "MAPPER_BANKED_RESET_BANK_0") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "MAPPER_BANKED_RESET_BANK_0") ||
      !require(machine->bus.cartridge_banks[2U * A64_ROML_ROM_BYTES] == 0x42U,
               "MAPPER_BANKED_RESET_RETENTION")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int zaxxon(void) {
  uint8_t system[A64_BASIC_ROM_BYTES + A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml4[4096];
  uint8_t roml8[A64_ROML_ROM_BYTES];
  uint8_t bank_bytes[2][A64_ROML_ROM_BYTES];
  a64_rom_view banks[2];
  const a64_cartridge_descriptor zaxxon = zaxxon_descriptor();
  a64_firmware_set firmware;
  a64_firmware_diagnostic diagnostic = {A64_FIRMWARE_ROLE_NONE,
                                        A64_FIRMWARE_ISSUE_NONE};
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  size_t index;
  int passed = 0;

  initialize_test_firmware(&firmware, system, character);
  mapper_roml_initialize(roml4, sizeof(roml4));
  build_bank_bytes(bank_bytes, banks, 2U);

  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml4, sizeof(roml4)},
      banks, 2U, &zaxxon);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "MAPPER_ZAXXON_BOOT")) {
    goto done;
  }
  for (index = 0U; index < 4096U; ++index) {
    if (!require(machine->bus.roml[4096U + index] ==
                     machine->bus.roml[index],
                 "MAPPER_ZAXXON_IN_HALF_MIRROR")) {
      goto done;
    }
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  /* The same byte at $8000 and $9000 proves the mirrored 4 KiB view. */
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == machine->bus.roml[0U],
               "MAPPER_ZAXXON_BOOT") ||
      !require(machine->bus.cartridge_romh_selected == 0U,
               "MAPPER_ZAXXON_ROMH_SELECT") ||
      !require(a64_bus_read_cpu(machine, 0x9000U) == machine->bus.roml[4096U],
               "MAPPER_ZAXXON_IN_HALF_MIRROR") ||
      !require(machine->bus.cartridge_romh_selected == 1U,
               "MAPPER_ZAXXON_ROMH_SELECT") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == banks[1].data[0U],
               "MAPPER_ZAXXON_ROMH_SELECT")) {
    goto done;
  }
  /* A deselected ROML read ($01 = $30) does not latch ROMH. */
  a64_bus_write_cpu(machine, 0x0001U, 0x30U);
  (void)a64_bus_read_cpu(machine, 0x8000U);
  if (!require(machine->bus.cartridge_romh_selected == 1U,
               "MAPPER_ZAXXON_ROMH_SELECT")) {
    goto done;
  }
  a64_machine_destroy(&machine);

  /* A cold vector in the mirrored half still boots. */
  mapper_roml_initialize(roml4, sizeof(roml4));
  roml4[0U] = 0x09U;
  roml4[1U] = 0x90U; /* cold vector -> $9009 */
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml4, sizeof(roml4)},
      banks, 2U, &zaxxon);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "MAPPER_ZAXXON_BOOT")) {
    goto done;
  }
  a64_machine_destroy(&machine);

  /* A vector at $A000 is outside the mirrored ROML and is refused. */
  mapper_roml_initialize(roml4, sizeof(roml4));
  roml4[0U] = 0x00U;
  roml4[1U] = 0xA0U; /* cold vector -> $A000 */
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml4, sizeof(roml4)},
      banks, 2U, &zaxxon);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) ==
                   A64_INVALID_ARGUMENT &&
                   diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
               "MAPPER_ZAXXON_VECTOR_OUTSIDE_ROM")) {
    goto done;
  }

  /* The 8 KiB ROML variant is out of scope and refused by the descriptor. */
  mapper_roml_initialize(roml8, sizeof(roml8));
  image = a64_cartridge_image_initialize_banked(
      A64_CARTRIDGE_LAYOUT_ZAXXON, (a64_rom_view){roml8, sizeof(roml8)},
      banks, 2U, &zaxxon);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) ==
                   A64_INVALID_ARGUMENT &&
                   diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR,
               "MAPPER_ZAXXON_8K_VARIANT_REFUSED")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--tracer") == 0) {
    return tracer() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--tracer-ocean") == 0) {
    return tracer_ocean() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--tracer-gs3") == 0) {
    return tracer_gs3() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--tracer-dinamic") == 0) {
    return tracer_dinamic() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--tracer-zaxxon") == 0) {
    return tracer_zaxxon() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--banked") == 0) {
    return banked() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--latch") == 0) {
    return latch() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--preflight") == 0) {
    return preflight() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--zaxxon") == 0) {
    return zaxxon() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--contract") == 0) {
    return contract() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--issue-name") == 0) {
    return issue_name() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--descriptor") == 0) {
    return descriptor() ? 0 : 1;
  }
  (void)fprintf(stderr,
                "usage: native_mapper_test "
                "--tracer|--tracer-ocean|--tracer-gs3|--tracer-dinamic|"
                "--tracer-zaxxon|--banked|--latch|"
                "--preflight|--zaxxon|--contract|--issue-name|--descriptor\n");
  return 2;
}
