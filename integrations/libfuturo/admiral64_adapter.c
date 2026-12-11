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
#define A64_VIDEO_BPP ((size_t)3U)
#define A64_VIDEO_ROW_BYTES ((size_t)A64_FRAME_WIDTH * A64_VIDEO_BPP)

struct lf_admiral64_state {
  lf_allocate_fn allocate;
  lf_deallocate_fn deallocate;
  void *allocator_context;
  a64_machine *machine;
  int loaded;
};

static int is_supported_configuration(const char *configuration_id) {
  return configuration_id == NULL ||
         strcmp(configuration_id, A64_CONFIGURATION_ID) == 0;
}

lf_status lf_admiral64_query_profile(const char *profile_id,
                                     const char *configuration_id,
                                     lf_profile *out) {
  if (profile_id == NULL || strcmp(profile_id, A64_PROFILE_ID) != 0) {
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
      .max_work_units = 1U,
      .max_guest_units = 1U,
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
      .audio_rate_numerator = 0U,
      .audio_rate_denominator = 0U,
      .audio_channels = 0U,
      .min_video_stride_bytes = A64_VIDEO_ROW_BYTES,
      .max_audio_samples_per_call = 0U,
      .media_extent_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES,
      .max_content_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES,
      .effective_configuration_id = A64_CONFIGURATION_ID,
      .frame_rate_numerator = 50U,
      .frame_rate_denominator = 1U,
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
  case LF_CAP_BOUNDED_EXECUTION:
  case LF_CAP_SOFTWARE_VIDEO:
    *supported = 1U;
    return LF_OK;
  case LF_CAP_LOGICAL_INPUT:
  case LF_CAP_AUDIO:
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
  if (input->buttons != 0U) {
    return LF_UNSUPPORTED;
  }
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
  *out = (lf_load_result){.struct_size = sizeof(*out)};
  if (state == NULL || request == NULL ||
      request->struct_size != sizeof(*request) || request->content_data == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  if (!is_supported_configuration(request->configuration_id) ||
      request->content_size_bytes != A64_DIAGNOSTIC_PAYLOAD_BYTES) {
    return LF_UNSUPPORTED;
  }
  payload = request->content_data;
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
    return status == A64_RESOURCE_EXHAUSTED ? LF_RESOURCE_EXHAUSTED
                                             : LF_INVALID_ARGUMENT;
  }
  state->loaded = 1;
  *out = (lf_load_result){
      .struct_size = sizeof(*out),
      .loaded = 1U,
      .content_size_bytes = request->content_size_bytes,
      .effective_configuration_id = A64_CONFIGURATION_ID,
  };
  return LF_OK;
}

static int checked_video_extent(size_t stride_bytes, size_t *extent_bytes) {
  const size_t rows_before_last = (size_t)A64_FRAME_HEIGHT - 1U;
  size_t row_offset;
  if (stride_bytes < A64_VIDEO_ROW_BYTES ||
      (rows_before_last != 0U && stride_bytes > SIZE_MAX / rows_before_last)) {
    return 0;
  }
  row_offset = rows_before_last * stride_bytes;
  if (A64_VIDEO_ROW_BYTES > SIZE_MAX - row_offset) {
    return 0;
  }
  *extent_bytes = row_offset + A64_VIDEO_ROW_BYTES;
  return 1;
}

lf_status lf_admiral64_advance(lf_admiral64_state *state,
                               const lf_run_request *request,
                               lf_run_result *out) {
  size_t video_extent = 0U;
  a64_status machine_status;
  if (out == NULL || out->struct_size != sizeof(*out)) {
    return LF_INVALID_ARGUMENT;
  }
  *out = (lf_run_result){
      .struct_size = sizeof(*out),
      .stop_reason = LF_STOP_REJECTED,
      .time_unit = LF_TIME_FRAME,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = A64_FRAME_WIDTH,
      .video_height = A64_FRAME_HEIGHT,
      .video_stride_bytes = request == NULL ? 0U : request->video_stride_bytes,
  };
  if (state == NULL || request == NULL ||
      request->struct_size != sizeof(*request)) {
    return LF_INVALID_ARGUMENT;
  }
  if (!state->loaded) {
    return LF_INVALID_ARGUMENT;
  }
  if (request->work_units == 0U) {
    return LF_INVALID_ARGUMENT;
  }
  if (request->work_units > 1U) {
    return LF_LIMIT_EXCEEDED;
  }
  if (request->audio_data != NULL || request->audio_capacity_samples != 0U) {
    return LF_UNSUPPORTED;
  }
  if (request->video_data == NULL) {
    return LF_INVALID_ARGUMENT;
  }
  if (!checked_video_extent(request->video_stride_bytes, &video_extent)) {
    return LF_LIMIT_EXCEEDED;
  }
  if (request->video_capacity_bytes < video_extent) {
    return LF_BUFFER_TOO_SMALL;
  }

  machine_status = a64_machine_advance_cycles(
      state->machine, (uint64_t)A64_PAL_CYCLES_PER_FRAME);
  if (machine_status != A64_OK) {
    return machine_status == A64_NOT_LOADED ? LF_INVALID_ARGUMENT
                                             : LF_LIMIT_EXCEEDED;
  }
  machine_status = a64_machine_copy_frame_rgb24(
      state->machine, request->video_data, request->video_capacity_bytes,
      request->video_stride_bytes);
  if (machine_status != A64_OK) {
    return LF_LIMIT_EXCEEDED;
  }
  *out = (lf_run_result){
      .struct_size = sizeof(*out),
      .requested_units = request->work_units,
      .actual_units = 1U,
      .overshoot_units = 0U,
      .sampled_buttons = 0U,
      .video_valid = 1U,
      .audio_valid = 0U,
      .cumulative_units = a64_machine_frame_count(state->machine),
      .core_ticks_valid = 0U,
      .cumulative_core_ticks = 0U,
      .time_unit = LF_TIME_FRAME,
      .core_tick_time_unit = LF_TIME_FRAME,
      .stop_reason = LF_STOP_BUDGET_REACHED,
      .video_format = LF_VIDEO_RGB24,
      .audio_encoding = LF_AUDIO_S16_NATIVE,
      .audio_layout = LF_AUDIO_INTERLEAVED,
      .video_width = A64_FRAME_WIDTH,
      .video_height = A64_FRAME_HEIGHT,
      .video_stride_bytes = request->video_stride_bytes,
      .video_extent_bytes = video_extent,
      .audio_produced_samples = 0U,
  };
  return LF_OK;
}
