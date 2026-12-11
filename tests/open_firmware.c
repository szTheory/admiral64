#include <admiral64/machine.h>

#include "machine_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_STRIDE ((size_t)A64_FRAME_WIDTH * 3U)
#define FRAME_BYTES (FRAME_STRIDE * (size_t)A64_FRAME_HEIGHT)
#define READY_CELLS 6U

static const uint8_t ready_codes[READY_CELLS] = {18U, 5U, 1U, 4U, 25U, 46U};

typedef struct ready_checkpoint {
  uint64_t guest_cycle;
  uint16_t row;
  uint16_t column;
  uint8_t screen[1000];
  uint8_t frame[FRAME_BYTES];
} ready_checkpoint;

static int require_condition(int condition, const char *name) {
  if (condition == 0) {
    (void)fprintf(stderr, "FAIL: %s\n", name);
    return 0;
  }
  return 1;
}

static void report_cpu_stop(const a64_machine *machine, const char *reason) {
  const size_t count = a64_machine_test_trace_count(machine);
  const size_t first = count > 8U ? count - 8U : 0U;
  size_t i;
  const uint16_t opcode_pc = machine->cpu.halted != 0U && machine->cpu.pc != 0U
                                 ? (uint16_t)(machine->cpu.pc - 1U)
                                 : machine->cpu.pc;
  (void)fprintf(stderr,
                "STOP: reason=%s last_guest_cycle=%" PRIu64
                " pc=$%04X opcode=$%02X halted=%u\n",
                reason, a64_machine_guest_cycles(machine), opcode_pc,
                machine->cpu.opcode, machine->cpu.halted);
  for (i = first; i < count; ++i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i, &event)) {
      (void)fprintf(stderr,
                    "TRACE: cycle=%" PRIu64 " addr=$%04X value=$%02X"
                    " phase=%u owner=%u ba=%u aec=%u\n",
                    event.guest_cycle, event.address, event.value,
                    event.requested_phase, event.owner, event.ba_low,
                    event.aec_low);
    }
  }
}

static int make_synthetic_machine(a64_machine **out_machine,
                                  uint8_t basic[A64_BASIC_ROM_BYTES],
                                  uint8_t kernal[A64_KERNAL_ROM_BYTES],
                                  uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x78); /* SEI at $FCE2 */
  kernal[0x1CE3U] = UINT8_C(0xD8); /* CLD at $FCE3 */
  kernal[0x1CE4U] = UINT8_C(0xEA); /* NOP at $FCE4 */
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cld(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_synthetic_machine(&machine, basic, kernal,
                                                 character),
                         "synthetic reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 5U) == A64_OK,
                         "five reset cycles execute")) {
    goto done;
  }
  {
    static const uint16_t addresses[5] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE3)};
    static const uint8_t values[5] = {UINT8_C(0xE2), UINT8_C(0xFC),
                                      UINT8_C(0x78), UINT8_C(0xD8),
                                      UINT8_C(0xD8)};
    static const uint8_t phases[5] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_OPCODE_FETCH};
    size_t i;
    if (!require_condition(a64_machine_test_trace_count(machine) == 5U,
                           "five reset bus phases are observed")) {
      goto done;
    }
    for (i = 0U; i < 5U; ++i) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, i, &event) &&
                                 event.address == addresses[i] &&
                                 event.value == values[i] &&
                                 event.requested_phase == phases[i],
                             "reset vector, SEI, and CLD bus trace matches")) {
        goto done;
      }
    }
  }
  if (!require_condition(machine->cpu.state == (uint8_t)A64_CPU_IMPLIED,
                         "CLD decodes as an implied instruction")) {
    report_cpu_stop(machine, "CLD unsupported after reset trace");
    goto done;
  }
  machine->cpu.p = UINT8_C(0xED);
  a64_cpu6510_cycle(machine, 1U, 0U);
  if (!require_condition(machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.state ==
                                 (uint8_t)A64_CPU_IMPLIED &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "stalled CLD dummy read does not commit status")) {
    goto done;
  }
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->cpu.p == UINT8_C(0xE5) &&
                             machine->cpu.state == (uint8_t)A64_CPU_FETCH &&
                             machine->current_trace.address ==
                                 UINT16_C(0xFCE4) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DUMMY_READ &&
                             machine->current_trace.owner == A64_BUS_OWNER_CPU,
                         "CLD clears only D on its completing dummy read")) {
    goto done;
  }
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->cpu.opcode == UINT8_C(0xEA) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             machine->current_trace.address ==
                                 UINT16_C(0xFCE4) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_OPCODE_FETCH,
                         "the next opcode fetch follows CLD")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_txs(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x9A); /* TXS at $FCE2 */
  kernal[0x1CE3U] = UINT8_C(0xEA); /* NOP at $FCE3 */
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic TXS reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "reset vector reaches the TXS opcode")) {
    goto done;
  }
  machine->cpu.x = UINT8_C(0x42);
  machine->cpu.p = UINT8_C(0xED);
  if (!require_condition(a64_machine_advance_cycles(machine, 1U) == A64_OK &&
                             machine->cpu.state ==
                                 (uint8_t)A64_CPU_IMPLIED,
                         "TXS fetches as an implied instruction")) {
    report_cpu_stop(machine, "TXS unsupported at reset checkpoint");
    goto done;
  }
  a64_cpu6510_cycle(machine, 1U, 0U);
  if (!require_condition(machine->cpu.sp == UINT8_C(0xFD) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.state ==
                                 (uint8_t)A64_CPU_IMPLIED,
                         "stalled TXS dummy read leaves SP and flags alone")) {
    goto done;
  }
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->cpu.sp == UINT8_C(0x42) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.state == (uint8_t)A64_CPU_FETCH &&
                             machine->current_trace.address ==
                                 UINT16_C(0xFCE3) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DUMMY_READ &&
                             machine->current_trace.owner == A64_BUS_OWNER_CPU,
                         "TXS copies X to SP on its dummy read without flags")) {
    goto done;
  }
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->cpu.opcode == UINT8_C(0xEA) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->current_trace.address ==
                                 UINT16_C(0xFCE3) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_OPCODE_FETCH,
                         "TXS is followed by the next opcode fetch")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int read_exact_file(const char *directory, const char *name,
                           uint8_t *destination, size_t expected_size) {
  char path[4096];
  FILE *file;
  size_t bytes;
  int path_length;
  int extra;
  path_length = snprintf(path, sizeof(path), "%s/%s", directory, name);
  if (path_length < 0 || (size_t)path_length >= sizeof(path)) {
    return 0;
  }
  file = fopen(path, "rb");
  if (file == NULL) {
    (void)fprintf(stderr, "FAIL: cannot open pinned role file %s\n", name);
    return 0;
  }
  bytes = fread(destination, 1U, expected_size, file);
  extra = fgetc(file);
  if (fclose(file) != 0 || bytes != expected_size || extra != EOF) {
    (void)fprintf(stderr,
                  "FAIL: role file %s has an unexpected byte length\n", name);
    return 0;
  }
  return 1;
}

static int find_ready_screen(const a64_machine *machine, uint16_t *out_row,
                             uint16_t *out_column,
                             uint8_t out_screen[1000]) {
  const uint16_t bank_base = (uint16_t)((uint16_t)machine->vic.bank << 14U);
  const uint16_t screen_base =
      (uint16_t)((uint16_t)(machine->vic.registers[0x18U] & 0xF0U) << 6U);
  unsigned cell;
  for (cell = 0U; cell < 1000U; ++cell) {
    out_screen[cell] = a64_bus_read_vic(
        (a64_machine *)machine, (uint16_t)(bank_base + screen_base + cell));
  }
  for (cell = 0U; cell + READY_CELLS <= 1000U; ++cell) {
    const unsigned column = cell % 40U;
    unsigned index;
    if (column + READY_CELLS > 40U) {
      continue;
    }
    for (index = 0U; index < READY_CELLS; ++index) {
      if (out_screen[cell + index] != ready_codes[index]) {
        break;
      }
    }
    if (index == READY_CELLS) {
      *out_row = (uint16_t)(cell / 40U);
      *out_column = (uint16_t)column;
      return 1;
    }
  }
  return 0;
}

static int verify_ready_glyphs(const a64_machine *machine,
                               const uint8_t character[A64_CHARACTER_ROM_BYTES],
                               const ready_checkpoint *checkpoint) {
  static const uint8_t palette[16][3] = {
      {0x00U, 0x00U, 0x00U}, {0xFFU, 0xFFU, 0xFFU}, {0x88U, 0x00U, 0x00U},
      {0xAAU, 0xFFU, 0xEEU}, {0xCCU, 0x44U, 0xCCU}, {0x00U, 0xCCU, 0x55U},
      {0x00U, 0x00U, 0xAAU}, {0xEEU, 0xEEU, 0x77U}, {0xDDU, 0x88U, 0x55U},
      {0x66U, 0x44U, 0x00U}, {0xFFU, 0x77U, 0x77U}, {0x33U, 0x33U, 0x33U},
      {0x77U, 0x77U, 0x77U}, {0xAAU, 0xFFU, 0x66U}, {0x00U, 0x88U, 0xFFU},
      {0xBBU, 0xBBU, 0xBBU},
  };
  uint8_t frame[FRAME_BYTES];
  size_t index;
  if (a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                   FRAME_STRIDE) != A64_OK) {
    return 0;
  }
  for (index = 0U; index < READY_CELLS; ++index) {
    const uint32_t x = A64_DISPLAY_X +
                       ((uint32_t)checkpoint->column + (uint32_t)index) * 8U;
    const uint32_t y = A64_DISPLAY_Y + (uint32_t)checkpoint->row * 8U;
    const uint8_t code = ready_codes[index];
    const uint8_t color = (uint8_t)(machine->bus.color_ram[
        ((size_t)checkpoint->row * 40U + checkpoint->column + index) &
        1023U] & UINT8_C(0x0F));
    const uint8_t background = machine->vic.background_color;
    unsigned glyph_y;
    for (glyph_y = 0U; glyph_y < 8U; ++glyph_y) {
      const uint8_t bits = character[(size_t)code * 8U + glyph_y];
      unsigned glyph_x;
      for (glyph_x = 0U; glyph_x < 8U; ++glyph_x) {
        const uint8_t expected_color =
            (bits & (uint8_t)(UINT8_C(0x80) >> glyph_x)) != 0U ? color
                                                                 : background;
        const size_t offset =
            ((size_t)(y + glyph_y) * (size_t)A64_FRAME_WIDTH + x + glyph_x) *
            3U;
        const uint8_t *rgb = frame + offset;
        if (offset + 2U >= sizeof(frame)) {
          return 0;
        }
        if (rgb[0] != palette[expected_color][0] ||
            rgb[1] != palette[expected_color][1] ||
            rgb[2] != palette[expected_color][2]) {
          return 0;
        }
      }
    }
  }
  return 1;
}

static int boot_to_ready(a64_machine *machine,
                         const uint8_t kernal[A64_KERNAL_ROM_BYTES],
                         const uint8_t character[A64_CHARACTER_ROM_BYTES],
                         ready_checkpoint *checkpoint) {
  unsigned frame;
  if (a64_machine_advance_cycles(machine, 5U) != A64_OK) {
    report_cpu_stop(machine, "could not advance initial reset cycles");
    return 0;
  }
  if (machine->cpu.halted != 0U) {
    const uint16_t address = machine->cpu.pc == 0U
                                 ? machine->cpu.pc
                                 : (uint16_t)(machine->cpu.pc - 1U);
    (void)fprintf(stderr,
                  "FAIL: firmware has not reached BASIC READY; reset vector"
                  "=$%02X%02X, stop opcode=$%02X after %" PRIu64
                  " guest cycles at $%04X\n",
                  kernal[0x1FFDU], kernal[0x1FFCU], machine->cpu.opcode,
                  a64_machine_guest_cycles(machine), address);
    report_cpu_stop(machine, "unsupported or halted firmware instruction");
    return 0;
  }
  for (frame = 0U; frame < 300U; ++frame) {
    const uint64_t cycles = frame == 0U
                                ? (uint64_t)A64_PAL_CYCLES_PER_FRAME - 5U
                                : (uint64_t)A64_PAL_CYCLES_PER_FRAME;
    uint16_t row = 0U;
    uint16_t column = 0U;
    if (a64_machine_advance_cycles(machine, cycles) != A64_OK) {
      report_cpu_stop(machine, "PAL guest advance failed");
      return 0;
    }
    if (machine->cpu.halted != 0U) {
      report_cpu_stop(machine, "firmware stopped before READY");
      return 0;
    }
    if (find_ready_screen(machine, &row, &column, checkpoint->screen)) {
      checkpoint->guest_cycle = a64_machine_guest_cycles(machine);
      checkpoint->row = row;
      checkpoint->column = column;
      if (!require_condition(
              a64_machine_copy_frame_rgb24(machine, checkpoint->frame,
                                           sizeof(checkpoint->frame),
                                           FRAME_STRIDE) == A64_OK,
              "completed RGB24 frame is available at READY")) {
        return 0;
      }
      if (!require_condition(verify_ready_glyphs(machine, character,
                                                  checkpoint),
                             "READY glyph pixels match pinned chargen bits")) {
        return 0;
      }
      return 1;
    }
  }
  report_cpu_stop(machine, "300 PAL-frame READY budget exhausted");
  return require_condition(0, "firmware reaches guest-generated BASIC READY");
}

static int test_ready(const char *directory) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  ready_checkpoint first;
  ready_checkpoint second;
  int ok = 0;
  if (!read_exact_file(directory, "basic_generic.rom", basic,
                       sizeof(basic)) ||
      !read_exact_file(directory, "kernal_generic.rom", kernal,
                       sizeof(kernal)) ||
      !read_exact_file(directory, "chargen_openroms.rom", character,
                       sizeof(character))) {
    return 0;
  }
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK,
                         "machine allocation succeeds") ||
      !require_condition(a64_machine_load_firmware(machine, &firmware) ==
                             A64_OK,
                         "pinned role images load through public API")) {
    goto done;
  }
  if (!require_condition(boot_to_ready(machine, kernal, character, &first),
                         "first cold reset reaches visible BASIC READY")) {
    goto done;
  }
  if (!require_condition(a64_machine_reset(machine) == A64_OK,
                         "second cold reset succeeds")) {
    goto done;
  }
  if (!require_condition(boot_to_ready(machine, kernal, character, &second),
                         "second cold reset reaches visible BASIC READY")) {
    goto done;
  }
  if (!require_condition(first.guest_cycle == second.guest_cycle &&
                             first.row == second.row &&
                             first.column == second.column &&
                             memcmp(first.screen, second.screen,
                                    sizeof(first.screen)) == 0 &&
                             memcmp(first.frame, second.frame,
                                    sizeof(first.frame)) == 0,
                         "cold boots reach identical READY screen and cycle")) {
    goto done;
  }
  (void)printf("open_firmware_ready: guest_cycle=%" PRIu64
               " frame=%" PRIu64 " READY=(%u,%u) cold_boots=2\n",
               first.guest_cycle,
               first.guest_cycle / (uint64_t)A64_PAL_CYCLES_PER_FRAME,
               first.row, first.column);
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "--cld") == 0) {
    const int passed = test_cld();
    if (passed != 0) {
      (void)puts("open_firmware_cld: NMOS status and bus witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--txs") == 0) {
    const int passed = test_txs();
    if (passed != 0) {
      (void)puts("open_firmware_txs: register and bus witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--ready") == 0) {
    return test_ready(argv[2]) != 0 ? 0 : 1;
  }
  (void)fprintf(stderr, "usage: %s --cld | --ready ROM_DIRECTORY\n", argv[0]);
  return 2;
}

