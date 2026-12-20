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
         descriptor->select_bit == 0U && descriptor->reset_selectors == 0U;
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

static int contract(void) {
  static const a64_cartridge_layout existing_layouts[] = {
      A64_CARTRIDGE_LAYOUT_ROML_8K, A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K,
      A64_CARTRIDGE_LAYOUT_ULTIMAX, A64_CARTRIDGE_LAYOUT_MAGIC_DESK};
  const a64_cartridge_descriptor zero = {0};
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
  if (!require(descriptor_is_all_none(&zero),
               "a zero-initialized descriptor has every field at NONE")) {
    return 0;
  }
  for (index = 0U;
       index < sizeof(existing_layouts) / sizeof(existing_layouts[0]);
       ++index) {
    image = a64_cartridge_image_initialize(
        existing_layouts[index], (a64_rom_view){roml, sizeof(roml)},
        (a64_rom_view){romh, sizeof(romh)}, NULL, 0U);
    if (!require(descriptor_is_all_none(&image.descriptor),
                 "the existing initializer leaves the descriptor all NONE")) {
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
  return require(image.exrom == 0U && image.game == 0U,
                 "the banked initializer derives the Zaxxon pair");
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
  return require(
      strcmp(a64_firmware_issue_name(A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR),
             "inconsistent banked-mapper descriptor") == 0,
      "MAPPER_ISSUE_NAME");
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--tracer") == 0) {
    return tracer() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--contract") == 0) {
    return contract() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--issue-name") == 0) {
    return issue_name() ? 0 : 1;
  }
  (void)fprintf(stderr,
                "usage: native_mapper_test --tracer|--contract|--issue-name\n");
  return 2;
}
