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
  uint8_t *basic = payload + A64_DIAGNOSTIC_HEADER_BYTES;
  uint8_t *kernal = payload + A64_DIAGNOSTIC_HEADER_BYTES +
                    A64_BASIC_ROM_BYTES;
  const size_t program_offset = 3U + 1763U;
  a64_machine *machine;
  size_t i;
  int ok = 0;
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

static int run_cpu_vic_test(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t written = 0U;
  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return require_condition(0, "fixture generation succeeds");
  }
  return run_timed_bus_probe(payload) && run_irq_probe(payload) &&
         run_line_zero_irq_probe(payload);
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
    if (event.address == UINT16_C(0xDC00) &&
        event.requested_phase == A64_CPU_PHASE_DATA_READ) {
      if (event.guest_cycle < 500U && (event.value & 1U) != 0U) {
        saw_release_before = 1;
      } else if (event.guest_cycle >= 500U && event.guest_cycle < 2500U &&
                 (event.value & 1U) == 0U) {
        saw_press = 1;
      } else if (event.guest_cycle >= 2500U && (event.value & 1U) != 0U) {
        saw_release_after = 1;
      }
    }
    if (event.address == UINT16_C(0xDC01) &&
        event.requested_phase == A64_CPU_PHASE_DATA_READ &&
        event.guest_cycle >= 500U && event.guest_cycle < 2500U) {
      if ((event.value & UINT8_C(0x04)) == 0U &&
          (event.value & UINT8_C(0x02)) != 0U) {
        saw_joy2 = 1;
      }
      if ((event.value & UINT8_C(0x02)) == 0U) {
        saw_matrix_key = 1;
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
        ((size_t)(A64_DISPLAY_Y) * A64_FRAME_WIDTH + A64_DISPLAY_X) * 3U;
    if (!require_condition(frame[pixel] == 0x00U && frame[pixel + 1U] == 0xCCU &&
                               frame[pixel + 2U] == 0x55U && frame[0] == 0x88U,
                           "authored glyph pixel and final released border match")) {
      goto done;
    }
  }

  memcpy(muted_payload, payload, sizeof(muted_payload));
  {
    uint8_t *kernal = muted_payload + A64_DIAGNOSTIC_HEADER_BYTES +
                      A64_BASIC_ROM_BYTES;
    int found = 0;
    for (i = 0U; i + 4U < 0x100U; ++i) {
      if (kernal[i] == UINT8_C(0xA9) && kernal[i + 1U] == UINT8_C(0x11) &&
          kernal[i + 2U] == UINT8_C(0x8D) && kernal[i + 3U] == UINT8_C(0x04) &&
          kernal[i + 4U] == UINT8_C(0xD4)) {
        kernal[i + 1U] = UINT8_C(0x10);
        found = 1;
        break;
      }
    }
    if (!require_condition(found, "fixture has one inspectable SID gate write")) {
      goto done;
    }
  }
  muted_machine = load_machine(muted_payload);
  if (!require_condition(muted_machine != NULL,
                         "gate-disabled SID control machine loads")) {
    goto done;
  }
  memset(muted_audio, 0x5A, sizeof(muted_audio));
  if (!require_condition(
          a64_machine_advance_av(muted_machine,
                                 (uint64_t)A64_PAL_CYCLES_PER_FRAME,
                                 muted_audio,
                                 sizeof(muted_audio) / sizeof(muted_audio[0]),
                                 &result) == A64_OK,
          "gate-disabled SID advances with exact sample count")) {
    goto done;
  }
  for (i = 0U; i < result.audio_samples_produced; ++i) {
    if (!require_condition(muted_audio[i] == 0,
                           "SID gate controls the digital output amplitude")) {
      goto done;
    }
  }
  ok = 1;
done:
  a64_machine_destroy(&muted_machine);
  a64_machine_destroy(&machine);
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
  if (argc == 2 && strcmp(argv[1], "--cia-sid") == 0) {
    const int result = run_cia_sid_test();
    if (result != 0) {
      (void)printf("pal_cia_sid: CIA/input/SID/PCM witnesses=pass\n");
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
