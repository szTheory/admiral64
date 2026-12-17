/* The SDK consumer can only load the exact diagnostic payload, which never
 * halts. This witness includes the staged adapter to overwrite the loaded
 * KERNAL copy and checks the stop reason the adapter then reports. */
#include "admiral64/adapter.c"
#include "admiral64/machine_internal.h"

#include <stdio.h>

static void *witness_allocate(void *context, size_t bytes) {
  (void)context;
  return malloc(bytes);
}

static void witness_deallocate(void *context, void *allocation) {
  (void)context;
  free(allocation);
}

static int advance(lf_admiral64_state *state, lf_stop_reason expected) {
  static uint8_t video[(size_t)A64_FRAME_HEIGHT * A64_VIDEO_ROW_BYTES];
  static int16_t audio[A64_AUDIO_MAX_SAMPLES];
  const lf_run_request request = {
      .struct_size = sizeof(request),
      .work_units = 1U,
      .video_data = video,
      .video_capacity_bytes = sizeof(video),
      .video_stride_bytes = A64_VIDEO_ROW_BYTES,
      .audio_data = audio,
      .audio_capacity_samples = A64_AUDIO_MAX_SAMPLES,
  };
  lf_run_result result = {.struct_size = sizeof(result)};
  const lf_status status = lf_admiral64_advance(state, &request, &result);
  if (status != LF_OK || result.stop_reason != expected) {
    (void)fprintf(stderr, "FAIL: LIBFUTURO_HALT status=%d stop_reason=%d\n",
                  (int)status, (int)result.stop_reason);
    return 0;
  }
  return 1;
}

int main(void) {
  static uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  size_t payload_size = 0U;
  lf_admiral64_state *state = NULL;
  lf_load_result loaded = {.struct_size = sizeof(loaded)};
  int passed = 0;

  if (a64_pal_diagnostic_generate(payload, sizeof(payload), &payload_size) &&
      lf_admiral64_create(witness_allocate, witness_deallocate, NULL,
                          &state) == LF_OK) {
    const lf_load_request request = {
        .struct_size = sizeof(request),
        .content_data = payload,
        .content_size_bytes = payload_size,
    };
    if (lf_admiral64_load(state, &request, &loaded) == LF_OK &&
        advance(state, LF_STOP_BUDGET_REACHED)) {
      /* Every opcode becomes $02; the vectors at the top stay. */
      memset(state->machine->bus.kernal_rom, 0x02, 0x1FFAU);
      passed = advance(state, LF_STOP_CORE_HALTED) &&
               advance(state, LF_STOP_CORE_HALTED);
    }
  }
  if (!passed) {
    (void)fprintf(stderr, "FAIL: LIBFUTURO_HALT witness did not pass\n");
  }
  lf_admiral64_destroy(&state);
  return passed ? 0 : 1;
}
