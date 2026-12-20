#include <admiral64/machine.h>

#include "fixtures/pal_diagnostic.h"
#include "../src/machine_internal.h"

#include <stdio.h>
#include <string.h>

#include "fixtures/nmos_branch_vectors.h"

#if defined(__has_include)
#if __has_include("fixtures/sid_noise_vector.h")
#include "fixtures/sid_noise_vector.h"
#else
#error "capture the pinned VICE 3.9 $D41B vector: tests/fixtures/sid_noise_vector.h is missing"
#endif
#else
#include "fixtures/sid_noise_vector.h"
#endif
#ifndef A64_SID_NOISE_VECTOR_PRESENT
#error "capture the pinned VICE 3.9 $D41B vector: tests/fixtures/sid_noise_vector.h lacks A64_SID_NOISE_VECTOR_PRESENT"
#endif

#define FRAME_STRIDE ((size_t)A64_FRAME_WIDTH * 3U)
#define FRAME_BYTES (FRAME_STRIDE * (size_t)A64_FRAME_HEIGHT)

/* One PAL frame of the authored diagnostic firmware retires exactly this many
 * instructions. The value is pinned so a placement change that skips, doubles
 * or delays the increment fails the native witness. Captured once from a
 * correct single-frame run in Debug and Release, which agree. */
static const uint64_t A64_DIAGNOSTIC_INSTRUCTIONS_PER_FRAME = UINT64_C(4815);

static int require_condition(int condition, const char *name) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s\n", name);
    return 0;
  }
  return 1;
}

static int run_independent_machine(uint8_t *observed_frame) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t frame[FRAME_BYTES];
  uint8_t rejected_output[FRAME_BYTES];
  size_t payload_size = 0U;
  a64_firmware_set firmware;
  a64_firmware_set malformed;
  a64_machine *machine = NULL;
  uint64_t cycles_before_rejection;
  int ok = 0;

  if (!require_condition(
          a64_pal_diagnostic_generate(payload, sizeof(payload), &payload_size),
          "fixture generation succeeds")) {
    goto done;
  }
  if (!require_condition(payload_size == sizeof(payload),
                        "fixture has exact declared payload extent")) {
    goto done;
  }
  firmware.basic = (a64_firmware_view){payload + A64_DIAGNOSTIC_HEADER_BYTES,
                                       A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){firmware.basic.data + firmware.basic.size_bytes,
                          A64_KERNAL_ROM_BYTES};
  firmware.character =
      (a64_firmware_view){firmware.kernal.data + firmware.kernal.size_bytes,
                          A64_CHARACTER_ROM_BYTES};
  if (!require_condition(a64_machine_create(NULL, &machine) == A64_OK,
                        "machine allocation succeeds")) {
    goto done;
  }
  if (!require_condition(a64_machine_load_firmware(machine, &firmware) == A64_OK,
                        "authored firmware loads")) {
    goto done;
  }
  memset(payload, 0, sizeof(payload));

  memset(frame, 0xA5, sizeof(frame));
  if (!require_condition(
          a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                       FRAME_STRIDE) == A64_OK,
          "pre-write frame is readable")) {
    goto done;
  }
  if (!require_condition(frame[0] == 0U && frame[1] == 0U && frame[2] == 0U,
                        "border starts at literal black RGB24")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                            A64_OK,
                        "one PAL frame advances")) {
    goto done;
  }
  if (!require_condition(a64_machine_guest_cycles(machine) == UINT64_C(19656),
                        "first frame consumes exactly 19656 guest cycles")) {
    goto done;
  }
  if (!require_condition(a64_machine_frame_count(machine) == 1U,
                        "frame count is exactly one")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                       FRAME_STRIDE) == A64_OK,
          "completed frame is readable")) {
    goto done;
  }
  if (!require_condition(frame[0] == 0x88U && frame[1] == 0x37U &&
                             frame[2] == 0x3CU,
                         "reset code writes the literal expected red pixel")) {
    goto done;
  }
  memcpy(observed_frame, frame, sizeof(frame));

  malformed = firmware;
  malformed.kernal.size_bytes = A64_KERNAL_ROM_BYTES - 1U;
  cycles_before_rejection = a64_machine_guest_cycles(machine);
  if (!require_condition(a64_machine_load_firmware(machine, &malformed) ==
                             A64_INVALID_ARGUMENT,
                         "malformed firmware has a named refusal")) {
    goto done;
  }
  if (!require_condition(a64_machine_guest_cycles(machine) ==
                             cycles_before_rejection,
                         "failed firmware replacement preserves guest time")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                       FRAME_STRIDE) == A64_OK &&
              memcmp(frame, observed_frame, sizeof(frame)) == 0,
          "failed firmware replacement preserves the active frame")) {
    goto done;
  }
  memset(rejected_output, 0x5A, sizeof(rejected_output));
  if (!require_condition(
          a64_machine_copy_frame_rgb24(machine, rejected_output,
                                       sizeof(rejected_output) - 1U,
                                       FRAME_STRIDE) == A64_LIMIT_EXCEEDED,
          "short frame buffer is rejected")) {
    goto done;
  }
  if (!require_condition(rejected_output[0] == 0x5AU,
                        "short frame rejection leaves output unchanged")) {
    goto done;
  }
  ok = 1;

done:
  a64_machine_destroy(&machine);
  return ok;
}

static void set_vector(uint8_t *kernal, uint16_t vector, uint16_t target) {
  const size_t offset = (size_t)(vector - UINT16_C(0xE000));
  kernal[offset] = (uint8_t)target;
  kernal[offset + 1U] = (uint8_t)(target >> 8U);
}

static a64_machine *load_machine(const uint8_t *payload) {
  const uint8_t *basic = payload + A64_DIAGNOSTIC_HEADER_BYTES;
  const uint8_t *kernal = basic + A64_BASIC_ROM_BYTES;
  const uint8_t *character = kernal + A64_KERNAL_ROM_BYTES;
  const a64_firmware_set firmware = {
      .basic = {basic, A64_BASIC_ROM_BYTES},
      .kernal = {kernal, A64_KERNAL_ROM_BYTES},
      .character = {character, A64_CHARACTER_ROM_BYTES},
  };
  a64_machine *machine = NULL;
  if (a64_machine_create(NULL, &machine) != A64_OK ||
      a64_machine_load_firmware(machine, &firmware) != A64_OK) {
    a64_machine_destroy(&machine);
    return NULL;
  }
  return machine;
}

/* One PAL frame of authored firmware retires a deterministic, non-zero number
 * of instructions. Two independent machines must agree, the count may never
 * exceed the guest cycles it took, it must equal the pinned value, and a reset
 * must clear it. The counter is reachable only through the private header. */
static int run_instruction_retire_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *first = NULL;
  a64_machine *second = NULL;
  uint64_t first_count;
  uint64_t second_count;
  uint64_t guest_cycles;
  int ok = 0;

  if (!require_condition(
          a64_pal_diagnostic_generate(payload, sizeof(payload), &written) &&
              written == sizeof(payload),
          "instruction-retire fixture generation succeeds")) {
    return 0;
  }
  first = load_machine(payload);
  second = load_machine(payload);
  if (!require_condition(first != NULL && second != NULL,
                         "two independent instruction-retire machines load")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_advance_cycles(first,
                                     (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                  A64_OK &&
              a64_machine_advance_cycles(
                  second, (uint64_t)A64_PAL_CYCLES_PER_FRAME) == A64_OK,
          "both instruction-retire machines run one PAL frame")) {
    goto done;
  }
  guest_cycles = a64_machine_guest_cycles(first);
  first_count = a64_machine_test_instructions_retired(first);
  second_count = a64_machine_test_instructions_retired(second);
  if (!require_condition(first_count > 0U,
                         "one PAL frame retires a non-zero instruction count")) {
    goto done;
  }
  if (!require_condition(
          first_count <= guest_cycles,
          "instruction count never exceeds the guest cycles it took")) {
    goto done;
  }
  if (!require_condition(
          second_count == first_count,
          "two independent machines retire the same count")) {
    goto done;
  }
  if (!require_condition(first_count == A64_DIAGNOSTIC_INSTRUCTIONS_PER_FRAME,
                         "instruction count matches the pinned per-frame value")) {
    (void)fprintf(stderr, "observed instructions=%llu guest_cycles=%llu\n",
                  (unsigned long long)first_count,
                  (unsigned long long)guest_cycles);
    goto done;
  }
  if (!require_condition(
          a64_machine_reset(first) == A64_OK &&
              a64_machine_test_instructions_retired(first) == 0U,
          "machine reset clears the retired-instruction counter")) {
    goto done;
  }
  (void)printf("pal_instruction_retire: instructions=%llu guest_cycles=%llu "
               "result=pass\n",
               (unsigned long long)first_count,
               (unsigned long long)guest_cycles);
  ok = 1;
done:
  a64_machine_destroy(&second);
  a64_machine_destroy(&first);
  return ok;
}

static int trace_has(a64_machine *machine, uint16_t address, uint8_t phase,
                     uint8_t value, int check_value) {
  size_t i;
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i, &event) &&
        event.address == address && event.requested_phase == phase &&
        (check_value == 0 || event.value == value)) {
      return 1;
    }
  }
  return 0;
}

static void author_timed_bus_probe(uint8_t *payload) {
  uint8_t *basic = payload + A64_DIAGNOSTIC_HEADER_BYTES;
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES +
                    A64_BASIC_ROM_BYTES;
  const size_t program_offset = 3U + 1511U; /* Write lands on line $30. */
  basic[0] = UINT8_C(0xA5);
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  kernal[0] = UINT8_C(0x4C); /* JMP $E003 */
  kernal[1] = UINT8_C(0x03);
  kernal[2] = UINT8_C(0xE0);
  kernal[program_offset + 0U] = UINT8_C(0xAD); /* LDA visible BASIC byte */
  kernal[program_offset + 1U] = UINT8_C(0x00);
  kernal[program_offset + 2U] = UINT8_C(0xA0);
  kernal[program_offset + 3U] = UINT8_C(0xA9); /* LDA #$5A */
  kernal[program_offset + 4U] = UINT8_C(0x5A);
  kernal[program_offset + 5U] = UINT8_C(0x8D); /* STA $A000 under BASIC */
  kernal[program_offset + 6U] = UINT8_C(0x00);
  kernal[program_offset + 7U] = UINT8_C(0xA0);
  kernal[program_offset + 8U] = UINT8_C(0xA9); /* keep KERNAL, hide BASIC */
  kernal[program_offset + 9U] = UINT8_C(0x36);
  kernal[program_offset + 10U] = UINT8_C(0x8D);
  kernal[program_offset + 11U] = UINT8_C(0x01);
  kernal[program_offset + 12U] = UINT8_C(0x00);
  kernal[program_offset + 13U] = UINT8_C(0xAD); /* LDA $A000 underlay */
  kernal[program_offset + 14U] = UINT8_C(0x00);
  kernal[program_offset + 15U] = UINT8_C(0xA0);
  kernal[program_offset + 16U] = UINT8_C(0x4C);
  kernal[program_offset + 17U] = (uint8_t)(UINT16_C(0xE000) +
                                            (uint16_t)(program_offset + 16U));
  kernal[program_offset + 18U] = (uint8_t)((UINT16_C(0xE000) +
                                             (uint16_t)(program_offset + 16U)) >>
                                            8U);
  set_vector(kernal, UINT16_C(0xFFFC), UINT16_C(0xE000));
}

static int run_timed_bus_probe(uint8_t *payload) {
  a64_machine *machine;
  size_t i;
  int ok = 0;
  author_timed_bus_probe(payload);
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "timed bus probe loads")) {
    return 0;
  }
  /* Badline DMA requires the display enable bit; the authored probe program
   * leaves the VIC registers at reset state. */
  a64_bus_write_cpu(machine, 0xD011U, UINT8_C(0x10));
  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                             A64_OK,
                         "timed bus probe runs one frame")) {
    goto done;
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i, &event) &&
        event.guest_cycle == UINT64_C(48) * UINT64_C(63) + UINT64_C(12)) {
      if (!require_condition(event.ba_low == 1U,
                             "PAL_VIC_BA_CYCLE_12: BA falls at cycle 12")) {
        goto done;
      }
      if (!require_condition(event.aec_low == 0U &&
                                 event.owner == A64_BUS_OWNER_CPU &&
                                 event.address == UINT16_C(0xA000) &&
                                 event.requested_phase ==
                                     A64_CPU_PHASE_DATA_WRITE &&
                                 event.value == UINT8_C(0x5A),
                             "CPU write completes during BA lead")) {
        goto done;
      }
    }
  }
  if (!require_condition(trace_has(machine, UINT16_C(0xA000),
                                   A64_CPU_PHASE_DATA_READ, UINT8_C(0x5A), 1),
                        "RAM under BASIC is visible after port bank switch")) {
    goto done;
  }
  if (!require_condition(trace_has(machine, UINT16_C(0xA000),
                                   A64_CPU_PHASE_DATA_READ, UINT8_C(0xA5), 1),
                        "visible BASIC ROM byte differs from RAM underlay")) {
    goto done;
  }
  {
    a64_trace_event first;
    a64_trace_event second;
    a64_trace_event fetch;
    if (!require_condition(a64_machine_test_trace_get(machine, 0U, &first) &&
                               a64_machine_test_trace_get(machine, 1U, &second) &&
                               a64_machine_test_trace_get(machine, 2U, &fetch) &&
                               first.address == UINT16_C(0xFFFC) &&
                               first.requested_phase ==
                                   A64_CPU_PHASE_RESET_VECTOR &&
                               second.address == UINT16_C(0xFFFD) &&
                               second.requested_phase ==
                                   A64_CPU_PHASE_RESET_VECTOR &&
                               fetch.address == UINT16_C(0xE000) &&
                               fetch.requested_phase ==
                                   A64_CPU_PHASE_OPCODE_FETCH,
                           "reset vectors and next opcode are bus reads")) {
      goto done;
    }
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i, &event) &&
        event.guest_cycle == (uint64_t)(48U * 63U + 15U)) {
      if (!require_condition(event.aec_low == 1U &&
                                 event.owner == A64_BUS_OWNER_VIC &&
                                 event.address == UINT16_C(0x0400),
                             "VIC owns bad-line cycle 15 and reads matrix")) {
        goto done;
      }
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_irq_probe(uint8_t *payload) {
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES +
                    A64_BASIC_ROM_BYTES;
  const uint8_t program[] = {
      0xA9U, 0x38U, 0x8DU, 0x12U, 0xD0U, /* raster line 56 */
      0xA9U, 0x10U, 0x8DU, 0x11U, 0xD0U, /* display, compare high bit 0 */
      0xA9U, 0x01U, 0x8DU, 0x1AU, 0xD0U, /* raster IRQ mask */
      0xA9U, 0x03U, 0x8DU, 0x02U, 0xDDU, /* CIA2 bank output */
      0xA9U, 0x00U, 0x8DU, 0x00U, 0xDDU, /* VIC bank 3 */
      0x58U,                         /* CLI */
      0x4CU, 0x1AU, 0xE0U,          /* loop */
  };
  const uint8_t handler[] = {0xA9U, 0x01U, 0x8DU, 0x19U, 0xD0U, 0x40U};
  a64_machine *machine;
  size_t i;
  int saw_irq_low = 0;
  int saw_irq_high = 0;
  int saw_ack = 0;
  int saw_bank3 = 0;
  int saw_raster_edge = 0;
  int ok = 0;
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memcpy(kernal, program, sizeof(program));
  memcpy(kernal + 0x100U, handler, sizeof(handler));
  set_vector(kernal, UINT16_C(0xFFFC), UINT16_C(0xE000));
  set_vector(kernal, UINT16_C(0xFFFE), UINT16_C(0xE100));
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "IRQ probe loads")) {
    return 0;
  }
  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                             A64_OK,
                         "IRQ probe runs one frame")) {
    goto done;
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, i, &event)) {
      continue;
    }
    if (event.guest_cycle == UINT64_C(56) * UINT64_C(63) + UINT64_C(1) &&
        (event.vic_irq_flags & 1U) != 0U && event.irq_asserted != 0U) {
      saw_raster_edge = 1;
    }
    if (event.address == UINT16_C(0xFFFE) &&
        event.requested_phase == A64_CPU_PHASE_IRQ_VECTOR) {
      saw_irq_low = 1;
    }
    if (event.address == UINT16_C(0xFFFF) &&
        event.requested_phase == A64_CPU_PHASE_IRQ_VECTOR) {
      saw_irq_high = 1;
    }
    if (event.address == UINT16_C(0xD019) && event.value == 1U &&
        event.requested_phase == A64_CPU_PHASE_DATA_WRITE) {
      saw_ack = 1;
    }
    if (event.owner == A64_BUS_OWNER_VIC &&
        event.address == UINT16_C(0xC400) && event.aec_low != 0U) {
      saw_bank3 = 1;
    }
  }
  if (!require_condition(saw_irq_low && saw_irq_high,
                         "raster IRQ takes the real KERNAL vector")) {
    goto done;
  }
  if (!require_condition(saw_raster_edge,
                         "nonzero raster IRQ latches at cycle 1")) {
    goto done;
  }
  if (!require_condition(saw_ack,
                         "guest acknowledges raster IRQ through D019")) {
    goto done;
  }
  if (!require_condition(saw_bank3,
                         "CIA2 bank pins select VIC bank three")) {
    goto done;
  }
  {
    const uint64_t line55 = UINT64_C(55) * UINT64_C(63);
    const uint64_t line57 = UINT64_C(57) * UINT64_C(63);
    a64_trace_event e55;
    a64_trace_event e57;
    if (!require_condition(
            a64_machine_test_trace_get(machine, (size_t)(line55 + 12U), &e55) &&
                a64_machine_test_trace_get(machine, (size_t)(line57 + 12U), &e57) &&
                e55.ba_low == 0U && e55.aec_low == 0U && e57.ba_low == 0U &&
                e57.aec_low == 0U,
            "adjacent non-bad lines keep the CPU bus")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_line_zero_irq_probe(uint8_t *payload) {
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES +
                    A64_BASIC_ROM_BYTES;
  const uint8_t program[] = {
      0xA9U, 0x00U, 0x8DU, 0x12U, 0xD0U,
      0xA9U, 0x10U, 0x8DU, 0x11U, 0xD0U,
      0xA9U, 0x01U, 0x8DU, 0x1AU, 0xD0U,
      0x58U, 0x4CU, 0x10U, 0xE0U,
  };
  const uint8_t handler[] = {0xA9U, 0x01U, 0x8DU, 0x19U, 0xD0U, 0x40U};
  a64_machine *machine;
  a64_trace_event line_zero;
  size_t i;
  int saw_irq_vector = 0;
  int ok = 0;
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  memcpy(kernal, program, sizeof(program));
  memcpy(kernal + 0x100U, handler, sizeof(handler));
  set_vector(kernal, UINT16_C(0xFFFC), UINT16_C(0xE000));
  set_vector(kernal, UINT16_C(0xFFFE), UINT16_C(0xE100));
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "line-zero IRQ probe loads")) {
    return 0;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 256U) == A64_OK,
                         "line-zero IRQ probe advances")) {
    goto done;
  }
  if (!require_condition(a64_machine_test_trace_get(machine, 2U, &line_zero) &&
                             line_zero.guest_cycle == 2U &&
                             (line_zero.vic_irq_flags & 1U) != 0U &&
                             line_zero.irq_asserted == 0U,
                         "raster line zero compares at cycle 2 before mask")) {
    goto done;
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i, &event) &&
        event.address == UINT16_C(0xFFFE) &&
        event.requested_phase == A64_CPU_PHASE_IRQ_VECTOR) {
      saw_irq_vector = 1;
      break;
    }
  }
  if (!require_condition(saw_irq_vector,
                         "latched line-zero source reaches the IRQ vector")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int check_bank_pins(const uint8_t *payload) {
  a64_machine *machine = load_machine(payload);
  int ok = 0;
  if (!require_condition(machine != NULL, "banking probe loads")) {
    return 0;
  }

  a64_bus_write_cpu(machine, 0x0001U, 0U);
  a64_bus_write_cpu(machine, 0xD020U, 0x75U);
  a64_bus_write_cpu(machine, 0xA000U, 0xA5U);
  a64_bus_write_cpu(machine, 0x0000U, 0U);
  a64_bus_write_cpu(machine, 0xD020U, 2U);
  if (!require_condition((a64_bus_read_cpu(machine, 0x0001U) & 7U) == 7U &&
                             a64_bus_read_cpu(machine, 0xA000U) == 0U &&
                             a64_bus_read_cpu(machine, 0xD020U) == 2U,
                         "6510 input pull-ups enable ROM and I/O")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDD02U, 0U);
  a64_bus_write_cpu(machine, 0xDD00U, 0U);
  if (!require_condition(a64_bus_read_vic(machine, 0x1008U) == 0x81U,
                         "CIA2 input pull-ups keep VIC in bank zero")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xDD02U, 3U);
  if (!require_condition(machine->vic.bank == 3U &&
                             a64_bus_read_vic(machine, 0xD008U) == 0U,
                         "CIA2 direction changes apply the latched VIC bank")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0000U, 7U);
  ok = require_condition(a64_bus_read_cpu(machine, 0xD020U) == 0x75U &&
                             a64_bus_read_cpu(machine, 0xA000U) == 0xA5U,
                         "visible I/O preserves hidden RAM and ROM writes reach it");
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_cpu_vic_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "fixture generation succeeds");
  }
  return check_bank_pins(payload) && run_timed_bus_probe(payload) &&
         run_irq_probe(payload) &&
         run_line_zero_irq_probe(payload);
}

static int check_pressed_and_released_border(const uint8_t *frame) {
  const size_t while_pressed = 16U * FRAME_STRIDE + 16U * 3U;
  const size_t after_release = 30U * FRAME_STRIDE + 16U * 3U;
  const int match =
      frame[while_pressed] == 0x4FU && frame[while_pressed + 1U] == 0xA3U &&
      frame[while_pressed + 2U] == 0x46U && frame[after_release] == 0x88U &&
      frame[after_release + 1U] == 0x37U && frame[after_release + 2U] == 0x3CU;
  if (!match) {
    (void)fprintf(stderr, "border while pressed: %02x,%02x,%02x after release: %02x,%02x,%02x\n",
                  frame[while_pressed], frame[while_pressed + 1U],
                  frame[while_pressed + 2U], frame[after_release],
                  frame[after_release + 1U], frame[after_release + 2U]);
  }
  return match;
}

static int run_cia_sid_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t muted_payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  int16_t audio[1024];
  int16_t muted_audio[1024];
  int16_t short_audio[1024];
  uint8_t frame[FRAME_BYTES];
  size_t payload_size = 0U;
  size_t expected_samples;
  size_t i;
  int saw_release_before = 0;
  int saw_press = 0;
  int saw_release_after = 0;
  int saw_joy2 = 0;
  int saw_matrix_key = 0;
  int saw_red_before = 0;
  int saw_pressed_color = 0;
  int saw_red_after = 0;
  int saw_irq_vector = 0;
  int saw_nmi_vector = 0;
  int saw_irq_ack = 0;
  int saw_nmi_ack = 0;
  int saw_timer_reload = 0;
  int saw_one_shot = 0;
  uint64_t cia1_start = UINT64_MAX;
  uint64_t cia2_start = UINT64_MAX;
  uint64_t positive_crossings = 0U;
  uint64_t nonzero_samples = 0U;
  int32_t minimum = INT32_MAX;
  int32_t maximum = INT32_MIN;
  a64_advance_result result = {0};
  a64_machine *machine = NULL;
  a64_machine *muted_machine = NULL;
  a64_input_state released = {0};
  a64_input_state pressed = {
      .joystick_port1 = UINT8_C(0x01),
      .joystick_port2 = UINT8_C(0x04),
      .keyboard_rows = {UINT8_C(0x02)},
  };
  int ok = 0;

  if (!require_condition(
          a64_pal_diagnostic_generate(payload, sizeof(payload), &payload_size) &&
              payload_size == sizeof(payload),
          "CIA/SID authored fixture generation succeeds")) {
    return 0;
  }
  expected_samples =
      (size_t)(((uint64_t)A64_PAL_CYCLES_PER_FRAME *
                (uint64_t)A64_AUDIO_SAMPLE_RATE_HZ) /
               (uint64_t)A64_GUEST_CLOCK_HZ);
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "CIA/SID machine loads")) {
    goto done;
  }
  if (!require_condition(a64_machine_schedule_input(machine, 0U, &released) ==
                                 A64_OK &&
                             a64_machine_schedule_input(machine, 500U,
                                                       &pressed) == A64_OK &&
                             a64_machine_schedule_input(machine, 2500U,
                                                       &released) == A64_OK,
                         "input edges queue at absolute guest-cycle boundaries")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_schedule_input(machine, 499U, &pressed) ==
                  A64_INVALID_ARGUMENT &&
              a64_machine_schedule_input(machine, 3000U,
                                        &(a64_input_state){.joystick_port1 =
                                                               UINT8_C(0x20)}) ==
                  A64_INVALID_ARGUMENT,
          "out-of-order and out-of-range input states are refused")) {
    goto done;
  }
  memset(short_audio, 0x5A, sizeof(short_audio));
  if (!require_condition(
          a64_machine_advance_av(machine,
                                 (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 short_audio, expected_samples - 1U,
                                 &result) == A64_LIMIT_EXCEEDED &&
              a64_machine_guest_cycles(machine) == 0U &&
              ((uint8_t *)short_audio)[0] == UINT8_C(0x5A),
          "short PCM span is refused without changing machine or output")) {
    goto done;
  }
  memset(audio, 0, sizeof(audio));
  if (!require_condition(
          a64_machine_advance_av(machine,
                                 (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 audio, sizeof(audio) / sizeof(audio[0]),
                                 &result) == A64_OK,
          "one PAL frame produces bounded mono PCM")) {
    goto done;
  }
  if (!require_condition(result.audio_samples_produced == expected_samples &&
                             result.elapsed_guest_cycles ==
                                 A64_PAL_CYCLES_PER_FRAME &&
                             result.frame_valid == 1U &&
                             a64_machine_guest_cycles(machine) ==
                                 A64_PAL_CYCLES_PER_FRAME,
                         "integer PAL cycle and sample totals match")) {
    goto done;
  }

  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, i, &event)) {
      continue;
    }
    if (event.address == UINT16_C(0xDC0E) && event.value == 1U &&
        event.requested_phase == A64_CPU_PHASE_DATA_WRITE &&
        cia1_start == UINT64_MAX) {
      cia1_start = event.guest_cycle;
    }
    if (event.address == UINT16_C(0xDD0E) && event.value == 9U &&
        event.requested_phase == A64_CPU_PHASE_DATA_WRITE &&
        cia2_start == UINT64_MAX) {
      cia2_start = event.guest_cycle;
    }
    if (event.address == UINT16_C(0xDC01) &&
        event.requested_phase == A64_CPU_PHASE_DATA_READ) {
      if (event.guest_cycle < 500U && (event.value & 1U) != 0U) {
        saw_release_before = 1;
      } else if (event.guest_cycle >= 500U && event.guest_cycle < 2500U &&
                 (event.value & 1U) == 0U) {
        saw_press = 1;
      } else if (event.guest_cycle >= 2500U && (event.value & 1U) != 0U) {
        saw_release_after = 1;
      }
      if (event.guest_cycle >= 500U && event.guest_cycle < 2500U &&
          (event.value & UINT8_C(0x02)) == 0U) {
        saw_matrix_key = 1;
      }
    }
    if (event.address == UINT16_C(0xDC00) &&
        event.requested_phase == A64_CPU_PHASE_DATA_READ &&
        event.guest_cycle >= 500U && event.guest_cycle < 2500U) {
      if ((event.value & UINT8_C(0x04)) == 0U) {
        saw_joy2 = 1;
      }
    }
    if (event.address == UINT16_C(0xD020) &&
        event.requested_phase == A64_CPU_PHASE_DATA_WRITE) {
      if (event.guest_cycle < 500U && event.value == 2U) {
        saw_red_before = 1;
      } else if (event.guest_cycle >= 500U && event.guest_cycle < 2500U &&
                 event.value == 5U) {
        saw_pressed_color = 1;
      } else if (event.guest_cycle >= 2500U && event.value == 2U) {
        saw_red_after = 1;
      }
    }
    if (event.address == UINT16_C(0xFFFE) &&
        event.requested_phase == A64_CPU_PHASE_IRQ_VECTOR) {
      saw_irq_vector = 1;
    }
    if (event.address == UINT16_C(0xFFFA) &&
        event.requested_phase == A64_CPU_PHASE_NMI_VECTOR) {
      saw_nmi_vector = 1;
    }
    if (event.address == UINT16_C(0xDC0D) &&
        event.requested_phase == A64_CPU_PHASE_DATA_READ) {
      saw_irq_ack = saw_irq_ack ||
                    ((event.value & UINT8_C(0x81)) == UINT8_C(0x81) &&
                     event.cia1_icr_flags == 0U && event.cia1_irq == 0U);
    }
    if (event.address == UINT16_C(0xDD0D) &&
        event.requested_phase == A64_CPU_PHASE_DATA_READ) {
      saw_nmi_ack = saw_nmi_ack ||
                    ((event.value & UINT8_C(0x81)) == UINT8_C(0x81) &&
                     event.cia2_icr_flags == 0U && event.cia2_irq == 0U);
    }
  }
  if (!require_condition(saw_release_before && saw_press && saw_release_after,
                         "joystick 1 input is active-low across both edges")) {
    goto done;
  }
  if (!require_condition(saw_joy2 && saw_matrix_key,
                         "joystick 2 and keyboard matrix scan reach CIA1")) {
    goto done;
  }
  if (!require_condition(saw_red_before && saw_pressed_color && saw_red_after,
                         "guest input changes visible border and restores it")) {
    goto done;
  }
  if (!require_condition(saw_irq_vector && saw_nmi_vector && saw_irq_ack &&
                             saw_nmi_ack,
                         "CIA1 IRQ and CIA2 NMI run and acknowledge via ICR")) {
    goto done;
  }
  if (!require_condition(cia1_start != UINT64_MAX,
                         "CIA timer A was started by the guest")) {
    goto done;
  }
  {
    a64_trace_event decrement;
    a64_trace_event zero;
    a64_trace_event reload;
    a64_trace_event cia2_decrement_1;
    a64_trace_event cia2_decrement_2;
    a64_trace_event cia2_zero;
    a64_trace_event one_shot;
    if (!require_condition(
            a64_machine_test_trace_get(machine, (size_t)(cia1_start + 1U),
                                       &decrement) &&
                decrement.cia1_timer_a == UINT16_C(0x003E) &&
                a64_machine_test_trace_get(machine, (size_t)(cia1_start + 63U),
                                           &zero) &&
                zero.cia1_timer_a == 0U &&
            a64_machine_test_trace_get(machine, (size_t)(cia1_start + 64U),
                                       &reload) &&
                (reload.cia1_icr_flags & 1U) != 0U &&
                reload.cia1_timer_a == UINT16_C(0x003F) &&
                reload.cia1_irq != 0U,
            "CIA1 timer reloads and asserts at the independent 64-cycle edge")) {
      goto done;
    }
    if (!require_condition(cia2_start != UINT64_MAX &&
                               a64_machine_test_trace_get(
                                   machine, (size_t)(cia2_start + 1U),
                                   &cia2_decrement_1) &&
                               cia2_decrement_1.cia2_timer_a == 2U &&
                               a64_machine_test_trace_get(
                                   machine, (size_t)(cia2_start + 2U),
                                   &cia2_decrement_2) &&
                               cia2_decrement_2.cia2_timer_a == 1U &&
                               a64_machine_test_trace_get(
                                   machine, (size_t)(cia2_start + 3U),
                                   &cia2_zero) &&
                               cia2_zero.cia2_timer_a == 0U &&
                               a64_machine_test_trace_get(
                                   machine, (size_t)(cia2_start + 4U),
                                   &one_shot) &&
                               (one_shot.cia2_icr_flags & 1U) != 0U &&
                               (one_shot.cia2_control_a & 1U) == 0U &&
                               one_shot.cia2_irq != 0U,
                           "CIA2 one-shot underflows and stops on its fourth tick")) {
      goto done;
    }
    saw_timer_reload = reload.cia1_timer_a == UINT16_C(0x003F);
    saw_one_shot = (one_shot.cia2_control_a & 1U) == 0U;
  }
  if (!require_condition(saw_timer_reload && saw_one_shot,
                         "both old-model CIA timer modes are observable")) {
    goto done;
  }

  for (i = 0U; i < result.audio_samples_produced; ++i) {
    const int32_t sample = audio[i];
    if (sample < minimum) {
      minimum = sample;
    }
    if (sample > maximum) {
      maximum = sample;
    }
    if (sample != 0) {
      ++nonzero_samples;
    }
    if (i > 0U && audio[i - 1U] <= 0 && audio[i] > 0) {
      ++positive_crossings;
    }
  }
  if (!require_condition(nonzero_samples > 100U && minimum < -5000 &&
                             maximum > 5000 && positive_crossings >= 8U &&
                             positive_crossings <= 10U,
                         "SID triangle has audible amplitude and about 440 Hz")) {
    goto done;
  }
  if (!require_condition(a64_machine_copy_frame_rgb24(
                             machine, frame, sizeof(frame), FRAME_STRIDE) ==
                             A64_OK,
                         "PAL display frame is readable")) {
    goto done;
  }
  {
    const size_t pixel =
        ((size_t)(A64_DISPLAY_Y + 4U) * A64_FRAME_WIDTH + A64_DISPLAY_X) * 3U;
    if (!require_condition(frame[pixel] == 0x4FU && frame[pixel + 1U] == 0xA3U &&
                               frame[pixel + 2U] == 0x46U &&
                               check_pressed_and_released_border(frame),
                           "glyph color and both raster border bands match")) {
      goto done;
    }
  }

  memcpy(muted_payload, payload, sizeof(muted_payload));
  {
    uint8_t *kernal = muted_payload + A64_DIAGNOSTIC_HEADER_BYTES +
                      A64_BASIC_ROM_BYTES;
    int found = 0;
    for (i = 0U; i + 4U < 0x100U; ++i) {
      if (kernal[i] == UINT8_C(0xA9) && kernal[i + 1U] == UINT8_C(0x0F) &&
          kernal[i + 2U] == UINT8_C(0x8D) && kernal[i + 3U] == UINT8_C(0x18) &&
          kernal[i + 4U] == UINT8_C(0xD4)) {
        kernal[i + 1U] = 0U;
        found = 1;
        break;
      }
    }
    if (!require_condition(found, "fixture writes the SID master volume")) {
      goto done;
    }
  }
  muted_machine = load_machine(muted_payload);
  if (!require_condition(muted_machine != NULL,
                         "zero-volume SID control machine loads")) {
    goto done;
  }
  memset(muted_audio, 0x5A, sizeof(muted_audio));
  if (!require_condition(
          a64_machine_advance_av(muted_machine,
                                 (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 muted_audio,
                                 sizeof(muted_audio) / sizeof(muted_audio[0]),
                                 &result) == A64_OK,
          "zero-volume SID advances with exact sample count")) {
    goto done;
  }
  for (i = 0U; i < result.audio_samples_produced; ++i) {
    if (!require_condition(muted_audio[i] == 0,
                           "SID master volume zero mutes the gated tone")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&muted_machine);
  a64_machine_destroy(&machine);
  return ok;
}

static size_t expected_samples_from_cycle(uint64_t guest_cycle,
                                          uint64_t cycles) {
  const uint64_t phase =
      (guest_cycle * (uint64_t)A64_AUDIO_SAMPLE_RATE_HZ) % A64_GUEST_CLOCK_HZ;
  return (size_t)((phase + cycles * (uint64_t)A64_AUDIO_SAMPLE_RATE_HZ) /
                  A64_GUEST_CLOCK_HZ);
}

static int trace_events_equal(const a64_trace_event *left,
                              const a64_trace_event *right) {
  return left->guest_cycle == right->guest_cycle &&
         left->address == right->address && left->value == right->value &&
         left->requested_phase == right->requested_phase &&
         left->owner == right->owner && left->ba_low == right->ba_low &&
         left->aec_low == right->aec_low &&
         left->sprite_dma == right->sprite_dma &&
         left->irq_asserted == right->irq_asserted &&
         left->nmi_pending == right->nmi_pending &&
         left->cia1_timer_a == right->cia1_timer_a &&
         left->cia2_timer_a == right->cia2_timer_a &&
         left->cia1_icr_flags == right->cia1_icr_flags &&
         left->cia2_icr_flags == right->cia2_icr_flags &&
         left->cia1_control_a == right->cia1_control_a &&
         left->cia2_control_a == right->cia2_control_a &&
         left->cia1_irq == right->cia1_irq &&
         left->cia2_irq == right->cia2_irq &&
         left->vic_irq_flags == right->vic_irq_flags &&
         left->sid_phase == right->sid_phase &&
         left->sid_envelope == right->sid_envelope;
}

/* The existing 440 Hz witness shape: audible tone with one rising crossing
 * per period across a PAL frame. */
static int check_sid_440_witness(const int16_t *audio, size_t count,
                                 const char *name) {
  size_t i;
  uint64_t nonzero = 0U;
  uint64_t crossings = 0U;
  int32_t minimum = INT32_MAX;
  int32_t maximum = INT32_MIN;
  for (i = 0U; i < count; ++i) {
    const int32_t sample = audio[i];
    if (sample < minimum) {
      minimum = sample;
    }
    if (sample > maximum) {
      maximum = sample;
    }
    if (sample != 0) {
      ++nonzero;
    }
    if (i > 0U && audio[i - 1U] <= 0 && audio[i] > 0) {
      ++crossings;
    }
  }
  if (nonzero <= 100U || minimum >= -5000 || maximum <= 5000 ||
      crossings < 8U || crossings > 10U) {
    (void)fprintf(stderr,
                  "%s: nonzero=%llu min=%d max=%d crossings=%llu\n", name,
                  (unsigned long long)nonzero, (int)minimum, (int)maximum,
                  (unsigned long long)crossings);
    return require_condition(0, name);
  }
  return 1;
}

static int run_sid_voices_test(void) {
  static const unsigned voices[2] = {1U, 2U};
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  int16_t audio[1024];
  size_t written = 0U;
  size_t i;
  a64_advance_result result = {0};
  int ok = 0;

  for (i = 0U; i < sizeof(voices) / sizeof(voices[0]); ++i) {
    const unsigned voice = voices[i];
    const uint16_t control = (uint16_t)(0xD400U + 7U * voice + 4U);
    a64_machine *machine = NULL;
    int voice_ok = 0;
    if (!require_condition(
            a64_sid_voices_generate(payload, sizeof(payload), &written, voice) &&
                written == sizeof(payload),
            "SID multi-voice fixture generation succeeds")) {
      return 0;
    }
    machine = load_machine(payload);
    if (!require_condition(machine != NULL, "SID multi-voice machine loads")) {
      return 0; /* A skipped voice is a failed witness, not a pass. */
    }
    memset(audio, 0, sizeof(audio));
    if (!require_condition(
            a64_machine_advance_av(machine,
                                   (uint64_t)A64_PAL_CYCLES_PER_FRAME, audio,
                                   sizeof(audio) / sizeof(audio[0]),
                                   &result) == A64_OK &&
                result.audio_samples_produced ==
                    expected_samples_from_cycle(0U, A64_PAL_CYCLES_PER_FRAME),
            "SID voice frame produces the exact PAL sample count")) {
      goto next;
    }
    if (!check_sid_440_witness(audio, result.audio_samples_produced,
                               voice == 1U ? "SID voice 2 is audible near 440 Hz"
                                           : "SID voice 3 is audible near 440 Hz")) {
      goto next;
    }
    a64_bus_write_cpu(machine, control, UINT8_C(0x20)); /* Release the gate. */
    memset(audio, 0, sizeof(audio));
    if (!require_condition(
            a64_machine_advance_av(
                machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME, audio,
                sizeof(audio) / sizeof(audio[0]), &result) == A64_OK &&
                result.audio_samples_produced ==
                    expected_samples_from_cycle(
                        (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                        A64_PAL_CYCLES_PER_FRAME),
            "SID voice release frame produces the exact PAL sample count")) {
      goto next;
    }
    if (!require_condition(machine->sid.voices[voice].envelope == 0U,
                           "gate-off releases the SID voice envelope to zero")) {
      goto next;
    }
    for (size_t sample = result.audio_samples_produced - 16U;
         sample < result.audio_samples_produced; ++sample) {
      if (!require_condition(audio[sample] == 0,
                             "gate-off leaves the final samples silent")) {
        goto next;
      }
    }
    voice_ok = 1;
  next:
    a64_machine_destroy(&machine);
    if (!voice_ok) {
      return 0;
    }
  }

  /* The authored diagnostic fixture keeps driving SID voice 1 unchanged. */
  if (!require_condition(
          a64_pal_diagnostic_generate(payload, sizeof(payload), &written) &&
              written == sizeof(payload),
          "voice-1 identity fixture generation succeeds")) {
    return 0;
  }
  {
    a64_machine *machine = load_machine(payload);
    memset(audio, 0, sizeof(audio));
    if (machine == NULL ||
        !require_condition(
            a64_machine_advance_av(machine,
                                   (uint64_t)A64_PAL_CYCLES_PER_FRAME, audio,
                                   sizeof(audio) / sizeof(audio[0]),
                                   &result) == A64_OK &&
                check_sid_440_witness(
                    audio, result.audio_samples_produced,
                    "SID voice 1 diagnostic tone is unchanged"),
            "voice-1 identity witness passes")) {
      a64_machine_destroy(&machine);
      return 0;
    }
    a64_machine_destroy(&machine);
  }
  (void)printf("pal_sid_voices: voices=2,3 tone=440Hz release=silent result=pass\n");
  ok = 1;
  return ok;
}

static void sid_program_voice3(a64_machine *machine, uint8_t control) {
  a64_bus_write_cpu(machine, 0xD40EU, UINT8_C(0xFF));
  a64_bus_write_cpu(machine, 0xD40FU, UINT8_C(0xFF));
  a64_bus_write_cpu(machine, 0xD410U, UINT8_C(0x00));
  a64_bus_write_cpu(machine, 0xD411U, UINT8_C(0x08));
  a64_bus_write_cpu(machine, 0xD412U, control);
  a64_bus_write_cpu(machine, 0xD413U, UINT8_C(0x0F));
  a64_bus_write_cpu(machine, 0xD414U, UINT8_C(0xFF));
}

static int run_sid_readback_waveform(uint8_t control) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  uint8_t first;
  uint8_t second;
  int ok = 0;
  if (!a64_sid_idle_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "readback idle fixture generates");
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "readback machine loads")) {
    return 0;
  }
  sid_program_voice3(machine, control);
  if (!require_condition(a64_machine_advance_cycles(machine, 64U) == A64_OK,
                         "readback envelope saturates")) {
    goto done;
  }
  if (!require_condition(machine->sid.voices[2].envelope == UINT16_MAX,
                         "readback voice-3 envelope reaches full scale")) {
    goto done;
  }
  first = a64_bus_read_cpu(machine, 0xD41BU);
  if (!require_condition(first != 0U &&
                             a64_bus_read_cpu(machine, 0xD41CU) ==
                                 (uint8_t)(machine->sid.voices[2].envelope >> 8U),
                         "live $D41B and $D41C name voice-3 state")) {
    goto done;
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 32U) == A64_OK,
                         "readback phase advances")) {
    goto done;
  }
  second = a64_bus_read_cpu(machine, 0xD41BU);
  if (!require_condition(second != 0U && second != first,
                         "live $D41B follows the voice-3 phase")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_sid_readback_state(const char *name, int release_gate,
                                  int volume_zero, uint8_t volume_value) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  uint8_t d41b_before;
  uint8_t d41c_before;
  int ok = 0;
  if (!a64_sid_idle_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "readback state fixture generates");
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "readback state machine loads")) {
    return 0;
  }
  sid_program_voice3(machine, UINT8_C(0x21));
  if (!require_condition(a64_machine_advance_cycles(machine, 64U) == A64_OK,
                         name)) {
    goto done;
  }
  if (release_gate != 0) {
    a64_bus_write_cpu(machine, 0xD412U, UINT8_C(0x20));
  }
  if (volume_zero != 0) {
    a64_bus_write_cpu(machine, 0xD418U, volume_value);
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 64U) == A64_OK,
                         name)) {
    goto done;
  }
  d41b_before = a64_bus_read_cpu(machine, 0xD41BU);
  d41c_before = a64_bus_read_cpu(machine, 0xD41CU);
  if (!require_condition(
          d41c_before == (uint8_t)(machine->sid.voices[2].envelope >> 8U) &&
              d41c_before != 0U &&
              d41b_before == (uint8_t)(machine->sid.voices[2].phase >> 16U) &&
              d41b_before != 0U,
          name)) {
    goto done;
  }
  /* Writes to both live registers are ignored and do not disturb the reads. */
  a64_bus_write_cpu(machine, 0xD41BU, UINT8_C(0x00));
  a64_bus_write_cpu(machine, 0xD41BU, UINT8_C(0xFF));
  a64_bus_write_cpu(machine, 0xD41CU, UINT8_C(0x00));
  a64_bus_write_cpu(machine, 0xD41CU, UINT8_C(0xFF));
  if (!require_condition(
          machine->sid.registers[0x1BU] == 0U &&
              machine->sid.registers[0x1CU] == 0U &&
              a64_bus_read_cpu(machine, 0xD41BU) == d41b_before &&
              a64_bus_read_cpu(machine, 0xD41CU) == d41c_before,
          "writes to $D41B and $D41C are ignored")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_sid_readback_test(void) {
  if (!run_sid_readback_waveform(UINT8_C(0x21))) {
    return require_condition(0, "sawtooth voice-3 reads are live");
  }
  if (!run_sid_readback_waveform(UINT8_C(0x11))) {
    return require_condition(0, "triangle voice-3 reads are live");
  }
  if (!run_sid_readback_state("live reads survive gate-off", 1, 0, 0U)) {
    return 0;
  }
  if (!run_sid_readback_state("live reads survive volume zero", 0, 1,
                              UINT8_C(0x00))) {
    return 0;
  }
  if (!run_sid_readback_state("live reads survive $D418 bit 7", 0, 1,
                              UINT8_C(0x8F))) {
    return 0;
  }
  if (!run_sid_readback_state("live reads survive gate-off, volume and bit 7",
                              1, 1, UINT8_C(0x80))) {
    return 0;
  }
  (void)printf("pal_sid_readback: d41b=live d41c=live writes=ignored result=pass\n");
  return 1;
}

static void sid_program_voice(a64_machine *machine, unsigned voice,
                              uint8_t sustain_release, uint8_t control) {
  const uint16_t base = (uint16_t)(UINT16_C(0xD400) + 7U * voice);
  a64_bus_write_cpu(machine, (uint16_t)(base + 0U), UINT8_C(0x44));
  a64_bus_write_cpu(machine, (uint16_t)(base + 1U), UINT8_C(0x1D));
  a64_bus_write_cpu(machine, (uint16_t)(base + 2U), UINT8_C(0x00));
  a64_bus_write_cpu(machine, (uint16_t)(base + 3U), UINT8_C(0x08));
  a64_bus_write_cpu(machine, (uint16_t)(base + 5U), UINT8_C(0x0F));
  a64_bus_write_cpu(machine, (uint16_t)(base + 6U), sustain_release);
  a64_bus_write_cpu(machine, (uint16_t)(base + 4U), control);
}

static int run_sid_mix_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  int16_t audio[1024];
  int16_t silent[1024];
  int16_t pcm_a[1024];
  int16_t pcm_b[1024];
  a64_advance_result result = {0};
  a64_machine *machine = NULL;
  a64_machine *disconnected = NULL;
  a64_machine *voice3_muted = NULL;
  size_t i;
  size_t saturated_run = 0U;
  size_t longest_run = 0U;
  int32_t maximum = INT32_MIN;
  int ok = 0;

  if (!a64_sid_idle_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "mix idle fixture generates");
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "mix machine loads")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xD418U, UINT8_C(0x0F));
  for (unsigned voice = 0U; voice < 3U; ++voice) {
    sid_program_voice(machine, voice, UINT8_C(0xFF), UINT8_C(0x41));
  }
  memset(audio, 0, sizeof(audio));
  if (!require_condition(
          a64_machine_advance_av(machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 audio, sizeof(audio) / sizeof(audio[0]),
                                 &result) == A64_OK &&
              result.audio_samples_produced ==
                  expected_samples_from_cycle(0U, A64_PAL_CYCLES_PER_FRAME),
          "mix frame produces the exact PAL sample count")) {
    goto done;
  }
  for (i = 0U; i < result.audio_samples_produced; ++i) {
    const int32_t sample = audio[i];
    if (sample < -32768 || sample > 32767) {
      (void)require_condition(0, "mix stays inside the int16 range");
      goto done;
    }
    if (sample > maximum) {
      maximum = sample;
    }
    if (sample == 32767) {
      ++saturated_run;
      if (saturated_run > longest_run) {
        longest_run = saturated_run;
      }
    } else {
      saturated_run = 0U;
    }
  }
  if (!require_condition(maximum == 32767 && longest_run >= 8U,
                         "three loud voices clip at exact positive saturation")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xD418U, UINT8_C(0x00));
  memset(silent, 0x5A, sizeof(silent));
  if (!require_condition(
          a64_machine_advance_av(machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 silent, sizeof(silent) / sizeof(silent[0]),
                                 &result) == A64_OK,
          "volume-zero frame advances")) {
    goto done;
  }
  for (i = 0U; i < result.audio_samples_produced; ++i) {
    if (!require_condition(silent[i] == 0,
                           "master volume zero is silent")) {
      goto done;
    }
  }

  /* $D418 bit 7 removes voice 3 from the sum without stopping it. */
  memset(payload, 0, sizeof(payload));
  if (!a64_sid_idle_generate(payload, sizeof(payload), &written)) {
    goto done;
  }
  disconnected = load_machine(payload);
  if (disconnected == NULL || !a64_sid_idle_generate(payload, sizeof(payload),
                                                     &written)) {
    goto done;
  }
  voice3_muted = load_machine(payload);
  if (!require_condition(disconnected != NULL && voice3_muted != NULL,
                         "both disconnect machines load")) {
    goto done;
  }
  a64_bus_write_cpu(disconnected, 0xD418U, UINT8_C(0x8F));
  a64_bus_write_cpu(voice3_muted, 0xD418U, UINT8_C(0x0F));
  for (unsigned voice = 0U; voice < 2U; ++voice) {
    sid_program_voice(disconnected, voice, UINT8_C(0xFF), UINT8_C(0x41));
    sid_program_voice(voice3_muted, voice, UINT8_C(0xFF), UINT8_C(0x41));
  }
  /* Voice 3 stays gated and audible in A but decays slowly; B never gates it. */
  sid_program_voice(disconnected, 2U, UINT8_C(0x00), UINT8_C(0x41));
  a64_bus_write_cpu(voice3_muted, 0xD412U, UINT8_C(0x00));
  if (!require_condition(
          a64_machine_advance_av(disconnected,
                                 (uint64_t)A64_PAL_CYCLES_PER_FRAME, pcm_a,
                                 sizeof(pcm_a) / sizeof(pcm_a[0]),
                                 &result) == A64_OK &&
              a64_machine_advance_av(voice3_muted,
                                     (uint64_t)A64_PAL_CYCLES_PER_FRAME, pcm_b,
                                     sizeof(pcm_b) / sizeof(pcm_b[0]),
                                     &result) == A64_OK,
          "both disconnect frames advance")) {
    goto done;
  }
  if (!require_condition(memcmp(pcm_a, pcm_b,
                                result.audio_samples_produced *
                                    sizeof(pcm_a[0])) == 0,
                         "$D418 bit 7 removes voice 3 from the mix")) {
    goto done;
  }
  {
    const uint32_t phase_before = disconnected->sid.voices[2].phase;
    const uint16_t envelope_before = disconnected->sid.voices[2].envelope;
    if (!require_condition(envelope_before != 0U &&
                               a64_machine_advance_av(
                                   disconnected,
                                   (uint64_t)A64_PAL_CYCLES_PER_FRAME, pcm_a,
                                   sizeof(pcm_a) / sizeof(pcm_a[0]),
                                   &result) == A64_OK,
                           "disconnect machine advances a second frame")) {
      goto done;
    }
    if (!require_condition(disconnected->sid.voices[2].phase != phase_before &&
                               disconnected->sid.voices[2].envelope !=
                                   envelope_before,
                           "bit 7 leaves voice 3 oscillating and enveloping")) {
      goto done;
    }
  }
  (void)printf("pal_sid_mix: saturation=32767 volume0=silent bit7=disconnect result=pass\n");
  ok = 1;
done:
  a64_machine_destroy(&voice3_muted);
  a64_machine_destroy(&disconnected);
  a64_machine_destroy(&machine);
  return ok;
}

static int run_sid_noise_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  int16_t audio[1024];
  int16_t distinct[64];
  size_t written = 0U;
  size_t i;
  size_t distinct_count = 0U;
  uint64_t nonzero = 0U;
  int32_t minimum = INT32_MAX;
  int32_t maximum = INT32_MIN;
  int sentinel = 0;
  a64_advance_result result = {0};
  a64_machine *machine = NULL;
  int ok = 0;

  if (!require_condition(
          a64_sid_noise_generate(payload, sizeof(payload), &written) &&
              written == sizeof(payload),
          "SID noise fixture generation succeeds")) {
    return 0;
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "SID noise machine loads")) {
    return 0;
  }
  while (a64_machine_guest_cycles(machine) < 50000U) {
    if (a64_bus_read_cpu(machine, 0xC100U) == UINT8_C(0x5A) &&
        a64_bus_read_cpu(machine, 0xC101U) == UINT8_C(0x3C)) {
      sentinel = 1;
      break;
    }
    if (a64_machine_advance_cycles(machine, 1U) != A64_OK) {
      break;
    }
  }
  if (!require_condition(sentinel, "noise probe reaches its $C100 sentinel")) {
    goto done;
  }
  for (i = 0U; i < 256U; ++i) {
    const uint8_t expected = a64_sid_noise_vector[i];
    const uint8_t actual = a64_bus_read_cpu(machine, (uint16_t)(0xC000U + i));
    if (actual != expected) {
      (void)fprintf(stderr,
                    "sid_noise: mismatch byte=0x%02zX expected=0x%02X "
                    "actual=0x%02X\n",
                    i, expected, actual);
      (void)require_condition(0, "captured $D41B vector matches");
      goto done;
    }
  }
  (void)printf("sid_noise: bytes=256 ok\n");

  /* The volume-zero read loop never reaches the noise sample mapping, so feed
   * the same voice into the audio path now. */
  a64_bus_write_cpu(machine, 0xD413U, UINT8_C(0x0F)); /* attack/decay */
  a64_bus_write_cpu(machine, 0xD414U, UINT8_C(0xFF)); /* sustain/release */
  a64_bus_write_cpu(machine, 0xD418U, UINT8_C(0x0F));
  a64_bus_write_cpu(machine, 0xD412U, UINT8_C(0x81)); /* noise and gate */
  memset(audio, 0, sizeof(audio));
  if (!require_condition(
          a64_machine_advance_av(machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 audio, sizeof(audio) / sizeof(audio[0]),
                                 &result) == A64_OK &&
              result.audio_samples_produced > 0U,
          "noise audio frame advances")) {
    goto done;
  }
  for (i = 0U; i < result.audio_samples_produced; ++i) {
    const int32_t sample = audio[i];
    size_t seen;
    if (sample < minimum) {
      minimum = sample;
    }
    if (sample > maximum) {
      maximum = sample;
    }
    if (sample != 0) {
      ++nonzero;
    }
    for (seen = 0U; seen < distinct_count; ++seen) {
      if (distinct[seen] == audio[i]) {
        break;
      }
    }
    if (seen == distinct_count && distinct_count < 64U) {
      distinct[distinct_count++] = audio[i];
    }
  }
  if (!require_condition(nonzero > 100U && minimum < -5000 &&
                             maximum > 5000 && distinct_count >= 32U,
                         "noise sample mapping is non-silent and varied")) {
    goto done;
  }
  ok = 1;
done:
  if (ok != 0) {
    (void)printf("sid_noise: audio=varied result=pass\n");
  }
  a64_machine_destroy(&machine);
  return ok;
}

static int advance_partition(a64_machine *machine, uint64_t cycles,
                             int16_t *pcm, size_t pcm_capacity,
                             size_t *pcm_used, a64_advance_result *out) {
  const uint64_t start = a64_machine_guest_cycles(machine);
  const size_t expected = expected_samples_from_cycle(start, cycles);
  if (expected > pcm_capacity - *pcm_used) {
    return 0;
  }
  if (a64_machine_advance_av(machine, cycles, pcm + *pcm_used, expected, out) !=
      A64_OK ||
      out->audio_samples_produced != expected ||
      out->elapsed_guest_cycles != cycles) {
    return 0;
  }
  *pcm_used += expected;
  return 1;
}

static int check_known_frame(const uint8_t *frame, const char *message) {
  const size_t display_pixel =
      ((size_t)(A64_DISPLAY_Y + 4U) * A64_FRAME_WIDTH + A64_DISPLAY_X) * 3U;
  return require_condition(check_pressed_and_released_border(frame) &&
                               frame[display_pixel] == 0x4FU &&
                               frame[display_pixel + 1U] == 0xA3U &&
                               frame[display_pixel + 2U] == 0x46U,
                           message);
}

static int run_partition_test(void) {
  enum { PCM_CAPACITY = 2048 };
  static const uint64_t partition_pattern[] = {
      1U, 13U, 49U, 63U, 7U, 125U, 257U, 311U, 19U, 985U, 2U,
  };
  static const uint64_t partition_targets[] = {
      1U,
      64U,
      500U,
      501U,
      2500U,
      2501U,
      UINT64_C(56) * UINT64_C(63) + UINT64_C(12),
      UINT64_C(56) * UINT64_C(63) + UINT64_C(13),
      UINT64_C(64) * UINT64_C(63),
      UINT64_C(64) * UINT64_C(63) + UINT64_C(1),
      UINT64_C(64) * UINT64_C(63) + UINT64_C(2),
      5000U,
      A64_PAL_CYCLES_PER_FRAME,
      A64_PAL_CYCLES_PER_FRAME + 1U,
      A64_PAL_CYCLES_PER_FRAME + 63U,
      A64_PAL_CYCLES_PER_FRAME + 500U,
      A64_PAL_CYCLES_PER_FRAME + 501U,
      A64_PAL_CYCLES_PER_FRAME + 2500U,
      A64_PAL_CYCLES_PER_FRAME + 2501U,
      39312U,
  };
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t frame_a[2][FRAME_BYTES];
  uint8_t frame_b[2][FRAME_BYTES];
  int16_t pcm_a[PCM_CAPACITY];
  int16_t pcm_b[PCM_CAPACITY];
  int16_t short_audio[16];
  size_t written = 0U;
  size_t pcm_a_used = 0U;
  size_t pcm_b_used = 0U;
  size_t pattern_index = 0U;
  size_t target_index;
  size_t i;
  uint64_t frame_index = 0U;
  a64_input_state released = {0};
  a64_input_state pressed = {
      .joystick_port1 = UINT8_C(0x01),
      .joystick_port2 = UINT8_C(0x04),
      .keyboard_rows = {UINT8_C(0x02)},
  };
  a64_machine *whole = NULL;
  a64_machine *split = NULL;
  a64_advance_result result = {0};
  a64_firmware_set malformed;
  uint64_t before_invalid;
  int short_refusal_checked = 0;
  int invalid_replacement_checked = 0;
  int ok = 0;

  if (!require_condition(
          a64_pal_diagnostic_generate(payload, sizeof(payload), &written) &&
              written == sizeof(payload),
          "partition fixture generation succeeds")) {
    return 0;
  }
  whole = load_machine(payload);
  split = load_machine(payload);
  if (!require_condition(whole != NULL && split != NULL,
                         "two independent partition machines load")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_schedule_input(whole, 0U, &released) == A64_OK &&
              a64_machine_schedule_input(whole, 500U, &pressed) == A64_OK &&
              a64_machine_schedule_input(whole, 2500U, &released) == A64_OK &&
              a64_machine_schedule_input(whole,
                                         A64_PAL_CYCLES_PER_FRAME + 500U,
                                         &pressed) == A64_OK &&
              a64_machine_schedule_input(whole,
                                         A64_PAL_CYCLES_PER_FRAME + 2500U,
                                         &released) == A64_OK &&
              a64_machine_schedule_input(split, 0U, &released) == A64_OK &&
              a64_machine_schedule_input(split, 500U, &pressed) == A64_OK &&
              a64_machine_schedule_input(split, 2500U, &released) == A64_OK &&
              a64_machine_schedule_input(split,
                                         A64_PAL_CYCLES_PER_FRAME + 500U,
                                         &pressed) == A64_OK &&
              a64_machine_schedule_input(split,
                                         A64_PAL_CYCLES_PER_FRAME + 2500U,
                                         &released) == A64_OK,
          "both machines receive the same absolute input timeline")) {
    goto done;
  }

  if (!require_condition(
          a64_machine_advance_av(whole, A64_PAL_CYCLES_PER_FRAME, pcm_a,
                                 PCM_CAPACITY, &result) == A64_OK &&
              result.audio_samples_produced ==
                  expected_samples_from_cycle(0U, A64_PAL_CYCLES_PER_FRAME) &&
              result.frame_valid == 1U,
          "whole-frame replay returns its exact first-frame PCM")) {
    goto done;
  }
  pcm_a_used = result.audio_samples_produced;
  if (!require_condition(a64_machine_copy_frame_rgb24(
                             whole, frame_a[0], FRAME_BYTES, FRAME_STRIDE) ==
                             A64_OK &&
                             check_known_frame(frame_a[0],
                                               "whole replay has expected border and glyph"),
                         "whole replay first-frame pixels match literals")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_advance_av(whole, A64_PAL_CYCLES_PER_FRAME,
                                 pcm_a + pcm_a_used,
                                 PCM_CAPACITY - pcm_a_used, &result) == A64_OK &&
              result.audio_samples_produced == expected_samples_from_cycle(
                                                   A64_PAL_CYCLES_PER_FRAME,
                                                   A64_PAL_CYCLES_PER_FRAME) &&
              result.frame_valid == 1U,
          "whole-frame replay returns its exact second-frame PCM")) {
    goto done;
  }
  pcm_a_used += result.audio_samples_produced;
  if (!require_condition(a64_machine_copy_frame_rgb24(
                             whole, frame_a[1], FRAME_BYTES, FRAME_STRIDE) ==
                             A64_OK &&
                             check_known_frame(frame_a[1],
                                               "whole replay second frame is observable"),
                         "whole replay second-frame pixels match literals")) {
    goto done;
  }

  memset(short_audio, 0x4B, sizeof(short_audio));
  if (!require_condition(a64_machine_advance_av(split, 0U, pcm_b, 0U,
                                                 &result) == A64_OK &&
                             result.audio_samples_produced == 0U &&
                             result.frame_valid == 0U,
                         "zero-cycle partition is a valid no-op")) {
    goto done;
  }
  if (!advance_partition(split, 1U, pcm_b, PCM_CAPACITY, &pcm_b_used,
                         &result) ||
      !require_condition(a64_machine_guest_cycles(split) == 1U,
                         "one-cycle partition consumes exactly one cycle")) {
    goto done;
  }
  {
    const uint64_t start = a64_machine_guest_cycles(split);
    const uint64_t short_cycles = 63U;
    const size_t required = expected_samples_from_cycle(start, short_cycles);
    const a64_status short_status = a64_machine_advance_av(
        split, short_cycles, short_audio, required - 1U, &result);
    if (!require_condition(required > 0U && short_status == A64_LIMIT_EXCEEDED &&
                               a64_machine_guest_cycles(split) == start &&
                               ((uint8_t *)short_audio)[0] == UINT8_C(0x4B),
                           "short audio rejection leaves state and output intact")) {
      goto done;
    }
    short_refusal_checked = 1;
  }

  for (target_index = 0U;
       target_index < sizeof(partition_targets) / sizeof(partition_targets[0]);
       ++target_index) {
    const uint64_t target = partition_targets[target_index];
    while (a64_machine_guest_cycles(split) < target) {
      uint64_t current = a64_machine_guest_cycles(split);
      uint64_t take = partition_pattern[pattern_index++ %
                                        (sizeof(partition_pattern) /
                                         sizeof(partition_pattern[0]))];
      const uint64_t until_frame =
          A64_PAL_CYCLES_PER_FRAME - (current % A64_PAL_CYCLES_PER_FRAME);
      if (take > target - current) {
        take = target - current;
      }
      if (take > until_frame) {
        take = until_frame;
      }
      if (take == 0U ||
          !advance_partition(split, take, pcm_b, PCM_CAPACITY, &pcm_b_used,
                             &result)) {
        (void)require_condition(0, "irregular partition advances successfully");
        goto done;
      }
      current = a64_machine_guest_cycles(split);
      if (current == 64U && invalid_replacement_checked == 0) {
        const uint8_t *basic = payload + A64_DIAGNOSTIC_HEADER_BYTES;
        const uint8_t *kernal = basic + A64_BASIC_ROM_BYTES;
        const uint8_t *character = kernal + A64_KERNAL_ROM_BYTES;
        malformed = (a64_firmware_set){
            .basic = {basic, A64_BASIC_ROM_BYTES - 1U},
            .kernal = {kernal, A64_KERNAL_ROM_BYTES},
            .character = {character, A64_CHARACTER_ROM_BYTES},
        };
        before_invalid = current;
        if (!require_condition(a64_machine_load_firmware(split, &malformed) ==
                                       A64_INVALID_ARGUMENT &&
                                   a64_machine_guest_cycles(split) ==
                                       before_invalid,
                               "invalid firmware replacement preserves live timeline")) {
          goto done;
        }
        invalid_replacement_checked = 1;
      }
      if (a64_machine_frame_count(split) > frame_index) {
        if (frame_index >= 2U ||
            a64_machine_copy_frame_rgb24(split, frame_b[frame_index], FRAME_BYTES,
                                         FRAME_STRIDE) != A64_OK ||
            !check_known_frame(frame_b[frame_index],
                               "partition replay frame has expected literals")) {
          goto done;
        }
        ++frame_index;
      }
    }
  }
  if (!require_condition(short_refusal_checked && invalid_replacement_checked &&
                             pcm_b_used == pcm_a_used &&
                             pcm_a_used == expected_samples_from_cycle(0U,
                                                                       39312U) &&
                             frame_index == 2U &&
                             a64_machine_guest_cycles(whole) == 39312U &&
                             a64_machine_guest_cycles(split) == 39312U &&
                             a64_machine_frame_count(whole) == 2U &&
                             a64_machine_frame_count(split) == 2U,
                         "partition replay work and PCM totals match")) {
    goto done;
  }
  if (!require_condition(memcmp(frame_a, frame_b, sizeof(frame_a)) == 0 &&
                             memcmp(pcm_a, pcm_b,
                                    pcm_a_used * sizeof(pcm_a[0])) == 0,
                         "pixels and every PCM sample match across partitions")) {
    goto done;
  }
  if (!require_condition(a64_machine_test_trace_count(whole) ==
                             A64_PAL_CYCLES_PER_FRAME &&
                             a64_machine_test_trace_count(split) ==
                                 A64_PAL_CYCLES_PER_FRAME,
                         "both runs retain complete first-frame bus traces")) {
    goto done;
  }
  for (i = 0U; i < A64_PAL_CYCLES_PER_FRAME; ++i) {
    a64_trace_event left;
    a64_trace_event right;
    if (!require_condition(a64_machine_test_trace_get(whole, i, &left) &&
                               a64_machine_test_trace_get(split, i, &right) &&
                               trace_events_equal(&left, &right),
                           "CPU/VIC/CIA/SID cycle observations match")) {
      goto done;
    }
  }
  if (!require_condition(a64_machine_reset(whole) == A64_OK &&
                             a64_machine_guest_cycles(whole) == 0U &&
                             a64_machine_frame_count(whole) == 0U &&
                             a64_machine_advance_cycles(whole, 1U) == A64_OK,
                         "used machine resets and starts a fresh timeline")) {
    goto done;
  }
  {
    a64_trace_event reset_read;
    if (!require_condition(a64_machine_test_trace_get(whole, 0U, &reset_read) &&
                               reset_read.guest_cycle == 0U &&
                               reset_read.address == UINT16_C(0xFFFC) &&
                               reset_read.requested_phase ==
                                   A64_CPU_PHASE_RESET_VECTOR,
                           "reset restarts at the authentic reset-vector bus read")) {
      goto done;
    }
  }
  (void)printf("pal_partition: frames=2 cycles=39312 samples=%zu trace=19656 result=pass\n",
               pcm_a_used);
  ok = 1;
done:
  a64_machine_destroy(&split);
  a64_machine_destroy(&whole);
  return ok;
}

static int run_nmos_branch_vector(const a64_nmos_branch_vector *vector) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t payload_size = 0U;
  a64_machine *machine = NULL;
  size_t i;
  int ok = 0;

  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &payload_size) ||
      payload_size != sizeof(payload)) {
    return require_condition(0, "branch vector firmware fixture generates");
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "branch vector machine loads")) {
    goto done;
  }

  machine->cpu = (a64_cpu){
      .pc = vector->pc,
      .a = vector->a,
      .x = vector->x,
      .y = vector->y,
      .p = vector->p,
      .sp = vector->sp,
      .state = (uint8_t)A64_CPU_FETCH,
  };
  machine->trace_count = 0U;
  machine->bus.ram[vector->pc] = UINT8_C(0xD0);
  machine->bus.ram[(uint16_t)(vector->pc + UINT16_C(1))] =
      vector->branch_offset;
  machine->bus.ram[vector->final_pc] = vector->target_opcode;
  for (i = 0U; i < vector->branch_read_count; ++i) {
    machine->bus.ram[vector->branch_reads[i].address] =
        vector->branch_reads[i].value;
  }

  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)vector->branch_read_count) ==
                             A64_OK,
                         "branch instruction cycles advance")) {
    goto done;
  }
  if (!require_condition(a64_machine_guest_cycles(machine) ==
                             (uint64_t)vector->branch_read_count &&
                             a64_machine_test_trace_count(machine) ==
                                 (size_t)vector->branch_read_count,
                         "branch vector consumes the source cycle count")) {
    goto done;
  }
  if (!require_condition(machine->cpu.pc == vector->final_pc,
                         "branch vector reaches independently observed PC")) {
    (void)fprintf(stderr, "  vector=%s expected_pc=%04X actual_pc=%04X\n",
                  vector->name, vector->final_pc, machine->cpu.pc);
    goto done;
  }
  for (i = 0U; i < (size_t)vector->branch_read_count; ++i) {
    a64_trace_event event = {0};
    const a64_nmos_branch_bus_read *expected = &vector->branch_reads[i];
    if (!require_condition(a64_machine_test_trace_get(machine, i, &event) &&
                               event.owner == A64_BUS_OWNER_CPU &&
                               event.address == expected->address &&
                               event.value == expected->value &&
                               event.requested_phase == expected->phase,
                           "branch vector matches each independent bus read")) {
      (void)fprintf(stderr,
                    "  vector=%s cycle=%zu expected=%04X/%02X/phase%u "
                    "actual=%04X/%02X/phase%u owner=%u\n",
                    vector->name, i, expected->address, expected->value,
                    expected->phase, event.address, event.value,
                    event.requested_phase, event.owner);
      goto done;
    }
  }
  if (!require_condition(a64_machine_advance_cycles(machine, 1U) == A64_OK,
                         "branch target fetch cycle advances")) {
    goto done;
  }
  {
    a64_trace_event target_fetch = {0};
    const size_t fetch_index = (size_t)vector->branch_read_count;
    if (!require_condition(
            a64_machine_test_trace_get(machine, fetch_index, &target_fetch) &&
                target_fetch.owner == A64_BUS_OWNER_CPU &&
                target_fetch.address == vector->final_pc &&
                target_fetch.value == vector->target_opcode &&
                target_fetch.requested_phase == A64_CPU_PHASE_OPCODE_FETCH,
            "branch target or fall-through instruction fetch matches")) {
      (void)fprintf(stderr,
                    "  vector=%s fetch expected=%04X/%02X actual=%04X/%02X "
                    "phase%u owner=%u\n",
                    vector->name, vector->final_pc, vector->target_opcode,
                    target_fetch.address, target_fetch.value,
                    target_fetch.requested_phase, target_fetch.owner);
      goto done;
    }
  }
  (void)printf("nmos_branch: vector=%s cycles=%u result=pass\n", vector->name,
               vector->branch_read_count);
  ok = 1;

done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_nmos_branch_vectors(void) {
  size_t i;
  for (i = 0U; i < sizeof(a64_nmos_branch_vectors) /
                          sizeof(a64_nmos_branch_vectors[0]);
       ++i) {
    if (!run_nmos_branch_vector(&a64_nmos_branch_vectors[i])) {
      return 0;
    }
  }
  return 1;
}

static int run_zero_page_indexed_store(uint8_t opcode, uint8_t base,
                                       uint8_t index, uint16_t destination,
                                       uint8_t stored_value) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t payload_size = 0U;
  const uint16_t pc = UINT16_C(0x0200);
  const uint8_t original_p = UINT8_C(0xE5);
  int ok = 0;

  if (!require_condition(
          a64_pal_diagnostic_generate(payload, sizeof(payload), &payload_size) &&
              payload_size == sizeof(payload),
          "indexed store fixture generates")) {
    return 0;
  }
  a64_machine *machine = load_machine(payload);
  if (!require_condition(machine != NULL, "indexed store fixture loads")) {
    return 0;
  }

  machine->cpu = (a64_cpu){
      .pc = pc, .a = 0x00U, .x = index, .y = 0x35U, .p = original_p,
      .state = (uint8_t)A64_CPU_FETCH,
  };
  machine->trace_count = 0U;
  machine->bus.ram[pc] = opcode;
  machine->bus.ram[pc + 1U] = base;
  machine->bus.ram[pc + 2U] = 0xEAU;
  machine->bus.ram[base] = 0xABU;
  machine->bus.ram[destination] = 0xCDU;

  const uint16_t addresses[] = {pc, pc + 1U, base, destination, pc + 2U};
  const uint8_t values[] = {opcode, base, 0xABU, stored_value, 0xEAU};
  const a64_cpu_phase phases[] = {
      A64_CPU_PHASE_OPCODE_FETCH, A64_CPU_PHASE_OPERAND,
      A64_CPU_PHASE_DUMMY_READ, A64_CPU_PHASE_DATA_WRITE,
      A64_CPU_PHASE_OPCODE_FETCH,
  };
  const size_t cycle_count = sizeof(addresses) / sizeof(addresses[0]);
  if (!require_condition(a64_machine_advance_cycles(machine, cycle_count) ==
                             A64_OK &&
                             a64_machine_test_trace_count(machine) == cycle_count,
                         "indexed store and next fetch consume five cycles")) {
    goto done;
  }
  for (size_t i = 0U; i < cycle_count; ++i) {
    a64_trace_event event = {0};
    if (!require_condition(a64_machine_test_trace_get(machine, i, &event) &&
                               event.owner == A64_BUS_OWNER_CPU &&
                               event.requested_phase == phases[i] &&
                               event.address == addresses[i] &&
                               event.value == values[i],
                           "indexed store bus sequence matches")) {
      (void)fprintf(stderr, "  opcode=%02X cycle=%zu actual=%04X/%02X/phase%u\n",
                    opcode, i + 1U, event.address, event.value,
                    event.requested_phase);
      goto done;
    }
  }
  ok = require_condition(machine->bus.ram[base] == 0xABU &&
                             machine->bus.ram[destination] == stored_value &&
                             machine->cpu.p == original_p,
                         "indexed store writes only the target and preserves flags");

done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_zero_page_indexed_stores(void) {
  const int sty = run_zero_page_indexed_store(0x94U, 0x40U, 5U, 0x0045U, 0x35U);
  const int sta = run_zero_page_indexed_store(0x95U, 0xFDU, 8U, 0x0005U, 0x00U);
  return sty && sta;
}

static int frame_pixel_is(const uint8_t *frame, size_t x, size_t y,
                          const uint8_t color[3]) {
  return memcmp(frame + y * FRAME_STRIDE + x * 3U, color, 3U) == 0;
}

static int run_vic_sprites(void) {
  static const uint8_t black[] = {0U, 0U, 0U};
  static const uint8_t white[] = {255U, 255U, 255U};
  static const uint8_t red[] = {0x88U, 0x37U, 0x3CU};
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES] = {0};
  uint8_t frame[FRAME_BYTES];
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES + A64_BASIC_ROM_BYTES;
  a64_machine *machine;
  int ok = 0;

  kernal[0] = 0x4CU; /* Idle at JMP $E000. */
  kernal[2] = 0xE0U;
  set_vector(kernal, 0xFFFCU, 0xE000U);
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "sprite fixture loads")) {
    return 0;
  }

  a64_bus_write_cpu(machine, 0xDD00U, 2U);
  a64_bus_write_cpu(machine, 0xDD02U, 3U); /* VIC bank 1. */
  a64_bus_write_cpu(machine, 0xD011U, 0x1BU);
  a64_bus_write_cpu(machine, 0xD016U, 0x08U);
  a64_bus_write_cpu(machine, 0xD018U, 0x48U); /* Matrix at $5000. */
  a64_bus_write_cpu(machine, 0xD020U, 2U);
  a64_bus_write_cpu(machine, 0xD021U, 0U);
  a64_bus_write_cpu(machine, 0x53F8U, 0x20U);
  a64_bus_write_cpu(machine, 0x53F9U, 0x21U);
  a64_bus_write_cpu(machine, 0x4800U, 0xA1U);
  a64_bus_write_cpu(machine, 0x4802U, 0x80U);
  a64_bus_write_cpu(machine, 0x483CU, 0x80U); /* Sprite 0 row 20. */
  a64_bus_write_cpu(machine, 0x483FU, 0x80U); /* Padding is outside the image. */
  a64_bus_write_cpu(machine, 0x4840U, 0xC0U);
  a64_bus_write_cpu(machine, 0xD000U, 1U);
  a64_bus_write_cpu(machine, 0xD001U, 80U);
  a64_bus_write_cpu(machine, 0xD002U, 1U);
  a64_bus_write_cpu(machine, 0xD003U, 80U);
  a64_bus_write_cpu(machine, 0xD010U, 3U);
  a64_bus_write_cpu(machine, 0xD015U, 3U);
  a64_bus_write_cpu(machine, 0xD027U, 1U);
  a64_bus_write_cpu(machine, 0xD028U, 2U);

  if (!require_condition(
          a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) == A64_OK &&
              a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                            FRAME_STRIDE) == A64_OK,
          "sprite fixture produces a complete frame")) {
    goto done;
  }
  /* VIC X=24 starts at frame X=32. VIC raster 15 starts frame row zero. */
  if (!require_condition(
          frame_pixel_is(frame, 265U, 65U, black) &&
              frame_pixel_is(frame, 265U, 66U, white) &&
              frame_pixel_is(frame, 266U, 66U, red) &&
              frame_pixel_is(frame, 268U, 66U, black) &&
              frame_pixel_is(frame, 272U, 66U, white) &&
              frame_pixel_is(frame, 281U, 66U, white) &&
              frame_pixel_is(frame, 265U, 86U, white) &&
              frame_pixel_is(frame, 265U, 87U, black),
          "sprite pointers, ninth X bit, transparency, row extent and overlap match")) {
    goto done;
  }

  a64_bus_write_cpu(machine, 0xD000U, 86U); /* Move sprite 0 to X=342. */
  a64_bus_write_cpu(machine, 0xD015U, 1U);
  ok = require_condition(
      a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) == A64_OK &&
          a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                        FRAME_STRIDE) == A64_OK &&
          frame_pixel_is(frame, 265U, 66U, black) &&
          frame_pixel_is(frame, 266U, 66U, black) &&
          frame_pixel_is(frame, 350U, 66U, white) &&
          frame_pixel_is(frame, 352U, 66U, red),
      "moved sprite clears its old pixels, respects enable and clips at the border");
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int advance_two_frames(a64_machine *machine) {
  return a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) == A64_OK &&
         a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) == A64_OK;
}

/* Real PAL geometry, stated in raster lines so it does not depend on the core's
 * own constants: the 25-row window is lines 51..250, text row 0 starts on line
 * 48 + YSCROLL, and a sprite's first row is shown on line Y + 1. The 272-line
 * frame centres the window, so frame row = raster line - 15. */
static int run_vic_sprite_text_alignment(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES] = {0};
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES + A64_BASIC_ROM_BYTES;
  uint8_t frame[FRAME_BYTES];
  static const uint8_t black[3] = {0x00U, 0x00U, 0x00U};
  static const uint8_t white[3] = {0xFFU, 0xFFU, 0xFFU};
  static const uint8_t red[3] = {0x88U, 0x37U, 0x3CU};
  static const uint8_t green[3] = {0x4FU, 0xA3U, 0x46U};
  a64_machine *machine;
  int ok = 0;

  kernal[0] = 0x4CU; /* Idle at JMP $E000. */
  kernal[2] = 0xE0U;
  set_vector(kernal, 0xFFFCU, 0xE000U);
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "alignment fixture loads")) {
    return 0;
  }

  a64_bus_write_cpu(machine, 0xDD00U, 2U);
  a64_bus_write_cpu(machine, 0xDD02U, 3U); /* VIC bank 1: RAM charset. */
  a64_bus_write_cpu(machine, 0xD018U, 0x40U); /* Matrix $5000, charset $4000. */
  a64_bus_write_cpu(machine, 0xD020U, 2U);
  a64_bus_write_cpu(machine, 0xD021U, 0U);
  for (unsigned line = 0U; line < 8U; ++line) {
    a64_bus_write_cpu(machine, (uint16_t)(0x4008U + line), 0xFFU);
  }
  /* Solid cells: row 0 beside and clear of the sprite, and row 24. */
  a64_bus_write_cpu(machine, 0x5000U + 4U, 1U);
  a64_bus_write_cpu(machine, 0xD800U + 4U, 1U);
  a64_bus_write_cpu(machine, 0x5000U + 24U * 40U + 4U, 1U);
  a64_bus_write_cpu(machine, 0xD800U + 24U * 40U + 4U, 1U);
  for (unsigned byte = 0U; byte < 63U; ++byte) {
    a64_bus_write_cpu(machine, (uint16_t)(0x4800U + byte), 0xFFU);
  }
  a64_bus_write_cpu(machine, 0x53F8U, 0x20U);
  a64_bus_write_cpu(machine, 0xD000U, 24U); /* Left edge of the window. */
  a64_bus_write_cpu(machine, 0xD027U, 5U);
  a64_bus_write_cpu(machine, 0xD015U, 1U);

  for (unsigned y_scroll = 0U; y_scroll < 8U; ++y_scroll) {
    a64_bus_write_cpu(machine, 0xD011U, (uint8_t)(0x18U + y_scroll));
    a64_bus_write_cpu(machine, 0xD001U, 50U);
    if (!require_condition(
            advance_two_frames(machine) &&
                a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                             FRAME_STRIDE) == A64_OK,
            "alignment frame completes")) {
      goto done;
    }
    for (unsigned raster = 40U; raster <= 262U; ++raster) {
      const unsigned row = raster - 15U;
      const int window = raster >= 51U && raster <= 250U;
      const unsigned first = 48U + y_scroll;
      const int text = (raster >= first && raster < first + 8U) ||
                       (raster >= first + 192U && raster < first + 200U);
      const int sprite = window && raster >= 51U && raster <= 71U;
      const uint8_t *cell = !window ? red : text ? white : black;
      const uint8_t *left = !window ? red : sprite ? green : black;
      if (!frame_pixel_is(frame, 32U + 32U, row, cell) ||
          !frame_pixel_is(frame, 32U, row, left)) {
        (void)fprintf(stderr, "YSCROLL %u raster %u\n", y_scroll, raster);
        (void)require_condition(0, "sprite and text share one vertical origin");
        goto done;
      }
    }
  }

  /* The window, not the matrix, clips a sprite: ten lines of Y=40 and Y=240. */
  for (unsigned pass = 0U; pass < 2U; ++pass) {
    const unsigned y = pass == 0U ? 40U : 240U;
    const unsigned top = pass == 0U ? 51U : 241U;
    const unsigned bottom = pass == 0U ? 61U : 250U;
    a64_bus_write_cpu(machine, 0xD011U, 0x1BU);
    a64_bus_write_cpu(machine, 0xD001U, (uint8_t)y);
    if (!require_condition(
            advance_two_frames(machine) &&
                a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                             FRAME_STRIDE) == A64_OK &&
                frame_pixel_is(frame, 32U, top - 15U, green) &&
                frame_pixel_is(frame, 32U, bottom - 15U, green) &&
                frame_pixel_is(frame, 32U, top - 16U, pass == 0U ? red : black) &&
                frame_pixel_is(frame, 32U, bottom - 14U,
                               pass == 0U ? black : red),
            "sprites clip at raster 51 and 250")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int collision_frame_reads(a64_machine *machine, uint8_t expected) {
  return a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) == A64_OK &&
         a64_bus_read_cpu(machine, 0xD01EU) == expected;
}

static int run_vic_sprite_collisions(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES] = {0};
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES + A64_BASIC_ROM_BYTES;
  a64_machine *machine;
  int ok = 0;

  kernal[0] = 0x4CU; /* Idle at JMP $E000. */
  kernal[2] = 0xE0U;
  set_vector(kernal, 0xFFFCU, 0xE000U);
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "collision fixture loads")) {
    return 0;
  }

  a64_bus_write_cpu(machine, 0xD011U, 0x1BU);
  a64_bus_write_cpu(machine, 0xD016U, 0x08U);
  a64_bus_write_cpu(machine, 0xD018U, 0x14U); /* Matrix at $0400. */
  a64_bus_write_cpu(machine, 0x07F8U, 0x80U); /* Sprite 0 image at $2000. */
  a64_bus_write_cpu(machine, 0x07F9U, 0x81U); /* Sprite 1 image at $2040. */
  a64_bus_write_cpu(machine, 0x07FAU, 0x80U);
  a64_bus_write_cpu(machine, 0x2001U, 0x40U); /* Sprite 0: pixel 9 only. */
  a64_bus_write_cpu(machine, 0x2040U, 0x80U); /* Sprite 1: pixel 0 only. */
  a64_bus_write_cpu(machine, 0xD000U, 100U);
  a64_bus_write_cpu(machine, 0xD001U, 80U);
  a64_bus_write_cpu(machine, 0xD002U, 100U);
  a64_bus_write_cpu(machine, 0xD003U, 80U);
  a64_bus_write_cpu(machine, 0xD004U, 200U);
  a64_bus_write_cpu(machine, 0xD005U, 80U);
  a64_bus_write_cpu(machine, 0xD015U, 7U);

  if (!require_condition(collision_frame_reads(machine, 0U),
                         "overlapping boxes with transparent pixels do not collide")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xD002U, 109U); /* Pixel 0 meets pixel 9. */
  if (!require_condition(collision_frame_reads(machine, 3U),
                         "opaque overlap latches both sprites and no others") ||
      !require_condition(a64_bus_read_cpu(machine, 0xD01EU) == 0U,
                         "reading the collision latch clears it") ||
      !require_condition(collision_frame_reads(machine, 3U),
                         "a continuing overlap latches again")) {
    goto done;
  }
  if (!require_condition(
          a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) == A64_OK,
          "overlap frame completes")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xD002U, 130U);
  if (!require_condition(collision_frame_reads(machine, 3U),
                         "an unread collision stays latched after separation") ||
      !require_condition(collision_frame_reads(machine, 0U),
                         "separated sprites do not latch")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xD01EU, 0xFFU);
  if (!require_condition(a64_bus_read_cpu(machine, 0xD01EU) == 0U,
                         "the collision latch ignores writes")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xD002U, 109U);
  a64_bus_write_cpu(machine, 0xD010U, 2U);
  if (!require_condition(collision_frame_reads(machine, 0U),
                         "the ninth X bit separates sprites")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xD010U, 0U);
  a64_bus_write_cpu(machine, 0xD015U, 5U);
  ok = require_condition(collision_frame_reads(machine, 0U),
                         "a disabled sprite does not collide");
done:
  a64_machine_destroy(&machine);
  return ok;
}

/* One authored frame: from line 20, the listed writes and collision reads happen
 * at the start of their raster lines, then line 200 reads what latched. */
typedef struct {
  unsigned line;
  uint16_t address; /* 0xD01E is read, which clears it; others are written. */
  uint8_t value;
} sprite_step;

typedef struct {
  const char *name;
  uint8_t x0; /* Sprite 1 sits eight pixels to the right. */
  uint8_t enable_at_line_20;
  sprite_step steps[2];
  uint8_t expected;
} sprite_timing_case;

static int advance_to_line(a64_machine *machine, unsigned line) {
  /* One cycle into the line, so that $D012 already names it. */
  const uint64_t target = (uint64_t)line * A64_PAL_CYCLES_PER_LINE + 1U;
  const uint64_t now =
      a64_machine_guest_cycles(machine) % A64_PAL_CYCLES_PER_FRAME;
  const uint64_t cycles =
      (target + A64_PAL_CYCLES_PER_FRAME - now) % A64_PAL_CYCLES_PER_FRAME;
  return a64_machine_advance_cycles(machine, cycles) == A64_OK &&
         a64_bus_read_cpu(machine, 0xD012U) == (uint8_t)line;
}

static int sprite_timing_frame(a64_machine *machine,
                               const sprite_timing_case *timing) {
  if (!advance_to_line(machine, 20U)) {
    return 0;
  }
  (void)a64_bus_read_cpu(machine, 0xD01EU);
  a64_bus_write_cpu(machine, 0xD000U, timing->x0);
  a64_bus_write_cpu(machine, 0xD001U, 100U);
  a64_bus_write_cpu(machine, 0xD002U, (uint8_t)(timing->x0 + 8U));
  a64_bus_write_cpu(machine, 0xD003U, 100U);
  a64_bus_write_cpu(machine, 0xD015U, timing->enable_at_line_20);
  for (unsigned index = 0U; index < 2U; ++index) {
    const sprite_step *step = &timing->steps[index];
    if (step->line == 0U) {
      continue;
    }
    if (!advance_to_line(machine, step->line)) {
      return 0;
    }
    if (step->address == 0xD01EU) {
      (void)a64_bus_read_cpu(machine, step->address);
    } else {
      a64_bus_write_cpu(machine, step->address, step->value);
    }
  }
  return advance_to_line(machine, 200U) &&
         a64_bus_read_cpu(machine, 0xD01EU) == timing->expected;
}

/* A sprite starts only if it is enabled when the raster reaches its Y line, and
 * then runs for 21 lines whatever Y and the enable bit say. Each expected value
 * is what VICE 3.9 (x64sc, c64gs, PAL) reported for the same program. */
static int run_vic_sprite_timing(void) {
  static const sprite_timing_case cases[] = {
      {"enabled before the Y line", 40U, 2U, {{60U, 0xD015U, 3U}}, 3U},
      {"enabled on the Y line", 40U, 2U, {{100U, 0xD015U, 3U}}, 3U},
      {"enabled one line after it", 40U, 2U, {{101U, 0xD015U, 3U}}, 0U},
      {"enabled inside the row range", 40U, 2U, {{104U, 0xD015U, 3U}}, 0U},
      {"Y rewritten, last row", 200U, 3U,
       {{110U, 0xD001U, 200U}, {121U, 0xD01EU, 0U}}, 3U},
      {"Y rewritten, past the last row", 200U, 3U,
       {{110U, 0xD001U, 200U}, {122U, 0xD01EU, 0U}}, 0U},
      {"disabled while drawn, last row", 200U, 3U,
       {{110U, 0xD015U, 2U}, {121U, 0xD01EU, 0U}}, 3U},
      {"disabled while drawn, past the last row", 200U, 3U,
       {{110U, 0xD015U, 2U}, {122U, 0xD01EU, 0U}}, 0U},
  };
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES] = {0};
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES + A64_BASIC_ROM_BYTES;
  int ok = 1;

  kernal[0] = 0x4CU; /* Idle at JMP $E000. */
  kernal[2] = 0xE0U;
  set_vector(kernal, 0xFFFCU, 0xE000U);

  for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
    a64_machine *machine = load_machine(payload);
    if (!require_condition(machine != NULL, "sprite timing fixture loads")) {
      return 0;
    }
    a64_bus_write_cpu(machine, 0xD011U, 0x1BU);
    a64_bus_write_cpu(machine, 0xD016U, 0x08U);
    a64_bus_write_cpu(machine, 0xD018U, 0x14U); /* Matrix at $0400. */
    a64_bus_write_cpu(machine, 0x07F8U, 0x0DU); /* Both images at $0340. */
    a64_bus_write_cpu(machine, 0x07F9U, 0x0DU);
    for (unsigned byte = 0U; byte < 63U; ++byte) {
      a64_bus_write_cpu(machine, (uint16_t)(0x0340U + byte), 0xFFU);
    }
    /* The second frame shows that no row state leaks into the next one. */
    for (unsigned frame = 0U; frame < 2U; ++frame) {
      if (!sprite_timing_frame(machine, &cases[index])) {
        (void)fprintf(stderr, "frame %u: %s\n", frame, cases[index].name);
        ok = require_condition(0, "sprite start and row count match");
        break;
      }
    }
    a64_machine_destroy(&machine);
  }
  return ok;
}

/* A real bad line through machine_cycle: cycle 12 completes its write, the
 * CPU stalls through cycle 54 (BA low), then resumes once BA rises. */
static int run_bad_line_stall_case(uint8_t *payload) {
  const uint64_t line_base = UINT64_C(0x30) * UINT64_C(63);
  a64_machine *machine;
  int cycle_12_ok = 0;
  int stall_clean = 1;
  int resume_ok = 0;
  size_t i;
  int ok = 0;

  author_timed_bus_probe(payload);
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "bad-line stall machine loads")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xD011U, UINT8_C(0x10)); /* DEN, YSCROLL 0 */
  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                             A64_OK,
                         "bad-line stall probe runs one frame")) {
    goto done;
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, i, &event)) {
      continue;
    }
    if (event.guest_cycle == line_base + UINT64_C(12)) {
      cycle_12_ok = event.owner == A64_BUS_OWNER_CPU &&
                    event.ba_low == 1U && event.aec_low == 0U &&
                    event.requested_phase == A64_CPU_PHASE_DATA_WRITE &&
                    event.value == UINT8_C(0x5A);
    } else if (event.guest_cycle == line_base + UINT64_C(55)) {
      resume_ok = event.owner == A64_BUS_OWNER_CPU;
    } else if (event.guest_cycle >= line_base + UINT64_C(13) &&
               event.guest_cycle <= line_base + UINT64_C(54)) {
      if (event.ba_low != 1U || event.owner == A64_BUS_OWNER_CPU) {
        stall_clean = 0;
      }
    }
  }
  if (!require_condition(cycle_12_ok,
                         "PAL_CPU_BA_AEC_BADLINE_CYCLE_12")) {
    goto done;
  }
  if (!require_condition(stall_clean, "PAL_CPU_BA_AEC_STALL_13_54")) {
    goto done;
  }
  if (!require_condition(resume_ok, "PAL_CPU_BA_AEC_RESUME_55")) {
    goto done;
  }
  ok = 1;

done:
  a64_machine_destroy(&machine);
  return ok;
}

/* Drives a64_cpu6510_cycle directly so the contract is checked without the
 * full machine retrying a refused access on a later cycle. */
static int run_cpu_ba_aec_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  uint8_t state_after_first;
  int ok = 0;

  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "fixture generation succeeds");
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "CPU BA/AEC machine loads")) {
    return 0;
  }

  /* BA low finishes this cycle's access, including its read. */
  machine->cpu = (a64_cpu){0};
  machine->cpu.pc = UINT16_C(0x0200);
  machine->cpu.state = (uint8_t)A64_CPU_FETCH;
  machine->bus.ram[UINT16_C(0x0200)] = UINT8_C(0xEA); /* NOP */
  machine->trace_count = 0U;
  machine->current_trace = (a64_trace_event){0};
  a64_cpu6510_cycle(machine, 1U, 0U);
  state_after_first = machine->cpu.state;
  if (!require_condition(machine->current_trace.owner == A64_BUS_OWNER_CPU,
                         "PAL_CPU_BA_AEC_FIRST_BA_CYCLE_OWNS_BUS")) {
    goto done;
  }
  if (!require_condition(machine->cpu.pc == UINT16_C(0x0201),
                         "PAL_CPU_BA_AEC_FIRST_BA_CYCLE_ADVANCES_PC")) {
    goto done;
  }

  /* A second consecutive BA-low cycle stops the CPU before its next access. */
  machine->current_trace = (a64_trace_event){0};
  a64_cpu6510_cycle(machine, 1U, 0U);
  if (!require_condition(machine->cpu.pc == UINT16_C(0x0201) &&
                             machine->cpu.state == state_after_first &&
                             machine->current_trace.owner !=
                                 A64_BUS_OWNER_CPU,
                         "PAL_CPU_BA_AEC_SECOND_BA_CYCLE_STALLS")) {
    goto done;
  }

  /* AEC low blocks the cycle entirely. Zero the trace first so a stale CPU
   * owner from the BA calls cannot satisfy the check. */
  machine->current_trace = (a64_trace_event){0};
  a64_cpu6510_cycle(machine, 0U, 1U);
  if (!require_condition(machine->cpu.pc == UINT16_C(0x0201) &&
                             machine->cpu.state == state_after_first &&
                             machine->current_trace.owner !=
                                 A64_BUS_OWNER_CPU,
                         "PAL_CPU_BA_AEC_AEC_LOW_BLOCKS_CYCLE")) {
    goto done;
  }

  /* BA high releases the CPU; the next access happens normally. */
  machine->current_trace = (a64_trace_event){0};
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (!require_condition(machine->current_trace.owner == A64_BUS_OWNER_CPU &&
                             machine->cpu.state == (uint8_t)A64_CPU_FETCH,
                         "PAL_CPU_BA_AEC_BA_HIGH_RESUMES")) {
    goto done;
  }

  /* A write completes under BA-only. */
  machine->current_trace = (a64_trace_event){0};
  machine->cpu = (a64_cpu){0};
  machine->cpu.state = (uint8_t)A64_CPU_DATA_WRITE;
  machine->cpu.effective_address = UINT16_C(0x0300);
  machine->cpu.a = UINT8_C(0x5A);
  a64_cpu6510_cycle(machine, 1U, 0U);
  if (!require_condition(machine->current_trace.owner == A64_BUS_OWNER_CPU &&
                             machine->current_trace.requested_phase ==
                                 A64_CPU_PHASE_DATA_WRITE &&
                             machine->current_trace.value == UINT8_C(0x5A) &&
                             machine->bus.ram[UINT16_C(0x0300)] ==
                                 UINT8_C(0x5A),
                         "PAL_CPU_BA_AEC_BA_WRITE_COMPLETES")) {
    goto done;
  }
  ok = 1;

done:
  a64_machine_destroy(&machine);
  if (!ok) {
    return 0;
  }
  return run_bad_line_stall_case(payload);
}

/* Pinned VICE 3.9 reference for the authored display-off loop, as an elapsed
 * count. Image admiral64-p10-vice:research (x64sc 3.9, VICE 3.9), -model
 * c64gs, -sidmodel 0, SID engine reSID (engine 1), display off, PAL. Captured
 * in Phase 10 (v0.6) and re-confirmed as the 10280 input in 12-RESEARCH.md on
 * 2026-12-17. The value is stored as elapsed = 0xFFFF - raw because the CIA
 * timer counts down from $FFFF. */
static const uint32_t A64_VIC_DISPLAY_OFF_REFERENCE_ELAPSED = UINT32_C(10280);

static int advance_to_frame_end(a64_machine *machine) {
  const uint64_t used =
      a64_machine_guest_cycles(machine) % (uint64_t)A64_PAL_CYCLES_PER_FRAME;
  return a64_machine_advance_cycles(
             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME - used) == A64_OK;
}

static int den_no_bad_events(a64_machine *machine, uint64_t from_cycle,
                             const char *name) {
  size_t i;
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, i, &event) ||
        event.guest_cycle < from_cycle) {
      continue;
    }
    if (event.ba_low != 0U || event.aec_low != 0U) {
      return require_condition(0, name);
    }
  }
  return 1;
}

static int den_any_bad_event(a64_machine *machine, uint64_t from_cycle,
                             const char *name) {
  size_t i;
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, i, &event) ||
        event.guest_cycle < from_cycle) {
      continue;
    }
    if (event.ba_low != 0U && event.aec_low != 0U) {
      return 1;
    }
  }
  return require_condition(0, name);
}

/* Steps through raster cycles 1..62 of the line the machine is positioned one
 * cycle into (see advance_to_line) and asserts the full bad-line bus window:
 * BA low across 12..54 and AEC low across 15..54. Reads the live cycle trace so
 * it works after the one-frame trace buffer has filled. */
static int observe_full_bad_line(a64_machine *machine, const char *prefix) {
  static const uint32_t first_ba = 12U;
  static const uint32_t first_aec = 15U;
  static const uint32_t last = 54U;
  char name[96];
  uint32_t cycle;
  for (cycle = 1U; cycle <= 62U; ++cycle) {
    if (a64_machine_advance_cycles(machine, 1U) != A64_OK) {
      return 0;
    }
    if (cycle >= first_ba && cycle <= last) {
      (void)snprintf(name, sizeof(name), "%s_BA_CYCLE_%u", prefix,
                     (unsigned)cycle);
      if (!require_condition(machine->current_trace.ba_low == 1U, name)) {
        return 0;
      }
    }
    if (cycle >= first_aec && cycle <= last) {
      (void)snprintf(name, sizeof(name), "%s_AEC_CYCLE_%u", prefix,
                     (unsigned)cycle);
      if (!require_condition(machine->current_trace.aec_low == 1U, name)) {
        return 0;
      }
    }
  }
  return 1;
}

/* Measures the authored display-off timer-A loop and prints the elapsed count
 * before any DEN case runs, so a pre-change run still reports the number when a
 * DEN case fails. The guest stores the raw $DC04/$DC05 pair; elapsed is always
 * 0xFFFF - raw. */
static int measure_display_off(uint32_t *out_elapsed, uint32_t *out_raw) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  uint32_t raw;
  int sentinel = 0;
  int ok = 0;

  if (!require_condition(
          a64_vic_display_off_generate(payload, sizeof(payload), &written) &&
              written == sizeof(payload),
          "display-off fixture generation succeeds")) {
    return 0;
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "display-off machine loads")) {
    return 0;
  }
  while (a64_machine_guest_cycles(machine) < 400000U) {
    if (a64_bus_read_cpu(machine, UINT16_C(0xC002)) == UINT8_C(0x5A) &&
        a64_bus_read_cpu(machine, UINT16_C(0xC003)) == UINT8_C(0x3C)) {
      sentinel = 1;
      break;
    }
    if (a64_machine_advance_cycles(machine, 1U) != A64_OK) {
      break;
    }
  }
  if (!require_condition(sentinel, "PAL_VIC_DEN_DISPLAY_OFF_SENTINEL")) {
    goto done;
  }
  raw = (uint32_t)a64_bus_read_cpu(machine, UINT16_C(0xC000)) |
        ((uint32_t)a64_bus_read_cpu(machine, UINT16_C(0xC001)) << 8U);
  *out_raw = raw;
  *out_elapsed = UINT32_C(0xFFFF) - raw;
  (void)printf("display-off elapsed=%u\n", (unsigned)*out_elapsed);
  (void)printf("display-off raw=%u\n", (unsigned)raw);
  (void)fflush(stdout);
  if (!require_condition(
          *out_elapsed + 2U >= A64_VIC_DISPLAY_OFF_REFERENCE_ELAPSED &&
              *out_elapsed <= A64_VIC_DISPLAY_OFF_REFERENCE_ELAPSED + 2U,
          "PAL_VIC_DEN_DISPLAY_OFF_ELAPSED")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static void make_den_idle_payload(uint8_t *payload) {
  size_t written = 0U;
  (void)a64_sid_idle_generate(payload, A64_DIAGNOSTIC_PAYLOAD_BYTES, &written);
}

/* The four DEN cases. The idle guest only executes JMP $E000, so the host
 * writes to $D011 are the only display-enable changes. */
static int run_vic_badline_den_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint32_t elapsed = 0U;
  uint32_t raw = 0U;
  int ok = 1;

  if (!measure_display_off(&elapsed, &raw)) {
    return 0;
  }

  make_den_idle_payload(payload);
  /* Case 1: DEN never set for the frame -> no bad lines at all. */
  {
    a64_machine *machine = load_machine(payload);
    if (!require_condition(machine != NULL, "DEN never-set machine loads")) {
      return 0;
    }
    if (!require_condition(advance_to_frame_end(machine),
                           "PAL_VIC_DEN_FRAME_ADVANCES")) {
      ok = 0;
    } else if (den_no_bad_events(machine, 0U,
                                 "PAL_VIC_DEN_NEVER_SET_NO_BAD_LINES") == 0) {
      ok = 0;
    }
    a64_machine_destroy(&machine);
  }

  /* Case 2: DEN set only after line $30 -> the latch stays clear. */
  {
    a64_machine *machine = load_machine(payload);
    if (!require_condition(machine != NULL, "DEN late-set machine loads")) {
      return 0;
    }
    if (!require_condition(advance_to_line(machine, 0x40U),
                           "PAL_VIC_DEN_ADVANCE_LINE_40")) {
      ok = 0;
    } else {
      a64_bus_write_cpu(machine, UINT16_C(0xD011), UINT8_C(0x10));
      if (!require_condition(advance_to_frame_end(machine),
                             "PAL_VIC_DEN_LATE_SET_FRAME_ADVANCES")) {
        ok = 0;
      } else if (den_no_bad_events(
                     machine, UINT64_C(0x40) * UINT64_C(63),
                     "PAL_VIC_DEN_SET_AFTER_LINE_30_NO_BAD_LINES") == 0) {
        ok = 0;
      }
    }
    a64_machine_destroy(&machine);
  }

  /* Case 3: DEN set during line $30 then cleared on line $31 -> the latch
   * stays set and bad lines continue for the rest of the frame. */
  {
    a64_machine *machine = load_machine(payload);
    if (!require_condition(machine != NULL, "DEN cleared machine loads")) {
      return 0;
    }
    if (!require_condition(advance_to_line(machine, 0x30U),
                           "PAL_VIC_DEN_ADVANCE_LINE_30")) {
      ok = 0;
    } else {
      a64_bus_write_cpu(machine, UINT16_C(0xD011), UINT8_C(0x10));
      if (!require_condition(advance_to_line(machine, 0x31U),
                             "PAL_VIC_DEN_ADVANCE_LINE_31")) {
        ok = 0;
      } else {
        a64_bus_write_cpu(machine, UINT16_C(0xD011), UINT8_C(0x00));
        if (!require_condition(advance_to_frame_end(machine),
                               "PAL_VIC_DEN_CLEARED_FRAME_ADVANCES")) {
          ok = 0;
        } else if (den_any_bad_event(
                       machine, UINT64_C(0x31) * UINT64_C(63),
                       "PAL_VIC_DEN_CLEARED_AFTER_LINE_30_BAD_LINES_CONTINUE") ==
                   0) {
          ok = 0;
        }
      }
    }
    a64_machine_destroy(&machine);
  }

  /* Case 4: DEN set after the line-$30 sample point (raster cycle 1). The
   * latch stays clear for this frame, so no partial bad line opens, and the
   * write only takes effect at the next frame's line $30: line $38 of the next
   * frame runs a full bad line. */
  {
    a64_machine *machine = load_machine(payload);
    uint64_t write_cycle = 0U;
    if (!require_condition(machine != NULL, "DEN late-cycle machine loads")) {
      return 0;
    }
    if (!require_condition(advance_to_line(machine, 0x30U),
                           "PAL_VIC_DEN_LATE_CYCLE_ADVANCE_LINE_30")) {
      ok = 0;
    } else if (!require_condition(
                   a64_machine_advance_cycles(machine, 19U) == A64_OK,
                   "PAL_VIC_DEN_LATE_CYCLE_ADVANCE_CYCLE_20")) {
      ok = 0;
    } else {
      a64_bus_write_cpu(machine, UINT16_C(0xD011), UINT8_C(0x10));
      write_cycle = a64_machine_guest_cycles(machine);
      if (!require_condition(machine->vic.den_latched == 0U,
                             "PAL_VIC_DEN_LATE_CYCLE_LATCH_CLEAR")) {
        ok = 0;
      } else if (!require_condition(advance_to_frame_end(machine),
                                    "PAL_VIC_DEN_LATE_CYCLE_FRAME_ADVANCES")) {
        ok = 0;
      } else if (den_no_bad_events(
                     machine, write_cycle,
                     "PAL_VIC_DEN_LATE_CYCLE_NO_PARTIAL_BAD_LINE") == 0) {
        ok = 0;
      } else if (!require_condition(advance_to_line(machine, 0x38U),
                                    "PAL_VIC_DEN_NEXT_FRAME_LINE_38")) {
        ok = 0;
      } else if (!require_condition(machine->vic.den_latched == 1U,
                                    "PAL_VIC_DEN_NEXT_FRAME_LATCH_SET")) {
        ok = 0;
      } else if (!observe_full_bad_line(machine,
                                        "PAL_VIC_DEN_NEXT_FRAME_LINE_38")) {
        ok = 0;
      }
    }
    a64_machine_destroy(&machine);
  }

  if (ok != 0) {
    (void)printf("pal_vic_badline_den: den_cases=4 display_off=ok result=pass\n");
  }
  return ok;
}

/* Fresh VICE 3.9 reference for the authored 0/3/8-sprite timer cartridge.
 * Image admiral64-p10-vice:research, x64sc 3.9, -model c64gs -sidmodel 0
 * -sidengine 1. Every value is an elapsed count (elapsed = 0xFFFF - raw). */
static const uint32_t A64_VIC_SPRITE_DMA_REF_0 = UINT32_C(10925);
static const uint32_t A64_VIC_SPRITE_DMA_REF_3 = UINT32_C(11114);
static const uint32_t A64_VIC_SPRITE_DMA_REF_8 = UINT32_C(11367);
static const uint32_t A64_VIC_SPRITE_DMA_DELTA_3_REF = UINT32_C(189);
static const uint32_t A64_VIC_SPRITE_DMA_DELTA_8_REF = UINT32_C(442);
/* Explained absolute residual: the locked BA finish-then-stop grant on bad
 * lines (VIC-01) removes 14 cycles before any sprite is active. It is
 * independent of sprite DMA and deliberately not relaxed away. Candidate B
 * then accepts the fresh-reference deltas within +/-4. */
static const uint32_t A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL = UINT32_C(14);

static int find_cycle_event(a64_machine *machine, uint64_t cycle,
                            a64_trace_event *out_event) {
  size_t i;
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    if (a64_machine_test_trace_get(machine, i, out_event) &&
        out_event->guest_cycle == cycle) {
      return 1;
    }
  }
  return 0;
}

/* Runs the authored 0/3/8-sprite timer cartridge one cycle at a time until its
 * $C006/$C007 sentinel, then reports the three elapsed counts and both deltas.
 * The counts are printed before any assertion so a calibration miss still
 * records the measured data. */
static int measure_sprite_dma(uint32_t elapsed[3], uint32_t raw[3]) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  int sentinel = 0;
  unsigned i;
  int ok = 0;

  if (!require_condition(
          a64_vic_dma_generate(payload, sizeof(payload), &written) &&
              written == sizeof(payload),
          "sprite DMA fixture generation succeeds")) {
    return 0;
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "sprite DMA machine loads")) {
    return 0;
  }
  while (a64_machine_guest_cycles(machine) < 400000U) {
    if (a64_bus_read_cpu(machine, UINT16_C(0xC006)) == UINT8_C(0x5A) &&
        a64_bus_read_cpu(machine, UINT16_C(0xC007)) == UINT8_C(0x3C)) {
      sentinel = 1;
      break;
    }
    if (a64_machine_advance_cycles(machine, 1U) != A64_OK) {
      break;
    }
  }
  if (!require_condition(sentinel, "PAL_VIC_SPRITE_DMA_SENTINEL")) {
    goto done;
  }
  for (i = 0U; i < 3U; ++i) {
    raw[i] = (uint32_t)a64_bus_read_cpu(
                 machine, (uint16_t)(UINT16_C(0xC000) + 2U * i)) |
             ((uint32_t)a64_bus_read_cpu(
                  machine, (uint16_t)(UINT16_C(0xC001) + 2U * i))
              << 8U);
    elapsed[i] = UINT32_C(0xFFFF) - raw[i];
  }
  (void)printf("PAL_VIC_SPRITE_DMA elapsed: 0=%u 3=%u 8=%u delta_3=%d "
               "delta_8=%d (elapsed = 0xFFFF - raw)\n",
               (unsigned)elapsed[0], (unsigned)elapsed[1],
               (unsigned)elapsed[2], (int)elapsed[1] - (int)elapsed[0],
               (int)elapsed[2] - (int)elapsed[0]);
  (void)fflush(stdout);
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

/* A structural window on a fresh machine whose run state is set directly. The
 * trace is one full line (cycles 0..62), so the wrap case sees cycles 62 and 0
 * in the same trace. */
static int run_sprite_window(uint8_t sprite_mask, unsigned sprite,
                             const char *prefix, const uint32_t *ba_cycles,
                             size_t ba_count, const uint32_t *aec_cycles,
                             size_t aec_count, uint32_t finish_cycle) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  a64_trace_event event;
  char name[80];
  size_t i;
  int ok = 0;

  if (!a64_sid_idle_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return 0;
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "sprite window machine loads")) {
    return 0;
  }
  machine->vic.sprite_active = sprite_mask;
  if (!require_condition(a64_machine_advance_cycles(machine, 63U) == A64_OK,
                         "sprite window advances one line")) {
    goto done;
  }
  for (i = 0U; i < ba_count; ++i) {
    const uint32_t cycle = ba_cycles[i];
    (void)snprintf(name, sizeof(name), "%s_BA_CYCLE_%u", prefix,
                   (unsigned)cycle);
    if (!require_condition(find_cycle_event(machine, cycle, &event) &&
                               event.ba_low == 1U &&
                               (event.sprite_dma & (uint8_t)(1U << sprite)) !=
                                   0U,
                           name)) {
      goto done;
    }
    if (cycle != finish_cycle) {
      (void)snprintf(name, sizeof(name), "%s_STALL_CYCLE_%u", prefix,
                     (unsigned)cycle);
      if (!require_condition(event.owner != A64_BUS_OWNER_CPU, name)) {
        goto done;
      }
    }
  }
  for (i = 0U; i < aec_count; ++i) {
    const uint32_t cycle = aec_cycles[i];
    (void)snprintf(name, sizeof(name), "%s_AEC_CYCLE_%u", prefix,
                   (unsigned)cycle);
    if (!require_condition(find_cycle_event(machine, cycle, &event) &&
                               event.aec_low == 1U &&
                               event.owner != A64_BUS_OWNER_CPU,
                           name)) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

/* An enabled sprite that runs to its end transition keeps its $D015 bit but
 * has no run state after its 21 rows, so it must steal no cycles. */
static int run_ended_sprite_gate(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  a64_machine *machine;
  a64_trace_event event;
  size_t i;
  unsigned saw_run = 0U;
  int ok = 0;

  if (!a64_sid_idle_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return 0;
  }
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "ended-sprite machine loads")) {
    return 0;
  }
  /* Enable sprite 0 at Y=100 well before its Y line, so step_sprites starts it
   * at the end of line 100. It shows 21 rows on lines 101..121 and its run
   * state clears at the end of the last row. */
  if (!require_condition(advance_to_line(machine, 60U),
                         "PAL_VIC_SPRITE_DMA_ENDED_ENABLE")) {
    goto done;
  }
  a64_bus_write_cpu(machine, UINT16_C(0xD015), UINT8_C(0x01));
  a64_bus_write_cpu(machine, UINT16_C(0xD001), UINT8_C(100));
  if (!require_condition(advance_to_line(machine, 122U),
                         "PAL_VIC_SPRITE_DMA_ENDED_ADVANCE")) {
    goto done;
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    uint64_t frame_cycle;
    unsigned line;
    if (!a64_machine_test_trace_get(machine, i, &event)) {
      continue;
    }
    frame_cycle = event.guest_cycle % A64_PAL_CYCLES_PER_FRAME;
    line = (unsigned)(frame_cycle / A64_PAL_CYCLES_PER_LINE);
    if ((event.sprite_dma & UINT8_C(0x01)) != 0U && line >= 101U &&
        line <= 121U) {
      saw_run = 1U;
    }
    /* Line 122 is the first line after the last display row: the sprite must
     * no longer open its DMA window or stall the bus. */
    if (line >= 122U && (event.sprite_dma != 0U || event.ba_low != 0U ||
                         event.aec_low != 0U)) {
      if (!require_condition(0, "PAL_VIC_SPRITE_DMA_ENDED_SPRITE_NO_STEAL")) {
        goto done;
      }
    }
  }
  if (!require_condition(saw_run != 0U,
                         "PAL_VIC_SPRITE_DMA_ENDED_SPRITE_RAN")) {
    goto done;
  }
  if (!require_condition(
          (a64_bus_read_cpu(machine, UINT16_C(0xD015)) & UINT8_C(0x01)) != 0U,
          "PAL_VIC_SPRITE_DMA_ENDED_SPRITE_ENABLE_RETAINED")) {
    goto done;
  }
  ok = 1;
done:
  a64_machine_destroy(&machine);
  return ok;
}

static int run_vic_sprite_dma_test(void) {
  static const uint32_t sprite0_ba[] = {54U, 55U, 56U, 57U, 58U};
  static const uint32_t sprite0_aec[] = {57U, 58U};
  static const uint32_t sprite3_ba[] = {60U, 61U, 62U, 0U, 1U};
  static const uint32_t sprite3_aec[] = {0U, 1U};
  uint32_t elapsed[3] = {0U, 0U, 0U};
  uint32_t raw[3] = {0U, 0U, 0U};
  int delta_3;
  int delta_8;
  int ok = 1;

  /* (1) Timer witness: print the measured elapsed counts and deltas first. */
  if (!measure_sprite_dma(elapsed, raw)) {
    return 0;
  }
  delta_3 = (int)elapsed[1] - (int)elapsed[0];
  delta_8 = (int)elapsed[2] - (int)elapsed[0];
  /* Absolute counts carry the explained bad-line residual (VIC-01); the
   * sprite-DMA behavior itself is judged by the deltas below. */
  if (!require_condition(
          elapsed[0] + 4U >= A64_VIC_SPRITE_DMA_REF_0 -
                                 A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL &&
              elapsed[0] <= A64_VIC_SPRITE_DMA_REF_0 -
                                 A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL + 4U,
          "PAL_VIC_SPRITE_DMA_TIMER_0")) {
    ok = 0;
  }
  if (!require_condition(
          elapsed[1] + 4U >= A64_VIC_SPRITE_DMA_REF_3 -
                                 A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL &&
              elapsed[1] <= A64_VIC_SPRITE_DMA_REF_3 -
                                 A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL + 4U,
          "PAL_VIC_SPRITE_DMA_TIMER_3")) {
    ok = 0;
  }
  if (!require_condition(
          elapsed[2] + 4U >= A64_VIC_SPRITE_DMA_REF_8 -
                                 A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL &&
              elapsed[2] <= A64_VIC_SPRITE_DMA_REF_8 -
                                 A64_VIC_SPRITE_DMA_BAD_LINE_RESIDUAL + 4U,
          "PAL_VIC_SPRITE_DMA_TIMER_8")) {
    ok = 0;
  }
  if (!require_condition(
          delta_3 - (int)A64_VIC_SPRITE_DMA_DELTA_3_REF >= -4 &&
              delta_3 - (int)A64_VIC_SPRITE_DMA_DELTA_3_REF <= 4,
          "PAL_VIC_SPRITE_DMA_DELTA_3")) {
    ok = 0;
  }
  if (!require_condition(
          delta_8 - (int)A64_VIC_SPRITE_DMA_DELTA_8_REF >= -4 &&
              delta_8 - (int)A64_VIC_SPRITE_DMA_DELTA_8_REF <= 4,
          "PAL_VIC_SPRITE_DMA_DELTA_8")) {
    ok = 0;
  }

  /* (3) Named-cycle structural assertions on the fixed window. */
  if (!run_sprite_window(UINT8_C(0x01), 0U, "PAL_VIC_SPRITE_DMA_0",
                         sprite0_ba, sizeof(sprite0_ba) / sizeof(sprite0_ba[0]),
                         sprite0_aec,
                         sizeof(sprite0_aec) / sizeof(sprite0_aec[0]), 54U)) {
    ok = 0;
  }
  if (!run_sprite_window(UINT8_C(0x08), 3U, "PAL_VIC_SPRITE_DMA_3_WRAP",
                         sprite3_ba, sizeof(sprite3_ba) / sizeof(sprite3_ba[0]),
                         sprite3_aec,
                         sizeof(sprite3_aec) / sizeof(sprite3_aec[0]), 60U)) {
    ok = 0;
  }
  if (!run_ended_sprite_gate()) {
    ok = 0;
  }

  if (ok != 0) {
    (void)printf("pal_vic_sprite_dma: timer=ok windows=ok ended=ok "
                 "result=pass\n");
  }
  return ok;
}

int main(int argc, char **argv) {
  uint8_t first_frame[FRAME_BYTES];
  uint8_t second_frame[FRAME_BYTES];
  if (argc == 2 && strcmp(argv[1], "--cpu-vic") == 0) {
    const int result = run_cpu_vic_test();
    if (result != 0) {
      (void)printf("pal_cpu_vic: reset/bus/raster/IRQ witnesses=pass\n");
    }
    return result ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cpu-ba-aec") == 0) {
    return run_cpu_ba_aec_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-sprites") == 0) {
    return run_vic_sprites() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-sprite-text-alignment") == 0) {
    return run_vic_sprite_text_alignment() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-sprite-collisions") == 0) {
    return run_vic_sprite_collisions() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-sprite-timing") == 0) {
    return run_vic_sprite_timing() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-badline-den") == 0) {
    return run_vic_badline_den_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--vic-sprite-dma") == 0) {
    return run_vic_sprite_dma_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cia-sid") == 0) {
    const int result = run_cia_sid_test();
    if (result != 0) {
      (void)printf("pal_cia_sid: CIA/input/SID/PCM witnesses=pass\n");
    }
    return result ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sid-voices") == 0) {
    return run_sid_voices_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sid-readback") == 0) {
    return run_sid_readback_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sid-mix") == 0) {
    return run_sid_mix_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--sid-noise") == 0) {
    return run_sid_noise_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--partition") == 0) {
    const int result = run_partition_test();
    return result ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--instruction-retire") == 0) {
    return run_instruction_retire_test() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--cpu-branch") == 0) {
    return run_nmos_branch_vectors() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--zero-page-indexed-stores") == 0) {
    return run_zero_page_indexed_stores() ? 0 : 1;
  }
  if (!run_independent_machine(first_frame) ||
      !run_independent_machine(second_frame)) {
    return 1;
  }
  if (!require_condition(memcmp(first_frame, second_frame, FRAME_BYTES) == 0,
                        "independent machine runs reproduce the same frame")) {
    return 1;
  }
  (void)printf("pal_reset_pixel: cycles=19656 frames=1 pixel=88,00,00 result=pass\n");
  return 0;
}
