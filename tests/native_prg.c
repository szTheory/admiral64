#include <admiral64/machine.h>

#include "machine_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_STRIDE ((size_t)A64_FRAME_WIDTH * 3U)
#define FRAME_BYTES (FRAME_STRIDE * (size_t)A64_FRAME_HEIGHT)
#define READY_FIRST_CELL 960U
#define READY_CELL_COUNT 6U

static const uint8_t ready_codes[READY_CELL_COUNT] = {18U, 5U, 1U, 4U, 25U, 46U};

static int require_condition(int condition, const char *message) {
  if (condition == 0) {
    (void)fprintf(stderr, "FAIL: %s\n", message);
    return 0;
  }
  return 1;
}

static void write_word(uint8_t *ram, uint16_t address, uint16_t value) {
  ram[address] = (uint8_t)value;
  ram[(uint16_t)(address + 1U)] = (uint8_t)(value >> 8U);
}

static int make_ready_machine(a64_machine **out_machine) {
  uint8_t basic[A64_BASIC_ROM_BYTES] = {0};
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES] = {0};
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  unsigned cell;
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (a64_machine_create(NULL, &machine) != A64_OK ||
      a64_machine_load_firmware(machine, &firmware) != A64_OK) {
    a64_machine_destroy(&machine);
    return 0;
  }

  /* Model a fresh, visibly rendered PAL BASIC READY checkpoint. */
  write_word(machine->bus.ram, UINT16_C(0x002B), UINT16_C(0x0801));
  write_word(machine->bus.ram, UINT16_C(0x002D), UINT16_C(0x0803));
  write_word(machine->bus.ram, UINT16_C(0x002F), UINT16_C(0x0803));
  write_word(machine->bus.ram, UINT16_C(0x0031), UINT16_C(0x0803));
  write_word(machine->bus.ram, UINT16_C(0x0037), UINT16_C(0xD000));
  machine->bus.ram[UINT16_C(0x0400)] = UINT8_C(0x20);
  machine->bus.ram[UINT16_C(0x03C0)] = UINT8_C(0x20);
  for (cell = 0U; cell < READY_CELL_COUNT; ++cell) {
    const size_t screen_cell = READY_FIRST_CELL + cell;
    const uint32_t pixel_x = UINT32_C(32) + (uint32_t)cell * 8U;
    const uint32_t pixel_y = UINT32_C(36) + UINT32_C(24) * 8U;
    const size_t pixel =
        ((size_t)pixel_y * (size_t)A64_FRAME_WIDTH + pixel_x) * 3U;
    machine->bus.ram[UINT16_C(0x0400) + screen_cell] = ready_codes[cell];
    machine->bus.color_ram[screen_cell] = UINT8_C(0x01);
    machine->bus.character_rom[(size_t)ready_codes[cell] * 8U] =
        UINT8_C(0x80);
    machine->vic.frame[pixel] = UINT8_C(0xFF);
    machine->vic.frame[pixel + 1U] = UINT8_C(0xFF);
    machine->vic.frame[pixel + 2U] = UINT8_C(0xFF);
  }
  machine->vic.registers[0x11U] = UINT8_C(0x18);
  machine->vic.registers[0x18U] = UINT8_C(0x14);
  machine->vic.background_color = UINT8_C(0x00);
  *out_machine = machine;
  return 1;
}

static uint64_t hash_bytes(uint64_t hash, const void *source, size_t size) {
  const uint8_t *bytes = (const uint8_t *)source;
  size_t index;
  for (index = 0U; index < size; ++index) {
    hash ^= bytes[index];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static uint64_t session_hash(const a64_machine *machine) {
  uint64_t hash = UINT64_C(1469598103934665603);
  hash = hash_bytes(hash, machine->bus.ram, sizeof(machine->bus.ram));
  hash = hash_bytes(hash, machine->bus.color_ram,
                    sizeof(machine->bus.color_ram));
  hash = hash_bytes(hash, machine->vic.frame, sizeof(machine->vic.frame));
  hash = hash_bytes(hash, &machine->cpu, sizeof(machine->cpu));
  hash = hash_bytes(hash, &machine->guest_cycles, sizeof(machine->guest_cycles));
  hash = hash_bytes(hash, &machine->frame_cycle, sizeof(machine->frame_cycle));
  hash = hash_bytes(hash, &machine->current_input,
                    sizeof(machine->current_input));
  hash = hash_bytes(hash, &machine->input_event_count,
                    sizeof(machine->input_event_count));
  hash = hash_bytes(hash, &machine->next_input_event,
                    sizeof(machine->next_input_event));
  hash = hash_bytes(hash, machine->input_events,
                    machine->input_event_count * sizeof(machine->input_events[0]));
  return hash;
}

static size_t build_prg(uint8_t *destination, size_t capacity,
                        const char *decimal_target, uint8_t leading_space,
                        uint8_t trailing_space, const uint8_t *code,
                        size_t code_size, uint16_t *out_entry) {
  size_t index = 7U;
  size_t decimal_length = strlen(decimal_target);
  size_t end_marker;
  size_t total;
  size_t cursor;
  if (destination == NULL || decimal_length == 0U ||
      (code == NULL && code_size != 0U)) {
    return 0U;
  }
  total = 2U + 2U + 2U + 1U + (leading_space != 0U ? 1U : 0U) +
          decimal_length + (trailing_space != 0U ? 1U : 0U) + 1U + 2U +
          code_size;
  if (total > capacity || total - 2U >
                             (size_t)(A64_BASIC_PRG_RAM_END -
                                      A64_BASIC_PRG_LOAD_ADDRESS)) {
    return 0U;
  }
  destination[0] = UINT8_C(0x01);
  destination[1] = UINT8_C(0x08);
  destination[4] = UINT8_C(0x0A);
  destination[5] = UINT8_C(0x00);
  destination[6] = UINT8_C(0x9E);
  if (leading_space != 0U) {
    destination[index++] = leading_space == 2U ? UINT8_C(0xA0) : UINT8_C(0x20);
  }
  memcpy(destination + index, decimal_target, decimal_length);
  index += decimal_length;
  if (trailing_space != 0U) {
    destination[index++] = trailing_space == 2U ? UINT8_C(0xA0) : UINT8_C(0x20);
  }
  end_marker = index;
  destination[index++] = 0U;
  destination[index++] = 0U;
  destination[index++] = 0U;
  if (code_size > 0U) {
    memcpy(destination + index, code, code_size);
  }
  destination[2] = (uint8_t)(UINT16_C(0x0800) + (uint16_t)end_marker);
  destination[3] = (uint8_t)((UINT16_C(0x0800) + (uint16_t)end_marker) >> 8U);
  cursor = index;
  if (out_entry != NULL) {
    *out_entry = (uint16_t)(A64_BASIC_PRG_LOAD_ADDRESS +
                            (uint16_t)(cursor - 2U));
  }
  return total;
}

static int refused_without_mutation(a64_machine *machine, const uint8_t *bytes,
                                    size_t size, a64_media_issue expected_issue,
                                    a64_status expected_status,
                                    const char *message) {
  const uint64_t before = session_hash(machine);
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  const a64_status status =
      a64_machine_load_prg(machine, bytes, size, &diagnostic);
  return require_condition(status == expected_status &&
                               diagnostic.issue == expected_issue &&
                               session_hash(machine) == before,
                           message);
}

static int test_envelope_refusals(void) {
  static const uint8_t code[] = {UINT8_C(0xEA), UINT8_C(0x60)};
  uint8_t valid[64];
  uint8_t mutated[64];
  uint16_t entry = 0U;
  const size_t valid_size = build_prg(valid, sizeof(valid), "2063", 2U, 1U,
                                      code, sizeof(code), &entry);
  a64_machine *machine = NULL;
  size_t prefix;
  int ok = 0;
  if (!require_condition(valid_size > 0U && entry == UINT16_C(0x080F),
                         "fixture identifies the first executable byte") ||
      !require_condition(make_ready_machine(&machine),
                         "synthetic visible READY session exists")) {
    goto done;
  }
  for (prefix = 0U; prefix + 1U < valid_size; ++prefix) {
    a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
    const uint64_t before = session_hash(machine);
    const a64_status status =
        a64_machine_load_prg(machine, valid, prefix, &diagnostic);
    if (!require_condition(status != A64_OK &&
                               session_hash(machine) == before,
                           "every incomplete PRG prefix is refused atomically")) {
      goto done;
    }
  }

  memcpy(mutated, valid, valid_size);
  mutated[0] = UINT8_C(0x00);
  if (!refused_without_mutation(machine, mutated, valid_size,
                                A64_MEDIA_ISSUE_UNSUPPORTED_LOAD_ADDRESS,
                                A64_INVALID_ARGUMENT,
                                "unsupported load address is diagnosed")) {
    goto done;
  }
  memcpy(mutated, valid, valid_size);
  mutated[6] = UINT8_C(0x00);
  if (!refused_without_mutation(machine, mutated, valid_size,
                                A64_MEDIA_ISSUE_UNSUPPORTED_TOKEN,
                                A64_INVALID_ARGUMENT,
                                "unsupported BASIC token is diagnosed")) {
    goto done;
  }
  memcpy(mutated, valid, valid_size);
  mutated[2] ^= UINT8_C(0x01);
  if (!refused_without_mutation(machine, mutated, valid_size,
                                A64_MEDIA_ISSUE_MALFORMED_LINK,
                                A64_INVALID_ARGUMENT,
                                "incorrect linked-line pointer is diagnosed")) {
    goto done;
  }
  memcpy(mutated, valid, valid_size);
  mutated[8] = (uint8_t)'X';
  if (!refused_without_mutation(machine, mutated, valid_size,
                                A64_MEDIA_ISSUE_UNSUPPORTED_FORMAT,
                                A64_INVALID_ARGUMENT,
                                "SYS without decimal digits is diagnosed")) {
    goto done;
  }
  {
    const size_t overflow_size = build_prg(mutated, sizeof(mutated), "999999",
                                           0U, 0U, code, sizeof(code), NULL);
    if (!refused_without_mutation(machine, mutated, overflow_size,
                                  A64_MEDIA_ISSUE_DECIMAL_OVERFLOW,
                                  A64_INVALID_ARGUMENT,
                                  "overflowing SYS decimal is diagnosed")) {
      goto done;
    }
  }
  memcpy(mutated, valid, valid_size);
  mutated[13] = UINT8_C(0x41);
  if (!refused_without_mutation(machine, mutated, valid_size,
                                A64_MEDIA_ISSUE_MALFORMED_TERMINATOR,
                                A64_INVALID_ARGUMENT,
                                "nonzero BASIC line terminator is diagnosed")) {
    goto done;
  }
  memcpy(mutated, valid, valid_size);
  mutated[14] = UINT8_C(0x01);
  if (!refused_without_mutation(machine, mutated, valid_size,
                                A64_MEDIA_ISSUE_MALFORMED_END_MARKER,
                                A64_INVALID_ARGUMENT,
                                "nonzero BASIC end marker is diagnosed")) {
    goto done;
  }

  {
    size_t invalid_size;
    uint16_t ignored_entry;
    invalid_size = build_prg(mutated, sizeof(mutated), "2060", 0U, 0U,
                             code, sizeof(code), &ignored_entry);
    if (!refused_without_mutation(machine, mutated, invalid_size,
                                  A64_MEDIA_ISSUE_ENTRY_OUTSIDE_PAYLOAD,
                                  A64_INVALID_ARGUMENT,
                                  "SYS cannot target the BASIC envelope")) {
      goto done;
    }
    invalid_size = build_prg(mutated, sizeof(mutated), "32768", 0U, 0U,
                             code, sizeof(code), &ignored_entry);
    if (!refused_without_mutation(machine, mutated, invalid_size,
                                  A64_MEDIA_ISSUE_ENTRY_OUTSIDE_PAYLOAD,
                                  A64_INVALID_ARGUMENT,
                                  "SYS cannot target beyond the PRG payload")) {
      goto done;
    }
  }

  {
    const size_t maximum_payload =
        (size_t)(A64_BASIC_PRG_RAM_END - A64_BASIC_PRG_LOAD_ADDRESS);
    const size_t too_large_size = maximum_payload + 3U;
    uint8_t *too_large = (uint8_t *)malloc(too_large_size);
    if (!require_condition(too_large != NULL,
                           "oversize fixture allocation succeeds")) {
      goto done;
    }
    memset(too_large, 0, too_large_size);
    too_large[0] = UINT8_C(0x01);
    too_large[1] = UINT8_C(0x08);
    if (!refused_without_mutation(machine, too_large, too_large_size,
                                  A64_MEDIA_ISSUE_PAYLOAD_TOO_LARGE,
                                  A64_LIMIT_EXCEEDED,
                                  "one byte past the RAM ceiling is refused")) {
      free(too_large);
      goto done;
    }
    free(too_large);
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_success_and_ceiling(void) {
  static const uint8_t code[] = {UINT8_C(0xA9), UINT8_C(0x2A), UINT8_C(0x8D),
                                 UINT8_C(0x00), UINT8_C(0x02), UINT8_C(0x4C),
                                 UINT8_C(0x0D), UINT8_C(0x08)};
  uint8_t valid[64];
  uint16_t entry = 0U;
  const size_t valid_size = build_prg(valid, sizeof(valid), "2063", 2U, 1U,
                                      code, sizeof(code), &entry);
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_ready_machine(&machine),
                         "visible READY session accepts a valid PRG") ||
      !require_condition(valid_size > 0U && entry == UINT16_C(0x080F),
                         "leading and trailing PETSCII spaces retain entry offset")) {
    goto done;
  }
  machine->bus.ram[A64_BASIC_PRG_RAM_END] = UINT8_C(0xC7);
  if (!require_condition(a64_machine_load_prg(machine, valid, valid_size,
                                               &diagnostic) == A64_OK &&
                             diagnostic.issue == A64_MEDIA_ISSUE_NONE &&
                             memcmp(machine->bus.ram + A64_BASIC_PRG_LOAD_ADDRESS,
                                    valid + 2U, valid_size - 2U) == 0 &&
                             machine->bus.ram[UINT16_C(0x002B)] == UINT8_C(0x01) &&
                             machine->bus.ram[UINT16_C(0x002C)] == UINT8_C(0x08) &&
                             machine->bus.ram[UINT16_C(0x002D)] ==
                                 (uint8_t)(A64_BASIC_PRG_LOAD_ADDRESS + valid_size - 2U) &&
                             machine->bus.ram[UINT16_C(0x002F)] ==
                                 (uint8_t)(A64_BASIC_PRG_LOAD_ADDRESS + valid_size - 2U) &&
                             machine->bus.ram[UINT16_C(0x0031)] ==
                                 (uint8_t)(A64_BASIC_PRG_LOAD_ADDRESS + valid_size - 2U) &&
                             machine->bus.ram[A64_BASIC_PRG_RAM_END] == UINT8_C(0xC7) &&
                             a64_machine_guest_cycles(machine) == 0U,
                         "valid SYS PRG copies bytes and updates end pointers atomically")) {
    goto done;
  }
  memset(valid, 0, valid_size);
  if (!require_condition(machine->bus.ram[entry] == code[0] &&
                             machine->bus.ram[entry + 1U] == code[1] &&
                             machine->bus.ram[entry + 7U] == code[7],
                         "guest RAM owns the borrowed program bytes")) {
    goto done;
  }
  a64_machine_destroy(&machine);

  {
    const size_t maximum_payload =
        (size_t)(A64_BASIC_PRG_RAM_END - A64_BASIC_PRG_LOAD_ADDRESS);
    const size_t code_size = maximum_payload - 13U;
    const size_t total_size = maximum_payload + 2U;
    uint8_t *ceiling = (uint8_t *)malloc(total_size);
    uint8_t *body = (uint8_t *)malloc(code_size);
    size_t ceiling_size;
    uint16_t last_entry = 0U;
    if (!require_condition(ceiling != NULL && body != NULL,
                           "exact-ceiling fixture allocations succeed")) {
      free(ceiling);
      free(body);
      goto done;
    }
    memset(body, UINT8_C(0xEA), code_size);
    ceiling_size = build_prg(ceiling, total_size, "40959", 0U, 0U,
                             body, code_size, &last_entry);
    free(body);
    if (!require_condition(ceiling_size == total_size &&
                               last_entry == UINT16_C(0x080E) &&
                               make_ready_machine(&machine),
                           "fixture fills the exact RAM ceiling")) {
      free(ceiling);
      goto done;
    }
    machine->bus.ram[A64_BASIC_PRG_RAM_END] = UINT8_C(0x5A);
    diagnostic.issue = A64_MEDIA_ISSUE_NONE;
    if (!require_condition(a64_machine_load_prg(machine, ceiling, ceiling_size,
                                                 &diagnostic) == A64_OK &&
                               diagnostic.issue == A64_MEDIA_ISSUE_NONE &&
                               machine->bus.ram[last_entry] == UINT8_C(0xEA) &&
                               machine->bus.ram[UINT16_C(0x9FFF)] == UINT8_C(0xEA) &&
                               machine->bus.ram[A64_BASIC_PRG_RAM_END] == UINT8_C(0x5A) &&
                               machine->bus.ram[UINT16_C(0x002D)] == UINT8_C(0x00) &&
                               machine->bus.ram[UINT16_C(0x002E)] == UINT8_C(0xA0),
                           "exact ceiling accepts last executable byte without crossing A000")) {
      free(ceiling);
      goto done;
    }
    free(ceiling);
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_active_session_continuation(void) {
  static const uint8_t code[] = {UINT8_C(0xA9), UINT8_C(0x2A), UINT8_C(0x8D),
                                 UINT8_C(0x00), UINT8_C(0x02), UINT8_C(0x4C),
                                 UINT8_C(0x0D), UINT8_C(0x08)};
  uint8_t prg[64];
  uint16_t entry = 0U;
  const size_t prg_size = build_prg(prg, sizeof(prg), "2061", 0U, 0U,
                                    code, sizeof(code), &entry);
  a64_machine *active = NULL;
  a64_machine *control = NULL;
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  int ok = 0;
  if (!require_condition(make_ready_machine(&active) &&
                             make_ready_machine(&control),
                         "paired visible READY sessions exist") ||
      !require_condition(prg_size > 0U && entry == UINT16_C(0x080D) &&
                             a64_machine_load_prg(active, prg, prg_size,
                                                  &diagnostic) == A64_OK &&
                             a64_machine_load_prg(control, prg, prg_size,
                                                  &diagnostic) == A64_OK,
                         "paired sessions load the same authored program")) {
    goto done;
  }
  active->cpu.pc = entry;
  active->cpu.state = (uint8_t)A64_CPU_FETCH;
  control->cpu.pc = entry;
  control->cpu.state = (uint8_t)A64_CPU_FETCH;
  if (!require_condition(a64_machine_advance_cycles(active, 31U) == A64_OK &&
                             a64_machine_advance_cycles(control, 31U) == A64_OK &&
                             active->bus.ram[UINT16_C(0x0200)] == UINT8_C(0x2A),
                         "authored code is running before replacement refusal")) {
    goto done;
  }
  if (!refused_without_mutation(active, prg, prg_size,
                                A64_MEDIA_ISSUE_SESSION_NOT_READY,
                                A64_NOT_LOADED,
                                "replacement refusal preserves running session state")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(active, 97U) == A64_OK &&
                             a64_machine_advance_cycles(control, 97U) == A64_OK &&
                             memcmp(active->bus.ram, control->bus.ram,
                                    sizeof(active->bus.ram)) == 0 &&
                             memcmp(&active->cpu, &control->cpu,
                                    sizeof(active->cpu)) == 0 &&
                             active->guest_cycles == control->guest_cycles &&
                             active->cpu.halted == 0U,
                         "failed replacement leaves the active program in control lockstep")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&active);
  a64_machine_destroy(&control);
  return ok;
}

static int test_relay_game(void) {
  static const uint8_t placeholder_code[] = {
      UINT8_C(0x4C), UINT8_C(0x0D), UINT8_C(0x08)};
  static const uint8_t title[] = {UINT8_C(18), UINT8_C(5), UINT8_C(12),
                                  UINT8_C(1), UINT8_C(25)};
  uint8_t prg[64];
  uint16_t entry = 0U;
  const size_t prg_size = build_prg(prg, sizeof(prg), "2061", 0U, 0U,
                                    placeholder_code,
                                    sizeof(placeholder_code), &entry);
  a64_machine *machine = NULL;
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  int ok = 0;
  if (!require_condition(make_ready_machine(&machine) && prg_size != 0U,
                         "synthetic READY session and SYS PRG exist") ||
      !require_condition(a64_machine_load_prg(machine, prg, prg_size,
                                               &diagnostic) == A64_OK,
                         "public PRG loader accepts the game envelope")) {
    goto done;
  }
  machine->cpu.pc = entry;
  machine->cpu.state = (uint8_t)A64_CPU_FETCH;
  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                             A64_OK,
                         "game advances through one bounded PAL frame")) {
    goto done;
  }
  if (!require_condition(memcmp(machine->bus.ram + UINT16_C(0x0400), title,
                                sizeof(title)) == 0,
                         "authored relay game draws its title before start")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--game") == 0) {
    if (!test_relay_game()) {
      return 1;
    }
    (void)puts("native_prg_game: relay title passed");
    return 0;
  }
  if (!test_envelope_refusals() || !test_success_and_ceiling() ||
      !test_active_session_continuation()) {
    return 1;
  }
  (void)puts("native_prg_refusal: SYS envelope, RAM ceiling, and rollback passed");
  return 0;
}
