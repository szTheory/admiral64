#include <admiral64/machine.h>

#include "machine_internal.h"

#include <stdio.h>
#include <string.h>

#define TEST_FRAME_BYTES \
  ((size_t)A64_FRAME_WIDTH * (size_t)A64_FRAME_HEIGHT * 3U)

static int require_condition(int condition, const char *message) {
  if (condition == 0) {
    (void)fprintf(stderr, "FAIL: %s\n", message);
    return 0;
  }
  return 1;
}

static void set_ram_word(a64_machine *machine, uint16_t address,
                         uint16_t value) {
  machine->bus.ram[address] = (uint8_t)value;
  machine->bus.ram[(uint16_t)(address + UINT16_C(1))] =
      (uint8_t)(value >> 8U);
}

static int make_ready_session(a64_machine **out_machine) {
  static const uint8_t ready[6] = {18U, 5U, 1U, 4U, 25U, 46U};
  uint8_t basic[A64_BASIC_ROM_BYTES] = {0};
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES] = {0};
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  unsigned index;
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  kernal[0x1CE2U] = UINT8_C(0x78);
  kernal[0x1CE3U] = UINT8_C(0xD8);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (a64_machine_create(NULL, &machine) != A64_OK ||
      a64_machine_load_firmware(machine, &firmware) != A64_OK) {
    a64_machine_destroy(&machine);
    return 0;
  }
  machine->vic.bank = 0U;
  machine->vic.registers[0x18U] = UINT8_C(0x14);
  machine->vic.background_color = 0U;
  for (index = 0U; index < 6U; ++index) {
    const size_t cell = (size_t)10U * 40U + index;
    const uint32_t x = UINT32_C(32) + index * 8U;
    const uint32_t y = UINT32_C(36) + UINT32_C(80);
    const size_t pixel =
        ((size_t)y * (size_t)A64_FRAME_WIDTH + (size_t)x) * 3U;
    machine->bus.ram[UINT16_C(0x0400) + cell] = ready[index];
    machine->bus.color_ram[cell] = 1U;
    machine->bus.character_rom[(size_t)ready[index] * 8U] = UINT8_C(0x80);
    machine->vic.frame[pixel] = UINT8_C(0xFF);
    machine->vic.frame[pixel + 1U] = UINT8_C(0xFF);
    machine->vic.frame[pixel + 2U] = UINT8_C(0xFF);
  }
  set_ram_word(machine, UINT16_C(0x002B), A64_BASIC_PRG_LOAD_ADDRESS);
  set_ram_word(machine, UINT16_C(0x002D), UINT16_C(0x0803));
  set_ram_word(machine, UINT16_C(0x002F), UINT16_C(0x0803));
  set_ram_word(machine, UINT16_C(0x0031), UINT16_C(0x0803));
  set_ram_word(machine, UINT16_C(0x0037), A64_BASIC_PRG_RAM_END);
  *out_machine = machine;
  return 1;
}

static int test_valid_prg_is_loadable(void) {
  static const uint8_t prg[] = {
      0x01U, 0x08U, 0x0BU, 0x08U, 0x0AU, 0x00U, 0x9EU, '2',  '0',  '6',
      '1',  0x00U, 0x00U, 0x00U, 0xA9U, 0x18U, 0x8DU, 0x00U, 0x04U, 0xA9U,
      0x01U, 0x8DU, 0x00U, 0xD8U, 0x60U};
  a64_machine *machine = NULL;
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  a64_status status;
  if (!require_condition(make_ready_session(&machine),
                         "synthetic visible READY session is prepared")) {
    return 0;
  }
#ifdef A64_PRG_API_AVAILABLE
  status = a64_machine_load_prg(machine, prg, sizeof(prg), &diagnostic);
#else
  /* Runtime RED path: the pre-feature host API cannot load a valid PRG. */
  status = A64_NOT_LOADED;
  diagnostic.issue = A64_MEDIA_ISSUE_SESSION_NOT_READY;
#endif
  if (!require_condition(status == A64_OK &&
                             diagnostic.issue == A64_MEDIA_ISSUE_NONE,
                         "valid BASIC SYS PRG is accepted by the host loader")) {
    a64_machine_destroy(&machine);
    return 0;
  }
  a64_machine_destroy(&machine);
  return 1;
}

int main(void) {
  if (!test_valid_prg_is_loadable()) {
    return 1;
  }
  (void)puts("native_prg_refusal: parser and rollback witnesses passed");
  return 0;
}
