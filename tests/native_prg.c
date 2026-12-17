#include <admiral64/machine.h>

#include "fixtures/relay_game.h"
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

static void populate_ready_state(a64_machine *machine) {
  unsigned cell;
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
  machine->vic.registers[0x11U] = UINT8_C(0x1B); /* KERNAL default scroll. */
  machine->vic.registers[0x18U] = UINT8_C(0x14);
  machine->vic.background_color = UINT8_C(0x00);
}

static int make_ready_machine(a64_machine **out_machine) {
  uint8_t basic[A64_BASIC_ROM_BYTES] = {0};
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES] = {0};
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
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
  populate_ready_state(machine);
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
  static const uint8_t code[] = {
      0xA9, 0x2A, 0x8D, 0x00, 0x02, /* running program marker */
      0xA9, 0x03, 0x85, 0x2D, 0x85, 0x2F, 0x85, 0x31, /* empty BASIC pointers */
      0xA9, 0x00, 0x8D, 0x01, 0x08, 0x8D, 0x02, 0x08, /* empty line link */
      0x4C, 0x0D, 0x08};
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
  if (!require_condition(a64_machine_advance_cycles(active, 50U) == A64_OK &&
                             a64_machine_advance_cycles(control, 50U) == A64_OK &&
                             active->bus.ram[0x0200U] == 0x2AU &&
                             active->bus.ram[0x002DU] == 0x03U &&
                             active->bus.ram[0x0801U] == 0U &&
                             active->bus.ram[0x0802U] == 0U,
                         "running guest restores empty READY pointers and line link")) {
    goto done;
  }
  if (!refused_without_mutation(active, prg, prg_size,
                                A64_MEDIA_ISSUE_SESSION_NOT_READY,
                                A64_NOT_LOADED,
                                "guest-restored pointers cannot reopen PRG loading")) {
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

typedef struct relay_result {
  uint64_t screen_hash;
  uint64_t frame_hash;
  uint64_t pcm_hash;
  uint64_t guest_cycles;
  uint64_t complete_frames;
  size_t audio_samples;
  size_t nonzero_audio_samples;
} relay_result;

static int advance_av_partitioned(a64_machine *machine, uint64_t cycles,
                                  uint64_t partition_cycles, int16_t *pcm,
                                  size_t pcm_capacity, size_t *pcm_count,
                                  size_t *complete_frames) {
  while (cycles > 0U) {
    const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
    uint64_t chunk = cycles;
    a64_advance_result result;
    if (chunk > partition_cycles) {
      chunk = partition_cycles;
    }
    if (chunk > frame_cycles) {
      chunk = frame_cycles;
    }
    if (chunk == 0U || *pcm_count > pcm_capacity ||
        a64_machine_advance_av(machine, chunk, pcm + *pcm_count,
                               pcm_capacity - *pcm_count, &result) != A64_OK) {
      return 0;
    }
    *pcm_count += result.audio_samples_produced;
    *complete_frames += result.frame_valid != 0U ? 1U : 0U;
    cycles -= chunk;
  }
  return 1;
}

static int schedule_pair(a64_machine *first, a64_machine *second,
                         uint64_t guest_cycle,
                         const a64_input_state *input) {
  return a64_machine_schedule_input(first, guest_cycle, input) == A64_OK &&
         a64_machine_schedule_input(second, guest_cycle, input) == A64_OK;
}

static int relay_marker_position(const a64_machine *machine) {
  unsigned position;
  for (position = 0U; position <= A64_RELAY_TRACK_GOAL; ++position) {
    if (machine->bus.ram[A64_RELAY_TRACK_BASE + position] ==
        A64_RELAY_PLAYER_GLYPH) {
      return (int)position;
    }
  }
  return -1;
}

static void prepare_relay_glyphs(a64_machine *machine) {
  static const uint8_t glyphs[] = {1U, 5U, 7U, 9U, 12U, 14U, 16U,
                                   18U, 23U, 25U, A64_RELAY_PLAYER_GLYPH};
  size_t index;
  for (index = 0U; index < sizeof(glyphs); ++index) {
    machine->bus.character_rom[(size_t)glyphs[index] * 8U] = UINT8_C(0xFF);
  }
}

static int relay_title_is(const a64_machine *machine,
                          const uint8_t *codes, size_t length,
                          uint16_t address) {
  return memcmp(machine->bus.ram + address, codes, length) == 0;
}

static int run_relay_game(uint8_t joystick_port, uint64_t partition_cycles,
                          relay_result *out_result) {
  static const uint8_t title[] = {18U, 5U, 12U, 1U, 25U};
  static const uint8_t waiting[] = {23U, 1U, 9U, 20U};
  static const uint8_t playing[] = {16U, 12U, 1U, 25U};
  static const uint8_t won[] = {23U, 9U, 14U};
  static const uint8_t refused_prg[] = {0U, 8U};
  enum { PCM_CAPACITY = 8192 };
  uint8_t prg[A64_RELAY_GAME_MAX_BYTES + 14U];
  uint8_t frame[FRAME_BYTES];
  int16_t pcm[PCM_CAPACITY] = {0};
  int16_t control_pcm[PCM_CAPACITY] = {0};
  uint16_t entry = 0U;
  size_t prg_size = 0U;
  size_t pcm_count = 0U;
  size_t control_pcm_count = 0U;
  size_t complete_frames = 0U;
  size_t control_frames = 0U;
  size_t nonzero_audio_samples = 0U;
  uint64_t cycle;
  uint64_t screen_hash;
  uint64_t frame_hash;
  uint64_t pcm_hash;
  size_t reset_sample_count = 0U;
  size_t reset_frames = 0U;
  int16_t reset_pcm[2048] = {0};
  unsigned sample;
  a64_machine *machine = NULL;
  a64_machine *control = NULL;
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  a64_input_state input = {0};
  a64_input_state released = {0};
  int position;
  int ok = 0;

  if ((joystick_port != 1U && joystick_port != 2U) ||
      !require_condition(a64_relay_game_generate(
                             prg, sizeof(prg), &prg_size, &entry) &&
                             entry == A64_RELAY_GAME_ENTRY && prg_size > 14U,
                         "authored game generator emits the linked SYS PRG") ||
      !require_condition(make_ready_machine(&machine) &&
                             make_ready_machine(&control),
                         "paired offline READY sessions exist")) {
    goto done;
  }
  prepare_relay_glyphs(machine);
  prepare_relay_glyphs(control);
  if (!require_condition(a64_machine_load_prg(machine, prg, prg_size,
                                               &diagnostic) == A64_OK &&
                             diagnostic.issue == A64_MEDIA_ISSUE_NONE &&
                             a64_machine_load_prg(control, prg, prg_size,
                                                  &diagnostic) == A64_OK,
                         "public PRG loader accepts the authored game")) {
    goto done;
  }
  machine->cpu.pc = entry;
  machine->cpu.state = (uint8_t)A64_CPU_FETCH;
  machine->cpu.p = UINT8_C(0x24);
  machine->cpu.sp = UINT8_C(0xFD);
  control->cpu.pc = entry;
  control->cpu.state = (uint8_t)A64_CPU_FETCH;
  control->cpu.p = UINT8_C(0x24);
  control->cpu.sp = UINT8_C(0xFD);
  if (!require_condition(advance_av_partitioned(
                             machine, 500U, partition_cycles, pcm,
                             PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 500U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames),
                         "guest paints title and waiting screen within bound") ||
      !require_condition(relay_title_is(machine, title, sizeof(title),
                                        UINT16_C(0x0400)) &&
                             relay_title_is(machine, waiting, sizeof(waiting),
                                            UINT16_C(0x0428)),
                         "RELAY title waits visibly for RETURN") ||
      !require_condition(session_hash(machine) == session_hash(control),
                         "neutral control sessions agree at the waiting screen")) {
    goto done;
  }

  input.keyboard_rows[0] = UINT8_C(0x02); /* RETURN */
  cycle = a64_machine_guest_cycles(machine);
  if (!require_condition(schedule_pair(machine, control, cycle, &input) &&
                             schedule_pair(machine, control, cycle + 100U,
                                           &released) &&
                             advance_av_partitioned(
                                 machine, 101U, partition_cycles, pcm,
                                 PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 101U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames) &&
                             advance_av_partitioned(
                                 machine, 500U, partition_cycles, pcm,
                                 PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 500U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames),
                         "RETURN press and release advance the guest start state") ||
      !require_condition(relay_title_is(machine, playing, sizeof(playing),
                                        UINT16_C(0x0428)) &&
                             machine->current_input.keyboard_rows[0] == 0U &&
                             relay_marker_position(machine) == 0,
                         "released RETURN starts play at the left bound") ||
      !require_condition(session_hash(machine) == session_hash(control),
                         "keyboard start replays identically in paired sessions")) {
    goto done;
  }

  if (!require_condition(advance_av_partitioned(
                             machine, 200U, partition_cycles, pcm,
                             PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 200U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames) &&
                             relay_marker_position(machine) == 0,
                         "neutral controls do not move the player")) {
    goto done;
  }

  input = (a64_input_state){0};
  if (joystick_port == 1U) {
    input.joystick_port1 = UINT8_C(0x04); /* left at the left boundary */
  } else {
    input.joystick_port2 = UINT8_C(0x04);
  }
  cycle = a64_machine_guest_cycles(machine) + 1U;
  if (!require_condition(schedule_pair(machine, control, cycle, &input) &&
                             schedule_pair(machine, control, cycle + 201U,
                                           &released) &&
                             advance_av_partitioned(
                                 machine, 202U, partition_cycles, pcm,
                                 PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 202U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames) &&
                             relay_marker_position(machine) == 0,
                         "left direction is bounded at the start cell")) {
    goto done;
  }

  input = (a64_input_state){0};
  if (joystick_port == 1U) {
    input.joystick_port1 = UINT8_C(0x08); /* right */
  } else {
    input.joystick_port2 = UINT8_C(0x08);
  }
  cycle = a64_machine_guest_cycles(machine) + 1U;
  if (!require_condition(schedule_pair(machine, control, cycle, &input) &&
                             schedule_pair(machine, control, cycle + 201U,
                                           &released) &&
                             advance_av_partitioned(
                                 machine, 202U, partition_cycles, pcm,
                                 PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 202U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames),
                         "selected joystick advances the game") ) {
    goto done;
  }
  position = relay_marker_position(machine);
  if (!require_condition(position > 0 &&
                             position < (int)A64_RELAY_TRACK_GOAL,
                         "joystick direction changes only the visible player position")) {
    goto done;
  }
  if (!require_condition(advance_av_partitioned(
                             machine, 200U, partition_cycles, pcm,
                             PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 200U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames) &&
                             relay_marker_position(machine) == position,
                         "released joystick does not keep moving the player")) {
    goto done;
  }

  {
    const uint64_t before_refusal = session_hash(machine);
    diagnostic.issue = A64_MEDIA_ISSUE_NONE;
    if (!require_condition(a64_machine_load_prg(
                              machine, refused_prg, sizeof(refused_prg),
                              &diagnostic) == A64_NOT_LOADED &&
                             diagnostic.issue ==
                                 A64_MEDIA_ISSUE_SESSION_NOT_READY &&
                             session_hash(machine) == before_refusal,
                         "active-game PRG refusal preserves the current session") ||
        !require_condition(advance_av_partitioned(
                               machine, 200U, partition_cycles, pcm,
                               PCM_CAPACITY, &pcm_count, &complete_frames) &&
                               advance_av_partitioned(
                                   control, 200U, partition_cycles,
                                   control_pcm, PCM_CAPACITY,
                                   &control_pcm_count, &control_frames) &&
                               session_hash(machine) == session_hash(control),
                           "active game continues in lockstep after bad media")) {
      goto done;
    }
  }

  cycle = a64_machine_guest_cycles(machine) + 1U;
  if (!require_condition(schedule_pair(machine, control, cycle, &input) &&
                             schedule_pair(machine, control, cycle + 4000U,
                                           &released) &&
                             advance_av_partitioned(
                                 machine, 4001U, partition_cycles, pcm,
                                 PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, 4001U, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames),
                         "bounded right input reaches the goal")) {
    goto done;
  }
  if (!require_condition(relay_title_is(machine, won, sizeof(won),
                                        UINT16_C(0x0400)) &&
                             relay_marker_position(machine) ==
                                 (int)A64_RELAY_TRACK_GOAL &&
                             machine->sid.voices[0].gate != 0U,
                         "goal displays WIN and gates the SID cue")) {
    goto done;
  }

  cycle = (uint64_t)A64_PAL_CYCLES_PER_FRAME - machine->frame_cycle;
  if (cycle == 0U) {
    cycle = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  }
  cycle += (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  if (!require_condition(advance_av_partitioned(
                             machine, cycle, partition_cycles, pcm,
                             PCM_CAPACITY, &pcm_count, &complete_frames) &&
                             advance_av_partitioned(
                                 control, cycle, partition_cycles,
                                 control_pcm, PCM_CAPACITY,
                                 &control_pcm_count, &control_frames) &&
                             complete_frames > 0U &&
                             a64_machine_copy_frame_rgb24(
                                 machine, frame, sizeof(frame), FRAME_STRIDE) ==
                                 A64_OK,
                         "completed PAL frames and RGB24 output are available")) {
    goto done;
  }
  for (sample = 0U; sample < pcm_count; ++sample) {
    if (pcm[sample] != 0) {
      ++nonzero_audio_samples;
    }
  }
  if (!require_condition(nonzero_audio_samples > 0U &&
                             control_pcm_count == pcm_count &&
                             memcmp(pcm, control_pcm,
                                    pcm_count * sizeof(pcm[0])) == 0 &&
                             pcm_count ==
                                 (size_t)((a64_machine_guest_cycles(machine) *
                                           (uint64_t)A64_AUDIO_SAMPLE_RATE_HZ) /
                                          (uint64_t)A64_GUEST_CLOCK_HZ),
                         "win cue produces nonzero PCM at the exact sample cadence")) {
    goto done;
  }
  screen_hash = hash_bytes(UINT64_C(1469598103934665603),
                           machine->bus.ram + UINT16_C(0x0400), 1000U);
  frame_hash = hash_bytes(UINT64_C(1469598103934665603), frame,
                          sizeof(frame));
  pcm_hash = hash_bytes(UINT64_C(1469598103934665603), pcm,
                        pcm_count * sizeof(pcm[0]));
  *out_result = (relay_result){
      .screen_hash = screen_hash,
      .frame_hash = frame_hash,
      .pcm_hash = pcm_hash,
      .guest_cycles = a64_machine_guest_cycles(machine),
      .complete_frames = a64_machine_frame_count(machine),
      .audio_samples = pcm_count,
      .nonzero_audio_samples = nonzero_audio_samples,
  };

  if (!require_condition(a64_machine_reset(machine) == A64_OK,
                         "public reset restarts the authored machine") ) {
    goto done;
  }
  populate_ready_state(machine);
  diagnostic.issue = A64_MEDIA_ISSUE_NONE;
  if (!require_condition(a64_machine_load_prg(machine, prg, prg_size,
                                               &diagnostic) == A64_OK,
                         "reset machine accepts a fresh copy of the PRG")) {
    goto done;
  }
  machine->cpu.pc = entry;
  machine->cpu.state = (uint8_t)A64_CPU_FETCH;
  machine->cpu.p = UINT8_C(0x24);
  machine->cpu.sp = UINT8_C(0xFD);
  if (!require_condition(advance_av_partitioned(
                             machine, 500U, partition_cycles, reset_pcm,
                             sizeof(reset_pcm) / sizeof(reset_pcm[0]),
                             &reset_sample_count, &reset_frames) &&
                             relay_title_is(machine, title, sizeof(title),
                                            UINT16_C(0x0400)) &&
                             relay_title_is(machine, waiting, sizeof(waiting),
                                            UINT16_C(0x0428)),
                         "reset and reload reproduce the original waiting screen")) {
    goto done;
  }
  if (!require_condition(reset_sample_count > 0U,
                         "reset replay advances audio cadence")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  a64_machine_destroy(&control);
  return ok;
}

static int test_relay_game(void) {
  relay_result port1;
  relay_result port1_replay;
  relay_result port2;
  relay_result port2_replay;
  if (!run_relay_game(1U, (uint64_t)A64_PAL_CYCLES_PER_FRAME, &port1) ||
      !run_relay_game(1U, (uint64_t)A64_PAL_CYCLES_PER_FRAME / 3U + 1U,
                      &port1_replay) ||
      !run_relay_game(2U, (uint64_t)A64_PAL_CYCLES_PER_FRAME / 4U,
                      &port2) ||
      !run_relay_game(2U, (uint64_t)A64_PAL_CYCLES_PER_FRAME / 3U + 1U,
                      &port2_replay)) {
    return 0;
  }
  return require_condition(port1.screen_hash == port2.screen_hash &&
                               port1.frame_hash == port2.frame_hash,
                           "both joystick ports reach the same visible goal") &&
         require_condition(port1.screen_hash == port1_replay.screen_hash &&
                               port1.frame_hash == port1_replay.frame_hash &&
                               port1.pcm_hash == port1_replay.pcm_hash &&
                               port1.guest_cycles ==
                                   port1_replay.guest_cycles &&
                               port1.complete_frames ==
                                   port1_replay.complete_frames &&
                               port1.audio_samples ==
                                   port1_replay.audio_samples,
                           "port 1 reset replay is stable across cycle partitions") &&
         require_condition(port2.screen_hash == port2_replay.screen_hash &&
                               port2.frame_hash == port2_replay.frame_hash &&
                               port2.pcm_hash == port2_replay.pcm_hash &&
                               port2.guest_cycles ==
                                   port2_replay.guest_cycles &&
                               port2.complete_frames ==
                                   port2_replay.complete_frames &&
                               port2.audio_samples ==
                                   port2_replay.audio_samples,
                           "port 2 reset replay is stable across cycle partitions");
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
