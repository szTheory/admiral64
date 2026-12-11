#include <admiral64/machine.h>

#include "fixtures/pal_diagnostic.h"
#include "../src/machine_internal.h"

#include <stdio.h>
#include <string.h>

#define FRAME_STRIDE ((size_t)A64_FRAME_WIDTH * 3U)
#define FRAME_BYTES (FRAME_STRIDE * (size_t)A64_FRAME_HEIGHT)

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
  if (!require_condition(frame[0] == 0x88U && frame[1] == 0x00U &&
                             frame[2] == 0x00U,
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

static int run_timed_bus_probe(uint8_t *payload) {
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES +
                    A64_BASIC_ROM_BYTES;
  const size_t program_offset = 3U + 1765U;
  a64_machine *machine;
  size_t i;
  int ok = 0;
  memset(kernal, UINT8_C(0xEA), A64_KERNAL_ROM_BYTES);
  kernal[0] = UINT8_C(0x4C); /* JMP $E003 */
  kernal[1] = UINT8_C(0x03);
  kernal[2] = UINT8_C(0xE0);
  kernal[program_offset + 0U] = UINT8_C(0xA9); /* LDA #$5A */
  kernal[program_offset + 1U] = UINT8_C(0x5A);
  kernal[program_offset + 2U] = UINT8_C(0x8D); /* STA $A000 under BASIC */
  kernal[program_offset + 3U] = UINT8_C(0x00);
  kernal[program_offset + 4U] = UINT8_C(0xA0);
  kernal[program_offset + 5U] = UINT8_C(0xA9); /* keep KERNAL, hide BASIC */
  kernal[program_offset + 6U] = UINT8_C(0x36);
  kernal[program_offset + 7U] = UINT8_C(0x8D);
  kernal[program_offset + 8U] = UINT8_C(0x01);
  kernal[program_offset + 9U] = UINT8_C(0x00);
  kernal[program_offset + 10U] = UINT8_C(0xAD); /* LDA $A000 underlay */
  kernal[program_offset + 11U] = UINT8_C(0x00);
  kernal[program_offset + 12U] = UINT8_C(0xA0);
  kernal[program_offset + 13U] = UINT8_C(0x4C);
  kernal[program_offset + 14U] = (uint8_t)(UINT16_C(0xE000) +
                                            (uint16_t)(program_offset + 13U));
  kernal[program_offset + 15U] = (uint8_t)((UINT16_C(0xE000) +
                                             (uint16_t)(program_offset + 13U)) >>
                                            8U);
  set_vector(kernal, UINT16_C(0xFFFC), UINT16_C(0xE000));
  machine = load_machine(payload);
  if (!require_condition(machine != NULL, "timed bus probe loads")) {
    return 0;
  }
  if (!require_condition(a64_machine_advance_cycles(
                             machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME) ==
                             A64_OK,
                         "timed bus probe runs one frame")) {
    goto done;
  }
  for (i = 0U; i < a64_machine_test_trace_count(machine); ++i) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, i, &event) &&
        event.guest_cycle == UINT64_C(3540)) {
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
        event.guest_cycle == (uint64_t)(56U * 63U + 15U)) {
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

static int run_cpu_vic_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "fixture generation succeeds");
  }
  return run_timed_bus_probe(payload) && run_irq_probe(payload);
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
