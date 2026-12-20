#include <admiral64/machine.h>

#include "machine_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_STRIDE ((size_t)A64_FRAME_WIDTH * 3U)
#define FRAME_BYTES (FRAME_STRIDE * (size_t)A64_FRAME_HEIGHT)
#define READY_CELLS 6U
#define CARTRIDGE_16K_CELLS 6U
#define CARTRIDGE_16K_BYTES 16480U
#define CARTRIDGE_16K_SINGLE_BYTES 16464U
#define CARTRIDGE_CHIP_HEADER_BYTES 16U

static const uint8_t ready_codes[READY_CELLS] = {18U, 5U, 1U, 4U, 25U, 46U};
static const uint8_t cartridge_16k_codes[CARTRIDGE_16K_CELLS] = {
    0x31U, 0x36U, 0x0BU, 0x20U, 0x0FU, 0x0BU};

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
  a64_trace_event preceding[7];
  size_t preceding_count = 0U;
  size_t i;
  const uint8_t has_halt = machine->cpu_halt_observed;
  const uint64_t last_cycle = has_halt != 0U
                                  ? machine->cpu_halt_cycle
                                  : a64_machine_guest_cycles(machine);
  const uint16_t opcode_pc = has_halt != 0U &&
                                     machine->cpu_halt_trace.owner ==
                                         A64_BUS_OWNER_CPU
                                 ? machine->cpu_halt_trace.address
                                 : (machine->cpu.pc != 0U
                                        ? (uint16_t)(machine->cpu.pc - 1U)
                                        : machine->cpu.pc);
  (void)fprintf(stderr,
                "STOP: reason=%s last_guest_cycle=%" PRIu64
                " guest_cycles_now=%" PRIu64
                " pc=$%04X opcode=$%02X halted=%u\n",
                reason, last_cycle, a64_machine_guest_cycles(machine),
                opcode_pc,
                has_halt != 0U ? machine->cpu_halt_trace.value
                               : machine->cpu.opcode,
                machine->cpu.halted);
  for (i = count; i > 0U && preceding_count < 7U; --i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i - 1U, &event) &&
        event.guest_cycle < last_cycle && event.owner != A64_BUS_OWNER_NONE) {
      preceding[preceding_count++] = event;
    }
  }
  while (preceding_count > 0U) {
    const a64_trace_event *event = &preceding[--preceding_count];
    (void)fprintf(stderr,
                  "TRACE: cycle=%" PRIu64 " addr=$%04X value=$%02X"
                  " phase=%u owner=%u ba=%u aec=%u\n",
                  event->guest_cycle, event->address, event->value,
                  event->requested_phase, event->owner, event->ba_low,
                  event->aec_low);
  }
  if (has_halt != 0U) {
    const a64_trace_event *event = &machine->cpu_halt_trace;
    (void)fprintf(stderr,
                  "TRACE: halt cycle=%" PRIu64 " addr=$%04X value=$%02X"
                  " phase=%u owner=%u ba=%u aec=%u\n",
                  event->guest_cycle, event->address, event->value,
                  event->requested_phase, event->owner, event->ba_low,
                  event->aec_low);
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
  a64_cpu6510_cycle(machine, 1U, 1U);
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
  a64_cpu6510_cycle(machine, 1U, 1U);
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

static int test_tsx(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xBA); /* TSX */
  kernal[0x1CE3U] = UINT8_C(0xBA);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic TSX image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "TSX test completes reset vector")) {
    goto done;
  }
  machine->cpu.sp = UINT8_C(0x00);
  machine->cpu.a = UINT8_C(0x55);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.sp == UINT8_C(0x00) &&
                             machine->cpu.x == UINT8_C(0x00) &&
                             machine->cpu.a == UINT8_C(0x55) &&
                             machine->cpu.p == UINT8_C(0x6F) &&
                             machine->cpu.pc == UINT16_C(0xFCE3),
                         "TSX transfers zero SP and updates Z only")) {
    report_cpu_stop(machine, "TSX zero transfer did not complete");
    goto done;
  }
  machine->cpu.sp = UINT8_C(0xFF);
  machine->cpu.a = UINT8_C(0x22);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.sp == UINT8_C(0xFF) &&
                             machine->cpu.x == UINT8_C(0xFF) &&
                             machine->cpu.a == UINT8_C(0x22) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "TSX transfers negative SP and preserves other flags")) {
    report_cpu_stop(machine, "TSX negative transfer did not complete");
    goto done;
  }
  {
    a64_trace_event zero_dummy;
    a64_trace_event negative_dummy;
    if (!require_condition(a64_machine_test_trace_get(machine, 3U,
                                                       &zero_dummy) &&
                               a64_machine_test_trace_get(machine, 5U,
                                                          &negative_dummy) &&
                               zero_dummy.address == UINT16_C(0xFCE3) &&
                               negative_dummy.address == UINT16_C(0xFCE4) &&
                               zero_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               negative_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ,
                           "TSX uses the implied dummy-read bus cycle")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_jsr_machine(a64_machine **out_machine,
                            uint8_t basic[A64_BASIC_ROM_BYTES],
                            uint8_t kernal[A64_KERNAL_ROM_BYTES],
                            uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x20); /* JSR $1234 at $FCE2 */
  kernal[0x1CE3U] = UINT8_C(0x34);
  kernal[0x1CE4U] = UINT8_C(0x12);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_jsr(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  a64_machine *stalled_machine = NULL;
  int ok = 0;
  if (!require_condition(make_jsr_machine(&machine, basic, kernal,
                                           character),
                         "synthetic JSR reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 8U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0x1234) &&
                             machine->cpu.sp == UINT8_C(0xFB) &&
                             machine->bus.ram[0x01FDU] == UINT8_C(0xFC) &&
                             machine->bus.ram[0x01FCU] == UINT8_C(0xE4),
                         "JSR fetches both operands and pushes return PC high-low")) {
    report_cpu_stop(machine, "JSR did not complete six bus cycles");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x01FD), UINT16_C(0x01FD),
        UINT16_C(0x01FC), UINT16_C(0xFCE4)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x20), UINT8_C(0x34),
        UINT8_C(0x00), UINT8_C(0xFC), UINT8_C(0xE4), UINT8_C(0x12)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_STACK,
        A64_CPU_PHASE_STACK, A64_CPU_PHASE_OPERAND};
    size_t index;
    if (!require_condition(a64_machine_test_trace_count(machine) == 8U,
                           "JSR witness records all eight reset and call cycles")) {
      goto done;
    }
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "JSR bus cycles match literal NMOS expectations")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_jsr_machine(&stalled_machine, basic, kernal,
                                           character),
                         "second synthetic JSR image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(stalled_machine, 4U) ==
                             A64_OK &&
                             stalled_machine->cpu.halted == 0U,
                         "JSR reaches its stack dummy read")) {
    report_cpu_stop(stalled_machine, "JSR did not reach stack dummy read");
    goto done;
  }
  stalled_machine->bus.ram[0x01FDU] = UINT8_C(0x7B);
  {
    const uint8_t state_before = stalled_machine->cpu.state;
    const uint8_t flags_before = stalled_machine->cpu.p;
    a64_cpu6510_cycle(stalled_machine, 1U, 1U);
    if (!require_condition(stalled_machine->cpu.state == state_before &&
                               stalled_machine->cpu.sp == UINT8_C(0xFD) &&
                               stalled_machine->cpu.pc == UINT16_C(0xFCE4) &&
                               stalled_machine->cpu.p == flags_before &&
                               stalled_machine->bus.ram[0x01FDU] ==
                                   UINT8_C(0x7B),
                           "stalled JSR stack read does not advance or write")) {
      goto done;
    }
  }
  a64_cpu6510_cycle(stalled_machine, 0U, 0U);
  if (!require_condition(stalled_machine->current_trace.address ==
                             UINT16_C(0x01FD) &&
                             stalled_machine->current_trace.value ==
                                 UINT8_C(0x7B) &&
                             stalled_machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DUMMY_READ &&
                             stalled_machine->current_trace.owner ==
                                 A64_BUS_OWNER_CPU &&
                             stalled_machine->cpu.sp == UINT8_C(0xFD),
                         "JSR performs its dummy stack read before pushes")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(stalled_machine, 3U) ==
                             A64_OK &&
                             stalled_machine->cpu.pc == UINT16_C(0x1234) &&
                             stalled_machine->cpu.sp == UINT8_C(0xFB) &&
                             stalled_machine->bus.ram[0x01FDU] ==
                                 UINT8_C(0xFC) &&
                             stalled_machine->bus.ram[0x01FCU] ==
                                 UINT8_C(0xE4),
                         "stalled JSR resumes with ordered return pushes")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  a64_machine_destroy(&stalled_machine);
  return ok;
}

static int test_jmp_indirect(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x6C); /* JMP ($20FF) */
  kernal[0x1CE3U] = UINT8_C(0xFF);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic indirect-JMP image loads")) {
    goto done;
  }
  machine->bus.ram[0x20FFU] = UINT8_C(0x34);
  machine->bus.ram[0x2000U] = UINT8_C(0x12);
  machine->bus.ram[0x2100U] = UINT8_C(0x56);
  if (!require_condition(a64_machine_advance_cycles(machine, 7U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0x1234) &&
                             machine->cpu.sp == UINT8_C(0xFD) &&
                             a64_machine_guest_cycles(machine) == 7U,
                         "indirect JMP wraps high-byte read within the pointer page")) {
    report_cpu_stop(machine, "indirect JMP did not complete page-wrapped read");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x20FF),
        UINT16_C(0x2000)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x6C),
        UINT8_C(0xFF), UINT8_C(0x20), UINT8_C(0x34),
        UINT8_C(0x12)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "indirect JMP reads the NMOS page-wrap addresses in order")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_absx_machine(a64_machine **out_machine,
                             uint8_t basic[A64_BASIC_ROM_BYTES],
                             uint8_t kernal[A64_KERNAL_ROM_BYTES],
                             uint8_t character[A64_CHARACTER_ROM_BYTES],
                             uint8_t operand_low, uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xBD); /* LDA absolute,X at $FCE2 */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_absx(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *stalled = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_absx_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0xF8),
                                           UINT8_C(0x20)),
                         "page-crossing LDA image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing test completes reset vector")) {
    goto done;
  }
  crossing->cpu.x = UINT8_C(0x10);
  crossing->cpu.a = UINT8_C(0x33);
  crossing->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             crossing->cpu.a == UINT8_C(0x80) &&
                             crossing->cpu.p == UINT8_C(0xA4),
                         "crossing LDA discards wrong-page data and sets N")) {
    report_cpu_stop(crossing, "LDA absolute,X did not complete page crossing");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2008),
        UINT16_C(0x2108)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xBD), UINT8_C(0xF8),
        UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x80)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(crossing, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "absolute,X crossing trace matches literal addresses")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_absx_machine(&stalled, basic, kernal, character,
                                           UINT8_C(0xF8), UINT8_C(0x20)),
                         "stalled page-crossing LDA image loads")) {
    goto done;
  }
  stalled->bus.ram[0x2008U] = UINT8_C(0x11);
  stalled->bus.ram[0x2108U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(stalled, 2U) == A64_OK,
                         "stalled crossing test completes reset vector")) {
    goto done;
  }
  stalled->cpu.x = UINT8_C(0x10);
  stalled->cpu.a = UINT8_C(0x33);
  stalled->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(stalled, 3U) == A64_OK &&
                             stalled->cpu.halted == 0U,
                         "crossing LDA reaches wrong-page read")) {
    report_cpu_stop(stalled, "LDA absolute,X did not reach indexed read");
    goto done;
  }
  {
    const uint8_t state_before = stalled->cpu.state;
    a64_cpu6510_cycle(stalled, 1U, 1U);
    if (!require_condition(stalled->cpu.state == state_before &&
                               stalled->cpu.a == UINT8_C(0x33) &&
                               stalled->cpu.p == UINT8_C(0x24),
                           "stalled wrong-page read does not commit LDA")) {
      goto done;
    }
  }
  a64_cpu6510_cycle(stalled, 0U, 0U);
  if (!require_condition(stalled->current_trace.address ==
                             UINT16_C(0x2008) &&
                             stalled->current_trace.value == UINT8_C(0x11) &&
                             stalled->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DUMMY_READ &&
                             stalled->cpu.a == UINT8_C(0x33) &&
                             stalled->cpu.p == UINT8_C(0x24),
                         "completed wrong-page read stays a dummy cycle")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(stalled, 1U) == A64_OK &&
                             stalled->cpu.a == UINT8_C(0x80) &&
                             stalled->cpu.p == UINT8_C(0xA4),
                         "correct page read commits after the dummy cycle")) {
    goto done;
  }
  if (!require_condition(make_absx_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0x00),
                                           UINT8_C(0x21)),
                         "same-page LDA image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x5A);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page test completes reset vector")) {
    goto done;
  }
  same_page->cpu.x = UINT8_C(0x08);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.pc == UINT16_C(0xFCE5) &&
                             same_page->cpu.a == UINT8_C(0x5A) &&
                             a64_machine_guest_cycles(same_page) == 6U &&
                             a64_machine_test_trace_count(same_page) == 6U,
                         "same-page LDA uses four instruction cycles")) {
    report_cpu_stop(same_page, "same-page LDA did not complete in four cycles");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(same_page, 5U, &event) &&
                               event.address == UINT16_C(0x2108) &&
                               event.value == UINT8_C(0x5A) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "same-page LDA reads the effective address directly")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&stalled);
  a64_machine_destroy(&same_page);
  return ok;
}

static int make_indy_machine(a64_machine **out_machine,
                             uint8_t basic[A64_BASIC_ROM_BYTES],
                             uint8_t kernal[A64_KERNAL_ROM_BYTES],
                             uint8_t character[A64_CHARACTER_ROM_BYTES],
                             uint8_t opcode) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = opcode;
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_lda_indirect_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_indy_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0xB1)),
                         "page-crossing indirect,Y image loads")) {
    goto done;
  }
  crossing->bus.ram[0x0010U] = UINT8_C(0xF8);
  crossing->bus.ram[0x0011U] = UINT8_C(0x20);
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing indirect,Y completes reset vector")) {
    goto done;
  }
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.a = UINT8_C(0x33);
  crossing->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(crossing, 6U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.pc == UINT16_C(0xFCE4) &&
                             crossing->cpu.a == UINT8_C(0x80) &&
                             crossing->cpu.p == UINT8_C(0xA4) &&
                             a64_machine_guest_cycles(crossing) == 8U,
                         "indirect,Y reads target after a page-cross dummy cycle")) {
    report_cpu_stop(crossing, "LDA indirect,Y did not complete page crossing");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0011),
        UINT16_C(0x2008), UINT16_C(0x2108)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xB1), UINT8_C(0x10),
        UINT8_C(0xF8), UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x80)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(crossing, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "indirect,Y pointer and crossed-page reads are ordered")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_indy_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0xB1)),
                         "same-page indirect,Y image loads")) {
    goto done;
  }
  same_page->bus.ram[0x0010U] = UINT8_C(0x00);
  same_page->bus.ram[0x0011U] = UINT8_C(0x21);
  same_page->bus.ram[0x2108U] = UINT8_C(0x5A);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page indirect,Y completes reset vector")) {
    goto done;
  }
  same_page->cpu.y = UINT8_C(0x08);
  if (!require_condition(a64_machine_advance_cycles(same_page, 5U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.pc == UINT16_C(0xFCE4) &&
                             same_page->cpu.a == UINT8_C(0x5A) &&
                             a64_machine_guest_cycles(same_page) == 7U &&
                             a64_machine_test_trace_count(same_page) == 7U,
                         "same-page indirect,Y skips the extra read cycle")) {
    report_cpu_stop(same_page, "same-page LDA indirect,Y did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int test_sta_indirect_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_indy_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0x91)),
                         "page-crossing STA indirect,Y image loads")) {
    goto done;
  }
  crossing->bus.ram[0x0010U] = UINT8_C(0xF8);
  crossing->bus.ram[0x0011U] = UINT8_C(0x20);
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing STA indirect,Y completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x5A);
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0xA4);
  if (!require_condition(a64_machine_advance_cycles(crossing, 6U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x5A) &&
                             crossing->cpu.y == UINT8_C(0x10) &&
                             crossing->cpu.p == UINT8_C(0xA4) &&
                             crossing->cpu.pc == UINT16_C(0xFCE4) &&
                             crossing->bus.ram[0x2008U] == UINT8_C(0x11) &&
                             crossing->bus.ram[0x2108U] == UINT8_C(0x5A) &&
                             a64_machine_guest_cycles(crossing) == 8U,
                         "STA indirect,Y writes only after its pointer and dummy read")) {
    report_cpu_stop(crossing, "STA indirect,Y did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0011),
        UINT16_C(0x2008), UINT16_C(0x2108)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x91), UINT8_C(0x10),
        UINT8_C(0xF8), UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x5A)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(crossing, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "STA indirect,Y writes after pointer reads and provisional address")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_indy_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0x91)),
                         "same-page STA indirect,Y image loads")) {
    goto done;
  }
  same_page->bus.ram[0x0010U] = UINT8_C(0x00);
  same_page->bus.ram[0x0011U] = UINT8_C(0x21);
  same_page->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page STA indirect,Y completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0x5A);
  same_page->cpu.y = UINT8_C(0x08);
  if (!require_condition(a64_machine_advance_cycles(same_page, 6U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->bus.ram[0x2108U] == UINT8_C(0x5A) &&
                             a64_machine_guest_cycles(same_page) == 8U &&
                             a64_machine_test_trace_count(same_page) == 8U,
                         "same-page STA indirect,Y keeps its provisional read cycle")) {
    report_cpu_stop(same_page, "same-page STA indirect,Y did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int make_cmpx_machine(a64_machine **out_machine,
                             uint8_t basic[A64_BASIC_ROM_BYTES],
                             uint8_t kernal[A64_KERNAL_ROM_BYTES],
                             uint8_t character[A64_CHARACTER_ROM_BYTES],
                             uint8_t operand_low, uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xDD); /* CMP absolute,X at $FCE2 */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cmpx(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_cmpx_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0xF8),
                                           UINT8_C(0x20)),
                         "page-crossing CMP image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x00);
  crossing->bus.ram[0x2108U] = UINT8_C(0x50);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "CMP test completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x50);
  crossing->cpu.x = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x50) &&
                             crossing->cpu.p == UINT8_C(0x6F) &&
                             crossing->cpu.pc == UINT16_C(0xFCE5),
                         "CMP absolute,X compares correct-page data and sets C/Z")) {
    report_cpu_stop(crossing, "CMP absolute,X did not complete comparison");
    goto done;
  }
  {
    a64_trace_event wrong_page;
    a64_trace_event effective;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U,
                                                       &wrong_page) &&
                               a64_machine_test_trace_get(crossing, 6U,
                                                          &effective) &&
                               wrong_page.address == UINT16_C(0x2008) &&
                               wrong_page.value == UINT8_C(0x00) &&
                               wrong_page.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               effective.address == UINT16_C(0x2108) &&
                               effective.value == UINT8_C(0x50) &&
                               effective.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "CMP crossing trace discards the provisional byte")) {
      goto done;
    }
  }
  if (!require_condition(make_cmpx_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0x00),
                                           UINT8_C(0x21)),
                         "same-page CMP image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page CMP completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0x40);
  same_page->cpu.x = UINT8_C(0x08);
  same_page->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.a == UINT8_C(0x40) &&
                             same_page->cpu.p == UINT8_C(0xEC) &&
                             a64_machine_guest_cycles(same_page) == 6U &&
                             a64_machine_test_trace_count(same_page) == 6U,
                         "same-page CMP clears carry and sets negative in four cycles")) {
    report_cpu_stop(same_page, "same-page CMP did not complete in four cycles");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int make_cmp_absolute_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xCD); /* CMP $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cmp_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *less = NULL;
  a64_machine *equal = NULL;
  int ok = 0;
  if (!require_condition(make_cmp_absolute_machine(&less, basic, kernal,
                                                    character),
                         "less-than CMP absolute image loads")) {
    goto done;
  }
  less->bus.ram[0x2000U] = UINT8_C(0x30);
  if (!require_condition(a64_machine_advance_cycles(less, 2U) == A64_OK,
                         "CMP absolute test completes reset vector")) {
    goto done;
  }
  less->cpu.a = UINT8_C(0x20);
  less->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(less, 4U) == A64_OK &&
                             less->cpu.halted == 0U &&
                             less->cpu.a == UINT8_C(0x20) &&
                             less->cpu.p == UINT8_C(0xEC) &&
                             less->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(less) == 6U,
                         "CMP absolute sets N and clears C while preserving V")) {
    report_cpu_stop(less, "CMP absolute did not complete comparison");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xCD),
        UINT8_C(0x00), UINT8_C(0x20), UINT8_C(0x30)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(less, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "CMP absolute reads opcode, address, and data in order")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_cmp_absolute_machine(&equal, basic, kernal,
                                                    character),
                         "equal CMP absolute image loads")) {
    goto done;
  }
  equal->bus.ram[0x2000U] = UINT8_C(0x50);
  if (!require_condition(a64_machine_advance_cycles(equal, 2U) == A64_OK,
                         "equal CMP absolute completes reset vector")) {
    goto done;
  }
  equal->cpu.a = UINT8_C(0x50);
  equal->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(equal, 4U) == A64_OK &&
                             equal->cpu.halted == 0U &&
                             equal->cpu.a == UINT8_C(0x50) &&
                             equal->cpu.p == UINT8_C(0x6F) &&
                             a64_machine_guest_cycles(equal) == 6U,
                         "CMP absolute sets C and Z for equal operands")) {
    report_cpu_stop(equal, "equal CMP absolute did not complete comparison");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&less);
  a64_machine_destroy(&equal);
  return ok;
}

static int make_cmp_absy_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES], uint8_t operand_low,
    uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xD9); /* CMP absolute,Y */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cmp_abs_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_cmp_absy_machine(&crossing, basic, kernal,
                                                character, UINT8_C(0xF8),
                                                UINT8_C(0x20)),
                         "page-crossing CMP absolute,Y image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x30);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing CMP absolute,Y completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x20);
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x20) &&
                             crossing->cpu.p == UINT8_C(0xEC) &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(crossing) == 7U,
                         "crossing CMP absolute,Y compares final-page data")) {
    report_cpu_stop(crossing, "CMP absolute,Y crossing did not complete");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event data;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U, &dummy) &&
                               a64_machine_test_trace_get(crossing, 6U, &data) &&
                               dummy.address == UINT16_C(0x2008) &&
                               dummy.value == UINT8_C(0x11) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               data.address == UINT16_C(0x2108) &&
                               data.value == UINT8_C(0x30) &&
                               data.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "crossing CMP absolute,Y reads provisional then final address")) {
      goto done;
    }
  }
  if (!require_condition(make_cmp_absy_machine(&same_page, basic, kernal,
                                                character, UINT8_C(0x00),
                                                UINT8_C(0x21)),
                         "same-page CMP absolute,Y image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x10);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page CMP absolute,Y completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0x10);
  same_page->cpu.y = UINT8_C(0x08);
  same_page->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.a == UINT8_C(0x10) &&
                             same_page->cpu.p == UINT8_C(0x6F) &&
                             same_page->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(same_page) == 6U,
                         "same-page CMP absolute,Y sets C/Z in four cycles")) {
    report_cpu_stop(same_page, "same-page CMP absolute,Y did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int make_cpx_machine(a64_machine **out_machine,
                            uint8_t basic[A64_BASIC_ROM_BYTES],
                            uint8_t kernal[A64_KERNAL_ROM_BYTES],
                            uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xEC); /* CPX absolute at $FCE2 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cpx_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *less = NULL;
  a64_machine *equal = NULL;
  int ok = 0;
  if (!require_condition(make_cpx_machine(&less, basic, kernal, character),
                         "less-than CPX image loads")) {
    goto done;
  }
  less->bus.ram[0x2000U] = UINT8_C(0x30);
  if (!require_condition(a64_machine_advance_cycles(less, 2U) == A64_OK,
                         "CPX test completes reset vector")) {
    goto done;
  }
  less->cpu.x = UINT8_C(0x20);
  less->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(less, 4U) == A64_OK &&
                             less->cpu.halted == 0U &&
                             less->cpu.x == UINT8_C(0x20) &&
                             less->cpu.p == UINT8_C(0xEC) &&
                             less->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(less) == 6U,
                         "CPX absolute sets N and clears C while preserving V")) {
    report_cpu_stop(less, "CPX absolute did not complete comparison");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xEC),
        UINT8_C(0x00), UINT8_C(0x20), UINT8_C(0x30)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(less, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "CPX absolute reads the operand and target in order")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_cpx_machine(&equal, basic, kernal, character),
                         "equal CPX image loads")) {
    goto done;
  }
  equal->bus.ram[0x2000U] = UINT8_C(0x50);
  if (!require_condition(a64_machine_advance_cycles(equal, 2U) == A64_OK,
                         "equal CPX test completes reset vector")) {
    goto done;
  }
  equal->cpu.x = UINT8_C(0x50);
  equal->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(equal, 4U) == A64_OK &&
                             equal->cpu.halted == 0U &&
                             equal->cpu.x == UINT8_C(0x50) &&
                             equal->cpu.p == UINT8_C(0x6F) &&
                             equal->cpu.pc == UINT16_C(0xFCE5),
                         "CPX absolute sets C and Z when registers match")) {
    report_cpu_stop(equal, "equal CPX absolute did not complete comparison");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&less);
  a64_machine_destroy(&equal);
  return ok;
}

static int make_cpx_immediate_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xE0); /* CPX #$30 */
  kernal[0x1CE3U] = UINT8_C(0x30);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cpx_immediate(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *less = NULL;
  a64_machine *equal = NULL;
  int ok = 0;
  if (!require_condition(make_cpx_immediate_machine(&less, basic, kernal,
                                                    character),
                         "less-than immediate CPX image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(less, 2U) == A64_OK,
                         "immediate CPX completes reset vector")) {
    goto done;
  }
  less->cpu.x = UINT8_C(0x20);
  less->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(less, 2U) == A64_OK &&
                             less->cpu.halted == 0U &&
                             less->cpu.x == UINT8_C(0x20) &&
                             less->cpu.p == UINT8_C(0xEC) &&
                             less->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(less) == 4U,
                         "immediate CPX sets N and clears C while preserving V")) {
    report_cpu_stop(less, "immediate CPX did not complete comparison");
    goto done;
  }
  {
    static const uint16_t addresses[4] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3)};
    static const uint8_t values[4] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xE0), UINT8_C(0x30)};
    size_t index;
    for (index = 0U; index < 4U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(less, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "immediate CPX reads its literal after opcode fetch")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_cpx_immediate_machine(&equal, basic, kernal,
                                                    character),
                         "equal immediate CPX image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(equal, 2U) == A64_OK,
                         "equal immediate CPX completes reset vector")) {
    goto done;
  }
  equal->cpu.x = UINT8_C(0x30);
  equal->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(equal, 2U) == A64_OK &&
                             equal->cpu.halted == 0U &&
                             equal->cpu.x == UINT8_C(0x30) &&
                             equal->cpu.p == UINT8_C(0x6F) &&
                             equal->cpu.pc == UINT16_C(0xFCE4),
                         "immediate CPX sets C and Z for equal operands")) {
    report_cpu_stop(equal, "equal immediate CPX did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&less);
  a64_machine_destroy(&equal);
  return ok;
}

static int make_adczp_machine(a64_machine **out_machine,
                              uint8_t basic[A64_BASIC_ROM_BYTES],
                              uint8_t kernal[A64_KERNAL_ROM_BYTES],
                              uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x65); /* ADC $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_adc_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *overflow = NULL;
  a64_machine *carry = NULL;
  int ok = 0;
  if (!require_condition(make_adczp_machine(&overflow, basic, kernal,
                                            character),
                         "overflow ADC zero-page image loads")) {
    goto done;
  }
  overflow->bus.ram[0x0010U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(overflow, 2U) == A64_OK,
                         "ADC zero-page completes reset vector")) {
    goto done;
  }
  overflow->cpu.a = UINT8_C(0x7F);
  overflow->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(overflow, 3U) == A64_OK &&
                             overflow->cpu.halted == 0U &&
                             overflow->cpu.a == UINT8_C(0x80) &&
                             overflow->cpu.p == UINT8_C(0xE4) &&
                             overflow->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(overflow) == 5U,
                         "ADC zero-page sets signed overflow and negative result")) {
    report_cpu_stop(overflow, "ADC zero-page did not complete arithmetic");
    goto done;
  }
  {
    static const uint16_t addresses[5] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010)};
    static const uint8_t values[5] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x65), UINT8_C(0x10),
        UINT8_C(0x01)};
    static const uint8_t phases[5] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 5U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(overflow, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "ADC zero-page reads its operand before arithmetic")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_adczp_machine(&carry, basic, kernal, character),
                         "carry-in ADC zero-page image loads")) {
    goto done;
  }
  carry->bus.ram[0x0010U] = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(carry, 2U) == A64_OK,
                         "carry-in ADC zero-page completes reset vector")) {
    goto done;
  }
  carry->cpu.a = UINT8_C(0xFF);
  carry->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(carry, 3U) == A64_OK &&
                             carry->cpu.halted == 0U &&
                             carry->cpu.a == UINT8_C(0x00) &&
                             carry->cpu.p == UINT8_C(0x27) &&
                             carry->cpu.pc == UINT16_C(0xFCE4),
                         "ADC zero-page includes carry-in and sets C/Z on wrap")) {
    report_cpu_stop(carry, "carry-in ADC zero-page did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&overflow);
  a64_machine_destroy(&carry);
  return ok;
}

static int test_decimal_arithmetic(void) {
  /* NMOS flags can differ from the adjusted result. Carry is set on a
   * decimal add overflow or a subtraction without borrow. */
  static const struct {
    uint8_t opcode, accumulator, operand, carry, result, status;
  } cases[] = {
      {0x69U, 0x09U, 0x01U, 0U, 0x10U, 0x28U},
      {0x69U, 0x79U, 0x00U, 1U, 0x80U, 0xE8U},
      {0x69U, 0x99U, 0x01U, 0U, 0x00U, 0xA9U},
      {0xE9U, 0x00U, 0x01U, 1U, 0x99U, 0xA8U},
      {0xE9U, 0x50U, 0x50U, 1U, 0x00U, 0x2BU},
  };
  const uint8_t basic[A64_BASIC_ROM_BYTES] = {0};
  const uint8_t kernal[A64_KERNAL_ROM_BYTES] = {0};
  const uint8_t character[A64_CHARACTER_ROM_BYTES] = {0};
  const a64_firmware_set firmware = {
      {basic, sizeof(basic)}, {kernal, sizeof(kernal)}, {character, sizeof(character)}};
  a64_machine *machine = NULL;
  int ok = 0;
  if (a64_machine_create(NULL, &machine) != A64_OK ||
      a64_machine_load_firmware(machine, &firmware) != A64_OK) {
    goto done;
  }
  for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    machine->cpu.pc = 0x0200U;
    machine->cpu.state = A64_CPU_FETCH;
    machine->cpu.a = cases[i].accumulator;
    machine->cpu.p = (uint8_t)(0x20U | cases[i].carry);
    machine->bus.ram[0x0200U] = 0xF8U; /* SED */
    machine->bus.ram[0x0201U] = cases[i].opcode;
    machine->bus.ram[0x0202U] = cases[i].operand;
    if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                               machine->cpu.pc == 0x0203U &&
                               machine->cpu.a == cases[i].result &&
                               machine->cpu.p == cases[i].status,
                           "NMOS decimal result, flags and instruction timing")) {
      (void)fprintf(stderr, "decimal case %zu: A=%02X P=%02X\n", i,
                    machine->cpu.a, machine->cpu.p);
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_adc_absy_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES], uint8_t operand_low,
    uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x79); /* ADC absolute,Y */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_adc_absolute_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_adc_absy_machine(&crossing, basic, kernal,
                                                character, UINT8_C(0xF8),
                                                UINT8_C(0x20)),
                         "page-crossing ADC absolute,Y image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing ADC absolute,Y completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x7F);
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x80) &&
                             crossing->cpu.y == UINT8_C(0x10) &&
                             crossing->cpu.p == UINT8_C(0xE4) &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(crossing) == 7U,
                         "crossing ADC absolute,Y adds indexed data and flags")) {
    report_cpu_stop(crossing, "ADC absolute,Y crossing did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2008),
        UINT16_C(0x2108)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x79), UINT8_C(0xF8),
        UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x01)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(crossing, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "crossing ADC absolute,Y reads wrong-page dummy then target")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_adc_absy_machine(&same_page, basic, kernal,
                                                character, UINT8_C(0x00),
                                                UINT8_C(0x21)),
                         "same-page ADC absolute,Y image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page ADC absolute,Y completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0xFE);
  same_page->cpu.y = UINT8_C(0x08);
  same_page->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.a == UINT8_C(0x00) &&
                             same_page->cpu.y == UINT8_C(0x08) &&
                             same_page->cpu.p == UINT8_C(0x27) &&
                             same_page->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(same_page) == 6U,
                         "same-page ADC absolute,Y carries into zero result")) {
    report_cpu_stop(same_page, "ADC absolute,Y same-page did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2108)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x79), UINT8_C(0x00),
        UINT8_C(0x21), UINT8_C(0x01)};
    static const uint8_t phases[6] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(same_page, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "same-page ADC absolute,Y reads target without dummy")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int test_adc_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x6D); /* ADC $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic absolute ADC reset image loads")) {
    goto done;
  }
  machine->bus.ram[UINT16_C(0x2000)] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "absolute ADC test completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x7F);
  machine->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xE4) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "ADC absolute reads then sets signed overflow and negative result")) {
    report_cpu_stop(machine, "ADC absolute did not complete arithmetic");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x6D), UINT8_C(0x00),
        UINT8_C(0x20), UINT8_C(0x01)};
    static const uint8_t phases[6] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "ADC absolute fetches its address before data")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_ldazp_machine(a64_machine **out_machine,
                              uint8_t basic[A64_BASIC_ROM_BYTES],
                              uint8_t kernal[A64_KERNAL_ROM_BYTES],
                              uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xA5); /* LDA $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_eor_immediate(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x49); /* EOR #$FF */
  kernal[0x1CE3U] = UINT8_C(0xFF);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic EOR immediate image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "EOR immediate test completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x00);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0xFF) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 4U,
                         "EOR immediate updates N/Z and preserves other flags")) {
    report_cpu_stop(machine, "EOR immediate did not complete");
    goto done;
  }
  {
    a64_trace_event operand;
    if (!require_condition(a64_machine_test_trace_get(machine, 3U, &operand) &&
                               operand.address == UINT16_C(0xFCE3) &&
                               operand.value == UINT8_C(0xFF) &&
                               operand.requested_phase ==
                                   A64_CPU_PHASE_OPERAND,
                           "EOR immediate reads its literal in cycle two")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_ora_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x05); /* ORA $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic ORA zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "ORA zero-page test completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x01);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x81) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "ORA zero-page updates N/Z after its data read")) {
    report_cpu_stop(machine, "ORA zero-page did not complete");
    goto done;
  }
  {
    a64_trace_event data;
    if (!require_condition(a64_machine_test_trace_get(machine, 4U, &data) &&
                               data.address == UINT16_C(0x0010) &&
                               data.value == UINT8_C(0x80) &&
                               data.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "ORA zero-page reads the selected byte on cycle three")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_lda_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_ldazp_machine(&machine, basic, kernal,
                                           character),
                         "LDA zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "LDA zero-page completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x5A);
  machine->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xA4) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "LDA zero-page loads data and updates N/Z")) {
    report_cpu_stop(machine, "LDA zero-page did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[5] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010)};
    static const uint8_t values[5] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA5), UINT8_C(0x10),
        UINT8_C(0x80)};
    static const uint8_t phases[5] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 5U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "LDA zero-page operand and data reads are ordered")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_sbc_absolute_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xED); /* SBC $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_sbc_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *overflow = NULL;
  a64_machine *borrow = NULL;
  int ok = 0;
  if (!require_condition(make_sbc_absolute_machine(&overflow, basic, kernal,
                                                    character),
                         "absolute SBC overflow image loads")) {
    goto done;
  }
  overflow->bus.ram[0x2000U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(overflow, 2U) == A64_OK,
                         "SBC absolute completes reset vector")) {
    goto done;
  }
  overflow->cpu.a = UINT8_C(0x80);
  overflow->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(overflow, 4U) == A64_OK &&
                             overflow->cpu.halted == 0U &&
                             overflow->cpu.a == UINT8_C(0x7E) &&
                             overflow->cpu.p == UINT8_C(0x65) &&
                             overflow->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(overflow) == 6U,
                         "SBC absolute includes borrow-in and computes overflow")) {
    report_cpu_stop(overflow, "SBC absolute did not complete subtraction");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xED),
        UINT8_C(0x00), UINT8_C(0x20), UINT8_C(0x01)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(overflow, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "SBC absolute fetches its target after both operands")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_sbc_absolute_machine(&borrow, basic, kernal,
                                                   character),
                         "absolute SBC borrow image loads")) {
    goto done;
  }
  borrow->bus.ram[0x2000U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(borrow, 2U) == A64_OK,
                         "borrow SBC completes reset vector")) {
    goto done;
  }
  borrow->cpu.a = UINT8_C(0x00);
  borrow->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(borrow, 4U) == A64_OK &&
                             borrow->cpu.halted == 0U &&
                             borrow->cpu.a == UINT8_C(0xFF) &&
                             borrow->cpu.p == UINT8_C(0xA4),
                         "SBC absolute sets N and clears C on underflow")) {
    report_cpu_stop(borrow, "underflow SBC absolute did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&overflow);
  a64_machine_destroy(&borrow);
  return ok;
}

static int make_inczp_machine(a64_machine **out_machine,
                              uint8_t basic[A64_BASIC_ROM_BYTES],
                              uint8_t kernal[A64_KERNAL_ROM_BYTES],
                              uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xE6); /* INC $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int make_sbc_absy_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES], uint8_t operand_low,
    uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xF9); /* SBC absolute,Y */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_sbc_absolute_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_sbc_absy_machine(&crossing, basic, kernal,
                                                character, UINT8_C(0xF8),
                                                UINT8_C(0x20)),
                         "page-crossing SBC absolute,Y image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x10);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing SBC absolute,Y completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x20);
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x10) &&
                             crossing->cpu.p == UINT8_C(0x25) &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(crossing) == 7U,
                         "crossing SBC absolute,Y subtracts final-page data")) {
    report_cpu_stop(crossing, "SBC absolute,Y crossing did not complete");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event data;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U, &dummy) &&
                               a64_machine_test_trace_get(crossing, 6U, &data) &&
                               dummy.address == UINT16_C(0x2008) &&
                               dummy.value == UINT8_C(0x11) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               data.address == UINT16_C(0x2108) &&
                               data.value == UINT8_C(0x10) &&
                               data.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "crossing SBC absolute,Y reads provisional then final address")) {
      goto done;
    }
  }
  if (!require_condition(make_sbc_absy_machine(&same_page, basic, kernal,
                                                character, UINT8_C(0x00),
                                                UINT8_C(0x21)),
                         "same-page SBC absolute,Y image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x20);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page SBC absolute,Y completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0x20);
  same_page->cpu.y = UINT8_C(0x08);
  same_page->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.a == UINT8_C(0x00) &&
                             same_page->cpu.p == UINT8_C(0x27) &&
                             same_page->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(same_page) == 6U,
                         "same-page SBC absolute,Y sets carry/zero in four cycles")) {
    report_cpu_stop(same_page, "same-page SBC absolute,Y did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int make_adc_absx_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES], uint8_t operand_low,
    uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x7D); /* ADC absolute,X */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_adc_absolute_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_adc_absx_machine(&crossing, basic, kernal,
                                                character, UINT8_C(0xF8),
                                                UINT8_C(0x20)),
                         "page-crossing ADC absolute,X image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing ADC absolute,X completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x7F);
  crossing->cpu.x = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x80) &&
                             crossing->cpu.p == UINT8_C(0xE4) &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(crossing) == 7U,
                         "crossing ADC absolute,X sets signed overflow")) {
    report_cpu_stop(crossing, "ADC absolute,X crossing did not complete");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event data;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U, &dummy) &&
                               a64_machine_test_trace_get(crossing, 6U, &data) &&
                               dummy.address == UINT16_C(0x2008) &&
                               dummy.value == UINT8_C(0x11) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               data.address == UINT16_C(0x2108) &&
                               data.value == UINT8_C(0x01) &&
                               data.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "crossing ADC absolute,X reads provisional then final address")) {
      goto done;
    }
  }
  if (!require_condition(make_adc_absx_machine(&same_page, basic, kernal,
                                                character, UINT8_C(0x00),
                                                UINT8_C(0x21)),
                         "same-page ADC absolute,X image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page ADC absolute,X completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0xFE);
  same_page->cpu.x = UINT8_C(0x08);
  same_page->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.a == UINT8_C(0x00) &&
                             same_page->cpu.p == UINT8_C(0x27) &&
                             same_page->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(same_page) == 6U,
                         "same-page ADC absolute,X carries into zero result")) {
    report_cpu_stop(same_page, "same-page ADC absolute,X did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int test_indirect_y_reads(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_indy_machine(&machine, basic, kernal, character,
                                            UINT8_C(0x71)),
                         "page-crossing ADC indirect,Y image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0xF8);
  machine->bus.ram[0x0011U] = UINT8_C(0x20);
  machine->bus.ram[0x2008U] = UINT8_C(0x11);
  machine->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "ADC indirect,Y completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x7F);
  machine->cpu.y = UINT8_C(0x10);
  machine->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xE4) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "ADC indirect,Y applies page-cross data and updates signed flags")) {
    report_cpu_stop(machine, "ADC indirect,Y did not complete page crossing");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0011),
        UINT16_C(0x2008), UINT16_C(0x2108)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x71), UINT8_C(0x10),
        UINT8_C(0xF8), UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x01)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!a64_machine_test_trace_get(machine, index, &event)) {
        (void)fprintf(stderr, "ADC indirect,Y trace[%zu] is unavailable\n", index);
        goto done;
      }
      if (event.address != addresses[index] || event.value != values[index] ||
          event.requested_phase != phases[index]) {
        (void)fprintf(stderr,
                      "ADC indirect,Y trace[%zu]: got $%04X=$%02X phase=%u; expected $%04X=$%02X phase=%u\n",
                      index, event.address, event.value,
                      (unsigned)event.requested_phase, addresses[index],
                      values[index], (unsigned)phases[index]);
        (void)require_condition(0,
                                "ADC indirect,Y reads pointer, wrong-page dummy, then target");
        goto done;
      }
    }
  }
  a64_machine_destroy(&machine);
  if (!require_condition(make_indy_machine(&machine, basic, kernal, character,
                                           UINT8_C(0x71)),
                         "same-page ADC indirect,Y image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x00);
  machine->bus.ram[0x0011U] = UINT8_C(0x20);
  machine->bus.ram[0x2008U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "same-page ADC indirect,Y completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x7F);
  machine->cpu.y = UINT8_C(0x08);
  machine->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(machine, 5U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xE4) &&
                             a64_machine_guest_cycles(machine) == 7U,
                         "same-page ADC indirect,Y adds target and updates signed flags")) {
    report_cpu_stop(machine, "same-page ADC indirect,Y did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0011),
        UINT16_C(0x2008)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x71), UINT8_C(0x10),
        UINT8_C(0x00), UINT8_C(0x20), UINT8_C(0x01)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "same-page ADC indirect,Y reads pointer then target without dummy")) {
        goto done;
      }
    }
  }
  a64_machine_destroy(&machine);
  if (!require_condition(make_indy_machine(&machine, basic, kernal, character,
                                            UINT8_C(0xF1)),
                         "page-crossing SBC indirect,Y image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0xF8);
  machine->bus.ram[0x0011U] = UINT8_C(0x20);
  machine->bus.ram[0x2008U] = UINT8_C(0x11);
  machine->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "SBC indirect,Y completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x80);
  machine->cpu.y = UINT8_C(0x10);
  machine->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->cpu.a == UINT8_C(0x7F) &&
                             machine->cpu.p == UINT8_C(0x65) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "SBC indirect,Y applies crossed target and preserves carry semantics")) {
    report_cpu_stop(machine, "SBC indirect,Y did not complete page crossing");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0011),
        UINT16_C(0x2008), UINT16_C(0x2108)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xF1), UINT8_C(0x10),
        UINT8_C(0xF8), UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x01)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "SBC indirect,Y reads pointer, wrong-page dummy, then target")) {
        goto done;
      }
    }
  }
  a64_machine_destroy(&machine);
  if (!require_condition(make_indy_machine(&machine, basic, kernal, character,
                                            UINT8_C(0xD1)),
                         "page-crossing CMP indirect,Y image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0xF8);
  machine->bus.ram[0x0011U] = UINT8_C(0x20);
  machine->bus.ram[0x2008U] = UINT8_C(0x11);
  machine->bus.ram[0x2108U] = UINT8_C(0x7F);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "CMP indirect,Y completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x80);
  machine->cpu.y = UINT8_C(0x10);
  machine->cpu.p = UINT8_C(0xE4);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0x65) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "CMP indirect,Y compares against the crossed target and preserves A")) {
    report_cpu_stop(machine, "CMP indirect,Y did not complete page crossing");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0011),
        UINT16_C(0x2008), UINT16_C(0x2108)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xD1), UINT8_C(0x10),
        UINT8_C(0xF8), UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x7F)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "CMP indirect,Y reads pointer, wrong-page dummy, then target")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_sbc_immediate_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xE9); /* SBC #$01 */
  kernal[0x1CE3U] = UINT8_C(0x01);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_sbc_immediate(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *overflow = NULL;
  a64_machine *borrow = NULL;
  int ok = 0;
  if (!require_condition(make_sbc_immediate_machine(&overflow, basic, kernal,
                                                     character),
                         "overflow SBC immediate image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(overflow, 2U) == A64_OK,
                         "overflow SBC completes reset vector")) {
    goto done;
  }
  overflow->cpu.a = UINT8_C(0x80);
  overflow->cpu.p = UINT8_C(0xA5);
  if (!require_condition(a64_machine_advance_cycles(overflow, 2U) == A64_OK &&
                             overflow->cpu.halted == 0U &&
                             overflow->cpu.a == UINT8_C(0x7F) &&
                             overflow->cpu.p == UINT8_C(0x65) &&
                             overflow->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(overflow) == 4U,
                         "SBC immediate sets carry and signed overflow")) {
    report_cpu_stop(overflow, "overflow SBC immediate did not complete");
    goto done;
  }
  if (!require_condition(make_sbc_immediate_machine(&borrow, basic, kernal,
                                                     character),
                         "borrow SBC immediate image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(borrow, 2U) == A64_OK,
                         "borrow SBC completes reset vector")) {
    goto done;
  }
  borrow->cpu.a = UINT8_C(0x00);
  borrow->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(borrow, 2U) == A64_OK &&
                             borrow->cpu.halted == 0U &&
                             borrow->cpu.a == UINT8_C(0xFE) &&
                             borrow->cpu.p == UINT8_C(0xA4) &&
                             borrow->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(borrow) == 4U,
                         "SBC immediate applies incoming borrow and sets negative")) {
    report_cpu_stop(borrow, "borrow SBC immediate did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&overflow);
  a64_machine_destroy(&borrow);
  return ok;
}

static int test_accumulator_shifts(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x4A); /* LSR A */
  kernal[0x1CE3U] = UINT8_C(0x4A);
  kernal[0x1CE4U] = UINT8_C(0x4A);
  kernal[0x1CE5U] = UINT8_C(0x0A); /* ASL A */
  kernal[0x1CE6U] = UINT8_C(0x0A);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic accumulator shift image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "shift test completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x81);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x40) &&
                             machine->cpu.p == UINT8_C(0x6D) &&
                             machine->cpu.pc == UINT16_C(0xFCE3),
                         "LSR shifts right and copies bit zero to carry")) {
    report_cpu_stop(machine, "LSR carry-out did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x20) &&
                             machine->cpu.p == UINT8_C(0x6C) &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "LSR clears carry when the shifted bit is zero")) {
    report_cpu_stop(machine, "second LSR did not complete");
    goto done;
  }
  machine->cpu.a = UINT8_C(0x01);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x6F) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "LSR sets Z and carry for a one-bit accumulator")) {
    report_cpu_stop(machine, "zero-result LSR did not complete");
    goto done;
  }
  machine->cpu.a = UINT8_C(0x81);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x02) &&
                             machine->cpu.p == UINT8_C(0x6D) &&
                             machine->cpu.pc == UINT16_C(0xFCE6) &&
                             a64_machine_guest_cycles(machine) == 10U,
                         "ASL shifts bit seven to carry and preserves flags")) {
    report_cpu_stop(machine, "ASL carry-out did not complete");
    goto done;
  }
  machine->cpu.a = UINT8_C(0xC0);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE7) &&
                             a64_machine_guest_cycles(machine) == 12U,
                         "ASL updates N from the shifted accumulator")) {
    report_cpu_stop(machine, "negative-result ASL did not complete");
    goto done;
  }
  {
    a64_trace_event first_dummy;
    a64_trace_event second_dummy;
    a64_trace_event third_dummy;
    a64_trace_event fourth_dummy;
    a64_trace_event fifth_dummy;
    if (!require_condition(a64_machine_test_trace_get(machine, 3U,
                                                       &first_dummy) &&
                               a64_machine_test_trace_get(machine, 5U,
                                                          &second_dummy) &&
                               a64_machine_test_trace_get(machine, 7U,
                                                          &third_dummy) &&
                               a64_machine_test_trace_get(machine, 9U,
                                                          &fourth_dummy) &&
                               a64_machine_test_trace_get(machine, 11U,
                                                          &fifth_dummy) &&
                               first_dummy.address == UINT16_C(0xFCE3) &&
                               second_dummy.address == UINT16_C(0xFCE4) &&
                               third_dummy.address == UINT16_C(0xFCE5) &&
                               fourth_dummy.address == UINT16_C(0xFCE6) &&
                               fifth_dummy.address == UINT16_C(0xFCE7) &&
                               first_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               second_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               third_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               fourth_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               fifth_dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ,
                           "accumulator shifts remain two-cycle implied operations")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_accumulator_rotates(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x2A); /* ROL A */
  kernal[0x1CE3U] = UINT8_C(0x6A); /* ROR A */
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic accumulator rotate image loads") ||
      !require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "accumulator rotate completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x81);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x02) &&
                             machine->cpu.p == UINT8_C(0x6D) &&
                             machine->cpu.pc == UINT16_C(0xFCE3),
                         "ROL A shifts carry into bit zero and updates N/Z/C")) {
    report_cpu_stop(machine, "ROL A did not complete two cycles");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x81) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "ROR A shifts carry into bit seven and updates N/Z/C")) {
    report_cpu_stop(machine, "ROR A did not complete two cycles");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE3), UINT16_C(0xFCE4)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x2A),
        UINT8_C(0x6A), UINT8_C(0x6A), UINT8_C(0xEA)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "accumulator rotations retain the two-cycle bus sequence")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_sbc_zero_page_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xE5); /* SBC $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_sbc_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *no_borrow = NULL;
  a64_machine *borrow = NULL;
  int ok = 0;
  if (!require_condition(make_sbc_zero_page_machine(&no_borrow, basic,
                                                    kernal, character),
                         "no-borrow SBC zero-page image loads")) {
    goto done;
  }
  no_borrow->bus.ram[0x0010U] = UINT8_C(0x02);
  if (!require_condition(a64_machine_advance_cycles(no_borrow, 2U) == A64_OK,
                         "SBC zero-page completes reset vector")) {
    goto done;
  }
  no_borrow->cpu.a = UINT8_C(0x05);
  no_borrow->cpu.p = UINT8_C(0x25);
  if (!require_condition(a64_machine_advance_cycles(no_borrow, 3U) == A64_OK &&
                             no_borrow->cpu.halted == 0U &&
                             no_borrow->cpu.a == UINT8_C(0x03) &&
                             no_borrow->cpu.p == UINT8_C(0x25) &&
                             no_borrow->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(no_borrow) == 5U,
                         "SBC zero-page subtracts with carry set")) {
    report_cpu_stop(no_borrow, "no-borrow SBC zero-page did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(no_borrow, 4U, &event) &&
                               event.address == UINT16_C(0x0010) &&
                               event.value == UINT8_C(0x02) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "SBC zero-page reads its operand on the third instruction cycle")) {
      goto done;
    }
  }
  if (!require_condition(make_sbc_zero_page_machine(&borrow, basic, kernal,
                                                    character),
                         "borrow SBC zero-page image loads")) {
    goto done;
  }
  borrow->bus.ram[0x0010U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(borrow, 2U) == A64_OK,
                         "borrow SBC zero-page completes reset vector")) {
    goto done;
  }
  borrow->cpu.a = UINT8_C(0x00);
  borrow->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(borrow, 3U) == A64_OK &&
                             borrow->cpu.halted == 0U &&
                             borrow->cpu.a == UINT8_C(0xFE) &&
                             borrow->cpu.p == UINT8_C(0xA4) &&
                             borrow->cpu.pc == UINT16_C(0xFCE4),
                         "SBC zero-page applies incoming borrow and sets N")) {
    report_cpu_stop(borrow, "borrow SBC zero-page did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&no_borrow);
  a64_machine_destroy(&borrow);
  return ok;
}

static int test_inc_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *wrap = NULL;
  a64_machine *negative = NULL;
  int ok = 0;
  if (!require_condition(make_inczp_machine(&wrap, basic, kernal, character),
                         "wrapping INC zero-page image loads")) {
    goto done;
  }
  wrap->bus.ram[0x0010U] = UINT8_C(0xFF);
  if (!require_condition(a64_machine_advance_cycles(wrap, 2U) == A64_OK,
                         "INC zero-page completes reset vector")) {
    goto done;
  }
  wrap->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(wrap, 5U) == A64_OK &&
                             wrap->cpu.halted == 0U &&
                             wrap->bus.ram[0x0010U] == UINT8_C(0x00) &&
                             wrap->cpu.p == UINT8_C(0x6F) &&
                             wrap->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(wrap) == 7U,
                         "INC zero-page wraps FF to zero and changes only N/Z")) {
    report_cpu_stop(wrap, "INC zero-page did not complete read-modify-write");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0010),
        UINT16_C(0x0010)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xE6), UINT8_C(0x10),
        UINT8_C(0xFF), UINT8_C(0xFF), UINT8_C(0x00)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_WRITE,
        A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(wrap, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "INC zero-page emits read, old write, and new write")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_inczp_machine(&negative, basic, kernal,
                                            character),
                         "negative-result INC zero-page image loads")) {
    goto done;
  }
  negative->bus.ram[0x0010U] = UINT8_C(0x7F);
  if (!require_condition(a64_machine_advance_cycles(negative, 2U) == A64_OK,
                         "negative-result INC completes reset vector")) {
    goto done;
  }
  negative->cpu.p = UINT8_C(0x6E);
  if (!require_condition(a64_machine_advance_cycles(negative, 5U) == A64_OK &&
                             negative->cpu.halted == 0U &&
                             negative->bus.ram[0x0010U] == UINT8_C(0x80) &&
                             negative->cpu.p == UINT8_C(0xEC),
                         "INC sets N and clears Z while preserving other flags")) {
    report_cpu_stop(negative, "INC negative result did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&wrap);
  a64_machine_destroy(&negative);
  return ok;
}

static int make_rts_machine(a64_machine **out_machine,
                            uint8_t basic[A64_BASIC_ROM_BYTES],
                            uint8_t kernal[A64_KERNAL_ROM_BYTES],
                            uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x60); /* RTS at $FCE2 */
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_rts(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  a64_machine *stalled = NULL;
  int ok = 0;
  if (!require_condition(make_rts_machine(&machine, basic, kernal,
                                           character),
                         "synthetic RTS reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "RTS test completes reset vector")) {
    goto done;
  }
  machine->cpu.sp = UINT8_C(0xFB);
  machine->bus.ram[0x01FCU] = UINT8_C(0xE4);
  machine->bus.ram[0x01FDU] = UINT8_C(0x12);
  machine->bus.ram[0x12E4U] = UINT8_C(0xEA);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0x12E5) &&
                             machine->cpu.sp == UINT8_C(0xFD),
                         "RTS pulls return PC and increments it after the dummy read")) {
    report_cpu_stop(machine, "RTS did not complete six bus cycles");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x01FB), UINT16_C(0x01FC),
        UINT16_C(0x01FD), UINT16_C(0x12E4)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x60), UINT8_C(0xEA),
        UINT8_C(0x00), UINT8_C(0xE4), UINT8_C(0x12), UINT8_C(0xEA)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_STACK, A64_CPU_PHASE_STACK,
        A64_CPU_PHASE_DUMMY_READ};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "RTS reads stack bytes and return target in order")) {
        goto done;
      }
    }
  }
  if (!require_condition(make_rts_machine(&stalled, basic, kernal,
                                           character),
                         "second synthetic RTS image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(stalled, 2U) == A64_OK,
                         "stalled RTS test completes reset vector")) {
    goto done;
  }
  stalled->cpu.sp = UINT8_C(0xFB);
  stalled->bus.ram[0x01FCU] = UINT8_C(0xE4);
  stalled->bus.ram[0x01FDU] = UINT8_C(0x12);
  stalled->bus.ram[0x12E4U] = UINT8_C(0xEA);
  if (!require_condition(a64_machine_advance_cycles(stalled, 3U) == A64_OK &&
                             stalled->cpu.halted == 0U,
                         "RTS reaches its first stack pull")) {
    report_cpu_stop(stalled, "RTS did not reach stack pull");
    goto done;
  }
  {
    const uint8_t state_before = stalled->cpu.state;
    a64_cpu6510_cycle(stalled, 1U, 1U);
    if (!require_condition(stalled->cpu.state == state_before &&
                               stalled->cpu.sp == UINT8_C(0xFB) &&
                               stalled->cpu.pc == UINT16_C(0xFCE3) &&
                               stalled->bus.ram[0x01FCU] == UINT8_C(0xE4),
                           "stalled RTS pull does not increment SP")) {
      goto done;
    }
  }
  a64_cpu6510_cycle(stalled, 0U, 0U);
  if (!require_condition(stalled->current_trace.address ==
                             UINT16_C(0x01FC) &&
                             stalled->current_trace.value == UINT8_C(0xE4) &&
                             stalled->current_trace.requested_phase ==
                                 A64_CPU_PHASE_STACK &&
                             stalled->cpu.sp == UINT8_C(0xFC),
                         "RTS increments SP only after the low-byte pull")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(stalled, 2U) == A64_OK &&
                             stalled->cpu.pc == UINT16_C(0x12E5) &&
                             stalled->cpu.sp == UINT8_C(0xFD),
                         "RTS resumes through high pull and final dummy read")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  a64_machine_destroy(&stalled);
  return ok;
}

static int test_pha(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x48); /* PHA */
  kernal[0x1CE3U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic PHA reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "PHA test completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x5A);
  machine->cpu.p = UINT8_C(0xED);
  machine->cpu.sp = UINT8_C(0xFD);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE3),
                         "PHA performs opcode fetch and PC dummy read")) {
    report_cpu_stop(machine, "PHA did not reach stack write");
    goto done;
  }
  {
    const uint8_t state_before = machine->cpu.state;
    a64_cpu6510_cycle(machine, 0U, 1U);
    if (!require_condition(machine->cpu.state == state_before &&
                               machine->cpu.sp == UINT8_C(0xFD) &&
                               machine->bus.ram[0x01FDU] == 0U,
                           "stalled PHA stack write does not decrement SP")) {
      goto done;
    }
  }
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->cpu.sp == UINT8_C(0xFC) &&
                             machine->bus.ram[0x01FDU] == UINT8_C(0x5A) &&
                             machine->cpu.a == UINT8_C(0x5A) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.state == (uint8_t)A64_CPU_FETCH &&
                             machine->current_trace.address ==
                                 UINT16_C(0x01FD) &&
                             machine->current_trace.value == UINT8_C(0x5A) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_STACK &&
                             machine->current_trace.owner ==
                                 A64_BUS_OWNER_CPU,
                         "PHA writes A and decrements SP only on the stack cycle")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_pla(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x48); /* PHA */
  kernal[0x1CE3U] = UINT8_C(0x68); /* PLA */
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic PHA/PLA image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "PLA test completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x5A);
  machine->cpu.p = UINT8_C(0x2D);
  machine->cpu.sp = UINT8_C(0xFD);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.sp == UINT8_C(0xFC) &&
                             machine->bus.ram[0x01FDU] == UINT8_C(0x5A) &&
                             machine->cpu.pc == UINT16_C(0xFCE3),
                         "PHA prepares the value for PLA")) {
    report_cpu_stop(machine, "PHA did not prepare stack data");
    goto done;
  }
  machine->cpu.a = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->cpu.sp == UINT8_C(0xFC) &&
                             machine->current_trace.address ==
                                 UINT16_C(0x01FC) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DUMMY_READ,
                         "PLA performs opcode, PC dummy, and stack dummy reads")) {
    report_cpu_stop(machine, "PLA did not reach stack pull");
    goto done;
  }
  {
    const uint8_t state_before = machine->cpu.state;
    a64_cpu6510_cycle(machine, 1U, 1U);
    if (!require_condition(machine->cpu.state == state_before &&
                               machine->cpu.a == UINT8_C(0x00) &&
                               machine->cpu.sp == UINT8_C(0xFC),
                           "stalled PLA pull does not commit A or SP")) {
      goto done;
    }
  }
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->cpu.a == UINT8_C(0x5A) &&
                             machine->cpu.p == UINT8_C(0x2D) &&
                             machine->cpu.sp == UINT8_C(0xFD) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             machine->cpu.state == (uint8_t)A64_CPU_FETCH &&
                             machine->current_trace.address ==
                                 UINT16_C(0x01FD) &&
                             machine->current_trace.value == UINT8_C(0x5A) &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_STACK &&
                             machine->current_trace.owner == A64_BUS_OWNER_CPU,
                         "PLA pulls A, updates N/Z, and increments SP on completion")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_ldx_machine(a64_machine **out_machine,
                            uint8_t basic[A64_BASIC_ROM_BYTES],
                            uint8_t kernal[A64_KERNAL_ROM_BYTES],
                            uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xA2); /* LDX #$27 */
  kernal[0x1CE3U] = UINT8_C(0x27);
  kernal[0x1CE4U] = UINT8_C(0xA6); /* LDX $10 */
  kernal[0x1CE5U] = UINT8_C(0x10);
  kernal[0x1CE6U] = UINT8_C(0xAE); /* LDX $2000 */
  kernal[0x1CE7U] = UINT8_C(0x00);
  kernal[0x1CE8U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_ldx_addressing(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_ldx_machine(&machine, basic, kernal, character),
                         "LDX addressing image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x80);
  machine->bus.ram[0x2000U] = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "LDX test completes reset vector")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.x == UINT8_C(0x27) &&
                             machine->cpu.p == UINT8_C(0x24) &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "LDX immediate loads X and sets N/Z")) {
    report_cpu_stop(machine, "LDX immediate did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.x == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xA4) &&
                             machine->cpu.pc == UINT16_C(0xFCE6),
                         "LDX zero-page loads data and sets negative")) {
    report_cpu_stop(machine, "LDX zero-page did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.x == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x26) &&
                             machine->cpu.pc == UINT16_C(0xFCE9) &&
                             a64_machine_guest_cycles(machine) == 11U,
                         "LDX absolute loads data and sets zero in four cycles")) {
    report_cpu_stop(machine, "LDX absolute did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[11] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0xFCE5),
        UINT16_C(0x0010), UINT16_C(0xFCE6), UINT16_C(0xFCE7),
        UINT16_C(0xFCE8), UINT16_C(0x2000)};
    static const uint8_t values[11] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA2), UINT8_C(0x27),
        UINT8_C(0xA6), UINT8_C(0x10), UINT8_C(0x80), UINT8_C(0xAE),
        UINT8_C(0x00), UINT8_C(0x20), UINT8_C(0x00)};
    static const uint8_t phases[11] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_OPCODE_FETCH,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 11U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "LDX addressing modes issue their expected reads")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_ldy_machine(a64_machine **out_machine,
                            uint8_t basic[A64_BASIC_ROM_BYTES],
                            uint8_t kernal[A64_KERNAL_ROM_BYTES],
                            uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xA0); /* LDY #$27 */
  kernal[0x1CE3U] = UINT8_C(0x27);
  kernal[0x1CE4U] = UINT8_C(0xA4); /* LDY $10 */
  kernal[0x1CE5U] = UINT8_C(0x10);
  kernal[0x1CE6U] = UINT8_C(0xAC); /* LDY $2000 */
  kernal[0x1CE7U] = UINT8_C(0x00);
  kernal[0x1CE8U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_ldy_addressing(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_ldy_machine(&machine, basic, kernal, character),
                         "LDY addressing image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x80);
  machine->bus.ram[0x2000U] = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "LDY test completes reset vector")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK &&
                             machine->cpu.y == UINT8_C(0x27) &&
                             machine->cpu.p == UINT8_C(0x24) &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "LDY immediate loads Y and updates N/Z")) {
    report_cpu_stop(machine, "LDY immediate did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.y == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xA4) &&
                             machine->cpu.pc == UINT16_C(0xFCE6),
                         "LDY zero-page loads data and sets negative")) {
    report_cpu_stop(machine, "LDY zero-page did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.y == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x26) &&
                             machine->cpu.pc == UINT16_C(0xFCE9) &&
                             a64_machine_guest_cycles(machine) == 11U,
                         "LDY absolute loads data and sets zero in four cycles")) {
    report_cpu_stop(machine, "LDY absolute did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[11] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0xFCE5),
        UINT16_C(0x0010), UINT16_C(0xFCE6), UINT16_C(0xFCE7),
        UINT16_C(0xFCE8), UINT16_C(0x2000)};
    static const uint8_t values[11] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA0), UINT8_C(0x27),
        UINT8_C(0xA4), UINT8_C(0x10), UINT8_C(0x80), UINT8_C(0xAC),
        UINT8_C(0x00), UINT8_C(0x20), UINT8_C(0x00)};
    static const uint8_t phases[11] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_OPCODE_FETCH,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 11U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "LDY addressing modes issue their expected reads")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_absy_machine(a64_machine **out_machine,
                             uint8_t basic[A64_BASIC_ROM_BYTES],
                             uint8_t kernal[A64_KERNAL_ROM_BYTES],
                             uint8_t character[A64_CHARACTER_ROM_BYTES],
                             uint8_t operand_low, uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xB9); /* LDA absolute,Y */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_lda_absolute_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_absy_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0xF8),
                                           UINT8_C(0x20)),
                         "page-crossing LDA absolute,Y image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing LDA absolute,Y completes reset vector")) {
    goto done;
  }
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.a = UINT8_C(0x33);
  crossing->cpu.p = UINT8_C(0x24);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.a == UINT8_C(0x80) &&
                             crossing->cpu.p == UINT8_C(0xA4) &&
                             crossing->cpu.pc == UINT16_C(0xFCE5),
                         "LDA absolute,Y discards the provisional-page byte")) {
    report_cpu_stop(crossing, "LDA absolute,Y did not complete crossing");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event data;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U, &dummy) &&
                               a64_machine_test_trace_get(crossing, 6U, &data) &&
                               dummy.address == UINT16_C(0x2008) &&
                               dummy.value == UINT8_C(0x11) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               data.address == UINT16_C(0x2108) &&
                               data.value == UINT8_C(0x80) &&
                               data.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "LDA absolute,Y reads provisional page before final data")) {
      goto done;
    }
  }
  if (!require_condition(make_absy_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0x00),
                                           UINT8_C(0x21)),
                         "same-page LDA absolute,Y image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x5A);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page LDA absolute,Y completes reset vector")) {
    goto done;
  }
  same_page->cpu.y = UINT8_C(0x08);
  if (!require_condition(a64_machine_advance_cycles(same_page, 4U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->cpu.a == UINT8_C(0x5A) &&
                             same_page->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(same_page) == 6U,
                         "same-page LDA absolute,Y completes in four instruction cycles")) {
    report_cpu_stop(same_page, "same-page LDA absolute,Y did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int test_tay(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xA9); /* LDA #$80 */
  kernal[0x1CE3U] = UINT8_C(0x80);
  kernal[0x1CE4U] = UINT8_C(0xA8); /* TAY */
  kernal[0x1CE5U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic TAY image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.y == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xA4) &&
                             machine->cpu.pc == UINT16_C(0xFCE5),
                         "TAY transfers A to Y and updates N/Z in two cycles")) {
    report_cpu_stop(machine, "TAY did not complete transfer");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0xFCE5)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA9), UINT8_C(0x80),
        UINT8_C(0xA8), UINT8_C(0xEA)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "TAY follows its implied dummy-read phase")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_cpy_immediate_machine(
    a64_machine **out_machine, uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xC0); /* CPY #$18 */
  kernal[0x1CE3U] = UINT8_C(0x18);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_cpy_immediate(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *less = NULL;
  a64_machine *equal = NULL;
  int ok = 0;
  if (!require_condition(make_cpy_immediate_machine(&less, basic, kernal,
                                                    character),
                         "less-than CPY image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(less, 2U) == A64_OK,
                         "CPY test completes reset vector")) {
    goto done;
  }
  less->cpu.y = UINT8_C(0x17);
  less->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(less, 2U) == A64_OK &&
                             less->cpu.halted == 0U &&
                             less->cpu.y == UINT8_C(0x17) &&
                             less->cpu.p == UINT8_C(0xEC) &&
                             less->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(less) == 4U,
                         "CPY immediate sets N and clears C while preserving V")) {
    report_cpu_stop(less, "CPY immediate did not complete comparison");
    goto done;
  }
  if (!require_condition(make_cpy_immediate_machine(&equal, basic, kernal,
                                                    character),
                         "equal CPY image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(equal, 2U) == A64_OK,
                         "equal CPY completes reset vector")) {
    goto done;
  }
  equal->cpu.y = UINT8_C(0x18);
  equal->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(equal, 2U) == A64_OK &&
                             equal->cpu.halted == 0U &&
                             equal->cpu.y == UINT8_C(0x18) &&
                             equal->cpu.p == UINT8_C(0x6F),
                         "CPY immediate sets C/Z for equal operands")) {
    report_cpu_stop(equal, "equal CPY immediate did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&less);
  a64_machine_destroy(&equal);
  return ok;
}

static int test_php_plp(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x08); /* PHP */
  kernal[0x1CE3U] = UINT8_C(0x28); /* PLP */
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic PHP/PLP image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "PHP/PLP test completes reset vector")) {
    goto done;
  }
  machine->cpu.p = UINT8_C(0xE5);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.p == UINT8_C(0xE5) &&
                             machine->cpu.sp == UINT8_C(0xFC) &&
                             machine->bus.ram[0x01FDU] == UINT8_C(0xF5) &&
                             machine->cpu.pc == UINT16_C(0xFCE3),
                         "PHP pushes status with B/U set and preserves P")) {
    report_cpu_stop(machine, "PHP did not complete status push");
    goto done;
  }
  machine->cpu.p = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.p == UINT8_C(0xE5) &&
                             machine->cpu.sp == UINT8_C(0xFD) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 9U,
                         "PLP restores flags from stack and ignores B")) {
    report_cpu_stop(machine, "PLP did not complete status pull");
    goto done;
  }
  {
    static const uint16_t addresses[9] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x01FD), UINT16_C(0xFCE3),
        UINT16_C(0xFCE4), UINT16_C(0x01FC), UINT16_C(0x01FD)};
    static const uint8_t values[9] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x08), UINT8_C(0x28),
        UINT8_C(0xF5), UINT8_C(0x28), UINT8_C(0xEA), UINT8_C(0x00),
        UINT8_C(0xF5)};
    static const uint8_t phases[9] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_STACK, A64_CPU_PHASE_OPCODE_FETCH,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_STACK};
    size_t index;
    for (index = 0U; index < 9U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "PHP/PLP bus phases match stack timing")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_bit_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x2C); /* BIT $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic BIT absolute image loads")) {
    goto done;
  }
  machine->bus.ram[0x2000U] = UINT8_C(0xC0);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "BIT absolute completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x00);
  machine->cpu.p = UINT8_C(0x2D);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0xEF) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "BIT absolute copies N/V and sets Z from A-and-memory")) {
    report_cpu_stop(machine, "BIT absolute did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 5U, &event) &&
                               event.address == UINT16_C(0x2000) &&
                               event.value == UINT8_C(0xC0) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "BIT absolute reads its data after address operands")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_bit_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x24); /* BIT $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic BIT zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0xC0);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "BIT zero-page completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x00);
  machine->cpu.p = UINT8_C(0x2D);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0xEF) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "BIT zero-page copies N/V and sets Z from A-and-memory")) {
    report_cpu_stop(machine, "BIT zero-page did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 4U, &event) &&
                               event.address == UINT16_C(0x0010) &&
                               event.value == UINT8_C(0xC0) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "BIT zero-page reads its operand in cycle three")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_and_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x2D); /* AND $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic AND absolute image loads")) {
    goto done;
  }
  machine->bus.ram[0x2000U] = UINT8_C(0x81);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "AND absolute completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0xC3);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x81) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "AND absolute updates A and N/Z while preserving other status")) {
    report_cpu_stop(machine, "AND absolute did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000)};
    static const uint8_t values[6] = {UINT8_C(0xE2), UINT8_C(0xFC),
                                      UINT8_C(0x2D), UINT8_C(0x00),
                                      UINT8_C(0x20), UINT8_C(0x81)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "AND absolute reads opcode, address, and data in order")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_logic_memory(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x25); /* AND $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1CE4U] = UINT8_C(0x45); /* EOR $11 */
  kernal[0x1CE5U] = UINT8_C(0x11);
  kernal[0x1CE6U] = UINT8_C(0x4D); /* EOR $2000 */
  kernal[0x1CE7U] = UINT8_C(0x00);
  kernal[0x1CE8U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic memory logical-operations image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x81);
  machine->bus.ram[0x0011U] = UINT8_C(0x55);
  machine->bus.ram[0x2000U] = UINT8_C(0x3F);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "memory logical-operations completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0xC3);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x81) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "AND zero-page updates A and N/Z after its data read")) {
    report_cpu_stop(machine, "AND zero-page did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 4U, &event) &&
                               event.address == UINT16_C(0x0010) &&
                               event.value == UINT8_C(0x81) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "AND zero-page reads its selected byte in cycle three")) {
      goto done;
    }
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0xD4) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE6) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "EOR zero-page combines the accumulator and memory while preserving flags")) {
    report_cpu_stop(machine, "EOR zero-page did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 7U, &event) &&
                               event.address == UINT16_C(0x0011) &&
                               event.value == UINT8_C(0x55) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "EOR zero-page reads the selected byte in cycle three")) {
      goto done;
    }
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0xEB) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE9) &&
                             a64_machine_guest_cycles(machine) == 12U,
                         "EOR absolute combines the accumulator and memory while preserving flags")) {
    report_cpu_stop(machine, "EOR absolute did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 11U, &event) &&
                               event.address == UINT16_C(0x2000) &&
                               event.value == UINT8_C(0x3F) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "EOR absolute reads the selected byte after both address operands")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_ora_absolute_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x19); /* ORA $20F8,Y */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic ORA absolute,Y image loads")) {
    goto done;
  }
  machine->bus.ram[0x2008U] = UINT8_C(0x11);
  machine->bus.ram[0x2108U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "ORA absolute,Y completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x80);
  machine->cpu.y = UINT8_C(0x10);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 5U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x81) &&
                             machine->cpu.y == UINT8_C(0x10) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 7U,
                         "ORA absolute,Y handles page crossing and updates N/Z")) {
    report_cpu_stop(machine, "ORA absolute,Y did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2008),
        UINT16_C(0x2108)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x19), UINT8_C(0xF8),
        UINT8_C(0x20), UINT8_C(0x11), UINT8_C(0x01)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "ORA absolute,Y reads provisional then crossed address")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_ora_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x0D); /* ORA $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic ORA absolute image loads")) {
    goto done;
  }
  machine->bus.ram[0x2000U] = UINT8_C(0x01);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "ORA absolute completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x80);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x81) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "ORA absolute updates A and N/Z while preserving other status")) {
    report_cpu_stop(machine, "ORA absolute did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000)};
    static const uint8_t values[6] = {UINT8_C(0xE2), UINT8_C(0xFC),
                                      UINT8_C(0x0D), UINT8_C(0x00),
                                      UINT8_C(0x20), UINT8_C(0x01)};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index],
                             "ORA absolute reads opcode, operands, and data in order")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_cpy_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xC4); /* CPY $F8 */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic CPY zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x30);
  if (!require_condition(machine->bus.ram[0x00F8U] == UINT8_C(0x30) &&
                             a64_bus_read_cpu(machine, UINT16_C(0x00F8)) ==
                                 UINT8_C(0x30),
                         "CPY zero-page data is visible through CPU RAM mapping")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "CPY zero-page completes reset vector")) {
    goto done;
  }
  if (!require_condition(machine->bus.ram[0x00F8U] == UINT8_C(0x30),
                         "CPY zero-page data survives the reset-vector reads")) {
    goto done;
  }
  machine->cpu.y = UINT8_C(0x20);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.y == UINT8_C(0x20) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "CPY zero-page compares Y and sets N/C without changing Y")) {
    report_cpu_stop(machine, "CPY zero-page did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 4U, &event) &&
                               event.address == UINT16_C(0x00F8) &&
                               event.value == UINT8_C(0x30) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "CPY zero-page reads the compared byte after its operand")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_cmp_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xC5); /* CMP $F9 */
  kernal[0x1CE3U] = UINT8_C(0xF9);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic CMP zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F9U] = UINT8_C(0x30);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "CMP zero-page completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x20);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x20) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "CMP zero-page compares A and preserves its value")) {
    report_cpu_stop(machine, "CMP zero-page did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_compare_zero_page(void) {
  return test_cpy_zero_page() && test_cmp_zero_page();
}

static int test_cpy_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xCC); /* CPY $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic CPY absolute image loads")) {
    goto done;
  }
  machine->bus.ram[0x2000U] = UINT8_C(0x30);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "CPY absolute completes reset vector")) {
    goto done;
  }
  machine->cpu.y = UINT8_C(0x20);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.y == UINT8_C(0x20) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "CPY absolute compares Y and updates only N/Z/C flags")) {
    report_cpu_stop(machine, "CPY absolute did not complete");
    goto done;
  }
  {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, 5U, &event) &&
                               event.address == UINT16_C(0x2000) &&
                               event.value == UINT8_C(0x30) &&
                               event.requested_phase ==
                                   A64_CPU_PHASE_DATA_READ,
                           "CPY absolute reads its target after both address bytes")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_inc_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xEE); /* INC $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic INC absolute image loads")) {
    goto done;
  }
  machine->bus.ram[0x2000U] = UINT8_C(0x7F);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "INC absolute completes reset vector")) {
    goto done;
  }
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[0x2000U] == UINT8_C(0x80) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "INC absolute writes old then incremented data and updates N/Z")) {
    report_cpu_stop(machine, "INC absolute did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000),
        UINT16_C(0x2000), UINT16_C(0x2000)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xEE), UINT8_C(0x00),
        UINT8_C(0x20), UINT8_C(0x7F), UINT8_C(0x7F), UINT8_C(0x80)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "INC absolute keeps its NMOS read and two writes in order")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_cpx_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xE4); /* CPX $F8 */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic CPX zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x20);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "CPX zero-page completes reset vector")) {
    goto done;
  }
  machine->cpu.x = UINT8_C(0x10);
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 3U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 5U,
                         "CPX zero-page compares X and updates only comparison flags")) {
    report_cpu_stop(machine, "CPX zero-page did not complete");
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_lda_zero_page_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xB5); /* LDA $F8,X */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic LDA zero-page,X image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x77);
  machine->bus.ram[0x0008U] = UINT8_C(0xA5);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "LDA zero-page,X completes reset vector")) {
    goto done;
  }
  machine->cpu.x = UINT8_C(0x10);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0xA5) &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 6U,
                         "LDA zero-page,X wraps its effective address to $08")) {
    report_cpu_stop(machine, "LDA zero-page,X did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[6] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x00F8), UINT16_C(0x0008)};
    static const uint8_t values[6] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xB5), UINT8_C(0xF8),
        UINT8_C(0x77), UINT8_C(0xA5)};
    static const uint8_t phases[6] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 6U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "LDA zero-page,X reads base then wrapped address")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_ldy_zero_page_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xB4); /* LDY $F8,X */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1CE4U] = UINT8_C(0xB4); /* LDY $F9,X */
  kernal[0x1CE5U] = UINT8_C(0xF9);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic LDY zero-page,X image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x31);
  machine->bus.ram[0x0008U] = UINT8_C(0xA5);
  machine->bus.ram[0x0108U] = UINT8_C(0x00);
  machine->bus.ram[0x00F9U] = UINT8_C(0x42);
  machine->bus.ram[0x0009U] = UINT8_C(0x00);
  machine->bus.ram[0x0109U] = UINT8_C(0x7F);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "LDY zero-page,X completes reset vector")) {
    goto done;
  }
  machine->cpu.x = UINT8_C(0x10);
  machine->cpu.y = UINT8_C(0x55);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.y == UINT8_C(0xA5) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "LDY zero-page,X wraps and sets negative only")) {
    report_cpu_stop(machine, "LDY zero-page,X negative case did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.y == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x6F) &&
                             machine->cpu.pc == UINT16_C(0xFCE6) &&
                             a64_machine_guest_cycles(machine) == 10U,
                         "LDY zero-page,X sets zero and completes normally")) {
    report_cpu_stop(machine, "LDY zero-page,X zero case did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[10] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x00F8), UINT16_C(0x0008),
        UINT16_C(0xFCE4), UINT16_C(0xFCE5), UINT16_C(0x00F9),
        UINT16_C(0x0009)};
    static const uint8_t values[10] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xB4), UINT8_C(0xF8),
        UINT8_C(0x31), UINT8_C(0xA5), UINT8_C(0xB4), UINT8_C(0xF9),
        UINT8_C(0x42), UINT8_C(0x00)};
    static const uint8_t phases[10] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 10U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "LDY zero-page,X reads base then wrapped address")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_ror_zero_page_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x76); /* ROR $F8,X */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic ROR zero-page,X image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x31);
  machine->bus.ram[0x0008U] = UINT8_C(0x02);
  machine->bus.ram[0x0108U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "ROR zero-page,X completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x44);
  machine->cpu.x = UINT8_C(0x10);
  machine->cpu.y = UINT8_C(0x55);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[0x0008U] == UINT8_C(0x81) &&
                             machine->bus.ram[0x0108U] == UINT8_C(0x80) &&
                             machine->cpu.a == UINT8_C(0x44) &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.y == UINT8_C(0x55) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "ROR zero-page,X wraps, rotates with carry and preserves registers")) {
    report_cpu_stop(machine, "ROR zero-page,X did not complete indexed RMW");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x00F8), UINT16_C(0x0008),
        UINT16_C(0x0008), UINT16_C(0x0008)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x76), UINT8_C(0xF8),
        UINT8_C(0x31), UINT8_C(0x02), UINT8_C(0x02), UINT8_C(0x81)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "ROR zero-page,X reads dummy, target and both writes")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_sbc_zero_page_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xF5); /* SBC $F8,X */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1CE4U] = UINT8_C(0xF5); /* SBC $F9,X */
  kernal[0x1CE5U] = UINT8_C(0xF9);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic SBC zero-page,X image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x31);
  machine->bus.ram[0x0008U] = UINT8_C(0x01);
  machine->bus.ram[0x0108U] = UINT8_C(0x40);
  machine->bus.ram[0x00F9U] = UINT8_C(0x42);
  machine->bus.ram[0x0009U] = UINT8_C(0x7F);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "SBC zero-page,X completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x80);
  machine->cpu.x = UINT8_C(0x10);
  machine->cpu.y = UINT8_C(0x55);
  machine->cpu.p = UINT8_C(0x25); /* Carry set: no borrow. */
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x7F) &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.y == UINT8_C(0x55) &&
                             machine->cpu.p == UINT8_C(0x65) &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "SBC zero-page,X wraps and sets carry and overflow")) {
    report_cpu_stop(machine, "SBC zero-page,X overflow case did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x27) &&
                             machine->cpu.pc == UINT16_C(0xFCE6) &&
                             a64_machine_guest_cycles(machine) == 10U,
                         "SBC zero-page,X reaches zero and clears overflow")) {
    report_cpu_stop(machine, "SBC zero-page,X zero case did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[10] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x00F8), UINT16_C(0x0008),
        UINT16_C(0xFCE4), UINT16_C(0xFCE5), UINT16_C(0x00F9),
        UINT16_C(0x0009)};
    static const uint8_t phases[10] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 10U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.requested_phase == phases[index],
                             "SBC zero-page,X reads base then wrapped address")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_adc_zero_page_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x75); /* ADC $F8,X */
  kernal[0x1CE3U] = UINT8_C(0xF8);
  kernal[0x1CE4U] = UINT8_C(0x75); /* ADC $F9,X */
  kernal[0x1CE5U] = UINT8_C(0xF9);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic ADC zero-page,X image loads")) {
    goto done;
  }
  machine->bus.ram[0x00F8U] = UINT8_C(0x31);
  machine->bus.ram[0x0008U] = UINT8_C(0x01);
  machine->bus.ram[0x0108U] = UINT8_C(0x40);
  machine->bus.ram[0x00F9U] = UINT8_C(0x42);
  machine->bus.ram[0x0009U] = UINT8_C(0x80);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "ADC zero-page,X completes reset vector")) {
    goto done;
  }
  machine->cpu.a = UINT8_C(0x7E);
  machine->cpu.x = UINT8_C(0x10);
  machine->cpu.y = UINT8_C(0x55);
  machine->cpu.p = UINT8_C(0x25); /* Carry set: adds one. */
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x80) &&
                             machine->cpu.x == UINT8_C(0x10) &&
                             machine->cpu.y == UINT8_C(0x55) &&
                             machine->cpu.p == UINT8_C(0xE4) &&
                             machine->cpu.pc == UINT16_C(0xFCE4),
                         "ADC zero-page,X wraps, adds carry and sets overflow")) {
    report_cpu_stop(machine, "ADC zero-page,X overflow case did not complete");
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 4U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.a == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x67) &&
                             machine->cpu.pc == UINT16_C(0xFCE6) &&
                             a64_machine_guest_cycles(machine) == 10U,
                         "ADC zero-page,X carries out to zero")) {
    report_cpu_stop(machine, "ADC zero-page,X zero case did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[10] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x00F8), UINT16_C(0x0008),
        UINT16_C(0xFCE4), UINT16_C(0xFCE5), UINT16_C(0x00F9),
        UINT16_C(0x0009)};
    static const uint8_t phases[10] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_READ};
    size_t index;
    for (index = 0U; index < 10U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.requested_phase == phases[index],
                             "ADC zero-page,X reads base then wrapped address")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_zero_page_index_family(void) {
  return test_cpx_zero_page() && test_lda_zero_page_x() &&
         test_ldy_zero_page_x() && test_ror_zero_page_x() &&
         test_sbc_zero_page_x() && test_adc_zero_page_x();
}

static int test_stx_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xA2); /* LDX #$27 */
  kernal[0x1CE3U] = UINT8_C(0x27);
  kernal[0x1CE4U] = UINT8_C(0x86); /* STX $01 */
  kernal[0x1CE5U] = UINT8_C(0x01);
  kernal[0x1CE6U] = UINT8_C(0x86); /* STX $00 */
  kernal[0x1CE7U] = UINT8_C(0x00);
  kernal[0x1CE8U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic zero-page store reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 10U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE8) &&
                             machine->cpu.x == UINT8_C(0x27) &&
                             machine->cpu.p == UINT8_C(0x24) &&
                             machine->bus.cpu_port_data == UINT8_C(0x27) &&
                             machine->bus.cpu_port_ddr == UINT8_C(0x27),
                         "STX zero-page writes X to CPU port and DDR without flags")) {
    report_cpu_stop(machine, "STX zero-page did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[10] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0xFCE5),
        UINT16_C(0x0001), UINT16_C(0xFCE6), UINT16_C(0xFCE7),
        UINT16_C(0x0000)};
    static const uint8_t values[10] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA2), UINT8_C(0x27),
        UINT8_C(0x86), UINT8_C(0x01), UINT8_C(0x27), UINT8_C(0x86),
        UINT8_C(0x00), UINT8_C(0x27)};
    static const uint8_t phases[10] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_OPCODE_FETCH,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 10U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "STX zero-page uses operand and write bus cycles")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_sta_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xA9); /* LDA #$27 */
  kernal[0x1CE3U] = UINT8_C(0x27);
  kernal[0x1CE4U] = UINT8_C(0x85); /* STA $01 */
  kernal[0x1CE5U] = UINT8_C(0x01);
  kernal[0x1CE6U] = UINT8_C(0x85); /* STA $00 */
  kernal[0x1CE7U] = UINT8_C(0x00);
  kernal[0x1CE8U] = UINT8_C(0x85); /* STA $02 */
  kernal[0x1CE9U] = UINT8_C(0x02);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic zero-page STA reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 13U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCEA) &&
                             machine->cpu.a == UINT8_C(0x27) &&
                             machine->cpu.p == UINT8_C(0x24) &&
                             machine->bus.cpu_port_data == UINT8_C(0x27) &&
                             machine->bus.cpu_port_ddr == UINT8_C(0x27) &&
                             machine->bus.ram[0x0002U] == UINT8_C(0x27),
                         "STA zero-page updates RAM and CPU port without flags")) {
    report_cpu_stop(machine, "STA zero-page did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[13] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0xFCE5),
        UINT16_C(0x0001), UINT16_C(0xFCE6), UINT16_C(0xFCE7),
        UINT16_C(0x0000), UINT16_C(0xFCE8), UINT16_C(0xFCE9),
        UINT16_C(0x0002)};
    static const uint8_t values[13] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA9), UINT8_C(0x27),
        UINT8_C(0x85), UINT8_C(0x01), UINT8_C(0x27), UINT8_C(0x85),
        UINT8_C(0x00), UINT8_C(0x27), UINT8_C(0x85), UINT8_C(0x02),
        UINT8_C(0x27)};
    static const uint8_t phases[13] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_OPCODE_FETCH,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_WRITE,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 13U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "STA zero-page operand and write phases are ordered")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_deczp_machine(a64_machine **out_machine,
                              uint8_t basic[A64_BASIC_ROM_BYTES],
                              uint8_t kernal[A64_KERNAL_ROM_BYTES],
                              uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0xC6); /* DEC $10 */
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_dec_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  int ok = 0;
  if (!require_condition(make_deczp_machine(&machine, basic, kernal,
                                            character),
                         "synthetic DEC zero-page image loads")) {
    goto done;
  }
  machine->bus.ram[0x0010U] = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "DEC test completes reset vector")) {
    goto done;
  }
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 5U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[0x0010U] == UINT8_C(0xFF) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 7U,
                         "DEC zero-page wraps 00 to FF and sets N")) {
    report_cpu_stop(machine, "DEC zero-page did not complete RMW");
    goto done;
  }
  {
    static const uint16_t addresses[7] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0010),
        UINT16_C(0x0010)};
    static const uint8_t values[7] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xC6),
        UINT8_C(0x10), UINT8_C(0x00), UINT8_C(0x00),
        UINT8_C(0xFF)};
    static const uint8_t phases[7] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_WRITE,
        A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 7U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "DEC zero-page performs read, old write, then decremented write")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_dec_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xCE); /* DEC $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic absolute DEC reset image loads")) {
    goto done;
  }
  machine->bus.ram[UINT16_C(0x2000)] = UINT8_C(0x00);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "absolute DEC test completes reset vector")) {
    goto done;
  }
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[UINT16_C(0x2000)] == UINT8_C(0xFF) &&
                             machine->cpu.p == UINT8_C(0xED) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "DEC absolute wraps 00 to FF and sets N in six cycles")) {
    report_cpu_stop(machine, "DEC absolute did not complete RMW");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000),
        UINT16_C(0x2000), UINT16_C(0x2000)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xCE), UINT8_C(0x00),
        UINT8_C(0x20), UINT8_C(0x00), UINT8_C(0x00), UINT8_C(0xFF)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "DEC absolute performs read, old write, then decremented write")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_ror_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x6E); /* ROR $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic absolute ROR reset image loads")) {
    goto done;
  }
  machine->bus.ram[UINT16_C(0x2000)] = UINT8_C(0x02);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "absolute ROR test completes reset vector")) {
    goto done;
  }
  machine->cpu.p = UINT8_C(0x6D); /* Carry-in one; preserve V, D, I, and U. */
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[UINT16_C(0x2000)] == UINT8_C(0x81) &&
                             machine->cpu.p == UINT8_C(0xEC) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "ROR absolute shifts carry into bit 7 and sets N in six cycles")) {
    report_cpu_stop(machine, "ROR absolute did not complete RMW");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000),
        UINT16_C(0x2000), UINT16_C(0x2000)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x6E), UINT8_C(0x00),
        UINT8_C(0x20), UINT8_C(0x02), UINT8_C(0x02), UINT8_C(0x81)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "ROR absolute performs read, old write, then rotated write")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_asl_absolute(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0x0E); /* ASL $2000 */
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic absolute ASL reset image loads")) {
    goto done;
  }
  machine->bus.ram[UINT16_C(0x2000)] = UINT8_C(0x81);
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "absolute ASL test completes reset vector")) {
    goto done;
  }
  machine->cpu.p = UINT8_C(0x6C);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[UINT16_C(0x2000)] == UINT8_C(0x02) &&
                             machine->cpu.p == UINT8_C(0x6D) &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         "ASL absolute moves bit 7 to carry in six cycles")) {
    report_cpu_stop(machine, "ASL absolute did not complete RMW");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000),
        UINT16_C(0x2000), UINT16_C(0x2000)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0x0E), UINT8_C(0x00),
        UINT8_C(0x20), UINT8_C(0x81), UINT8_C(0x81), UINT8_C(0x02)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "ASL absolute performs read, old write, then shifted write")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

typedef struct absolute_shift_case {
  uint8_t opcode;
  uint8_t memory_before;
  uint8_t status_before;
  uint8_t memory_after;
  uint8_t status_after;
  const char *name;
} absolute_shift_case;

static int run_absolute_shift_case(const absolute_shift_case *test_case) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  static const uint16_t addresses[8] = {
      UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
      UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0x2000),
      UINT16_C(0x2000), UINT16_C(0x2000)};
  static const uint8_t phases[8] = {
      A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
      A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
      A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_READ,
      A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_DATA_WRITE};
  const uint8_t values[8] = {
      UINT8_C(0xE2), UINT8_C(0xFC), test_case->opcode, UINT8_C(0x00),
      UINT8_C(0x20), test_case->memory_before, test_case->memory_before,
      test_case->memory_after};
  size_t index;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = test_case->opcode;
  kernal[0x1CE3U] = UINT8_C(0x00);
  kernal[0x1CE4U] = UINT8_C(0x20);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "absolute shift fixture loads")) {
    goto done;
  }
  machine->bus.ram[UINT16_C(0x2000)] = test_case->memory_before;
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "absolute shift fixture completes reset vector")) {
    goto done;
  }
  machine->cpu.p = test_case->status_before;
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[UINT16_C(0x2000)] ==
                                 test_case->memory_after &&
                             machine->cpu.p == test_case->status_after &&
                             machine->cpu.pc == UINT16_C(0xFCE5) &&
                             a64_machine_guest_cycles(machine) == 8U,
                         test_case->name)) {
    report_cpu_stop(machine, test_case->name);
    goto done;
  }
  for (index = 0U; index < 8U; ++index) {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                               event.address == addresses[index] &&
                               event.value == values[index] &&
                               event.requested_phase == phases[index],
                           "absolute shift uses ordered read and two writes")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_absolute_shifts(void) {
  static const absolute_shift_case cases[] = {
      {UINT8_C(0x2E), UINT8_C(0x40), UINT8_C(0x6D), UINT8_C(0x81),
       UINT8_C(0xEC), "ROL absolute carries bit 7 out and carry in to bit 0"},
      {UINT8_C(0x4E), UINT8_C(0x81), UINT8_C(0x6C), UINT8_C(0x40),
       UINT8_C(0x6D), "LSR absolute carries bit 0 out and clears N"},
  };
  size_t index;
  for (index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
    if (!run_absolute_shift_case(&cases[index])) {
      return 0;
    }
  }
  return 1;
}

typedef struct zero_page_shift_case {
  uint8_t opcode;
  uint8_t memory_before;
  uint8_t status_before;
  uint8_t memory_after;
  uint8_t status_after;
  const char *name;
} zero_page_shift_case;

static int run_zero_page_shift_case(const zero_page_shift_case *test_case) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  static const uint16_t addresses[7] = {
      UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
      UINT16_C(0xFCE3), UINT16_C(0x0010), UINT16_C(0x0010),
      UINT16_C(0x0010)};
  static const uint8_t phases[7] = {
      A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
      A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
      A64_CPU_PHASE_DATA_READ, A64_CPU_PHASE_DATA_WRITE,
      A64_CPU_PHASE_DATA_WRITE};
  const uint8_t values[7] = {
      UINT8_C(0xE2), UINT8_C(0xFC), test_case->opcode, UINT8_C(0x10),
      test_case->memory_before, test_case->memory_before,
      test_case->memory_after};
  size_t index;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = test_case->opcode;
  kernal[0x1CE3U] = UINT8_C(0x10);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "zero-page shift fixture loads")) {
    goto done;
  }
  machine->bus.ram[UINT16_C(0x0010)] = test_case->memory_before;
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "zero-page shift fixture completes reset vector")) {
    goto done;
  }
  machine->cpu.p = test_case->status_before;
  if (!require_condition(a64_machine_advance_cycles(machine, 5U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->bus.ram[UINT16_C(0x0010)] ==
                                 test_case->memory_after &&
                             machine->cpu.p == test_case->status_after &&
                             machine->cpu.pc == UINT16_C(0xFCE4) &&
                             a64_machine_guest_cycles(machine) == 7U,
                         test_case->name)) {
    report_cpu_stop(machine, test_case->name);
    goto done;
  }
  for (index = 0U; index < 7U; ++index) {
    a64_trace_event event;
    if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                               event.address == addresses[index] &&
                               event.value == values[index] &&
                               event.requested_phase == phases[index],
                           "zero-page shift uses ordered read and two writes")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_zero_page_shifts(void) {
  static const zero_page_shift_case cases[] = {
      {UINT8_C(0x06), UINT8_C(0x81), UINT8_C(0x6C), UINT8_C(0x02),
       UINT8_C(0x6D), "ASL zero page sets carry from bit 7"},
      {UINT8_C(0x26), UINT8_C(0x40), UINT8_C(0x6D), UINT8_C(0x81),
       UINT8_C(0xEC), "ROL zero page carries input into bit 0"},
      {UINT8_C(0x46), UINT8_C(0x81), UINT8_C(0x6C), UINT8_C(0x40),
       UINT8_C(0x6D), "LSR zero page sets carry from bit 0"},
      {UINT8_C(0x66), UINT8_C(0x02), UINT8_C(0x6D), UINT8_C(0x81),
       UINT8_C(0xEC), "ROR zero page carries input into bit 7"},
  };
  size_t index;
  for (index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
    if (!run_zero_page_shift_case(&cases[index])) {
      return 0;
    }
  }
  return 1;
}

static int test_sty_zero_page(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xA0); /* LDY #$27 */
  kernal[0x1CE3U] = UINT8_C(0x27);
  kernal[0x1CE4U] = UINT8_C(0x84); /* STY $01 */
  kernal[0x1CE5U] = UINT8_C(0x01);
  kernal[0x1CE6U] = UINT8_C(0x84); /* STY $00 */
  kernal[0x1CE7U] = UINT8_C(0x00);
  kernal[0x1CE8U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic zero-page STY reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 10U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.pc == UINT16_C(0xFCE8) &&
                             machine->cpu.y == UINT8_C(0x27) &&
                             machine->cpu.p == UINT8_C(0x24) &&
                             machine->bus.cpu_port_data == UINT8_C(0x27) &&
                             machine->bus.cpu_port_ddr == UINT8_C(0x27),
                         "STY zero-page writes Y to CPU port and DDR without flags")) {
    report_cpu_stop(machine, "STY zero-page did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[10] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE4), UINT16_C(0xFCE5),
        UINT16_C(0x0001), UINT16_C(0xFCE6), UINT16_C(0xFCE7),
        UINT16_C(0x0000)};
    static const uint8_t values[10] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xA0), UINT8_C(0x27),
        UINT8_C(0x84), UINT8_C(0x01), UINT8_C(0x27), UINT8_C(0x84),
        UINT8_C(0x00), UINT8_C(0x27)};
    static const uint8_t phases[10] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
        A64_CPU_PHASE_DATA_WRITE, A64_CPU_PHASE_OPCODE_FETCH,
        A64_CPU_PHASE_OPERAND, A64_CPU_PHASE_DATA_WRITE};
    size_t index;
    for (index = 0U; index < 10U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index, &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "STY zero-page uses operand and write bus cycles")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int make_stay_machine(a64_machine **out_machine,
                             uint8_t basic[A64_BASIC_ROM_BYTES],
                             uint8_t kernal[A64_KERNAL_ROM_BYTES],
                             uint8_t character[A64_CHARACTER_ROM_BYTES],
                             uint8_t operand_low, uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x99); /* STA absolute,Y at $FCE2 */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_sta_absolute_y(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  a64_machine *stalled = NULL;
  int ok = 0;
  if (!require_condition(make_stay_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0xF8),
                                           UINT8_C(0x20)),
                         "page-crossing STA image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing STA test completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x5A);
  crossing->cpu.y = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0xA4);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             crossing->cpu.a == UINT8_C(0x5A) &&
                             crossing->cpu.p == UINT8_C(0xA4) &&
                             crossing->bus.ram[0x2008U] == UINT8_C(0x11) &&
                             crossing->bus.ram[0x2108U] == UINT8_C(0x5A),
                         "STA absolute,Y stores only to the effective page")) {
    report_cpu_stop(crossing, "STA absolute,Y did not complete indexed store");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event write;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U, &dummy) &&
                               a64_machine_test_trace_get(crossing, 6U,
                                                          &write) &&
                               dummy.address == UINT16_C(0x2008) &&
                               dummy.value == UINT8_C(0x11) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               write.address == UINT16_C(0x2108) &&
                               write.value == UINT8_C(0x5A) &&
                               write.requested_phase ==
                                   A64_CPU_PHASE_DATA_WRITE,
                           "crossing STA reads wrong page before final write")) {
      goto done;
    }
  }
  if (!require_condition(make_stay_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0x00),
                                           UINT8_C(0x21)),
                         "same-page STA image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page STA test completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0x5A);
  same_page->cpu.y = UINT8_C(0x08);
  if (!require_condition(a64_machine_advance_cycles(same_page, 5U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->bus.ram[0x2108U] == UINT8_C(0x5A) &&
                             a64_machine_guest_cycles(same_page) == 7U &&
                             a64_machine_test_trace_count(same_page) == 7U,
                         "same-page STA keeps its five instruction cycles")) {
    report_cpu_stop(same_page, "same-page STA did not complete in five cycles");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event write;
    if (!require_condition(a64_machine_test_trace_get(same_page, 5U, &dummy) &&
                               a64_machine_test_trace_get(same_page, 6U,
                                                          &write) &&
                               dummy.address == UINT16_C(0x2108) &&
                               dummy.value == UINT8_C(0x22) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               write.address == UINT16_C(0x2108) &&
                               write.value == UINT8_C(0x5A) &&
                               write.requested_phase ==
                                   A64_CPU_PHASE_DATA_WRITE,
                           "same-page STA still performs its dummy read")) {
      goto done;
    }
  }
  if (!require_condition(make_stay_machine(&stalled, basic, kernal, character,
                                           UINT8_C(0xF8), UINT8_C(0x20)),
                         "stalled crossing STA image loads")) {
    goto done;
  }
  stalled->bus.ram[0x2008U] = UINT8_C(0x11);
  stalled->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(stalled, 2U) == A64_OK,
                         "stalled STA test completes reset vector")) {
    goto done;
  }
  stalled->cpu.a = UINT8_C(0x5A);
  stalled->cpu.y = UINT8_C(0x10);
  if (!require_condition(a64_machine_advance_cycles(stalled, 3U) == A64_OK &&
                             stalled->cpu.halted == 0U,
                         "STA reaches indexed dummy read")) {
    report_cpu_stop(stalled, "STA did not reach indexed dummy read");
    goto done;
  }
  {
    const uint8_t state_before = stalled->cpu.state;
    a64_cpu6510_cycle(stalled, 1U, 1U);
    if (!require_condition(stalled->cpu.state == state_before &&
                               stalled->bus.ram[0x2108U] == UINT8_C(0x22),
                           "stalled indexed dummy read does not write early")) {
      goto done;
    }
  }
  a64_cpu6510_cycle(stalled, 0U, 0U);
  if (!require_condition(stalled->current_trace.address ==
                             UINT16_C(0x2008) &&
                             stalled->current_trace.value == UINT8_C(0x11) &&
                             stalled->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DUMMY_READ &&
                             stalled->bus.ram[0x2108U] == UINT8_C(0x22),
                         "successful wrong-page read remains a dummy cycle")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(stalled, 1U) == A64_OK &&
                             stalled->bus.ram[0x2108U] == UINT8_C(0x5A),
                         "STA writes only after the dummy read completes")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  a64_machine_destroy(&stalled);
  return ok;
}

static int make_stax_machine(a64_machine **out_machine,
                             uint8_t basic[A64_BASIC_ROM_BYTES],
                             uint8_t kernal[A64_KERNAL_ROM_BYTES],
                             uint8_t character[A64_CHARACTER_ROM_BYTES],
                             uint8_t operand_low, uint8_t operand_high) {
  a64_firmware_set firmware;
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x9D); /* STA absolute,X at $FCE2 */
  kernal[0x1CE3U] = operand_low;
  kernal[0x1CE4U] = operand_high;
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character,
                                            A64_CHARACTER_ROM_BYTES};
  return a64_machine_create(NULL, out_machine) == A64_OK &&
         a64_machine_load_firmware(*out_machine, &firmware) == A64_OK;
}

static int test_sta_absolute_x(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *crossing = NULL;
  a64_machine *same_page = NULL;
  int ok = 0;
  if (!require_condition(make_stax_machine(&crossing, basic, kernal,
                                           character, UINT8_C(0xF8),
                                           UINT8_C(0x20)),
                         "page-crossing STA absolute,X image loads")) {
    goto done;
  }
  crossing->bus.ram[0x2008U] = UINT8_C(0x11);
  crossing->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(crossing, 2U) == A64_OK,
                         "crossing STA absolute,X completes reset vector")) {
    goto done;
  }
  crossing->cpu.a = UINT8_C(0x5A);
  crossing->cpu.x = UINT8_C(0x10);
  crossing->cpu.p = UINT8_C(0xA4);
  if (!require_condition(a64_machine_advance_cycles(crossing, 5U) == A64_OK &&
                             crossing->cpu.halted == 0U &&
                             crossing->cpu.pc == UINT16_C(0xFCE5) &&
                             crossing->cpu.a == UINT8_C(0x5A) &&
                             crossing->cpu.x == UINT8_C(0x10) &&
                             crossing->cpu.p == UINT8_C(0xA4) &&
                             crossing->bus.ram[0x2008U] == UINT8_C(0x11) &&
                             crossing->bus.ram[0x2108U] == UINT8_C(0x5A),
                         "STA absolute,X writes only to the effective address")) {
    report_cpu_stop(crossing, "STA absolute,X did not complete");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event write;
    if (!require_condition(a64_machine_test_trace_get(crossing, 5U, &dummy) &&
                               a64_machine_test_trace_get(crossing, 6U,
                                                          &write) &&
                               dummy.address == UINT16_C(0x2008) &&
                               dummy.value == UINT8_C(0x11) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               write.address == UINT16_C(0x2108) &&
                               write.value == UINT8_C(0x5A) &&
                               write.requested_phase ==
                                   A64_CPU_PHASE_DATA_WRITE,
                           "STA absolute,X reads the provisional page before writing")) {
      goto done;
    }
  }
  if (!require_condition(make_stax_machine(&same_page, basic, kernal,
                                           character, UINT8_C(0x00),
                                           UINT8_C(0x21)),
                         "same-page STA absolute,X image loads")) {
    goto done;
  }
  same_page->bus.ram[0x2108U] = UINT8_C(0x22);
  if (!require_condition(a64_machine_advance_cycles(same_page, 2U) == A64_OK,
                         "same-page STA absolute,X completes reset vector")) {
    goto done;
  }
  same_page->cpu.a = UINT8_C(0x5A);
  same_page->cpu.x = UINT8_C(0x08);
  if (!require_condition(a64_machine_advance_cycles(same_page, 5U) == A64_OK &&
                             same_page->cpu.halted == 0U &&
                             same_page->bus.ram[0x2108U] == UINT8_C(0x5A) &&
                             a64_machine_guest_cycles(same_page) == 7U &&
                             a64_machine_test_trace_count(same_page) == 7U,
                         "same-page STA absolute,X keeps its dummy-read cycle")) {
    report_cpu_stop(same_page, "same-page STA absolute,X did not complete");
    goto done;
  }
  {
    a64_trace_event dummy;
    a64_trace_event write;
    if (!require_condition(a64_machine_test_trace_get(same_page, 5U, &dummy) &&
                               a64_machine_test_trace_get(same_page, 6U,
                                                          &write) &&
                               dummy.address == UINT16_C(0x2108) &&
                               dummy.value == UINT8_C(0x22) &&
                               dummy.requested_phase ==
                                   A64_CPU_PHASE_DUMMY_READ &&
                               write.address == UINT16_C(0x2108) &&
                               write.value == UINT8_C(0x5A) &&
                               write.requested_phase ==
                                   A64_CPU_PHASE_DATA_WRITE,
                           "same-page STA absolute,X dummy-reads before writing")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&crossing);
  a64_machine_destroy(&same_page);
  return ok;
}

static int test_y_index(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  kernal[0x1CE2U] = UINT8_C(0xC8); /* INY */
  kernal[0x1CE3U] = UINT8_C(0x88); /* DEY */
  kernal[0x1CE4U] = UINT8_C(0xC8); /* INY */
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic Y-index reset image loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 2U) == A64_OK,
                         "Y-index test completes reset vector")) {
    goto done;
  }
  machine->cpu.y = UINT8_C(0xFF);
  machine->cpu.p = UINT8_C(0x6D);
  if (!require_condition(a64_machine_advance_cycles(machine, 6U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             machine->cpu.y == UINT8_C(0x00) &&
                             machine->cpu.p == UINT8_C(0x6F) &&
                             machine->cpu.pc == UINT16_C(0xFCE5),
                         "INY and DEY wrap Y and update only N/Z")) {
    report_cpu_stop(machine, "Y-index implied operations did not complete");
    goto done;
  }
  {
    static const uint16_t addresses[8] = {
        UINT16_C(0xFFFC), UINT16_C(0xFFFD), UINT16_C(0xFCE2),
        UINT16_C(0xFCE3), UINT16_C(0xFCE3), UINT16_C(0xFCE4),
        UINT16_C(0xFCE4), UINT16_C(0xFCE5)};
    static const uint8_t values[8] = {
        UINT8_C(0xE2), UINT8_C(0xFC), UINT8_C(0xC8), UINT8_C(0x88),
        UINT8_C(0x88), UINT8_C(0xC8), UINT8_C(0xC8), UINT8_C(0xEA)};
    static const uint8_t phases[8] = {
        A64_CPU_PHASE_RESET_VECTOR, A64_CPU_PHASE_RESET_VECTOR,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_DUMMY_READ,
        A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_DUMMY_READ};
    size_t index;
    for (index = 0U; index < 8U; ++index) {
      a64_trace_event event;
      if (!require_condition(a64_machine_test_trace_get(machine, index,
                                                         &event) &&
                                 event.address == addresses[index] &&
                                 event.value == values[index] &&
                                 event.requested_phase == phases[index],
                             "INY and DEY retain two-cycle dummy-read phases")) {
        goto done;
      }
    }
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

static int read_bounded_path(const char *path, uint8_t *destination,
                             size_t capacity, size_t *out_size) {
  FILE *file;
  size_t bytes;
  int extra;
  if (out_size == NULL) {
    return 0;
  }
  file = fopen(path, "rb");
  if (file == NULL) {
    (void)fprintf(stderr, "FAIL: cannot open fixture file %s\n", path);
    return 0;
  }
  bytes = fread(destination, 1U, capacity, file);
  extra = fgetc(file);
  {
    const int read_error = ferror(file);
    const int close_error = fclose(file);
    if (read_error != 0 || close_error != 0 || bytes == 0U ||
        extra != EOF) {
      (void)fprintf(stderr,
                    "FAIL: fixture file %s is empty or exceeds %zu bytes\n",
                    path, capacity);
      return 0;
    }
  }
  *out_size = bytes;
  return 1;
}

static uint16_t read_be16(const uint8_t *bytes) {
  return (uint16_t)(((uint16_t)bytes[0] << 8U) | (uint16_t)bytes[1]);
}

static uint32_t read_be32(const uint8_t *bytes) {
  return ((uint32_t)bytes[0] << 24U) | ((uint32_t)bytes[1] << 16U) |
         ((uint32_t)bytes[2] << 8U) | (uint32_t)bytes[3];
}

static int read_exact_path(const char *path, uint8_t *destination,
                           size_t expected_size) {
  FILE *file;
  size_t bytes;
  int extra;
  file = fopen(path, "rb");
  if (file == NULL) {
    (void)fprintf(stderr, "FAIL: cannot open fixture file %s\n", path);
    return 0;
  }
  bytes = fread(destination, 1U, expected_size, file);
  extra = fgetc(file);
  {
    const int read_error = ferror(file);
    const int close_error = fclose(file);
    if (read_error != 0 || close_error != 0 || bytes != expected_size ||
        extra != EOF) {
      (void)fprintf(stderr,
                    "FAIL: fixture file %s is not exactly %zu bytes\n", path,
                    expected_size);
      return 0;
    }
  }
  return 1;
}

/* The authored 16 KiB CRT carries the normal EXROM/GAME pair, a 64-byte
 * header and two 8 KiB CHIP packets at $8000 and $A000. Everything is
 * validated before any machine is created. */
static int cartridge_16k_header_ok(const uint8_t *cartridge) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R',
                                        'T', 'R', 'I', 'D', 'G', 'E', ' ',
                                        ' ', ' '};
  static const uint8_t chip_magic[4] = {'C', 'H', 'I', 'P'};
  const size_t low_chip = 64U;
  const size_t high_chip =
      64U + CARTRIDGE_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES;
  if (memcmp(cartridge, signature, sizeof(signature)) != 0 ||
      read_be32(cartridge + 0x10U) != 64U ||
      read_be16(cartridge + 0x14U) != 0x0100U ||
      read_be16(cartridge + 0x16U) != 0U || cartridge[0x18U] != 0U ||
      cartridge[0x19U] != 0U) {
    return 0;
  }
  if (memcmp(cartridge + low_chip, chip_magic, sizeof(chip_magic)) != 0 ||
      read_be32(cartridge + low_chip + 4U) !=
          (uint32_t)(CARTRIDGE_CHIP_HEADER_BYTES + A64_ROML_ROM_BYTES) ||
      read_be16(cartridge + low_chip + 8U) != 0U ||
      read_be16(cartridge + low_chip + 10U) != 0U ||
      read_be16(cartridge + low_chip + 12U) != 0x8000U) {
    return 0;
  }
  if (memcmp(cartridge + high_chip, chip_magic, sizeof(chip_magic)) != 0 ||
      read_be32(cartridge + high_chip + 4U) !=
          (uint32_t)(CARTRIDGE_CHIP_HEADER_BYTES + A64_ROMH_ROM_BYTES) ||
      read_be16(cartridge + high_chip + 8U) != 0U ||
      read_be16(cartridge + high_chip + 10U) != 0U ||
      read_be16(cartridge + high_chip + 12U) != 0xA000U) {
    return 0;
  }
  return 1;
}

/* The authored single-CHIP 16 KiB CRT carries the normal EXROM/GAME pair and
 * one CHIP packet at $8000 that declares both 8192-byte halves. */
static int cartridge_16k_single_header_ok(const uint8_t *cartridge) {
  static const uint8_t signature[16] = {'C', '6', '4', ' ', 'C', 'A', 'R',
                                        'T', 'R', 'I', 'D', 'G', 'E', ' ',
                                        ' ', ' '};
  static const uint8_t chip_magic[4] = {'C', 'H', 'I', 'P'};
  const size_t chip = 64U;
  if (memcmp(cartridge, signature, sizeof(signature)) != 0 ||
      read_be32(cartridge + 0x10U) != 64U ||
      read_be16(cartridge + 0x14U) != 0x0100U ||
      read_be16(cartridge + 0x16U) != 0U || cartridge[0x18U] != 0U ||
      cartridge[0x19U] != 0U) {
    return 0;
  }
  if (memcmp(cartridge + chip, chip_magic, sizeof(chip_magic)) != 0 ||
      read_be32(cartridge + chip + 4U) !=
          (uint32_t)(CARTRIDGE_CHIP_HEADER_BYTES +
                     2U * A64_ROML_ROM_BYTES) ||
      read_be16(cartridge + chip + 8U) != 0U ||
      read_be16(cartridge + chip + 10U) != 0U ||
      read_be16(cartridge + chip + 12U) != 0x8000U ||
      read_be16(cartridge + chip + 14U) !=
          (uint16_t)(2U * A64_ROML_ROM_BYTES)) {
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

static int find_cartridge_16k_screen(const a64_machine *machine,
                                     uint16_t *out_row,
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
  for (cell = 0U; cell + CARTRIDGE_16K_CELLS <= 1000U; ++cell) {
    const unsigned column = cell % 40U;
    unsigned index;
    if (column + CARTRIDGE_16K_CELLS > 40U) {
      continue;
    }
    for (index = 0U; index < CARTRIDGE_16K_CELLS; ++index) {
      if (out_screen[cell + index] != cartridge_16k_codes[index]) {
        break;
      }
    }
    if (index == CARTRIDGE_16K_CELLS) {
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
  uint8_t palette[16][3];
  for (unsigned color_index = 0U; color_index < 16U; ++color_index) {
    a64_palette_rgb(color_index, palette[color_index]);
  }
  uint8_t frame[FRAME_BYTES];
  const uint8_t y_scroll =
      (uint8_t)(machine->vic.registers[0x11U] & UINT8_C(0x07));
  size_t index;
  if (a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                   FRAME_STRIDE) != A64_OK) {
    return 0;
  }
  for (index = 0U; index < READY_CELLS; ++index) {
    const uint32_t x = A64_DISPLAY_X +
                       ((uint32_t)checkpoint->column + (uint32_t)index) * 8U;
    const uint32_t y = a64_text_row_frame_y(checkpoint->row, y_scroll);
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
          (void)fprintf(stderr,
                        "READY pixel mismatch screen=(%u,%u) cell=%zu"
                        " code=$%02X matrix=$%02X d011=$%02X d018=$%02X"
                        " raster=%u glyph=(%u,%u)"
                        " bits=$%02X color=%u bg=%u expected=%02X/%02X/%02X"
                        " actual=%02X/%02X/%02X\n",
                        checkpoint->row, checkpoint->column, index, code,
                        machine->vic.matrix[checkpoint->column + index],
                        machine->vic.registers[0x11U],
                        machine->vic.registers[0x18U],
                        machine->vic.raster_line, glyph_x, glyph_y, bits,
                        expected_color, background, palette[expected_color][0],
                        palette[expected_color][1], palette[expected_color][2],
                        rgb[0], rgb[1], rgb[2]);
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
      uint16_t refreshed_row = 0U;
      uint16_t refreshed_column = 0U;
      if (frame + 2U > 300U) {
        report_cpu_stop(machine, "READY pixel refresh would exceed frame budget");
        return require_condition(0,
                                 "READY glyph frame completes within 300 PAL frames");
      }
      if (a64_machine_advance_cycles(
              machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) != A64_OK) {
        report_cpu_stop(machine, "could not advance READY pixel refresh frame");
        return 0;
      }
      if (machine->cpu.halted != 0U) {
        report_cpu_stop(machine, "firmware stopped during READY pixel refresh");
        return 0;
      }
      if (!find_ready_screen(machine, &refreshed_row, &refreshed_column,
                             checkpoint->screen) ||
          refreshed_row != row || refreshed_column != column) {
        report_cpu_stop(machine, "READY screen changed during pixel refresh");
        return require_condition(0,
                                 "READY screen persists through full raster refresh");
      }
      checkpoint->guest_cycle = a64_machine_guest_cycles(machine);
      checkpoint->row = refreshed_row;
      checkpoint->column = refreshed_column;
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

static int screen_line_contains(const uint8_t screen[1000], unsigned row,
                                const uint8_t *codes, size_t code_count) {
  size_t column;
  if (row >= 25U || code_count > 40U) {
    return 0;
  }
  for (column = 0U; column + code_count <= 40U; ++column) {
    if (memcmp(screen + (size_t)row * 40U + column, codes, code_count) == 0) {
      return 1;
    }
  }
  return 0;
}

static int screen_line_is_one(const uint8_t screen[1000], unsigned row) {
  size_t column;
  unsigned non_space = 0U;
  if (row >= 25U) {
    return 0;
  }
  for (column = 0U; column < 40U; ++column) {
    const uint8_t code = screen[(size_t)row * 40U + column];
    if (code != UINT8_C(0x20)) {
      if (code != UINT8_C(0x31)) {
        return 0;
      }
      ++non_space;
    }
  }
  return non_space == 1U;
}

static int screen_has_typed_result(const uint8_t screen[1000]) {
  static const uint8_t command[] = {UINT8_C(0x3F), UINT8_C(0x22),
                                    UINT8_C(0x31), UINT8_C(0x22)};
  unsigned command_row;
  for (command_row = 0U; command_row < 25U; ++command_row) {
    unsigned result_row;
    if (!screen_line_contains(screen, command_row, command,
                              sizeof(command))) {
      continue;
    }
    for (result_row = command_row + 1U; result_row < 25U; ++result_row) {
      unsigned ready_row;
      if (!screen_line_is_one(screen, result_row)) {
        continue;
      }
      for (ready_row = result_row + 1U; ready_row < 25U; ++ready_row) {
        if (screen_line_contains(screen, ready_row, ready_codes,
                                 READY_CELLS)) {
          return 1;
        }
      }
    }
  }
  return 0;
}

static void dump_nonempty_screen_rows(const uint8_t screen[1000]) {
  unsigned row;
  for (row = 0U; row < 25U; ++row) {
    size_t column;
    int nonempty = 0;
    for (column = 0U; column < 40U; ++column) {
      if (screen[(size_t)row * 40U + column] != UINT8_C(0x20)) {
        nonempty = 1;
        break;
      }
    }
    if (nonempty != 0) {
      (void)fprintf(stderr, "SCREEN %02u:", row);
      for (column = 0U; column < 40U; ++column) {
        (void)fprintf(stderr, " %02X",
                      screen[(size_t)row * 40U + column]);
      }
      (void)fputc('\n', stderr);
    }
  }
}

static int schedule_key_tap(a64_machine *machine, uint64_t *next_cycle,
                            const a64_input_state *pressed) {
  const a64_input_state released = {0};
  const uint64_t scan_interval = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  const uint64_t release_cycle = *next_cycle + scan_interval * 2U;
  if (a64_machine_schedule_input(machine, *next_cycle, pressed) != A64_OK ||
      a64_machine_schedule_input(machine, release_cycle, &released) !=
          A64_OK) {
    return 0;
  }
  *next_cycle += scan_interval * 3U;
  return 1;
}

static int advance_to_cycle(a64_machine *machine, uint64_t target_cycle,
                            uint64_t partition_cycles) {
  while (a64_machine_guest_cycles(machine) < target_cycle) {
    const uint64_t remaining =
        target_cycle - a64_machine_guest_cycles(machine);
    uint64_t chunk = partition_cycles;
    if (chunk > (uint64_t)A64_PAL_CYCLES_PER_FRAME) {
      chunk = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
    }
    if (chunk > remaining) {
      chunk = remaining;
    }
    if (a64_machine_advance_cycles(machine, chunk) != A64_OK ||
        machine->cpu.halted != 0U) {
      report_cpu_stop(machine, "scheduled keyboard input halted the guest");
      return 0;
    }
  }
  return 1;
}

static int type_basic_command(a64_machine *machine, uint64_t partition_cycles,
                              uint8_t out_screen[1000]) {
  a64_input_state question = {0};
  a64_input_state quote = {0};
  a64_input_state one = {0};
  a64_input_state enter = {0};
  const uint64_t scan_interval = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  uint64_t next_cycle = a64_machine_guest_cycles(machine) + 1U;
  const uint64_t first_press_cycle = next_cycle;
  uint64_t release_cycle;
  uint64_t deadline;
  uint16_t ready_row = 0U;
  uint16_t ready_column = 0U;
  question.keyboard_rows[1] = UINT8_C(0x80); /* left SHIFT */
  question.keyboard_rows[6] = UINT8_C(0x80);  /* /? key */
  quote.keyboard_rows[1] = UINT8_C(0x80);     /* left SHIFT */
  quote.keyboard_rows[7] = UINT8_C(0x08);     /* 2/" key */
  one.keyboard_rows[7] = UINT8_C(0x01);       /* 1 */
  enter.keyboard_rows[0] = UINT8_C(0x02);     /* RETURN */
  if (!schedule_key_tap(machine, &next_cycle, &question) ||
      !schedule_key_tap(machine, &next_cycle, &quote) ||
      !schedule_key_tap(machine, &next_cycle, &one) ||
      !schedule_key_tap(machine, &next_cycle, &quote) ||
      !schedule_key_tap(machine, &next_cycle, &enter)) {
    return require_condition(0, "matrix press and release events are queued");
  }
  if (!advance_to_cycle(machine, first_press_cycle + 1U, partition_cycles) ||
      !require_condition(machine->current_input.keyboard_rows[1] ==
                                 UINT8_C(0x80) &&
                             machine->current_input.keyboard_rows[6] ==
                                 UINT8_C(0x80),
                         "scheduled SHIFT and slash press reaches the live matrix")) {
    return 0;
  }
  release_cycle = next_cycle - scan_interval;
  deadline = release_cycle + scan_interval * 20U;
  if (!advance_to_cycle(machine, deadline, partition_cycles)) {
    return 0;
  }
  if (!require_condition(find_ready_screen(machine, &ready_row,
                                           &ready_column, out_screen),
                         "typed BASIC screen includes guest READY")) {
    return 0;
  }
  if (!screen_has_typed_result(out_screen)) {
    dump_nonempty_screen_rows(out_screen);
    return require_condition(
        0,
        "BASIC displays ?\"1\", prints 1 on a separate line, and returns READY");
  }
  return 1;
}

static int run_typed_case(const char *directory, uint64_t partition_cycles,
                          uint8_t out_screen[1000], uint64_t *out_cycle) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  ready_checkpoint ready;
  unsigned command;
  int ok = 0;
  if (!read_exact_file(directory, "basic_generic.rom", basic, sizeof(basic)) ||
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
                         "typing machine allocation succeeds") ||
      !require_condition(a64_machine_load_firmware(machine, &firmware) ==
                             A64_OK,
                         "typing machine loads pinned role images") ||
      !boot_to_ready(machine, kernal, character, &ready)) {
    goto done;
  }
  for (command = 0U; command < 2U; ++command) {
    if (!type_basic_command(machine, partition_cycles, out_screen)) {
      goto done;
    }
  }
  *out_cycle = a64_machine_guest_cycles(machine);
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_typing(const char *directory) {
  uint8_t frame_partition_screen[1000];
  uint8_t subframe_partition_screen[1000];
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  uint64_t frame_partition_cycle = 0U;
  uint64_t subframe_partition_cycle = 0U;
  if (!run_typed_case(directory, frame_cycles, frame_partition_screen,
                      &frame_partition_cycle) ||
      !run_typed_case(directory, frame_cycles / 3U + 1U,
                      subframe_partition_screen, &subframe_partition_cycle)) {
    return 0;
  }
  if (!require_condition(frame_partition_cycle == subframe_partition_cycle &&
                             memcmp(frame_partition_screen,
                                    subframe_partition_screen,
                                    sizeof(frame_partition_screen)) == 0,
                         "aligned input partitions yield identical screen and cycle")) {
    return 0;
  }
  (void)printf("open_firmware_typing: guest_cycle=%" PRIu64
               " commands=2 partitions=frame,subframe\n",
               frame_partition_cycle);
  return 1;
}

typedef enum snake_control_mode {
  SNAKE_CONTROL_KEYBOARD = 0,
  SNAKE_CONTROL_JOYSTICK_PORT_2 = 1
} snake_control_mode;

typedef struct snake_observation {
  uint64_t screen_hash;
  uint64_t frame_hash;
  uint64_t pcm_hash;
  uint64_t guest_cycle;
  uint64_t frame_count;
  size_t audio_samples;
  uint16_t head_x;
  uint16_t head_y;
} snake_observation;

static uint64_t open_firmware_hash(uint64_t hash, const void *source,
                                   size_t size) {
  const uint8_t *bytes = (const uint8_t *)source;
  size_t index;
  for (index = 0U; index < size; ++index) {
    hash ^= bytes[index];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static int copy_machine_screen(const a64_machine *machine,
                               uint8_t screen[1000]) {
  if (machine == NULL || screen == NULL) {
    return 0;
  }
  memcpy(screen, machine->bus.ram + UINT16_C(0x0400), 1000U);
  return 1;
}

static int snake_control_menu_visible(const uint8_t screen[1000]) {
  static const uint8_t joystick_hint[] = {
      10U, 15U, 25U, 19U, 20U, 9U, 3U, 11U, 32U, 15U,
      14U, 32U, 16U, 15U, 18U, 20U, 32U, (uint8_t)'2'};
  static const uint8_t keyboard_hint[] = {
      11U, 5U, 25U, 2U, 15U, 1U, 18U, 4U, 32U, 32U, 23U, 1U, 19U, 4U};
  static const uint8_t pause_hint[] = {
      16U, 1U, 21U, 19U, 5U, 32U, (uint8_t)'-', 32U, 6U, 9U, 18U, 5U,
      32U, 2U, 21U, 20U, 20U, 15U, 14U, 32U, 15U, 18U, 32U, 19U, 16U,
      1U, 3U, 5U, 32U, 2U, 1U, 18U};
  return screen_line_contains(screen, 18U, joystick_hint,
                              sizeof(joystick_hint)) &&
         screen_line_contains(screen, 20U, keyboard_hint,
                              sizeof(keyboard_hint)) &&
         screen_line_contains(screen, 22U, pause_hint,
                              sizeof(pause_hint));
}

static int snake_initial_head_visible(const uint8_t screen[1000]) {
  unsigned row;
  unsigned column;
  int fruit_found = 0;
  if (screen[40U + 20U] != UINT8_C(160) ||
      screen[13U * 40U + 20U] != UINT8_C(81)) {
    return 0;
  }
  for (row = 2U; row < 24U; ++row) {
    for (column = 1U; column < 39U; ++column) {
      if (screen[row * 40U + column] == UINT8_C(83)) {
        fruit_found = 1;
      }
    }
  }
  return fruit_found;
}

static int snake_find_head(const a64_machine *machine,
                           const uint8_t screen[1000], uint16_t *out_x,
                           uint16_t *out_y) {
  unsigned row;
  unsigned column;
  for (row = 1U; row < 24U; ++row) {
    for (column = 1U; column < 39U; ++column) {
      const size_t cell = (size_t)row * 40U + column;
      if (screen[cell] == UINT8_C(81) &&
          (machine->bus.color_ram[cell] & UINT8_C(0x0F)) == UINT8_C(1)) {
        *out_x = (uint16_t)column;
        *out_y = (uint16_t)row;
        return 1;
      }
    }
  }
  return 0;
}

static int start_pinned_snake(a64_machine *machine, const uint8_t *prg,
                              size_t prg_size, uint64_t partition_cycles,
                              uint64_t *out_menu_cycle) {
  static const uint8_t run_text[] = {18U, 21U, 14U}; /* RUN */
  static const uint8_t run_keys[4][2] = {
      {2U, UINT8_C(0x02)}, /* R */
      {3U, UINT8_C(0x40)}, /* U */
      {4U, UINT8_C(0x80)}, /* N */
      {0U, UINT8_C(0x02)}, /* RETURN */
  };
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  const uint64_t launch_start = a64_machine_guest_cycles(machine);
  const uint64_t launch_deadline = launch_start + frame_cycles * 300U;
  uint64_t next_cycle = launch_start + 1U;
  uint8_t screen[1000];
  size_t key_index;
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  if (!require_condition(a64_machine_load_prg(machine, prg, prg_size,
                                               &diagnostic) == A64_OK &&
                             diagnostic.issue == A64_MEDIA_ISSUE_NONE,
                         "pinned Snake PRG stages through the public loader")) {
    return 0;
  }
  for (key_index = 0U; key_index < 3U; ++key_index) {
    a64_input_state pressed = {0};
    pressed.keyboard_rows[run_keys[key_index][0]] = run_keys[key_index][1];
    if (!schedule_key_tap(machine, &next_cycle, &pressed)) {
      return require_condition(0,
                               "RUN key snapshots schedule through the public input API");
    }
  }
  if (!advance_to_cycle(machine, next_cycle, partition_cycles) ||
      !copy_machine_screen(machine, screen)) {
    return 0;
  }
  {
    size_t cell;
    int run_text_visible = 0;
    for (cell = 0U; cell + sizeof(run_text) <= sizeof(screen); ++cell) {
      if (memcmp(screen + cell, run_text, sizeof(run_text)) == 0) {
        run_text_visible = 1;
        break;
      }
    }
    if (!require_condition(run_text_visible,
                           "pinned BASIC visibly receives the typed RUN command")) {
      dump_nonempty_screen_rows(screen);
      return 0;
    }
  }
  {
    a64_input_state enter = {0};
    enter.keyboard_rows[run_keys[3][0]] = run_keys[3][1];
    if (!schedule_key_tap(machine, &next_cycle, &enter)) {
      return require_condition(0,
                               "RUN RETURN press and release are scheduled");
    }
  }
  while (a64_machine_guest_cycles(machine) < launch_deadline) {
    uint64_t target = a64_machine_guest_cycles(machine) + frame_cycles;
    if (target > launch_deadline) {
      target = launch_deadline;
    }
    if (!advance_to_cycle(machine, target, partition_cycles) ||
        !copy_machine_screen(machine, screen)) {
      return 0;
    }
    if (snake_control_menu_visible(screen)) {
      *out_menu_cycle = a64_machine_guest_cycles(machine);
      return require_condition(
          *out_menu_cycle - launch_start <= frame_cycles * 300U,
          "pinned Snake reaches its observed control menu within 300 PAL frames");
    }
  }
  report_cpu_stop(machine, "pinned Snake did not reach its control menu");
  return require_condition(0,
                           "pinned Snake reaches its observed control menu within 300 PAL frames");
}

static int select_snake_controls(a64_machine *machine,
                                 snake_control_mode mode,
                                 uint64_t partition_cycles) {
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  uint64_t cycle = a64_machine_guest_cycles(machine) + 1U;
  uint8_t screen[1000];
  if (mode == SNAKE_CONTROL_KEYBOARD) {
    a64_input_state space = {0};
    space.keyboard_rows[7] = UINT8_C(0x10); /* SPACE: row 7, column 4 */
    if (!schedule_key_tap(machine, &cycle, &space) ||
        !advance_to_cycle(machine, cycle, partition_cycles)) {
      return require_condition(0,
                               "SPACE press and release select keyboard play");
    }
  } else {
    a64_input_state fire = {0};
    a64_input_state released = {0};
    const uint64_t release_cycle = cycle + frame_cycles * 2U;
    fire.joystick_port2 = UINT8_C(0x10); /* Oscar64 joy_poll(0) reads PRA */
    if (a64_machine_schedule_input(machine, cycle, &fire) != A64_OK ||
        a64_machine_schedule_input(machine, release_cycle, &released) !=
            A64_OK ||
        !advance_to_cycle(machine, cycle + 1U, partition_cycles) ||
         !require_condition(machine->current_input.joystick_port2 ==
                                   UINT8_C(0x10) &&
                               (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                                UINT8_C(0x10)) == 0U,
                           "scheduled port 2 fire is active low at CIA1 PRA") ||
        !advance_to_cycle(machine, release_cycle + frame_cycles,
                          partition_cycles)) {
      return require_condition(0,
                               "port 2 fire press and release select joystick play");
    }
  }
  if (!copy_machine_screen(machine, screen) ||
      machine->current_input.joystick_port1 != 0U ||
      machine->current_input.joystick_port2 != 0U ||
      memcmp(machine->current_input.keyboard_rows,
             (uint8_t[8]){0U}, 8U) != 0) {
    return require_condition(0,
                             "control selection leaves all inputs released");
  }
  return require_condition(!snake_control_menu_visible(screen),
                           "input selection leaves the title menu");
}

static int wait_for_snake_head(a64_machine *machine,
                               uint64_t partition_cycles,
                               uint64_t *out_game_start_cycle) {
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  const uint64_t deadline = a64_machine_guest_cycles(machine) +
                            frame_cycles * 40U;
  uint8_t screen[1000];
  while (a64_machine_guest_cycles(machine) < deadline) {
    uint64_t target = a64_machine_guest_cycles(machine) + frame_cycles;
    if (target > deadline) {
      target = deadline;
    }
    if (!advance_to_cycle(machine, target, partition_cycles) ||
        !copy_machine_screen(machine, screen)) {
      return 0;
    }
    if (snake_initial_head_visible(screen)) {
      *out_game_start_cycle = a64_machine_guest_cycles(machine);
      return 1;
    }
  }
  report_cpu_stop(machine, "Snake did not initialize the visible playfield");
  return require_condition(0,
                           "selected input mode reaches the visible playfield within 40 PAL frames");
}

static int run_snake_variant(const char *directory,
                             snake_control_mode mode, int turn_up,
                             uint64_t partition_cycles,
                             snake_observation *out_observation) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t snake_prg[4512];
  uint8_t screen[1000];
  uint8_t frame[FRAME_BYTES];
  int16_t pcm[2048];
  a64_firmware_set firmware;
  a64_firmware_diagnostic firmware_diagnostic;
  a64_machine *machine = NULL;
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  uint64_t menu_cycle = 0U;
  uint64_t game_start_cycle = 0U;
  uint64_t observation_start_cycle;
  uint64_t branch_deadline;
  uint64_t cycles_to_boundary;
  uint64_t audio_phase_before;
  a64_advance_result audio_result;
  size_t expected_audio_samples;
  size_t pcm_hash_bytes;
  uint16_t head_x;
  uint16_t head_y;
  int ok = 0;

  if (!read_exact_file(directory, "basic_generic.rom", basic, sizeof(basic)) ||
      !read_exact_file(directory, "kernal_generic.rom", kernal,
                       sizeof(kernal)) ||
      !read_exact_file(directory, "chargen_openroms.rom", character,
                       sizeof(character)) ||
      !read_exact_file(directory, "snake.prg", snake_prg,
                       sizeof(snake_prg))) {
    return 0;
  }
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &firmware, &firmware_diagnostic) ==
                             A64_OK &&
                             firmware_diagnostic.issue ==
                                 A64_FIRMWARE_ISSUE_NONE,
                         "real Open ROMs roles reach BASIC READY before Snake")) {
    goto done;
  }
  if (!start_pinned_snake(machine, snake_prg, sizeof(snake_prg),
                          partition_cycles, &menu_cycle) ||
      !select_snake_controls(machine, mode, partition_cycles) ||
      !wait_for_snake_head(machine, partition_cycles, &game_start_cycle)) {
    goto done;
  }
  observation_start_cycle = game_start_cycle;
  if (turn_up != 0) {
    a64_input_state direction = {0};
    a64_input_state released = {0};
    const uint64_t press_cycle = observation_start_cycle + 1U;
    const uint64_t release_cycle = press_cycle + frame_cycles * 2U;
    if (mode == SNAKE_CONTROL_KEYBOARD) {
      direction.keyboard_rows[1] = UINT8_C(0x02); /* W */
    } else {
      direction.joystick_port2 =
          UINT8_C(0x01); /* Oscar64 joy_poll(0) reads PRA */
    }
    if (a64_machine_schedule_input(machine, press_cycle, &direction) !=
            A64_OK ||
        a64_machine_schedule_input(machine, release_cycle, &released) !=
            A64_OK ||
        !advance_to_cycle(machine, press_cycle + 1U, partition_cycles) ||
        !require_condition(
            mode == SNAKE_CONTROL_KEYBOARD
                ? machine->current_input.keyboard_rows[1] == UINT8_C(0x02)
                : machine->current_input.joystick_port2 == UINT8_C(0x01) &&
                      (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                       UINT8_C(0x01)) == 0U,
            "scheduled Snake direction reaches the active keyboard or joystick pin")) {
      return require_condition(0,
                               "direction press and release schedule after the title selection");
    }
  }
  branch_deadline = game_start_cycle + frame_cycles * 600U;
  observation_start_cycle += frame_cycles * 20U;
  if (observation_start_cycle > branch_deadline ||
      !advance_to_cycle(machine, observation_start_cycle, partition_cycles) ||
      !copy_machine_screen(machine, screen)) {
    goto done;
  }
  if (!snake_find_head(machine, screen, &head_x, &head_y)) {
    dump_nonempty_screen_rows(screen);
    return require_condition(0, "guest screen exposes the Snake head color");
  }
  cycles_to_boundary = frame_cycles - machine->frame_cycle;
  if (cycles_to_boundary > 0U &&
      !advance_to_cycle(machine,
                        a64_machine_guest_cycles(machine) + cycles_to_boundary,
                        partition_cycles)) {
    goto done;
  }
  audio_phase_before = machine->audio_phase;
  if (!require_condition(a64_machine_advance_av(
                             machine, frame_cycles, pcm,
                             sizeof(pcm) / sizeof(pcm[0]), &audio_result) ==
                             A64_OK &&
                             audio_result.frame_valid != 0U &&
                             audio_result.elapsed_guest_cycles == frame_cycles,
                         "Snake advances with a complete bounded AV frame")) {
    goto done;
  }
  expected_audio_samples = (size_t)(
      (audio_phase_before +
       frame_cycles * (uint64_t)A64_AUDIO_SAMPLE_RATE_HZ) /
      (uint64_t)A64_GUEST_CLOCK_HZ);
  if (!require_condition(audio_result.audio_samples_produced ==
                             expected_audio_samples &&
                             a64_machine_copy_frame_rgb24(
                                 machine, frame, sizeof(frame), FRAME_STRIDE) ==
                                 A64_OK,
                         "Snake PCM count follows the PAL guest clock and frame is copyable")) {
    goto done;
  }
  pcm_hash_bytes = audio_result.audio_samples_produced * sizeof(pcm[0]);
  *out_observation = (snake_observation){
      .screen_hash = open_firmware_hash(UINT64_C(1469598103934665603),
                                        machine->bus.ram + UINT16_C(0x0400),
                                        1000U),
      .frame_hash = open_firmware_hash(UINT64_C(1469598103934665603), frame,
                                      sizeof(frame)),
      .pcm_hash = open_firmware_hash(UINT64_C(1469598103934665603), pcm,
                                     pcm_hash_bytes),
      .guest_cycle = a64_machine_guest_cycles(machine),
      .frame_count = a64_machine_frame_count(machine),
      .audio_samples = audio_result.audio_samples_produced,
      .head_x = head_x,
      .head_y = head_y,
  };
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int snake_observations_equal(const snake_observation *left,
                                    const snake_observation *right) {
  return left->screen_hash == right->screen_hash &&
         left->frame_hash == right->frame_hash &&
         left->pcm_hash == right->pcm_hash &&
         left->guest_cycle == right->guest_cycle &&
         left->frame_count == right->frame_count &&
         left->audio_samples == right->audio_samples &&
         left->head_x == right->head_x && left->head_y == right->head_y;
}

enum {
  TRAIL_PLAYER_ROW = 14,
  TRAIL_PLAYER_START = 20,
  TRAIL_PLAYER_GOAL = 22,
  TRAIL_GAME_MAX_PRG_BYTES = 8192
};

static const uint8_t trail_title_codes[] = {
    20U, 18U, 1U, 9U, 12U, 32U, 17U, 21U, 5U, 19U, 20U};
static const uint8_t trail_start_codes[] = {
    6U, 9U, 18U, 5U, 32U, 20U, 15U, 32U, 19U, 20U, 1U, 18U, 20U};
static const uint8_t trail_play_hint_codes[] = {
    18U, 9U, 7U, 8U, 20U, 32U, 20U, 15U, 32U, 18U,
    5U, 1U, 3U, 8U, 32U, 19U, 20U, 1U, 18U};
static const uint8_t trail_win_codes[] = {
    25U, 15U, 21U, 32U, 23U, 9U, 14U};
static const uint8_t trail_run_codes[] = {18U, 21U, 14U};

typedef struct trail_observation {
  uint64_t screen_hash;
  uint64_t frame_hash;
  uint64_t guest_cycle;
  uint8_t player_column;
  uint8_t goal_code;
  uint8_t win_visible;
} trail_observation;

static int screen_contains_codes(const uint8_t screen[1000],
                                 const uint8_t *codes, size_t code_count) {
  size_t cell;
  for (cell = 0U; cell + code_count <= 1000U; ++cell) {
    if (memcmp(screen + cell, codes, code_count) == 0) {
      return 1;
    }
  }
  return 0;
}

static int trail_title_visible(const uint8_t screen[1000]) {
  return screen_line_contains(screen, 4U, trail_title_codes,
                              sizeof(trail_title_codes)) &&
         screen_line_contains(screen, 8U, trail_start_codes,
                              sizeof(trail_start_codes));
}

static int trail_play_visible(const uint8_t screen[1000]) {
  return screen_line_contains(screen, 4U, trail_title_codes,
                              sizeof(trail_title_codes)) &&
         screen_line_contains(screen, 8U, trail_play_hint_codes,
                              sizeof(trail_play_hint_codes));
}

static int trail_find_player(const uint8_t screen[1000], uint8_t *out_column) {
  const size_t row_start = (size_t)TRAIL_PLAYER_ROW * 40U;
  unsigned column;
  for (column = TRAIL_PLAYER_START; column <= TRAIL_PLAYER_GOAL; ++column) {
    if (screen[row_start + column] == UINT8_C(0x00)) {
      *out_column = (uint8_t)column;
      return 1;
    }
  }
  return 0;
}

static int verify_trail_title_rendering(const a64_machine *machine) {
  uint8_t palette[16][3];
  for (unsigned color_index = 0U; color_index < 16U; ++color_index) {
    a64_palette_rgb(color_index, palette[color_index]);
  }
  uint8_t frame[FRAME_BYTES];
  const uint8_t y_scroll =
      (uint8_t)(machine->vic.registers[0x11U] & UINT8_C(0x07));
  size_t index;
  if (a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                   FRAME_STRIDE) != A64_OK) {
    return 0;
  }
  for (index = 0U; index < sizeof(trail_title_codes); ++index) {
    const uint32_t x = A64_DISPLAY_X + 14U * 8U + (uint32_t)index * 8U;
    const uint32_t y = a64_text_row_frame_y(4U, y_scroll);
    const size_t cell = 4U * 40U + 14U + index;
    const uint8_t color =
        (uint8_t)(machine->bus.color_ram[cell] & UINT8_C(0x0F));
    const uint8_t background = machine->vic.background_color;
    unsigned foreground_pixels = 0U;
    unsigned glyph_y;
    if (trail_title_codes[index] == UINT8_C(0x20)) {
      continue;
    }
    for (glyph_y = 0U; glyph_y < 8U; ++glyph_y) {
      unsigned glyph_x;
      for (glyph_x = 0U; glyph_x < 8U; ++glyph_x) {
        const size_t offset =
            ((size_t)(y + glyph_y) * (size_t)A64_FRAME_WIDTH + x + glyph_x) *
            3U;
        if (offset + 2U >= sizeof(frame)) {
          (void)fprintf(stderr,
                        "FAIL: Trail Quest glyph pixel offset exceeds frame\n");
          return 0;
        }
        if (memcmp(frame + offset, palette[color], 3U) == 0) {
          ++foreground_pixels;
        } else if (memcmp(frame + offset, palette[background], 3U) != 0) {
          (void)fprintf(stderr,
                        "FAIL: Trail Quest title has an unexpected pixel color\n");
          return 0;
        }
      }
    }
    if (foreground_pixels < 4U) {
      (void)fprintf(stderr,
                    "FAIL: Trail Quest title glyph %zu has too few visible pixels\n",
                    index);
      return 0;
    }
  }
  return 1;
}

static int start_trail_quest(a64_machine *machine, const uint8_t *prg,
                             size_t prg_size, uint64_t partition_cycles,
                             uint64_t *out_title_cycle) {
  static const uint8_t run_keys[3][2] = {
      {2U, UINT8_C(0x02)}, /* R */
      {3U, UINT8_C(0x40)}, /* U */
      {4U, UINT8_C(0x80)}, /* N */
  };
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  uint64_t next_cycle = a64_machine_guest_cycles(machine) + 1U;
  uint8_t screen[1000];
  size_t key_index;
  unsigned frame;
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  if (!require_condition(a64_machine_load_prg(machine, prg, prg_size,
                                               &diagnostic) == A64_OK &&
                             diagnostic.issue == A64_MEDIA_ISSUE_NONE,
                         "Trail Quest PRG stages through the public loader")) {
    return 0;
  }
  for (key_index = 0U; key_index < 3U; ++key_index) {
    a64_input_state pressed = {0};
    pressed.keyboard_rows[run_keys[key_index][0]] = run_keys[key_index][1];
    if (!schedule_key_tap(machine, &next_cycle, &pressed)) {
      return require_condition(
          0, "BASIC RUN letters schedule through the public matrix API");
    }
  }
  if (!advance_to_cycle(machine, next_cycle, partition_cycles) ||
      !copy_machine_screen(machine, screen) ||
      !require_condition(screen_contains_codes(
                             screen, trail_run_codes,
                             sizeof(trail_run_codes)),
                         "real BASIC prompt visibly receives RUN")) {
    return 0;
  }
  {
    a64_input_state enter = {0};
    enter.keyboard_rows[0] = UINT8_C(0x02); /* RETURN */
    next_cycle = a64_machine_guest_cycles(machine) + 1U;
    if (!schedule_key_tap(machine, &next_cycle, &enter) ||
        !advance_to_cycle(machine, next_cycle, partition_cycles)) {
      return require_condition(0, "BASIC RUN RETURN press and release schedule");
    }
  }
  for (frame = 0U; frame < 20U; ++frame) {
    const uint64_t current = a64_machine_guest_cycles(machine);
    const uint64_t target =
        (current / frame_cycles + 1U) * frame_cycles;
    if (!advance_to_cycle(machine, target, partition_cycles) ||
        !copy_machine_screen(machine, screen)) {
      return 0;
    }
    if (trail_title_visible(screen)) {
      const uint64_t refreshed_cycle =
          a64_machine_guest_cycles(machine) + frame_cycles;
      if (!advance_to_cycle(machine, refreshed_cycle, partition_cycles) ||
          !copy_machine_screen(machine, screen) ||
          !require_condition(trail_title_visible(screen),
                             "Trail Quest title persists through a full frame")) {
        return 0;
      }
      *out_title_cycle = a64_machine_guest_cycles(machine);
      return require_condition(
          verify_trail_title_rendering(machine),
          "BASIC RUN renders the Trail Quest title with pinned glyph pixels");
    }
  }
  report_cpu_stop(machine, "Trail Quest title did not appear after BASIC RUN");
  return require_condition(0,
                           "real BASIC RUN reaches Trail Quest within 20 PAL frames");
}

static int wait_for_trail_playfield(a64_machine *machine,
                                    uint64_t partition_cycles,
                                    uint64_t *out_game_cycle) {
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  unsigned frame;
  uint8_t screen[1000];
  for (frame = 0U; frame < 12U; ++frame) {
    const uint64_t current = a64_machine_guest_cycles(machine);
    const uint64_t target =
        (current / frame_cycles + 1U) * frame_cycles;
    if (!advance_to_cycle(machine, target, partition_cycles) ||
        !copy_machine_screen(machine, screen)) {
      return 0;
    }
    if (trail_play_visible(screen)) {
      *out_game_cycle = a64_machine_guest_cycles(machine);
      return 1;
    }
  }
  return require_condition(
      0, "scheduled fire reaches the visible Trail Quest playfield");
}

static int capture_trail_observation(a64_machine *machine,
                                     trail_observation *out_observation) {
  uint8_t screen[1000];
  uint8_t frame[FRAME_BYTES];
  uint8_t player_column;
  if (!copy_machine_screen(machine, screen) ||
      !trail_find_player(screen, &player_column) ||
      a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                   FRAME_STRIDE) != A64_OK) {
    return require_condition(0,
                            "Trail Quest exposes a copied screen and frame");
  }
  out_observation->screen_hash =
      open_firmware_hash(UINT64_C(1469598103934665603), screen,
                         sizeof(screen));
  out_observation->frame_hash =
      open_firmware_hash(UINT64_C(1469598103934665603), frame, sizeof(frame));
  out_observation->guest_cycle = a64_machine_guest_cycles(machine);
  out_observation->player_column = player_column;
  out_observation->goal_code =
      screen[(size_t)TRAIL_PLAYER_ROW * 40U + TRAIL_PLAYER_GOAL];
  out_observation->win_visible =
      (uint8_t)screen_line_contains(screen, 6U, trail_win_codes,
                                    sizeof(trail_win_codes));
  return 1;
}

static int trail_observations_equal(const trail_observation *left,
                                    const trail_observation *right) {
  return left->screen_hash == right->screen_hash &&
         left->frame_hash == right->frame_hash &&
         left->guest_cycle == right->guest_cycle &&
         left->player_column == right->player_column &&
         left->goal_code == right->goal_code &&
         left->win_visible == right->win_visible;
}

static int run_trail_variant(const char *directory,
                             const char *trail_prg_path, int directed,
                             uint64_t partition_cycles,
                             trail_observation *out_first_move,
                             trail_observation *out_goal) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t trail_prg[TRAIL_GAME_MAX_PRG_BYTES];
  size_t trail_prg_size = 0U;
  a64_firmware_set firmware;
  a64_firmware_diagnostic firmware_diagnostic;
  a64_machine *machine = NULL;
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  uint64_t title_cycle = 0U;
  uint64_t game_cycle = 0U;
  uint64_t press_cycle;
  uint64_t release_cycle;
  a64_input_state fire = {0};
  a64_input_state right = {0};
  a64_input_state released = {0};
  int ok = 0;

  if (!read_exact_file(directory, "basic_generic.rom", basic, sizeof(basic)) ||
      !read_exact_file(directory, "kernal_generic.rom", kernal,
                       sizeof(kernal)) ||
      !read_exact_file(directory, "chargen_openroms.rom", character,
                       sizeof(character)) ||
      !read_bounded_path(trail_prg_path, trail_prg, sizeof(trail_prg),
                         &trail_prg_size)) {
    return 0;
  }
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &firmware, &firmware_diagnostic) ==
                             A64_OK &&
                             firmware_diagnostic.issue ==
                                 A64_FIRMWARE_ISSUE_NONE,
                         "pinned Open ROMs cold-boot before Trail Quest")) {
    goto done;
  }
  if (!start_trail_quest(machine, trail_prg, trail_prg_size, partition_cycles,
                         &title_cycle)) {
    goto done;
  }
  press_cycle = title_cycle + 1U;
  release_cycle = press_cycle + frame_cycles * 2U;
  fire.joystick_port2 = UINT8_C(0x10);
  if (a64_machine_schedule_input(machine, press_cycle, &fire) != A64_OK ||
      a64_machine_schedule_input(machine, release_cycle, &released) !=
          A64_OK ||
      !advance_to_cycle(machine, press_cycle + 1U, partition_cycles) ||
      !require_condition(machine->current_input.joystick_port2 ==
                                 UINT8_C(0x10) &&
                             (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                              UINT8_C(0x10)) == 0U,
                         "port 2 fire reaches CIA1 PRA active low")) {
    goto done;
  }
  if (!advance_to_cycle(machine, release_cycle + 1U, partition_cycles) ||
      !require_condition(machine->current_input.joystick_port2 == 0U &&
                             (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                              UINT8_C(0x10)) != 0U,
                         "port 2 fire release returns CIA1 PRA high")) {
    goto done;
  }
  if (!wait_for_trail_playfield(machine, partition_cycles, &game_cycle)) {
    goto done;
  }
  if (directed != 0) {
    right.joystick_port2 = UINT8_C(0x08);
    press_cycle = game_cycle + 1U;
    release_cycle = press_cycle + frame_cycles * 2U;
    if (a64_machine_schedule_input(machine, press_cycle, &right) != A64_OK ||
        a64_machine_schedule_input(machine, release_cycle, &released) !=
            A64_OK ||
        !advance_to_cycle(machine, press_cycle + 1U, partition_cycles) ||
        !require_condition(machine->current_input.joystick_port2 ==
                                   UINT8_C(0x08) &&
                               (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                                UINT8_C(0x08)) == 0U,
                           "scheduled port 2 Right reaches CIA1 PRA active low") ||
        !advance_to_cycle(machine, release_cycle + 1U, partition_cycles) ||
        !require_condition(machine->current_input.joystick_port2 == 0U &&
                               (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                                UINT8_C(0x08)) != 0U,
                           "scheduled port 2 Right release returns CIA1 PRA high")) {
      goto done;
    }
  }
  if (!advance_to_cycle(machine, game_cycle + frame_cycles * 3U,
                        partition_cycles) ||
      !capture_trail_observation(machine, out_first_move) ||
      !require_condition(machine->current_input.joystick_port1 == 0U &&
                             machine->current_input.joystick_port2 == 0U &&
                             memcmp(machine->current_input.keyboard_rows,
                                    (uint8_t[8]){0U}, 8U) == 0,
                         "first movement observation follows complete release")) {
    goto done;
  }
  if (directed != 0) {
    right.joystick_port2 = UINT8_C(0x08);
    press_cycle = game_cycle + frame_cycles * 3U + 1U;
    release_cycle = press_cycle + frame_cycles * 2U;
    if (a64_machine_schedule_input(machine, press_cycle, &right) != A64_OK ||
        a64_machine_schedule_input(machine, release_cycle, &released) !=
            A64_OK ||
        !advance_to_cycle(machine, press_cycle + 1U, partition_cycles) ||
        !require_condition(machine->current_input.joystick_port2 ==
                                   UINT8_C(0x08) &&
                               (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                                UINT8_C(0x08)) == 0U,
                           "second port 2 Right press reaches CIA1 PRA") ||
        !advance_to_cycle(machine, release_cycle + 1U, partition_cycles) ||
        !require_condition(machine->current_input.joystick_port2 == 0U &&
                               (a64_bus_read_cpu(machine, UINT16_C(0xDC00)) &
                                UINT8_C(0x08)) != 0U,
                           "second port 2 Right release returns CIA1 PRA high")) {
      goto done;
    }
  }
  if (!advance_to_cycle(machine, game_cycle + frame_cycles * 6U,
                        partition_cycles) ||
      !capture_trail_observation(machine, out_goal) ||
      !require_condition(machine->current_input.joystick_port1 == 0U &&
                             machine->current_input.joystick_port2 == 0U &&
                             memcmp(machine->current_input.keyboard_rows,
                                    (uint8_t[8]){0U}, 8U) == 0,
                         "goal observation follows complete input release")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_trail_quest(const char *directory,
                            const char *trail_prg_path) {
  trail_observation neutral_first;
  trail_observation neutral_goal;
  trail_observation directed_first;
  trail_observation directed_goal;
  trail_observation replay_first;
  trail_observation replay_goal;
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  if (!run_trail_variant(directory, trail_prg_path, 0, frame_cycles,
                         &neutral_first, &neutral_goal) ||
      !run_trail_variant(directory, trail_prg_path, 1, frame_cycles,
                         &directed_first, &directed_goal) ||
      !run_trail_variant(directory, trail_prg_path, 1,
                         frame_cycles / 4U + 1U, &replay_first,
                         &replay_goal)) {
    return 0;
  }
  if (!require_condition(neutral_first.player_column == TRAIL_PLAYER_START &&
                             neutral_first.goal_code == UINT8_C(0x2A) &&
                             neutral_first.win_visible == 0U,
                         "cycle-aligned neutral play leaves player before the star") ||
      !require_condition(directed_first.player_column ==
                                 TRAIL_PLAYER_START + 1U &&
                             directed_first.goal_code == UINT8_C(0x2A) &&
                             directed_first.win_visible == 0U,
                         "one Right move advances the visible player and preserves the goal") ||
      !require_condition(directed_goal.player_column == TRAIL_PLAYER_GOAL &&
                             directed_goal.goal_code == UINT8_C(0x00) &&
                             directed_goal.win_visible != 0U,
                         "second Right move reaches and renders the visible win state") ||
      !require_condition(neutral_goal.player_column == TRAIL_PLAYER_START &&
                             neutral_goal.win_visible == 0U,
                         "neutral replay remains in play without reaching the star") ||
      !require_condition(trail_observations_equal(&directed_first,
                                                   &replay_first) &&
                             trail_observations_equal(&directed_goal,
                                                      &replay_goal),
                         "Trail Quest replay is identical across cycle partitions")) {
    return 0;
  }
  (void)printf("open_firmware_trail: menu_run=real-basic neutral_player=%u directed_player=%u goal=%u partitions=frame,quarter-frame\n",
               neutral_first.player_column, directed_first.player_column,
               directed_goal.player_column);
  return 1;
}

static int test_play(const char *directory, const char *trail_prg_path) {
  snake_observation keyboard;
  snake_observation keyboard_control;
  snake_observation keyboard_replay;
  snake_observation joystick;
  snake_observation joystick_control;
  snake_observation joystick_replay;
  const uint64_t frame_cycles = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  if (!run_snake_variant(directory, SNAKE_CONTROL_KEYBOARD, 1,
                         frame_cycles, &keyboard) ||
      !run_snake_variant(directory, SNAKE_CONTROL_KEYBOARD, 0,
                         frame_cycles, &keyboard_control) ||
      !run_snake_variant(directory, SNAKE_CONTROL_KEYBOARD, 1,
                         frame_cycles / 4U + 1U, &keyboard_replay) ||
      !run_snake_variant(directory, SNAKE_CONTROL_JOYSTICK_PORT_2, 1,
                         frame_cycles / 4U + 1U, &joystick) ||
      !run_snake_variant(directory, SNAKE_CONTROL_JOYSTICK_PORT_2, 0,
                         frame_cycles, &joystick_control) ||
      !run_snake_variant(directory, SNAKE_CONTROL_JOYSTICK_PORT_2, 1,
                         frame_cycles, &joystick_replay)) {
    return 0;
  }
  if (!require_condition(keyboard.head_x == UINT16_C(20) &&
                             keyboard.head_y == UINT16_C(12) &&
                             keyboard_control.head_x == UINT16_C(21) &&
                             keyboard_control.head_y == UINT16_C(13),
                         "W moves Snake up one cell against the aligned neutral path") ||
      !require_condition(joystick.head_x == UINT16_C(20) &&
                             joystick.head_y == UINT16_C(12) &&
                             joystick_control.head_x == UINT16_C(21) &&
                             joystick_control.head_y == UINT16_C(13),
                         "port 2 up moves Snake up one cell against the aligned neutral path") ||
      !require_condition(snake_observations_equal(&keyboard,
                                                   &keyboard_replay),
                         "keyboard Snake reset and partition replay are identical") ||
      !require_condition(snake_observations_equal(&joystick,
                                                   &joystick_replay),
                         "port 2 Snake reset and partition replay are identical")) {
    return 0;
  }
  (void)printf("open_firmware_play: source=snake.prg menu_run=real-basic keyboard_head=(%u,%u) joystick_port2_head=(%u,%u) frames=%" PRIu64 " samples=%zu\n",
               keyboard.head_x, keyboard.head_y, joystick.head_x,
               joystick.head_y, keyboard.frame_count,
               keyboard.audio_samples);
  return test_trail_quest(directory, trail_prg_path);
}

static int frame_pixel_is(const uint8_t *frame, uint32_t x, uint32_t y,
                          uint8_t red, uint8_t green, uint8_t blue) {
  const size_t offset = ((size_t)y * (size_t)A64_FRAME_WIDTH + x) * 3U;
  return frame[offset] == red && frame[offset + 1U] == green &&
         frame[offset + 2U] == blue;
}

static int test_vic_y_scroll(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t frame[FRAME_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  int ok = 0;
  memset(basic, 0, sizeof(basic));
  memset(kernal, UINT8_C(0xEA), sizeof(kernal));
  memset(character, 0, sizeof(character));
  character[8U] = UINT8_C(0x80);
  character[15U] = UINT8_C(0x01);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK &&
                             a64_machine_load_firmware(machine, &firmware) ==
                                 A64_OK,
                         "synthetic VIC scroll image loads")) {
    goto done;
  }
  machine->bus.ram[0x0400U] = UINT8_C(0x01);
  machine->bus.color_ram[0] = UINT8_C(0x01);
  machine->bus.ram[0x0400U + 23U * 40U] = UINT8_C(0x01);
  machine->bus.color_ram[23U * 40U] = UINT8_C(0x01);
  machine->vic.registers[0x11U] = UINT8_C(0x18);
  machine->vic.registers[0x18U] = UINT8_C(0x14);
  machine->vic.background_color = UINT8_C(0x06);
  {
    a64_status advance_status = a64_machine_advance_cycles(
        machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME);
    if (advance_status == A64_OK) {
      advance_status = a64_machine_advance_cycles(
          machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME);
    }
    const a64_status frame_status = a64_machine_copy_frame_rgb24(
        machine, frame, sizeof(frame), FRAME_STRIDE);
    if (!require_condition(advance_status == A64_OK && frame_status == A64_OK,
                          "VIC completes a zero-scroll frame")) {
      (void)fprintf(stderr,
                    "VIC scroll diagnostics: advance=%d frame=%d halted=%u\n",
                    (int)advance_status, (int)frame_status,
                    machine->cpu.halted);
      report_cpu_stop(machine, "zero-scroll rendering frame failed");
      goto done;
    }
  }
  /* YSCROLL 0 puts row 0 on raster 48..55; the window opens on raster 51, so
   * glyph line 7 is window line 4 and glyph line 0 stays behind the border. */
  if (!require_condition(frame_pixel_is(frame, A64_DISPLAY_X + 7U,
                                        A64_DISPLAY_Y + 4U, UINT8_C(0xFF),
                                        UINT8_C(0xFF), UINT8_C(0xFF)) &&
                             frame_pixel_is(frame, A64_DISPLAY_X,
                                            A64_DISPLAY_Y - 3U, 0U, 0U, 0U),
                         "zero-scroll row zero is clipped by the top border")) {
    goto done;
  }
  machine->vic.registers[0x11U] = UINT8_C(0x1B);
  if (!require_condition(
          a64_machine_advance_cycles(machine,
                                     (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                  A64_OK &&
              a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                           FRAME_STRIDE) == A64_OK,
          "VIC completes a three-line-scroll frame")) {
    goto done;
  }
  if (!require_condition(
          frame_pixel_is(frame, A64_DISPLAY_X, A64_DISPLAY_Y, 255U, 255U, 255U) &&
              frame_pixel_is(frame, A64_DISPLAY_X + 7U, A64_DISPLAY_Y + 7U,
                             255U, 255U, 255U),
          "three-line scroll keeps glyph rows zero through seven in order")) {
    goto done;
  }
  {
    uint8_t blue[3];
    a64_palette_rgb(6U, blue);
    if (!require_condition(
            frame_pixel_is(frame, A64_DISPLAY_X + 7U,
                           A64_DISPLAY_Y + 23U * 8U + 7U, 255U, 255U, 255U) &&
                frame_pixel_is(frame, A64_DISPLAY_X, A64_DISPLAY_Y + 24U * 8U,
                               blue[0], blue[1], blue[2]) &&
                frame_pixel_is(frame, A64_DISPLAY_X,
                               A64_DISPLAY_Y + A64_DISPLAY_HEIGHT, 0U, 0U, 0U),
            "scroll keeps all 25 rows and no matrix row repeats below them")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

typedef struct allocation_control {
  size_t calls;
  size_t fail_at;
} allocation_control;

static void *controlled_allocate(void *context, size_t bytes) {
  allocation_control *control = (allocation_control *)context;
  const size_t call = control->calls++;
  if (call == control->fail_at) {
    return NULL;
  }
  return malloc(bytes);
}

static void controlled_deallocate(void *context, void *allocation) {
  (void)context;
  free(allocation);
}

static void fill_synthetic_firmware(uint8_t basic[A64_BASIC_ROM_BYTES],
                                    uint8_t kernal[A64_KERNAL_ROM_BYTES],
                                    uint8_t character[A64_CHARACTER_ROM_BYTES],
                                    a64_firmware_set *firmware) {
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, 0, A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = UINT8_C(0x78);
  kernal[0x1CE3U] = UINT8_C(0xD8);
  kernal[0x1CE4U] = UINT8_C(0xEA);
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware->basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware->kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware->character =
      (a64_firmware_view){character, A64_CHARACTER_ROM_BYTES};
}

static void fill_nonbooting_firmware(
    uint8_t basic[A64_BASIC_ROM_BYTES],
    uint8_t kernal[A64_KERNAL_ROM_BYTES],
    uint8_t character[A64_CHARACTER_ROM_BYTES], a64_firmware_set *firmware,
    uint8_t opcode) {
  memset(basic, 0, A64_BASIC_ROM_BYTES);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memset(character, UINT8_C(0xFF), A64_CHARACTER_ROM_BYTES);
  kernal[0x1CE2U] = opcode;
  if (opcode == UINT8_C(0x4C)) {
    kernal[0x1CE3U] = UINT8_C(0xE2);
    kernal[0x1CE4U] = UINT8_C(0xFC);
  }
  kernal[0x1FFCU] = UINT8_C(0xE2);
  kernal[0x1FFDU] = UINT8_C(0xFC);
  firmware->basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware->kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware->character =
      (a64_firmware_view){character, A64_CHARACTER_ROM_BYTES};
}

static a64_firmware_view *firmware_role_view(a64_firmware_set *firmware,
                                             a64_firmware_role role) {
  switch (role) {
  case A64_FIRMWARE_ROLE_BASIC:
    return &firmware->basic;
  case A64_FIRMWARE_ROLE_KERNAL:
    return &firmware->kernal;
  case A64_FIRMWARE_ROLE_CHARACTER:
    return &firmware->character;
  case A64_FIRMWARE_ROLE_NONE:
  default:
    return NULL;
  }
}

static size_t firmware_role_size(a64_firmware_role role) {
  switch (role) {
  case A64_FIRMWARE_ROLE_BASIC:
    return A64_BASIC_ROM_BYTES;
  case A64_FIRMWARE_ROLE_KERNAL:
    return A64_KERNAL_ROM_BYTES;
  case A64_FIRMWARE_ROLE_CHARACTER:
    return A64_CHARACTER_ROM_BYTES;
  case A64_FIRMWARE_ROLE_NONE:
  default:
    return 0U;
  }
}

static int require_preserved_machine(a64_machine *machine,
                                     a64_machine *original,
                                     const a64_machine *control,
                                     uint64_t expected_cycle) {
  uint8_t frame[FRAME_BYTES];
  uint8_t control_frame[FRAME_BYTES];
  if (!require_condition(machine == original,
                         "refusal preserves the active machine handle") ||
      !require_condition(a64_machine_guest_cycles(machine) == expected_cycle &&
                             a64_machine_guest_cycles(machine) ==
                                 a64_machine_guest_cycles(control),
                         "refusal preserves the active guest-cycle checkpoint") ||
      !require_condition(a64_machine_frame_count(machine) ==
                             a64_machine_frame_count(control),
                         "refusal preserves the active frame checkpoint") ||
      !require_condition(memcmp(&machine->current_input,
                                &control->current_input,
                                sizeof(machine->current_input)) == 0 &&
                             machine->input_event_count ==
                                 control->input_event_count &&
                             machine->next_input_event ==
                                 control->next_input_event &&
                             memcmp(machine->input_events,
                                    control->input_events,
                                    sizeof(machine->input_events)) == 0,
                         "refusal preserves current and queued input")) {
    return 0;
  }
  if (!require_condition(
          a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                       FRAME_STRIDE) == A64_OK &&
              a64_machine_copy_frame_rgb24(control, control_frame,
                                           sizeof(control_frame),
                                           FRAME_STRIDE) == A64_OK,
          "active and control frames remain readable")) {
    return 0;
  }
  return require_condition(memcmp(frame, control_frame, sizeof(frame)) == 0,
                           "refusal preserves the active frame pixels");
}

static int test_boot_refusal(void) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t rejected_basic[A64_BASIC_ROM_BYTES];
  uint8_t rejected_kernal[A64_KERNAL_ROM_BYTES];
  uint8_t rejected_character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set active_firmware;
  a64_firmware_set rejected_firmware;
  allocation_control active_allocations = {0U, SIZE_MAX};
  allocation_control control_allocations = {0U, SIZE_MAX};
  a64_allocator active_allocator = {controlled_allocate,
                                    controlled_deallocate,
                                    &active_allocations};
  a64_allocator control_allocator = {controlled_allocate,
                                     controlled_deallocate,
                                     &control_allocations};
  a64_machine *machine = NULL;
  a64_machine *control = NULL;
  a64_machine *original = NULL;
  a64_input_state pressed = {0};
  a64_input_state released = {0};
  a64_firmware_diagnostic diagnostic;
  size_t allocation_failure;
  unsigned role_index;
  int ok = 0;
  fill_synthetic_firmware(basic, kernal, character, &active_firmware);
  if (!require_condition(a64_machine_create(&active_allocator, &machine) ==
                             A64_OK &&
                             a64_machine_load_firmware(machine,
                                                       &active_firmware) ==
                                 A64_OK,
                         "active synthetic session loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_create(&control_allocator, &control) ==
                             A64_OK &&
                             a64_machine_load_firmware(control,
                                                       &active_firmware) ==
                                 A64_OK,
                         "paired control session loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 5U) == A64_OK &&
                             a64_machine_advance_cycles(control, 5U) ==
                                 A64_OK,
                         "paired sessions reach a common cycle checkpoint")) {
    goto done;
  }
  pressed.keyboard_rows[1] = UINT8_C(0x02);
  if (!require_condition(a64_machine_schedule_input(machine, 8U, &pressed) ==
                             A64_OK &&
                             a64_machine_schedule_input(machine, 10U,
                                                        &released) == A64_OK &&
                             a64_machine_schedule_input(control, 8U,
                                                        &pressed) == A64_OK &&
                             a64_machine_schedule_input(control, 10U,
                                                        &released) == A64_OK,
                         "paired sessions retain matching queued input")) {
    goto done;
  }
  original = machine;
  fill_nonbooting_firmware(rejected_basic, rejected_kernal,
                           rejected_character, &rejected_firmware,
                           UINT8_C(0x4C));
  for (role_index = (unsigned)A64_FIRMWARE_ROLE_BASIC;
       role_index <= (unsigned)A64_FIRMWARE_ROLE_CHARACTER; ++role_index) {
    const a64_firmware_role role = (a64_firmware_role)role_index;
    a64_firmware_set invalid = rejected_firmware;
    a64_firmware_view *view = firmware_role_view(&invalid, role);
    view->data = NULL;
    if (!require_condition(a64_machine_boot_firmware(
                               &machine, &invalid, &diagnostic) ==
                               A64_INVALID_ARGUMENT &&
                               diagnostic.role == role &&
                               diagnostic.issue == A64_FIRMWARE_ISSUE_MISSING,
                           "each missing firmware role is identified")) {
      goto done;
    }
    if (!require_preserved_machine(machine, original, control, 5U)) {
      goto done;
    }
    invalid = rejected_firmware;
    view = firmware_role_view(&invalid, role);
    view->size_bytes = firmware_role_size(role) - 1U;
    if (!require_condition(a64_machine_boot_firmware(
                               &machine, &invalid, &diagnostic) ==
                               A64_INVALID_ARGUMENT &&
                               diagnostic.role == role &&
                               diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_SIZE,
                           "each wrong firmware size is identified")) {
      goto done;
    }
    if (!require_preserved_machine(machine, original, control, 5U)) {
      goto done;
    }
  }
  {
    static const a64_firmware_role allocation_roles[4] = {
        A64_FIRMWARE_ROLE_NONE, A64_FIRMWARE_ROLE_BASIC,
        A64_FIRMWARE_ROLE_KERNAL, A64_FIRMWARE_ROLE_CHARACTER};
    for (allocation_failure = 0U; allocation_failure < 4U;
         ++allocation_failure) {
      active_allocations.calls = 0U;
      active_allocations.fail_at = allocation_failure;
      if (!require_condition(a64_machine_boot_firmware(
                                 &machine, &rejected_firmware, &diagnostic) ==
                                 A64_RESOURCE_EXHAUSTED &&
                                 diagnostic.role ==
                                     allocation_roles[allocation_failure] &&
                                 diagnostic.issue ==
                                     A64_FIRMWARE_ISSUE_ALLOCATION,
                             "candidate and each ROM allocation failure are identified")) {
        active_allocations.fail_at = SIZE_MAX;
        goto done;
      }
      active_allocations.fail_at = SIZE_MAX;
      if (!require_preserved_machine(machine, original, control, 5U)) {
        goto done;
      }
    }
  }
  fill_nonbooting_firmware(rejected_basic, rejected_kernal,
                           rejected_character, &rejected_firmware,
                           UINT8_C(0x02));
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &rejected_firmware, &diagnostic) ==
                             A64_NOT_LOADED &&
                             diagnostic.role == A64_FIRMWARE_ROLE_NONE &&
                             diagnostic.issue == A64_FIRMWARE_ISSUE_HALTED,
                         "halted candidate reports an incompatible boot")) {
    goto done;
  }
  if (!require_preserved_machine(machine, original, control, 5U)) {
    goto done;
  }
  fill_nonbooting_firmware(rejected_basic, rejected_kernal,
                           rejected_character, &rejected_firmware,
                           UINT8_C(0x4C));
  if (!require_condition(rejected_kernal[0x1FFCU] == UINT8_C(0xE2) &&
                             rejected_kernal[0x1FFDU] == UINT8_C(0xFC),
                         "timeout candidate has a valid reset vector")) {
    goto done;
  }
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &rejected_firmware, &diagnostic) ==
                             A64_NOT_LOADED &&
                             diagnostic.role == A64_FIRMWARE_ROLE_NONE &&
                             diagnostic.issue ==
                                 A64_FIRMWARE_ISSUE_READY_TIMEOUT,
                         "vector-valid candidate times out at the READY frame limit")) {
    goto done;
  }
  if (!require_preserved_machine(machine, original, control, 5U)) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 20U) == A64_OK &&
                             a64_machine_advance_cycles(control, 20U) ==
                                 A64_OK &&
                             require_preserved_machine(machine, original,
                                                       control, 25U),
                         "failed replacement preserves deterministic input continuation")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_advance_cycles(
              machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) == A64_OK &&
              a64_machine_advance_cycles(
                  control, (uint64_t)A64_PAL_CYCLES_PER_FRAME) == A64_OK &&
              require_preserved_machine(
                  machine, original, control,
                  25U + (uint64_t)A64_PAL_CYCLES_PER_FRAME),
          "failed replacement preserves future frame continuation")) {
    goto done;
  }
  ok = 1;
done:
  active_allocations.fail_at = SIZE_MAX;
  a64_machine_destroy(&machine);
  a64_machine_destroy(&control);
  return ok;
}

static int type_run_and_verify_sys(a64_machine *machine,
                                   const uint8_t character[A64_CHARACTER_ROM_BYTES]) {
  static const uint8_t prg[] = {
      UINT8_C(0x01), UINT8_C(0x08), UINT8_C(0x0B), UINT8_C(0x08),
      UINT8_C(0x0A), UINT8_C(0x00), UINT8_C(0x9E), UINT8_C(0x32),
      UINT8_C(0x30), UINT8_C(0x36), UINT8_C(0x31), UINT8_C(0x00),
      UINT8_C(0x00), UINT8_C(0x00), UINT8_C(0xA9), UINT8_C(0x18),
      UINT8_C(0x8D), UINT8_C(0x00), UINT8_C(0x04), UINT8_C(0xA9),
      UINT8_C(0x01), UINT8_C(0x8D), UINT8_C(0x00), UINT8_C(0xD8),
      UINT8_C(0x60)};
  static const uint8_t run_keys[4][2] = {
      {2U, UINT8_C(0x02)}, /* R */
      {3U, UINT8_C(0x40)}, /* U */
      {4U, UINT8_C(0x80)}, /* N */
      {0U, UINT8_C(0x02)}, /* RETURN */
  };
  static const uint8_t white[3] = {UINT8_C(0xFF), UINT8_C(0xFF), UINT8_C(0xFF)};
  const uint64_t scan_interval = (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  const uint64_t partition_cycles = scan_interval / 4U;
  const uint8_t y_scroll =
      (uint8_t)(machine->vic.registers[0x11U] & UINT8_C(0x07));
  uint64_t next_cycle = a64_machine_guest_cycles(machine) + 1U;
  uint64_t release_cycle;
  uint64_t deadline;
  uint16_t marker_row;
  uint16_t marker_column;
  uint8_t screen[1000];
  a64_media_diagnostic diagnostic = {A64_MEDIA_ISSUE_NONE};
  const a64_status load_status =
      a64_machine_load_prg(machine, prg, sizeof(prg), &diagnostic);
  size_t index;
  int found_marker_pixel = 0;
  if (load_status != A64_OK || diagnostic.issue != A64_MEDIA_ISSUE_NONE) {
    (void)fprintf(stderr,
                  "PRG load diagnostics: status=%d issue=%d guest_cycle=%" PRIu64
                  " pointers=%02X%02X/%02X%02X/%02X%02X/%02X%02X memsiz=%02X%02X\n",
                  (int)load_status, (int)diagnostic.issue,
                  a64_machine_guest_cycles(machine), machine->bus.ram[0x002C],
                  machine->bus.ram[0x002B], machine->bus.ram[0x002E],
                  machine->bus.ram[0x002D], machine->bus.ram[0x0030],
                  machine->bus.ram[0x002F], machine->bus.ram[0x0032],
                  machine->bus.ram[0x0031], machine->bus.ram[0x0038],
                  machine->bus.ram[0x0037]);
  }
  if (!require_condition(load_status == A64_OK &&
                             diagnostic.issue == A64_MEDIA_ISSUE_NONE &&
                             machine->bus.ram[UINT16_C(0x002B)] == UINT8_C(0x01) &&
                             machine->bus.ram[UINT16_C(0x002C)] == UINT8_C(0x08) &&
                             machine->bus.ram[UINT16_C(0x002D)] == UINT8_C(0x18) &&
                             machine->bus.ram[UINT16_C(0x002E)] == UINT8_C(0x08) &&
                             machine->bus.ram[UINT16_C(0x002F)] == UINT8_C(0x18) &&
                             machine->bus.ram[UINT16_C(0x0031)] == UINT8_C(0x18) &&
                             machine->bus.ram[UINT16_C(0x0037)] == UINT8_C(0x00) &&
                             machine->bus.ram[UINT16_C(0x0038)] == UINT8_C(0xD0),
                         "pinned READY session stages the linked $0801 SYS PRG")) {
    return 0;
  }
  for (index = 0U; index < 3U; ++index) {
    a64_input_state pressed = {0};
    pressed.keyboard_rows[run_keys[index][0]] = run_keys[index][1];
    if (!schedule_key_tap(machine, &next_cycle, &pressed)) {
      return require_condition(0, "RUN key taps schedule through the public matrix API");
    }
  }
  if (!advance_to_cycle(machine, next_cycle, partition_cycles)) {
    return 0;
  }
  if (!find_ready_screen(machine, &marker_row, &marker_column, screen)) {
    return require_condition(0, "BASIC READY prompt remains visible before RUN return");
  }
  {
    int run_text_visible = 0;
    for (index = 0U; index + 3U <= 1000U; ++index) {
      if (screen[index] == UINT8_C(18) && screen[index + 1U] == UINT8_C(21) &&
          screen[index + 2U] == UINT8_C(14)) {
        run_text_visible = 1;
        break;
      }
    }
    if (!require_condition(run_text_visible,
                           "keyboard matrix displays the typed RUN command")) {
      dump_nonempty_screen_rows(screen);
      return 0;
    }
  }
  machine->trace_count = 0U;
  {
    a64_input_state enter = {0};
    enter.keyboard_rows[run_keys[3][0]] = run_keys[3][1];
    next_cycle = a64_machine_guest_cycles(machine) + 1U;
    if (!schedule_key_tap(machine, &next_cycle, &enter)) {
      return require_condition(0, "RUN RETURN tap schedules through the public matrix API");
    }
  }
  release_cycle = next_cycle - scan_interval;
  deadline = release_cycle + scan_interval * 20U;
  if (!advance_to_cycle(machine, deadline, partition_cycles)) {
    return 0;
  }
  if (machine->cpu.halted != 0U ||
      machine->bus.ram[UINT16_C(0x0400)] != UINT8_C(0x18) ||
      machine->bus.color_ram[0] != UINT8_C(0x01)) {
    (void)fprintf(stderr,
                  "RUN diagnostics: halted=%u pc=$%04X cycle=%" PRIu64
                  " screen=$%02X color=%u trace_count=%zu"
                  " entry=%02X%02X%02X%02X%02X%02X\n",
                  machine->cpu.halted, machine->cpu.pc,
                  a64_machine_guest_cycles(machine),
                  machine->bus.ram[UINT16_C(0x0400)],
                  machine->bus.color_ram[0],
                  a64_machine_test_trace_count(machine), machine->bus.ram[0x080D],
                  machine->bus.ram[0x080E], machine->bus.ram[0x080F],
                  machine->bus.ram[0x0810], machine->bus.ram[0x0811],
                  machine->bus.ram[0x0812]);
    dump_nonempty_screen_rows(machine->bus.ram + UINT16_C(0x0400));
    for (index = 0U; index < a64_machine_test_trace_count(machine); ++index) {
      a64_trace_event event;
      if (a64_machine_test_trace_get(machine, index, &event) &&
          event.owner == A64_BUS_OWNER_CPU &&
          ((event.address >= UINT16_C(0x0801) &&
            event.address <= UINT16_C(0x0818)) ||
           event.address == UINT16_C(0x0400) ||
           event.address == UINT16_C(0xD800) || index < 3U ||
           index + 3U >= a64_machine_test_trace_count(machine))) {
        (void)fprintf(stderr,
                      "RUN TRACE: cycle=%" PRIu64 " address=$%04X"
                      " value=$%02X phase=%u\n",
                      event.guest_cycle, event.address, event.value,
                      event.requested_phase);
      }
    }
  }
  if (!require_condition(machine->cpu.halted == 0U &&
                             machine->bus.ram[UINT16_C(0x0400)] == UINT8_C(0x18) &&
                             machine->bus.color_ram[0] == UINT8_C(0x01),
                         "typed RUN enters SYS code and writes the visible marker")) {
    return 0;
  }
  /* Observe the marker after a complete raster pass with the new screen data. */
  if (!advance_to_cycle(machine,
                        (a64_machine_frame_count(machine) + 2U) * scan_interval,
                        partition_cycles) ||
      !require_condition(find_ready_screen(machine, &marker_row, &marker_column,
                                           screen),
                         "BASIC remains active after returning from SYS")) {
    return 0;
  }
  for (index = 0U; index < 8U; ++index) {
    const uint8_t bits = character[(size_t)UINT8_C(0x18) * 8U + index];
    unsigned bit;
    for (bit = 0U; bit < 8U; ++bit) {
      const size_t pixel =
          (((size_t)a64_text_row_frame_y(0U, y_scroll) + index) *
               (size_t)A64_FRAME_WIDTH +
           (size_t)A64_DISPLAY_X + bit) * 3U;
      if ((bits & (uint8_t)(UINT8_C(0x80) >> bit)) != 0U &&
          memcmp(machine->vic.frame + pixel, white, sizeof(white)) == 0) {
        found_marker_pixel = 1;
      }
    }
  }
  if (!require_condition(found_marker_pixel != 0,
                         "SYS marker glyph is present in the rendered frame")) {
    return 0;
  }
  (void)printf("open_firmware_run: typed RUN reached SYS marker at $080D cycle=%" PRIu64 "\n",
               a64_machine_guest_cycles(machine));
  return 1;
}

static int test_ready(const char *directory) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  ready_checkpoint first;
  ready_checkpoint second;
  uint8_t blank_character[A64_CHARACTER_ROM_BYTES] = {0};
  a64_machine *before_refusal;
  uint64_t before_refusal_cycle;
  uint8_t after_refusal_frame[FRAME_BYTES];
  uint8_t copied_screen[1000];
  uint16_t copied_ready_row = 0U;
  uint16_t copied_ready_column = 0U;
  a64_firmware_diagnostic diagnostic;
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
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &firmware, &diagnostic) == A64_OK &&
                             diagnostic.issue == A64_FIRMWARE_ISSUE_NONE,
                         "pinned role images qualify and boot through public API")) {
    goto done;
  }
  if (!require_condition(
          find_ready_screen(machine, &first.row, &first.column,
                            first.screen) &&
              verify_ready_glyphs(machine, character, &first) &&
              a64_machine_copy_frame_rgb24(machine, first.frame,
                                           sizeof(first.frame),
                                           FRAME_STRIDE) == A64_OK,
          "first qualified cold boot renders BASIC READY")) {
    goto done;
  }
  first.guest_cycle = a64_machine_guest_cycles(machine);
  memset(basic, 0, sizeof(basic));
  memset(kernal, 0, sizeof(kernal));
  memset(character, 0, sizeof(character));
  if (!require_condition(a64_machine_advance_cycles(machine, 100U) == A64_OK &&
                             machine->cpu.halted == 0U &&
                             memcmp(machine->bus.basic_rom, basic,
                                    sizeof(basic)) != 0 &&
                             memcmp(machine->bus.kernal_rom, kernal,
                                    sizeof(kernal)) != 0 &&
                             memcmp(machine->bus.character_rom, character,
                                    sizeof(character)) != 0 &&
                             find_ready_screen(machine, &copied_ready_row,
                                               &copied_ready_column,
                                               copied_screen) &&
                             copied_ready_row == first.row &&
                             copied_ready_column == first.column &&
                             memcmp(copied_screen, first.screen,
                                    sizeof(copied_screen)) == 0,
                         "qualified boot owns copies of borrowed firmware spans")) {
    goto done;
  }
  if (!read_exact_file(directory, "basic_generic.rom", basic,
                       sizeof(basic)) ||
      !read_exact_file(directory, "kernal_generic.rom", kernal,
                       sizeof(kernal)) ||
      !read_exact_file(directory, "chargen_openroms.rom", character,
                       sizeof(character))) {
    goto done;
  }
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &firmware, &diagnostic) == A64_OK &&
                             diagnostic.issue == A64_FIRMWARE_ISSUE_NONE,
                         "second candidate replaces the working machine after READY")) {
    goto done;
  }
  if (!require_condition(
          find_ready_screen(machine, &second.row, &second.column,
                            second.screen) &&
              verify_ready_glyphs(machine, character, &second) &&
              a64_machine_copy_frame_rgb24(machine, second.frame,
                                           sizeof(second.frame),
                                           FRAME_STRIDE) == A64_OK,
          "second qualified cold boot renders BASIC READY")) {
    goto done;
  }
  second.guest_cycle = a64_machine_guest_cycles(machine);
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
  before_refusal = machine;
  before_refusal_cycle = a64_machine_guest_cycles(machine);
  firmware.character = (a64_firmware_view){blank_character,
                                             sizeof(blank_character)};
  if (!require_condition(a64_machine_boot_firmware(
                             &machine, &firmware, &diagnostic) ==
                             A64_NOT_LOADED &&
                             diagnostic.role == A64_FIRMWARE_ROLE_CHARACTER &&
                             diagnostic.issue ==
                                 A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE &&
                             machine == before_refusal &&
                             a64_machine_guest_cycles(machine) ==
                                 before_refusal_cycle &&
                             a64_machine_copy_frame_rgb24(
                                 machine, after_refusal_frame,
                                 sizeof(after_refusal_frame), FRAME_STRIDE) ==
                                 A64_OK &&
                             memcmp(after_refusal_frame, second.frame,
                                    sizeof(after_refusal_frame)) == 0,
                         "blank character image cannot replace visible READY session")) {
    goto done;
  }
  if (!type_run_and_verify_sys(machine, character)) {
    goto done;
  }
  (void)printf("open_firmware_ready: guest_cycle=%" PRIu64
               " frame=%" PRIu64 " READY=(%u,%u) cold_boots=2\n",
               second.guest_cycle,
               second.guest_cycle / (uint64_t)A64_PAL_CYCLES_PER_FRAME,
               first.row, first.column);
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_cartridge_16k(const char *directory, const char *crt_path) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t cartridge[CARTRIDGE_16K_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  a64_firmware_diagnostic diagnostic;
  uint16_t row = 0U;
  uint16_t column = 0U;
  uint8_t screen[1000];
  unsigned frame;
  int found = 0;
  int ok = 0;
  if (!read_exact_file(directory, "basic_generic.rom", basic,
                       sizeof(basic)) ||
      !read_exact_file(directory, "kernal_generic.rom", kernal,
                       sizeof(kernal)) ||
      !read_exact_file(directory, "chargen_openroms.rom", character,
                       sizeof(character)) ||
      !read_exact_path(crt_path, cartridge, sizeof(cartridge))) {
    return 0;
  }
  if (!require_condition(cartridge_16k_header_ok(cartridge),
                         "the authored 16 KiB CRT has the normal header and "
                         "both CHIP packets")) {
    return 0;
  }
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  const a64_cartridge_image image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K,
      (a64_rom_view){cartridge + 64U + CARTRIDGE_CHIP_HEADER_BYTES,
                     A64_ROML_ROM_BYTES},
      (a64_rom_view){cartridge + 64U + CARTRIDGE_CHIP_HEADER_BYTES +
                         A64_ROML_ROM_BYTES + CARTRIDGE_CHIP_HEADER_BYTES,
                     A64_ROMH_ROM_BYTES},
      NULL, 0U);
  if (!require_condition(
          a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                           &diagnostic) == A64_OK &&
              diagnostic.issue == A64_FIRMWARE_ISSUE_NONE,
          "the authored 16 KiB fixture boots through the open-roms KERNAL")) {
    goto done;
  }
  for (frame = 0U; frame < 300U; ++frame) {
    if (find_cartridge_16k_screen(machine, &row, &column, screen)) {
      found = 1;
      break;
    }
    if (a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) !=
        A64_OK) {
      break;
    }
  }
  if (!require_condition(found != 0,
                         "the authored 16 KiB fixture did not print 16K OK "
                         "on its first screen")) {
    goto done;
  }
  (void)printf("open_firmware_cartridge_16k: screen=(%u,%u) frames=%u\n",
               (unsigned)row, (unsigned)column, frame);
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int test_cartridge_16k_single(const char *directory,
                                     const char *crt_path) {
  uint8_t basic[A64_BASIC_ROM_BYTES];
  uint8_t kernal[A64_KERNAL_ROM_BYTES];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t cartridge[CARTRIDGE_16K_SINGLE_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  a64_firmware_diagnostic diagnostic;
  uint16_t row = 0U;
  uint16_t column = 0U;
  uint8_t screen[1000];
  unsigned frame;
  int found = 0;
  int ok = 0;
  if (!read_exact_file(directory, "basic_generic.rom", basic,
                       sizeof(basic)) ||
      !read_exact_file(directory, "kernal_generic.rom", kernal,
                       sizeof(kernal)) ||
      !read_exact_file(directory, "chargen_openroms.rom", character,
                       sizeof(character)) ||
      !read_exact_path(crt_path, cartridge, sizeof(cartridge))) {
    return 0;
  }
  if (!require_condition(
          cartridge_16k_single_header_ok(cartridge),
          "the authored single-CHIP 16 KiB CRT has the normal header and one "
          "16400-byte CHIP packet")) {
    return 0;
  }
  firmware.basic = (a64_firmware_view){basic, sizeof(basic)};
  firmware.kernal = (a64_firmware_view){kernal, sizeof(kernal)};
  firmware.character = (a64_firmware_view){character, sizeof(character)};
  const a64_cartridge_image image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K,
      (a64_rom_view){cartridge + 64U + CARTRIDGE_CHIP_HEADER_BYTES,
                     A64_ROML_ROM_BYTES},
      (a64_rom_view){cartridge + 64U + CARTRIDGE_CHIP_HEADER_BYTES +
                         A64_ROML_ROM_BYTES,
                     A64_ROMH_ROM_BYTES},
      NULL, 0U);
  if (!require_condition(
          a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                           &diagnostic) == A64_OK &&
              diagnostic.issue == A64_FIRMWARE_ISSUE_NONE,
          "the authored single-CHIP 16 KiB fixture boots through the open-roms "
          "KERNAL")) {
    goto done;
  }
  for (frame = 0U; frame < 300U; ++frame) {
    if (find_cartridge_16k_screen(machine, &row, &column, screen)) {
      found = 1;
      break;
    }
    if (a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) !=
        A64_OK) {
      break;
    }
  }
  if (!require_condition(found != 0,
                         "the authored single-CHIP 16 KiB fixture did not "
                         "print 16K OK on its first screen")) {
    goto done;
  }
  (void)printf(
      "open_firmware_cartridge_16k_single: screen=(%u,%u) frames=%u\n",
      (unsigned)row, (unsigned)column, frame);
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
  if (argc == 2 && strcmp(argv[1], "--tsx") == 0) {
    const int passed = test_tsx();
    if (passed != 0) {
      (void)puts("open_firmware_tsx: stack-pointer transfer witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--jsr") == 0) {
    const int passed = test_jsr();
    if (passed != 0) {
      (void)puts("open_firmware_jsr: stack and cycle witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--jmp-indirect") == 0) {
    const int passed = test_jmp_indirect();
    if (passed != 0) {
      (void)puts("open_firmware_jmpi: indirect jump wrap witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--absx") == 0) {
    const int passed = test_absx();
    if (passed != 0) {
      (void)puts("open_firmware_absx: addressing witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cmpx") == 0) {
    const int passed = test_cmpx();
    if (passed != 0) {
      (void)puts("open_firmware_cmpx: compare flags and addressing witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--rts") == 0) {
    const int passed = test_rts();
    if (passed != 0) {
      (void)puts("open_firmware_rts: return-stack witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--pha") == 0) {
    const int passed = test_pha();
    if (passed != 0) {
      (void)puts("open_firmware_pha: stack-write timing witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--pla") == 0) {
    const int passed = test_pla();
    if (passed != 0) {
      (void)puts("open_firmware_pla: stack-pull timing witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--ldx") == 0) {
    const int passed = test_ldx_addressing();
    if (passed != 0) {
      (void)puts("open_firmware_ldx: addressing and flag witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--ldy") == 0) {
    const int passed = test_ldy_addressing();
    if (passed != 0) {
      (void)puts("open_firmware_ldy: addressing and flag witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--lda-absy") == 0) {
    const int passed = test_lda_absolute_y();
    if (passed != 0) {
      (void)puts("open_firmware_ldaabsy: absolute,Y read witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--tay") == 0) {
    const int passed = test_tay();
    if (passed != 0) {
      (void)puts("open_firmware_tay: register transfer witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cpy-immediate") == 0) {
    const int passed = test_cpy_immediate();
    if (passed != 0) {
      (void)puts("open_firmware_cpyi: immediate compare witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--php-plp") == 0) {
    const int passed = test_php_plp();
    if (passed != 0) {
      (void)puts("open_firmware_plp: status stack witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--bit-absolute") == 0) {
    const int passed = test_bit_absolute() && test_bit_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_bit: absolute and zero-page bit-test witnesses passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--and-abs") == 0) {
    const int passed = test_and_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_and_abs: absolute AND witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--logic-memory") == 0) {
    const int passed = test_logic_memory();
    if (passed != 0) {
      (void)puts("open_firmware_logic_memory: AND and EOR zero page plus EOR absolute passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--ora-abs-y") == 0) {
    const int passed = test_ora_absolute_y();
    if (passed != 0) {
      (void)puts("open_firmware_ora_abs_y: indexed ORA witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--ora-abs") == 0) {
    const int passed = test_ora_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_ora_abs: absolute ORA witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--compare-zp") == 0) {
    const int passed = test_compare_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_compare_zp: zero-page compare witnesses passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cpy-abs") == 0) {
    const int passed = test_cpy_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_cpy_abs: absolute CPY witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--inc-abs") == 0) {
    const int passed = test_inc_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_inc_abs: absolute RMW witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--zp-index") == 0) {
    const int passed = test_zero_page_index_family();
    if (passed != 0) {
      (void)puts("open_firmware_zp_index: compare and indexed load witnesses passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-y-scroll") == 0) {
    const int passed = test_vic_y_scroll();
    if (passed != 0) {
      (void)puts("open_firmware_vic_scroll: scroll phase witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--stx-zp") == 0) {
    const int passed = test_stx_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_stx: zero-page store witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sta-zp") == 0) {
    const int passed = test_sta_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_stazp: zero-page store witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sta-y") == 0) {
    const int passed = test_sta_absolute_y();
    if (passed != 0) {
      (void)puts("open_firmware_stay: indexed store witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--y-index") == 0) {
    const int passed = test_y_index();
    if (passed != 0) {
      (void)puts("open_firmware_yindex: register and status witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cpx") == 0) {
    const int passed = test_cpx_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_cpx: absolute compare witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cmp-absolute") == 0) {
    const int passed = test_cmp_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_cmp: absolute compare witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cmp-abs-y") == 0) {
    const int passed = test_cmp_abs_y();
    if (passed != 0) {
      (void)puts("open_firmware_cmpabsy: indexed compare witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cpx-immediate") == 0) {
    const int passed = test_cpx_immediate();
    if (passed != 0) {
      (void)puts("open_firmware_cpxi: immediate compare witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--adc-zp") == 0) {
    const int passed = test_adc_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_adczp: zero-page arithmetic witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--adc-absolute") == 0) {
    const int passed = test_adc_absolute() && test_adc_absolute_y();
    if (passed != 0) {
      (void)puts("open_firmware_adc_absolute: accumulator and bus witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--decimal") == 0) {
    return test_decimal_arithmetic() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--adc-abs-x") == 0) {
    const int passed = test_adc_absolute_x();
    if (passed != 0) {
      (void)puts("open_firmware_adcx: indexed add witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--indirect-y-reads") == 0) {
    const int passed = test_indirect_y_reads();
    if (passed != 0) {
      (void)puts("open_firmware_indirect_y_reads: ADC, SBC, and CMP page-cross witnesses passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--eor-immediate") == 0) {
    const int passed = test_eor_immediate();
    if (passed != 0) {
      (void)puts("open_firmware_eori: immediate XOR witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--ora-zp") == 0) {
    const int passed = test_ora_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_orazp: zero-page OR witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--inc-zp") == 0) {
    const int passed = test_inc_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_inczp: read-modify-write witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--dec-zp") == 0) {
    const int passed = test_dec_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_deczp: decrement RMW witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--dec-absolute") == 0) {
    const int passed = test_dec_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_dec_absolute: decrement RMW timing passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--ror-absolute") == 0) {
    const int passed = test_ror_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_ror_absolute: rotate RMW timing passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--asl-absolute") == 0) {
    const int passed = test_asl_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_asl_absolute: shift RMW timing passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--absolute-shifts") == 0) {
    const int passed = test_absolute_shifts();
    if (passed != 0) {
      (void)puts("open_firmware_absolute_shifts: ROL and LSR RMW passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--zero-page-shifts") == 0) {
    const int passed = test_zero_page_shifts();
    if (passed != 0) {
      (void)puts("open_firmware_zero_page_shifts: shift and rotate RMW passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--lda-zp") == 0) {
    const int passed = test_lda_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_ldazp: zero-page load witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sbc-abs") == 0) {
    const int passed = test_sbc_absolute();
    if (passed != 0) {
      (void)puts("open_firmware_sbca: absolute subtract witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sbc-zp") == 0) {
    const int passed = test_sbc_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_sbczp: zero-page subtract witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sbc-abs-y") == 0) {
    const int passed = test_sbc_absolute_y();
    if (passed != 0) {
      (void)puts("open_firmware_sbcy: indexed subtract witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sbc-immediate") == 0) {
    const int passed = test_sbc_immediate();
    if (passed != 0) {
      (void)puts("open_firmware_sbci: immediate subtract witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--accumulator-shift") == 0) {
    const int passed = test_accumulator_shifts();
    if (passed != 0) {
      (void)puts("open_firmware_shift_a: accumulator shift witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--accumulator-rotate") == 0) {
    const int passed = test_accumulator_rotates();
    if (passed != 0) {
      (void)puts("open_firmware_accumulator_rotates: ROL and ROR A witnesses passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sty-zp") == 0) {
    const int passed = test_sty_zero_page();
    if (passed != 0) {
      (void)puts("open_firmware_sty: zero-page store witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--lda-indy") == 0) {
    const int passed = test_lda_indirect_y();
    if (passed != 0) {
      (void)puts("open_firmware_indy: pointer and indexed-read witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sta-indy") == 0) {
    const int passed = test_sta_indirect_y();
    if (passed != 0) {
      (void)puts("open_firmware_indys: pointer and indexed-store witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sta-x") == 0) {
    const int passed = test_sta_absolute_x();
    if (passed != 0) {
      (void)puts("open_firmware_stax: indexed store witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--ready") == 0) {
    return test_ready(argv[2]) != 0 ? 0 : 1;
  }
  if (argc == 4 && strcmp(argv[1], "--cartridge-16k") == 0) {
    return test_cartridge_16k(argv[2], argv[3]) != 0 ? 0 : 1;
  }
  if (argc == 4 && strcmp(argv[1], "--cartridge-16k-single") == 0) {
    return test_cartridge_16k_single(argv[2], argv[3]) != 0 ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--refusal") == 0) {
    const int passed = test_boot_refusal();
    if (passed != 0) {
      (void)puts("open_firmware_refusal: rollback witness passed");
    }
    return passed != 0 ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--typing") == 0) {
    return test_typing(argv[2]) != 0 ? 0 : 1;
  }
  if (argc == 4 && strcmp(argv[1], "--play") == 0) {
    return test_play(argv[2], argv[3]) != 0 ? 0 : 1;
  }
  (void)fprintf(stderr,
                "usage: %s --cld | --ready ROM_DIRECTORY | "
                "--cartridge-16k ROM_DIRECTORY CRT_PATH | "
                "--cartridge-16k-single ROM_DIRECTORY CRT_PATH | "
                "--typing ROM_DIRECTORY "
                "| --play ROM_DIRECTORY TRAIL_QUEST_PRG\n",
                argv[0]);
  return 2;
}

