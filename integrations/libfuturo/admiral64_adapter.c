#include "../libfuturo_internal.h"

#include <admiral64/machine.h>

#include "pal_diagnostic.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef LF_BUILD_ID
#define LF_BUILD_ID "unversioned"
#endif

#define A64_PROFILE_ID "admiral64-pal-diagnostic"
#define A64_CONFIGURATION_ID "admiral64-pal-diagnostic-default"
#define A64_INPUT_MASK UINT32_C(0x00001F1F)
#define A64_VIDEO_BPP ((size_t)3U)
#define A64_VIDEO_ROW_BYTES ((size_t)A64_FRAME_WIDTH * A64_VIDEO_BPP)
#define A64_AUDIO_MAX_SAMPLES ((size_t)958U)
#define A64_FRAME_RATE_NUMERATOR UINT32_C(13684)
#define A64_FRAME_RATE_DENOMINATOR UINT32_C(273)

struct lf_admiral64_state {
  lf_allocate_fn allocate;
  lf_deallocate_fn deallocate;
  void *allocator_context;
  a64_machine *machine;
  uint32_t pending_buttons;
  int loaded;
};

static int is_supported_configuration(const char *configuration_id) {
  return configuration_id == NULL ||
         strcmp(configuration_id, A64_CONFIGURATION_ID) == 0;
}

static void fill_load_result(const lf_admiral64_state *state,
                             lf_load_result *out) {
  *out = (lf_load_result){
      .struct_size = sizeof(*out),
      .loaded = state != NULL && state->loaded ? 1U : 0U,
      .content_size_bytes = state != NULL && state->loaded
                                ? A64_DIAGNOSTIC_PAYLOAD_BYTES
                                : 0U,
      .effective_configuration_id = state != NULL && state->loaded
                                        ? A64_CONFIGURATION_ID
                                        : NULL,
  };
}

lf_status lf_admiral64_query_profile(const char *profile_id,
                                     const char *configuration_id,
                                     lf_profile *out) {
  if (out == NULL || profile_id == NULL ||
      strcmp(profile_id, A64_PROFILE_ID) != 0) {
    return LF_INVALID_ARGUMENT;
  }
  if (!is_supported_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  *out = (lf_profile){
      .struct_size = sizeof(*out),
      .profile_id = A64_PROFILE_ID,
      .core_id = "admiral64",
      .build_id = LF_BUILD_ID,
      .api_revision = 1U,
      .behavior_revision = 1U,
      .input_mask = A64_INPUT_MASK,
      .max_work_units = 1U,
      .max_guest_units = UINT32_MAX,
      .atomic_quantum_units = 1U,
      .max_overshoot_units = 0U,
      .time_unit = LF_TIME_FRAME,
      .input_sampling = LF_INPUT_AT_ADVANCE_START,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = A64_FRAME_WIDTH,
      .video_height = A64_FRAME_HEIGHT,
      .video_bytes_per_pixel = 3U,
      .audio_rate_numerator = A64_AUDIO_SAMPLE_RATE_HZ,
      .audio_rate_denominator = 1U,
      .audio_channels = 1U,
      .min_video_stride_bytes = A64_VIDEO_ROW_BYTES,
      .max_audio_samples_per_call = A64_AUDIO_MAX_SAMPLES,
      .media_extent_bytes = 0U,
      .max_content_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES,
      .effective_configuration_id = A64_CONFIGURATION_ID,
      .frame_rate_numerator = A64_FRAME_RATE_NUMERATOR,
      .frame_rate_denominator = A64_FRAME_RATE_DENOMINATOR,
  };
  return LF_OK;
}

lf_status lf_admiral64_get_capability(const char *configuration_id,
                                      lf_capability capability,
                                      uint32_t *supported) {
  if (supported == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *supported = 0U;
  if (!is_supported_configuration(configuration_id)) {
    return LF_UNSUPPORTED;
  }
  switch (capability) {
  case LF_CAP_LOGICAL_INPUT:
  case LF_CAP_BOUNDED_EXECUTION:
  case LF_CAP_SOFTWARE_VIDEO:
  case LF_CAP_AUDIO:
    *supported = 1U;
    return LF_OK;
  case LF_CAP_IN_MEMORY_MEDIA_COPY:
  case LF_CAP_SNAPSHOT:
  case LF_CAP_HARDWARE_VIDEO:
  case LF_CAP_CONCURRENT_USE:
    return LF_UNSUPPORTED;
  default:
    return LF_INVALID_ARGUMENT;
  }
}

lf_status lf_admiral64_create(lf_allocate_fn allocate,
                              lf_deallocate_fn deallocate,
                              void *allocator_context,
                              lf_admiral64_state **out) {
  lf_admiral64_state *state;
  a64_allocator machine_allocator;
  a64_status machine_status;
  if (allocate == NULL || deallocate == NULL || out == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  *out = NULL;
  state = allocate(allocator_context, sizeof(*state));
  if (state == NULL) {
    return LF_RESOURCE_EXHAUSTED;
  }
  memset(state, 0, sizeof(*state));
  state->allocate = allocate;
  state->deallocate = deallocate;
  state->allocator_context = allocator_context;
  machine_allocator.allocate = allocate;
  machine_allocator.deallocate = deallocate;
  machine_allocator.context = allocator_context;
  machine_status = a64_machine_create(&machine_allocator, &state->machine);
  if (machine_status != A64_OK) {
    deallocate(allocator_context, state);
    return machine_status == A64_RESOURCE_EXHAUSTED ? LF_RESOURCE_EXHAUSTED
                                                     : LF_INVALID_ARGUMENT;
  }
  *out = state;
  return LF_OK;
}

void lf_admiral64_destroy(lf_admiral64_state **owned) {
  lf_admiral64_state *state;
  if (owned == NULL || *owned == NULL) {
    return;
  }
  state = *owned;
  *owned = NULL;
  a64_machine_destroy(&state->machine);
  state->deallocate(state->allocator_context, state);
}

lf_status lf_admiral64_set_input(lf_admiral64_state *state,
                                 const lf_input *input) {
  if (state == NULL || input == NULL || input->struct_size != sizeof(*input)) {
    return LF_INVALID_ARGUMENT;
  }
  if ((input->buttons & ~A64_INPUT_MASK) != 0U) {
    return LF_UNSUPPORTED;
  }
  state->pending_buttons = input->buttons;
  return LF_OK;
}

lf_status lf_admiral64_load(lf_admiral64_state *state,
                            const lf_load_request *request,
                            lf_load_result *out) {
  const uint8_t *payload;
  const uint8_t *basic;
  const uint8_t *kernal;
  const uint8_t *character;
  a64_firmware_set firmware;
  a64_status status;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  fill_load_result(state, out);
  if (state == NULL || request == NULL ||
      request->struct_size != sizeof(*request) || request->content_data == NULL ||
      request->content_size_bytes == 0U) {
    return LF_INVALID_ARGUMENT;
  }
  if (request->content_size_bytes > A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return LF_LIMIT_EXCEEDED;
  }
  if (!is_supported_configuration(request->configuration_id)) {
    return LF_UNSUPPORTED;
  }
  payload = request->content_data;
  if (request->content_size_bytes < A64_DIAGNOSTIC_HEADER_BYTES) {
    return LF_INVALID_ARGUMENT;
  }
  if (payload[0] != (uint8_t)'A' || payload[1] != (uint8_t)'6' ||
      payload[2] != (uint8_t)'4' || payload[3] != (uint8_t)'D') {
    return LF_UNSUPPORTED;
  }
  if (request->content_size_bytes != A64_DIAGNOSTIC_PAYLOAD_BYTES ||
      payload[4] != (uint8_t)(A64_DIAGNOSTIC_VERSION & UINT16_C(0xFF)) ||
      payload[5] != (uint8_t)(A64_DIAGNOSTIC_VERSION >> 8U) ||
      payload[6] != 0U || payload[7] != 0U) {
    return LF_INVALID_ARGUMENT;
  }
  if (!a64_pal_diagnostic_matches(payload, request->content_size_bytes)) {
    return LF_UNSUPPORTED;
  }
  basic = payload + A64_DIAGNOSTIC_HEADER_BYTES;
  kernal = basic + A64_BASIC_ROM_BYTES;
  character = kernal + A64_KERNAL_ROM_BYTES;
  firmware.basic = (a64_firmware_view){basic, A64_BASIC_ROM_BYTES};
  firmware.kernal = (a64_firmware_view){kernal, A64_KERNAL_ROM_BYTES};
  firmware.character = (a64_firmware_view){character, A64_CHARACTER_ROM_BYTES};
  status = a64_machine_load_firmware(state->machine, &firmware);
  if (status != A64_OK) {
    fill_load_result(state, out);
    return status == A64_RESOURCE_EXHAUSTED ? LF_RESOURCE_EXHAUSTED
                                             : LF_INVALID_ARGUMENT;
  }
  state->loaded = 1;
  state->pending_buttons = 0U;
  fill_load_result(state, out);
  return LF_OK;
}

static lf_status checked_video_extent(size_t stride_bytes,
                                      size_t *extent_bytes) {
  const size_t rows_before_last = (size_t)A64_FRAME_HEIGHT - 1U;
  size_t row_offset;
  if (stride_bytes < A64_VIDEO_ROW_BYTES) {
    return LF_INVALID_ARGUMENT;
  }
  if (rows_before_last != 0U && stride_bytes > SIZE_MAX / rows_before_last) {
    return LF_LIMIT_EXCEEDED;
  }
  row_offset = rows_before_last * stride_bytes;
  if (A64_VIDEO_ROW_BYTES > SIZE_MAX - row_offset) {
    return LF_LIMIT_EXCEEDED;
  }
  *extent_bytes = row_offset + A64_VIDEO_ROW_BYTES;
  return LF_OK;
}

static lf_run_result rejected_result(const lf_admiral64_state *state,
                                     const lf_run_request *request) {
  const int valid_request = request != NULL &&
                            request->struct_size == sizeof(*request);
  return (lf_run_result){
      .struct_size = sizeof(lf_run_result),
      .requested_units = valid_request ? request->work_units : 0U,
      .actual_units = 0U,
      .overshoot_units = 0U,
      .sampled_buttons = 0U,
      .video_valid = 0U,
      .audio_valid = 0U,
      .cumulative_units = state == NULL
                              ? 0U
                              : a64_machine_frame_count(state->machine),
      .core_ticks_valid = 0U,
      .cumulative_core_ticks = 0U,
      .time_unit = LF_TIME_FRAME,
      .core_tick_time_unit = LF_TIME_FRAME,
      .stop_reason = LF_STOP_REJECTED,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = A64_FRAME_WIDTH,
      .video_height = A64_FRAME_HEIGHT,
      .audio_rate_numerator = A64_AUDIO_SAMPLE_RATE_HZ,
      .audio_rate_denominator = 1U,
      .audio_channels = 1U,
      .video_stride_bytes = valid_request ? request->video_stride_bytes : 0U,
      .video_extent_bytes = 0U,
      .audio_produced_samples = 0U,
  };
}

lf_status lf_admiral64_advance(lf_admiral64_state *state,
                               const lf_run_request *request,
                               lf_run_result *out) {
  size_t video_extent = 0U;
  a64_input_state input_state = {0};
  a64_advance_result machine_result;
  a64_cpu_halt halt;
  a64_status machine_status;
  uint64_t current_cycles;
  lf_status extent_status;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = rejected_result(state, request);
  if (state == NULL || request == NULL ||
      request->struct_size != sizeof(*request)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!state->loaded) {
    return LF_INVALID_ARGUMENT;
  }
  if (request->work_units == 0U) {
    out->stop_reason = LF_STOP_BUDGET_REACHED;
    return LF_OK;
  }
  if (request->work_units > 1U) {
    return LF_LIMIT_EXCEEDED;
  }
  if (request->video_data == NULL || request->audio_data == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  extent_status = checked_video_extent(request->video_stride_bytes,
                                       &video_extent);
  if (extent_status != LF_OK) {
    return extent_status;
  }
  if (request->video_capacity_bytes < video_extent ||
      request->audio_capacity_samples < A64_AUDIO_MAX_SAMPLES) {
    return LF_BUFFER_TOO_SMALL;
  }

  current_cycles = a64_machine_guest_cycles(state->machine);
  if ((uint64_t)A64_PAL_CYCLES_PER_FRAME > UINT64_MAX - current_cycles) {
    return LF_LIMIT_EXCEEDED;
  }
  input_state.joystick_port1 = (uint8_t)(state->pending_buttons & 0x1FU);
  input_state.joystick_port2 = (uint8_t)((state->pending_buttons >> 8U) & 0x1FU);
  machine_status = a64_machine_schedule_input(state->machine, current_cycles,
                                               &input_state);
  if (machine_status != A64_OK) {
    return machine_status == A64_NOT_LOADED ? LF_INVALID_ARGUMENT
                                            : LF_LIMIT_EXCEEDED;
  }
  memset(&machine_result, 0, sizeof(machine_result));
  machine_status = a64_machine_advance_av(
      state->machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME,
      request->audio_data, request->audio_capacity_samples, &machine_result);
  if (machine_status != A64_OK) {
    return machine_status == A64_NOT_LOADED ? LF_INVALID_ARGUMENT
                                            : LF_LIMIT_EXCEEDED;
  }
  machine_status = a64_machine_copy_frame_rgb24(
      state->machine, request->video_data, request->video_capacity_bytes,
      request->video_stride_bytes);
  if (machine_status != A64_OK ||
      a64_machine_cpu_halt(state->machine, &halt) != A64_OK) {
    return LF_LIMIT_EXCEEDED;
  }
  *out = (lf_run_result){
      .struct_size = sizeof(*out),
      .requested_units = request->work_units,
      .actual_units = 1U,
      .overshoot_units = 0U,
      .sampled_buttons = state->pending_buttons,
      .video_valid = machine_result.frame_valid != 0U ? 1U : 0U,
      .audio_valid = 1U,
      .cumulative_units = a64_machine_frame_count(state->machine),
      .core_ticks_valid = 0U,
      .cumulative_core_ticks = 0U,
      .time_unit = LF_TIME_FRAME,
      .core_tick_time_unit = LF_TIME_FRAME,
      .stop_reason = halt.halted != 0U ? LF_STOP_CORE_HALTED
                                       : LF_STOP_BUDGET_REACHED,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = A64_FRAME_WIDTH,
      .video_height = A64_FRAME_HEIGHT,
      .audio_rate_numerator = A64_AUDIO_SAMPLE_RATE_HZ,
      .audio_rate_denominator = 1U,
      .audio_channels = 1U,
      .video_stride_bytes = request->video_stride_bytes,
      .video_extent_bytes = video_extent,
      .audio_produced_samples = machine_result.audio_samples_produced,
  };
  return LF_OK;
}
