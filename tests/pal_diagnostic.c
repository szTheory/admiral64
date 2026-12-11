#include <admiral64/machine.h>

#include "fixtures/pal_diagnostic.h"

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

int main(void) {
  uint8_t first_frame[FRAME_BYTES];
  uint8_t second_frame[FRAME_BYTES];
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
