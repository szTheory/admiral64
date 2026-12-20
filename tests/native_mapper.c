/* End-to-end synthetic CRT tracer: raw bytes enter the extracted decoder, the
 * decoded image boots the existing Magic Desk machine route, and a bank write
 * changes the byte read at $8000.
 *
 * usage: native_mapper_test --tracer
 */
#include <admiral64/machine.h>

#include "cartridge_classify.h"
#include "crt_decode.h"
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

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--tracer") == 0) {
    return tracer() ? 0 : 1;
  }
  (void)fprintf(stderr, "usage: native_mapper_test --tracer\n");
  return 2;
}
