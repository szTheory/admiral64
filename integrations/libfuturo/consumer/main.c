#include <libfuturo/libfuturo.h>

#include "pal_diagnostic.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_PROFILE_ID "admiral64-pal-diagnostic"
#define A64_CONFIGURATION_ID "admiral64-pal-diagnostic-default"
#define A64_FRAME_WIDTH UINT32_C(384)
#define A64_FRAME_HEIGHT UINT32_C(272)
#define A64_FRAME_ROW_BYTES ((size_t)A64_FRAME_WIDTH * 3U)
#define A64_FRAME_BYTES (A64_FRAME_ROW_BYTES * (size_t)A64_FRAME_HEIGHT)
#define A64_FRAME_PAD ((size_t)7U)
#define A64_PADDED_STRIDE (A64_FRAME_ROW_BYTES + A64_FRAME_PAD)
#define A64_PADDED_EXTENT \
  ((size_t)(A64_FRAME_HEIGHT - 1U) * A64_PADDED_STRIDE + A64_FRAME_ROW_BYTES)
#define A64_PADDED_BUFFER (A64_PADDED_EXTENT + (size_t)16U)
#define A64_AUDIO_RATE UINT64_C(48000)
#define A64_GUEST_CLOCK UINT64_C(985248)
#define A64_PAL_CYCLES UINT64_C(19656)
#define A64_MAX_AUDIO_SAMPLES ((size_t)958U)
#define A64_INPUT_MASK UINT32_C(0x00001F1F)
#define A64_DIAGNOSTIC_BASIC_BYTES ((size_t)8192U)

#ifndef EXPECTED_BUILD_ID
#error "EXPECTED_BUILD_ID must be supplied by the configure-time receipt"
#endif

typedef struct allocation_counts {
  size_t calls;
  size_t allocations;
  size_t deallocations;
  size_t fail_at;
} allocation_counts;

static int check_condition(int condition, const char *name) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s\n", name);
    return 0;
  }
  return 1;
}

#define CHECK(condition, name) \
  do {                         \
    if (!check_condition((condition), (name))) { \
      goto done;               \
    }                          \
  } while (0)

static void *counted_allocate(void *context, size_t bytes) {
  allocation_counts *counts = context;
  void *allocation;
  ++counts->calls;
  if (counts->fail_at != 0U && counts->calls == counts->fail_at) {
    return NULL;
  }
  allocation = malloc(bytes);
  if (allocation != NULL) {
    ++counts->allocations;
  }
  return allocation;
}

static void counted_deallocate(void *context, void *allocation) {
  allocation_counts *counts = context;
  if (allocation != NULL) {
    ++counts->deallocations;
  }
  free(allocation);
}

static int check_capability(const char *configuration,
                            lf_capability capability,
                            lf_status expected_status,
                            uint32_t expected_supported) {
  uint32_t supported = UINT32_MAX;
  const lf_status status = lf_get_capability(
      A64_PROFILE_ID, configuration, capability, &supported);
  if (status != expected_status || supported != expected_supported) {
    (void)fprintf(stderr,
                  "FAIL: capability=%d status=%d supported=%u expected=%u\n",
                  (int)capability, (int)status, supported,
                  expected_supported);
    return 0;
  }
  return 1;
}

static int generate_payload(uint8_t *payload, size_t capacity,
                            size_t *payload_size) {
  return a64_pal_diagnostic_generate(payload, capacity, payload_size) &&
         *payload_size == A64_DIAGNOSTIC_PAYLOAD_BYTES;
}

static lf_run_request make_run_request(uint32_t work_units,
                                       uint8_t *video,
                                       size_t video_capacity,
                                       size_t video_stride,
                                       int16_t *audio,
                                       size_t audio_capacity) {
  return (lf_run_request){
      .struct_size = sizeof(lf_run_request),
      .work_units = work_units,
      .video_data = video,
      .video_capacity_bytes = video_capacity,
      .video_stride_bytes = video_stride,
      .audio_data = audio,
      .audio_capacity_samples = audio_capacity,
  };
}

static lf_status set_buttons(lf_instance *instance, uint32_t buttons) {
  const lf_input input = {
      .struct_size = sizeof(lf_input),
      .buttons = buttons,
  };
  return lf_set_input(instance, &input);
}

static lf_status run_with_buttons(lf_instance *instance, uint32_t buttons,
                                  uint8_t *video, size_t video_capacity,
                                  size_t video_stride, int16_t *audio,
                                  size_t audio_capacity,
                                  lf_run_result *result) {
  lf_run_request request = make_run_request(
      1U, video, video_capacity, video_stride, audio, audio_capacity);
  const lf_status input_status = set_buttons(instance, buttons);
  if (input_status != LF_OK) {
    return input_status;
  }
  *result = (lf_run_result){.struct_size = sizeof(*result)};
  return lf_advance(instance, &request, result);
}

static size_t samples_for_frame(uint64_t frame_number) {
  const uint64_t total =
      frame_number * A64_PAL_CYCLES * A64_AUDIO_RATE / A64_GUEST_CLOCK;
  const uint64_t previous =
      (frame_number - 1U) * A64_PAL_CYCLES * A64_AUDIO_RATE /
      A64_GUEST_CLOCK;
  return (size_t)(total - previous);
}

static int output_is_byte(const uint8_t *bytes, size_t length,
                          uint8_t expected) {
  size_t index;
  for (index = 0U; index < length; ++index) {
    if (bytes[index] != expected) {
      return 0;
    }
  }
  return 1;
}

static int padding_is_untouched(const uint8_t *frame, uint8_t expected) {
  uint32_t row;
  size_t index;
  for (row = 0U; row < A64_FRAME_HEIGHT; ++row) {
    const size_t start = (size_t)row * A64_PADDED_STRIDE + A64_FRAME_ROW_BYTES;
    for (index = 0U; index < A64_FRAME_PAD; ++index) {
      if (frame[start + index] != expected) {
        return 0;
      }
    }
  }
  for (index = A64_PADDED_EXTENT; index < A64_PADDED_BUFFER; ++index) {
    if (frame[index] != expected) {
      return 0;
    }
  }
  return 1;
}

static int test_profile_contract(void) {
  lf_profile profile = {.struct_size = sizeof(profile)};
  lf_profile named = {.struct_size = sizeof(named)};
  lf_profile invalid = {.struct_size = sizeof(invalid)};
  int ok = 0;

  CHECK(lf_get_profile(A64_PROFILE_ID, NULL, &profile) == LF_OK,
        "default PAL profile query succeeds");
  if (profile.frame_rate_numerator != 13684U ||
      profile.frame_rate_denominator != 273U) {
    (void)fprintf(stderr,
                  "FAIL: exact PAL cadence expected=13684/273 actual=%u/%u\n",
                  profile.frame_rate_numerator,
                  profile.frame_rate_denominator);
    goto done;
  }
  CHECK(lf_get_profile(A64_PROFILE_ID, A64_CONFIGURATION_ID, &named) == LF_OK,
        "named default configuration query succeeds");
  CHECK(strcmp(profile.profile_id, A64_PROFILE_ID) == 0 &&
            strcmp(profile.core_id, "admiral64") == 0 &&
            strcmp(profile.build_id, EXPECTED_BUILD_ID) == 0 &&
            profile.api_revision == 1U && profile.behavior_revision == 1U &&
            profile.input_mask == A64_INPUT_MASK &&
            profile.max_work_units == 1U &&
            profile.atomic_quantum_units == 1U &&
            profile.max_overshoot_units == 0U &&
            profile.time_unit == LF_TIME_FRAME &&
            profile.input_sampling == LF_INPUT_AT_ADVANCE_START &&
            profile.video_format == LF_VIDEO_RGB24 &&
            profile.audio_encoding == LF_AUDIO_S16_NATIVE &&
            profile.audio_layout == LF_AUDIO_INTERLEAVED &&
            profile.video_width == A64_FRAME_WIDTH &&
            profile.video_height == A64_FRAME_HEIGHT &&
            profile.video_bytes_per_pixel == 3U &&
            profile.min_video_stride_bytes == A64_FRAME_ROW_BYTES &&
            profile.audio_rate_numerator == 48000U &&
            profile.audio_rate_denominator == 1U &&
            profile.audio_channels == 1U &&
            profile.max_audio_samples_per_call == A64_MAX_AUDIO_SAMPLES &&
            profile.media_extent_bytes == 0U &&
            profile.max_content_bytes == A64_DIAGNOSTIC_PAYLOAD_BYTES &&
            strcmp(profile.effective_configuration_id,
                   A64_CONFIGURATION_ID) == 0 &&
            profile.frame_rate_numerator == 13684U &&
            profile.frame_rate_denominator == 273U,
        "profile declares exact bounded PAL video, audio, work and input values");
  CHECK(strcmp(named.effective_configuration_id,
               profile.effective_configuration_id) == 0 &&
            strcmp(named.build_id, profile.build_id) == 0,
        "default and named configuration identities agree");
  CHECK(lf_get_profile("admiral64-unknown", NULL, &invalid) ==
            LF_INVALID_ARGUMENT,
        "unknown profile uses the SDK invalid-argument status");
  CHECK(lf_get_profile(A64_PROFILE_ID, "admiral64-pal-diagnostic-other",
                       &invalid) == LF_UNSUPPORTED,
        "unknown configuration is explicitly unsupported");
  CHECK(lf_get_profile(A64_PROFILE_ID, NULL, NULL) == LF_INVALID_ARGUMENT,
        "profile query rejects a null output record");
  CHECK(check_capability(NULL, LF_CAP_LOGICAL_INPUT, LF_OK, 1U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_LOGICAL_INPUT,
                             LF_OK, 1U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_BOUNDED_EXECUTION,
                             LF_OK, 1U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_SOFTWARE_VIDEO,
                             LF_OK, 1U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_AUDIO, LF_OK, 1U),
        "input, bounded work, software video and audio are advertised");
  CHECK(check_capability(A64_CONFIGURATION_ID,
                         LF_CAP_IN_MEMORY_MEDIA_COPY, LF_UNSUPPORTED, 0U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_SNAPSHOT,
                             LF_UNSUPPORTED, 0U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_HARDWARE_VIDEO,
                             LF_UNSUPPORTED, 0U) &&
            check_capability(A64_CONFIGURATION_ID, LF_CAP_CONCURRENT_USE,
                             LF_UNSUPPORTED, 0U),
        "unsupported capabilities return zero support");
  CHECK(check_capability("wrong-configuration", LF_CAP_AUDIO,
                         LF_UNSUPPORTED, 0U) &&
            check_capability(A64_CONFIGURATION_ID, (lf_capability)999,
                             LF_INVALID_ARGUMENT, 0U),
        "unsupported selectors return the declared status and zero support");
  CHECK(lf_get_capability(A64_PROFILE_ID, NULL, LF_CAP_AUDIO, NULL) ==
            LF_INVALID_ARGUMENT,
        "capability query rejects a null output pointer");
  ok = 1;

done:
  return ok;
}

static int test_allocator_lifecycle(void) {
  size_t fail_at;
  int saw_success = 0;
  allocation_counts unpaired_counts = {0U, 0U, 0U, 0U};
  lf_create_options unpaired = {
      .struct_size = sizeof(unpaired),
      .allocate = counted_allocate,
      .deallocate = NULL,
      .allocator_context = &unpaired_counts,
  };
  lf_instance *instance = NULL;
  int ok = 0;

  CHECK(lf_create("admiral64-unknown", NULL, &instance) ==
            LF_INVALID_ARGUMENT &&
            instance == NULL,
        "create rejects an unknown profile and clears the owner handle");
  instance = (lf_instance *)(uintptr_t)1U;
  CHECK(lf_create(A64_PROFILE_ID, &unpaired, &instance) ==
            LF_INVALID_ARGUMENT &&
            instance == NULL && unpaired_counts.allocations == 0U,
        "create rejects an incomplete allocator pair before allocation");
  for (fail_at = 1U; fail_at <= 16U; ++fail_at) {
    allocation_counts counts = {0U, 0U, 0U, fail_at};
    lf_create_options options = {
        .struct_size = sizeof(options),
        .allocate = counted_allocate,
        .deallocate = counted_deallocate,
        .allocator_context = &counts,
    };
    lf_status status;
    instance = (lf_instance *)(uintptr_t)1U;
    status = lf_create(A64_PROFILE_ID, &options, &instance);
    if (status == LF_OK) {
      CHECK(instance != NULL, "successful create transfers an instance handle");
      CHECK(lf_destroy(&instance) == LF_OK && instance == NULL,
            "destroy consumes and clears the owned handle");
      CHECK(counts.allocations == counts.deallocations,
            "successful create/destroy balances every custom allocation");
      saw_success = 1;
      break;
    }
    CHECK(status == LF_RESOURCE_EXHAUSTED && instance == NULL,
          "allocator refusal returns resource exhausted without a handle");
    CHECK(counts.allocations == counts.deallocations,
          "partial create releases every allocation after allocator refusal");
  }
  CHECK(saw_success, "allocation-failure sweep reaches a successful create");
  CHECK(lf_destroy(&instance) == LF_OK && instance == NULL,
        "destroy accepts an already-cleared handle");
  CHECK(lf_destroy(NULL) == LF_INVALID_ARGUMENT,
        "destroy rejects a null owner-handle pointer");
  ok = 1;

done:
  lf_destroy(&instance);
  return ok;
}

static lf_status load_request(lf_instance *instance, const uint8_t *payload,
                              size_t payload_size,
                              const char *configuration,
                              lf_load_result *result) {
  const lf_load_request request = {
      .struct_size = sizeof(lf_load_request),
      .content_data = payload,
      .content_size_bytes = payload_size,
      .configuration_id = configuration,
  };
  *result = (lf_load_result){.struct_size = sizeof(*result)};
  return lf_load(instance, &request, result);
}

static int is_fresh_load_result(const lf_load_result *result) {
  return result->struct_size == sizeof(*result) && result->loaded == 0U &&
         result->content_size_bytes == 0U &&
         result->effective_configuration_id == NULL;
}

static int test_fresh_load_refusals(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t malformed[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t foreign[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t altered[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t oversized[A64_DIAGNOSTIC_PAYLOAD_BYTES + 1U];
  uint8_t frame[A64_FRAME_BYTES];
  int16_t audio[A64_MAX_AUDIO_SAMPLES];
  size_t payload_size = 0U;
  lf_load_result result = {.struct_size = sizeof(result)};
  lf_load_request request = {
      .struct_size = sizeof(request),
      .content_data = payload,
      .content_size_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES,
      .configuration_id = NULL,
  };
  lf_instance *instance = NULL;
  lf_run_result run_result = {.struct_size = sizeof(run_result)};
  lf_run_request run = make_run_request(1U, frame, sizeof(frame),
                                        A64_FRAME_ROW_BYTES, audio,
                                        A64_MAX_AUDIO_SAMPLES);
  int ok = 0;

  CHECK(generate_payload(payload, sizeof(payload), &payload_size),
        "authored fixture generates for refusal tests");
  CHECK(lf_create(A64_PROFILE_ID, NULL, &instance) == LF_OK &&
            instance != NULL,
        "fresh-refusal instance is created");
  CHECK(lf_load(instance, NULL, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "missing load request is malformed and reports an unloaded result");
  request.struct_size = 0U;
  CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "malformed load record is rejected with unloaded metadata");
  request.struct_size = sizeof(request);
  request.content_data = NULL;
  CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "null content pointer is rejected as malformed");
  request.content_data = payload;
  request.content_size_bytes = 0U;
  CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "empty content is rejected as malformed");
  request.content_size_bytes = payload_size - 1U;
  CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "truncated authored content is rejected as malformed");

  memcpy(malformed, payload, sizeof(malformed));
  malformed[4] = UINT8_C(2);
  request.content_data = malformed;
  request.content_size_bytes = sizeof(malformed);
  CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "unsupported diagnostic version is malformed");
  memcpy(malformed, payload, sizeof(malformed));
  malformed[6] = UINT8_C(1);
  CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
            is_fresh_load_result(&result),
        "nonzero diagnostic reserved bytes are malformed");

  memcpy(foreign, payload, sizeof(foreign));
  foreign[0] = (uint8_t)'X';
  request.content_data = foreign;
  CHECK(lf_load(instance, &request, &result) == LF_UNSUPPORTED &&
            is_fresh_load_result(&result),
        "foreign content type is unsupported, not malformed");
  memcpy(altered, payload, sizeof(altered));
  altered[A64_DIAGNOSTIC_HEADER_BYTES + A64_DIAGNOSTIC_BASIC_BYTES + 200U] ^=
      UINT8_C(1);
  request.content_data = altered;
  CHECK(lf_load(instance, &request, &result) == LF_UNSUPPORTED &&
            is_fresh_load_result(&result),
        "well-formed but unrecognized diagnostic content is unsupported");

  memcpy(oversized, payload, sizeof(payload));
  oversized[sizeof(payload)] = 0U;
  request.content_data = oversized;
  request.content_size_bytes = sizeof(oversized);
  CHECK(lf_load(instance, &request, &result) == LF_LIMIT_EXCEEDED &&
            is_fresh_load_result(&result),
        "content above the profile maximum is rejected before parsing");
  request.content_data = payload;
  request.content_size_bytes = payload_size;
  request.configuration_id = "admiral64-pal-diagnostic-other";
  CHECK(lf_load(instance, &request, &result) == LF_UNSUPPORTED &&
            is_fresh_load_result(&result),
        "alien configuration is unsupported on a fresh instance");

  request.configuration_id = NULL;
  result = (lf_load_result){.struct_size = sizeof(result) - 1U,
                            .loaded = UINT32_C(0x5A),
                            .content_size_bytes = (size_t)0x5A5AU,
                            .effective_configuration_id = "sentinel"};
  {
    const lf_load_result before = result;
    CHECK(lf_load(instance, &request, &result) == LF_INVALID_ARGUMENT &&
              memcmp(&result, &before, sizeof(result)) == 0,
          "malformed result record is left untouched");
  }

  memset(frame, 0x5A, sizeof(frame));
  memset(audio, 0x6B, sizeof(audio));
  run_result = (lf_run_result){.struct_size = sizeof(run_result)};
  CHECK(lf_advance(instance, &run, &run_result) == LF_INVALID_ARGUMENT &&
            run_result.actual_units == 0U &&
            run_result.stop_reason == LF_STOP_REJECTED &&
            run_result.video_valid == 0U && run_result.audio_valid == 0U &&
            output_is_byte(frame, sizeof(frame), 0x5A) &&
            output_is_byte((const uint8_t *)audio, sizeof(audio), 0x6B),
        "unloaded execution refuses without progress or output writes");
  ok = 1;

done:
  lf_destroy(&instance);
  return ok;
}

static int expect_loaded_refusal(lf_instance *instance,
                                 const lf_load_request *request,
                                 lf_status expected_status) {
  lf_load_result result = {.struct_size = sizeof(result)};
  const lf_status status = lf_load(instance, request, &result);
  if (status != expected_status || result.struct_size != sizeof(result) ||
      result.loaded != 1U ||
      result.content_size_bytes != A64_DIAGNOSTIC_PAYLOAD_BYTES ||
      result.effective_configuration_id == NULL ||
      strcmp(result.effective_configuration_id, A64_CONFIGURATION_ID) != 0) {
    (void)fprintf(stderr,
                  "FAIL: rejected replacement status=%d expected=%d loaded=%u\n",
                  (int)status, (int)expected_status, result.loaded);
    return 0;
  }
  return 1;
}

static int create_loaded_instance(lf_instance **instance,
                                  const lf_create_options *options,
                                  const uint8_t *payload,
                                  const char *configuration) {
  lf_load_result result = {.struct_size = sizeof(result)};
  if (lf_create(A64_PROFILE_ID, options, instance) != LF_OK ||
      *instance == NULL ||
      load_request(*instance, payload, A64_DIAGNOSTIC_PAYLOAD_BYTES,
                   configuration, &result) != LF_OK ||
      result.loaded != 1U ||
      result.content_size_bytes != A64_DIAGNOSTIC_PAYLOAD_BYTES ||
      result.effective_configuration_id == NULL ||
      strcmp(result.effective_configuration_id, A64_CONFIGURATION_ID) != 0) {
    lf_destroy(instance);
    return 0;
  }
  return 1;
}

static int test_active_load_rollback_and_ownership(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t retry_payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t malformed[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t foreign[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t altered[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t oversized[A64_DIAGNOSTIC_PAYLOAD_BYTES + 1U];
  uint8_t subject_frame[A64_FRAME_BYTES];
  uint8_t control_frame[A64_FRAME_BYTES];
  int16_t subject_audio[A64_MAX_AUDIO_SAMPLES];
  int16_t control_audio[A64_MAX_AUDIO_SAMPLES];
  size_t payload_size = 0U;
  size_t retry_size = 0U;
  size_t offset;
  size_t live_before;
  allocation_counts counts = {0U, 0U, 0U, 0U};
  lf_create_options options = {
      .struct_size = sizeof(options),
      .allocate = counted_allocate,
      .deallocate = counted_deallocate,
      .allocator_context = &counts,
  };
  lf_load_request request;
  lf_run_result subject_result = {.struct_size = sizeof(subject_result)};
  lf_run_result control_result = {.struct_size = sizeof(control_result)};
  lf_instance *subject = NULL;
  lf_instance *control = NULL;
  int ok = 0;

  CHECK(generate_payload(payload, sizeof(payload), &payload_size) &&
            generate_payload(retry_payload, sizeof(retry_payload),
                             &retry_size) &&
            payload_size == retry_size,
        "authored content generates for active-load rollback");
  CHECK(create_loaded_instance(&subject, &options, payload, NULL) &&
            create_loaded_instance(&control, NULL, payload,
                                   A64_CONFIGURATION_ID),
        "default and named configuration instances load independently");
  memset(payload, 0xA5, sizeof(payload));

  memcpy(malformed, retry_payload, sizeof(malformed));
  malformed[4] = UINT8_C(2);
  request = (lf_load_request){sizeof(request), malformed, sizeof(malformed),
                              A64_CONFIGURATION_ID};
  CHECK(expect_loaded_refusal(subject, &request, LF_INVALID_ARGUMENT),
        "malformed replacement reports and preserves the prior loaded session");
  memcpy(foreign, retry_payload, sizeof(foreign));
  foreign[0] = (uint8_t)'X';
  request.content_data = foreign;
  CHECK(expect_loaded_refusal(subject, &request, LF_UNSUPPORTED),
        "foreign replacement reports and preserves the prior loaded session");
  memcpy(altered, retry_payload, sizeof(altered));
  altered[A64_DIAGNOSTIC_HEADER_BYTES + A64_DIAGNOSTIC_BASIC_BYTES + 200U] ^=
      UINT8_C(1);
  request.content_data = altered;
  CHECK(expect_loaded_refusal(subject, &request, LF_UNSUPPORTED),
        "unrecognized same-size content reports an unsupported refusal");
  request.content_data = retry_payload;
  request.configuration_id = "admiral64-pal-diagnostic-other";
  CHECK(expect_loaded_refusal(subject, &request, LF_UNSUPPORTED),
        "unsupported replacement configuration preserves the active session");
  memcpy(oversized, retry_payload, sizeof(retry_payload));
  oversized[sizeof(retry_payload)] = 0U;
  request.content_data = oversized;
  request.content_size_bytes = sizeof(oversized);
  request.configuration_id = A64_CONFIGURATION_ID;
  CHECK(expect_loaded_refusal(subject, &request, LF_LIMIT_EXCEEDED),
        "oversized replacement preserves the active session");

  live_before = counts.allocations - counts.deallocations;
  for (offset = 1U; offset <= 3U; ++offset) {
    lf_load_result result = {.struct_size = sizeof(result)};
    const size_t failure_call = counts.calls + offset;
    counts.fail_at = failure_call;
    request = (lf_load_request){sizeof(request), retry_payload,
                                sizeof(retry_payload), NULL};
    CHECK(lf_load(subject, &request, &result) == LF_RESOURCE_EXHAUSTED &&
              result.loaded == 1U &&
              result.content_size_bytes == A64_DIAGNOSTIC_PAYLOAD_BYTES &&
              result.effective_configuration_id != NULL &&
              strcmp(result.effective_configuration_id,
                     A64_CONFIGURATION_ID) == 0,
          "firmware-copy allocation refusal preserves the active session");
    counts.fail_at = 0U;
    CHECK(counts.allocations - counts.deallocations == live_before,
          "partial replacement allocations are released exactly once");
  }

  CHECK(set_buttons(subject, 0U) == LF_OK && set_buttons(control, 0U) == LF_OK,
        "control instances receive identical released input");
  {
    lf_run_request subject_request = make_run_request(
        1U, subject_frame, sizeof(subject_frame), A64_FRAME_ROW_BYTES,
        subject_audio, A64_MAX_AUDIO_SAMPLES);
    lf_run_request control_request = make_run_request(
        1U, control_frame, sizeof(control_frame), A64_FRAME_ROW_BYTES,
        control_audio, A64_MAX_AUDIO_SAMPLES);
    CHECK(lf_advance(subject, &subject_request, &subject_result) == LF_OK &&
              lf_advance(control, &control_request, &control_result) == LF_OK,
          "both previously loaded sessions continue after rejected loads");
  }
  CHECK(subject_result.cumulative_units == 1U &&
            control_result.cumulative_units == 1U &&
            subject_result.audio_produced_samples == samples_for_frame(1U) &&
            memcmp(subject_frame, control_frame, sizeof(subject_frame)) == 0 &&
            memcmp(subject_audio, control_audio,
                   samples_for_frame(1U) * sizeof(subject_audio[0])) == 0,
        "accepted content ownership and failed-load rollback preserve continuation");

  request = (lf_load_request){sizeof(request), foreign, sizeof(foreign), NULL};
  CHECK(expect_loaded_refusal(subject, &request, LF_UNSUPPORTED),
        "rejected replacement after progress preserves a running session");
  {
    lf_run_request subject_request = make_run_request(
        1U, subject_frame, sizeof(subject_frame), A64_FRAME_ROW_BYTES,
        subject_audio, A64_MAX_AUDIO_SAMPLES);
    lf_run_request control_request = make_run_request(
        1U, control_frame, sizeof(control_frame), A64_FRAME_ROW_BYTES,
        control_audio, A64_MAX_AUDIO_SAMPLES);
    CHECK(lf_advance(subject, &subject_request, &subject_result) == LF_OK &&
              lf_advance(control, &control_request, &control_result) == LF_OK &&
              subject_result.cumulative_units == 2U &&
              control_result.cumulative_units == 2U &&
              memcmp(subject_frame, control_frame, sizeof(subject_frame)) == 0 &&
              memcmp(subject_audio, control_audio,
                     samples_for_frame(2U) * sizeof(subject_audio[0])) == 0,
          "the active session continues byte-for-byte after a post-progress refusal");
  }
  ok = 1;

done:
  lf_destroy(&subject);
  lf_destroy(&control);
  if (counts.allocations != counts.deallocations) {
    (void)fprintf(stderr,
                  "FAIL: active-load allocator balance allocations=%lu frees=%lu\n",
                  (unsigned long)counts.allocations,
                  (unsigned long)counts.deallocations);
    ok = 0;
  }
  return ok;
}

static int test_video_audio_input_and_preflight(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t subject_frame[A64_PADDED_BUFFER];
  uint8_t control_frame[A64_PADDED_BUFFER];
  int16_t subject_audio[A64_MAX_AUDIO_SAMPLES];
  int16_t control_audio[A64_MAX_AUDIO_SAMPLES];
  size_t payload_size = 0U;
  size_t produced;
  uint32_t frame_number = 0U;
  uint32_t bit;
  lf_run_result subject_result = {.struct_size = sizeof(subject_result)};
  lf_run_result control_result = {.struct_size = sizeof(control_result)};
  lf_instance *subject = NULL;
  lf_instance *control = NULL;
  lf_status status;
  int ok = 0;

  CHECK(generate_payload(payload, sizeof(payload), &payload_size),
        "authored content generates for AV and input");
  CHECK(create_loaded_instance(&subject, NULL, payload, NULL) &&
            create_loaded_instance(&control, NULL, payload,
                                   A64_CONFIGURATION_ID),
        "AV and input control instances load");
  CHECK(set_buttons(subject, UINT32_C(1)) == LF_OK,
        "port one up input becomes pending");
  CHECK(set_buttons(subject, UINT32_C(1) << 16U) == LF_UNSUPPORTED,
        "unsupported full-keyboard control is refused");
  {
    lf_input malformed_input = {
        .struct_size = sizeof(lf_input) - 1U,
        .buttons = 0U,
    };
    CHECK(lf_set_input(subject, &malformed_input) == LF_INVALID_ARGUMENT,
          "bad input record size is rejected before changing pending buttons");
  }

  memset(subject_frame, 0x5A, sizeof(subject_frame));
  memset(subject_audio, 0x6B, sizeof(subject_audio));
  {
    lf_run_request zero = make_run_request(
        0U, subject_frame, sizeof(subject_frame), A64_PADDED_STRIDE,
        subject_audio, A64_MAX_AUDIO_SAMPLES);
    subject_result = (lf_run_result){.struct_size = sizeof(subject_result)};
    CHECK(lf_advance(subject, &zero, &subject_result) == LF_OK &&
              subject_result.requested_units == 0U &&
              subject_result.actual_units == 0U &&
              subject_result.overshoot_units == 0U &&
              subject_result.sampled_buttons == 0U &&
              subject_result.cumulative_units == 0U &&
              subject_result.stop_reason == LF_STOP_BUDGET_REACHED &&
              subject_result.video_valid == 0U &&
              subject_result.audio_valid == 0U &&
              subject_result.video_extent_bytes == 0U &&
              subject_result.audio_produced_samples == 0U &&
              output_is_byte(subject_frame, sizeof(subject_frame), 0x5A) &&
              output_is_byte((const uint8_t *)subject_audio,
                             sizeof(subject_audio), 0x6B),
          "zero work reports no AV, does not advance, and leaves pending input unsampled");
  }

  {
    lf_run_request rejected = make_run_request(
        2U, subject_frame, sizeof(subject_frame), A64_PADDED_STRIDE,
        subject_audio, A64_MAX_AUDIO_SAMPLES);
    memset(subject_frame, 0x5A, sizeof(subject_frame));
    memset(subject_audio, 0x6B, sizeof(subject_audio));
    subject_result = (lf_run_result){.struct_size = sizeof(subject_result)};
    CHECK(lf_advance(subject, &rejected, &subject_result) == LF_LIMIT_EXCEEDED &&
              subject_result.actual_units == 0U &&
              subject_result.cumulative_units == 0U &&
              output_is_byte(subject_frame, sizeof(subject_frame), 0x5A) &&
              output_is_byte((const uint8_t *)subject_audio,
                             sizeof(subject_audio), 0x6B),
          "excessive work is rejected before input sampling, progress, or writes");
    rejected.work_units = 1U;
    rejected.video_capacity_bytes = A64_PADDED_EXTENT - 1U;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_BUFFER_TOO_SMALL &&
              output_is_byte(subject_frame, sizeof(subject_frame), 0x5A) &&
              output_is_byte((const uint8_t *)subject_audio,
                             sizeof(subject_audio), 0x6B),
          "one-byte-short video extent is rejected without writes");
    rejected.video_capacity_bytes = sizeof(subject_frame);
    rejected.video_stride_bytes = A64_FRAME_ROW_BYTES - 1U;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_INVALID_ARGUMENT &&
              output_is_byte(subject_frame, sizeof(subject_frame), 0x5A),
          "stride shorter than one RGB row is an invalid request");
    rejected.video_stride_bytes = SIZE_MAX;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_LIMIT_EXCEEDED &&
              output_is_byte(subject_frame, sizeof(subject_frame), 0x5A),
          "overflowing row extent is rejected before arithmetic or writes");
    rejected.video_stride_bytes = A64_PADDED_STRIDE;
    rejected.video_capacity_bytes = sizeof(subject_frame);
    rejected.audio_capacity_samples = A64_MAX_AUDIO_SAMPLES - 1U;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_BUFFER_TOO_SMALL &&
              output_is_byte(subject_frame, sizeof(subject_frame), 0x5A) &&
              output_is_byte((const uint8_t *)subject_audio,
                             sizeof(subject_audio), 0x6B),
          "one-sample-short PCM capacity is rejected before progress");
    rejected.audio_capacity_samples = A64_MAX_AUDIO_SAMPLES;
    rejected.video_data = NULL;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_INVALID_ARGUMENT,
          "positive work requires a video destination");
    rejected.video_data = subject_frame;
    rejected.audio_data = NULL;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_INVALID_ARGUMENT,
          "positive work requires an audio destination");
    rejected.audio_data = subject_audio;
    rejected.struct_size -= 1U;
    CHECK(lf_advance(subject, &rejected, &subject_result) ==
              LF_INVALID_ARGUMENT,
          "malformed run request size is rejected");
  }

  memset(subject_frame, 0x5A, sizeof(subject_frame));
  memset(subject_audio, 0x6B, sizeof(subject_audio));
  subject_result = (lf_run_result){.struct_size = sizeof(subject_result)};
  {
    lf_run_request request = make_run_request(
        1U, subject_frame, A64_PADDED_EXTENT, A64_PADDED_STRIDE,
        subject_audio, A64_MAX_AUDIO_SAMPLES);
    status = lf_advance(subject, &request, &subject_result);
  }
  CHECK(status == LF_OK, "first complete AV frame advances successfully");
  ++frame_number;
  produced = samples_for_frame(frame_number);
  CHECK(subject_result.requested_units == 1U &&
            subject_result.actual_units == 1U &&
            subject_result.overshoot_units == 0U &&
            subject_result.sampled_buttons == 1U &&
            subject_result.cumulative_units == frame_number &&
            subject_result.core_ticks_valid == 0U &&
            subject_result.cumulative_core_ticks == 0U &&
            subject_result.time_unit == LF_TIME_FRAME &&
            subject_result.video_valid == 1U &&
            subject_result.audio_valid == 1U &&
            subject_result.video_format == LF_VIDEO_RGB24 &&
            subject_result.audio_encoding == LF_AUDIO_S16_NATIVE &&
            subject_result.audio_layout == LF_AUDIO_INTERLEAVED &&
            subject_result.video_width == A64_FRAME_WIDTH &&
            subject_result.video_height == A64_FRAME_HEIGHT &&
            subject_result.audio_rate_numerator == 48000U &&
            subject_result.audio_rate_denominator == 1U &&
            subject_result.audio_channels == 1U &&
            subject_result.video_stride_bytes == A64_PADDED_STRIDE &&
            subject_result.video_extent_bytes == A64_PADDED_EXTENT &&
            subject_result.audio_produced_samples == produced &&
            subject_result.stop_reason == LF_STOP_BUDGET_REACHED,
        "frame result reports complete work, bounded RGB24, and mono PCM metadata");
  CHECK(produced == 957U && samples_for_frame(2U) == 958U,
        "consecutive PAL frames declare literal PCM sample counts 957 then 958");
  CHECK(subject_frame[0] == 0x00U && subject_frame[1] == 0xCCU &&
            subject_frame[2] == 0x55U &&
            padding_is_untouched(subject_frame, 0x5A),
        "guest-visible port-one press changes the pixel while row padding stays intact");
  {
    size_t index;
    size_t nonzero = 0U;
    int32_t minimum = INT32_MAX;
    int32_t maximum = INT32_MIN;
    for (index = 0U; index < produced; ++index) {
      const int32_t sample = subject_audio[index];
      if (sample != 0) {
        ++nonzero;
      }
      if (sample < minimum) {
        minimum = sample;
      }
      if (sample > maximum) {
        maximum = sample;
      }
    }
    CHECK(nonzero > 100U && minimum < -5000 && maximum > 5000,
          "authored digital SID tone produces audible nonzero S16 samples");
  }
  CHECK(output_is_byte((const uint8_t *)(subject_audio + produced),
                       (A64_MAX_AUDIO_SAMPLES - produced) * sizeof(int16_t),
                       0x6B),
        "PCM bytes after the declared produced extent remain untouched");

  memset(control_frame, 0x5A, sizeof(control_frame));
  memset(control_audio, 0x6B, sizeof(control_audio));
  CHECK(run_with_buttons(control, 0U, control_frame, A64_PADDED_EXTENT,
                         A64_PADDED_STRIDE, control_audio,
                         A64_MAX_AUDIO_SAMPLES, &control_result) == LF_OK,
        "released control instance advances its first frame");
  CHECK(control_result.sampled_buttons == 0U &&
            control_result.audio_produced_samples == produced &&
            control_frame[0] == 0x88U && control_frame[1] == 0x00U &&
            control_frame[2] == 0x00U &&
            memcmp(subject_audio, control_audio,
                   produced * sizeof(subject_audio[0])) == 0,
        "released control keeps the original border pixel and matches SID samples");

  memset(subject_frame, 0x5A, sizeof(subject_frame));
  memset(subject_audio, 0x6B, sizeof(subject_audio));
  CHECK(run_with_buttons(subject, 0U, subject_frame, A64_PADDED_EXTENT,
                         A64_PADDED_STRIDE, subject_audio,
                         A64_MAX_AUDIO_SAMPLES, &subject_result) == LF_OK,
        "second frame samples released input");
  ++frame_number;
  CHECK(subject_result.audio_produced_samples == samples_for_frame(frame_number) &&
            subject_result.cumulative_units == frame_number &&
            subject_frame[0] == 0x88U && subject_frame[1] == 0x00U &&
            subject_frame[2] == 0x00U,
        "second consecutive frame reports 958 bounded samples and released border");

  for (bit = 0U; bit <= 12U; ++bit) {
    uint32_t buttons;
    if (bit > 4U && bit < 8U) {
      continue;
    }
    buttons = UINT32_C(1) << bit;
    memset(subject_frame, 0x5A, sizeof(subject_frame));
    memset(subject_audio, 0x6B, sizeof(subject_audio));
    CHECK(run_with_buttons(subject, buttons, subject_frame,
                           A64_PADDED_EXTENT, A64_PADDED_STRIDE,
                           subject_audio, A64_MAX_AUDIO_SAMPLES,
                           &subject_result) == LF_OK,
          "each declared button on both ports is accepted");
    ++frame_number;
    CHECK(subject_result.sampled_buttons == buttons &&
              subject_result.cumulative_units == frame_number &&
              subject_result.audio_produced_samples ==
                  samples_for_frame(frame_number) &&
              padding_is_untouched(subject_frame, 0x5A),
          "advance samples the exact supported mask at the frame boundary");
    if (bit == 0U) {
      CHECK(subject_frame[0] == 0x00U && subject_frame[1] == 0xCCU &&
                subject_frame[2] == 0x55U,
            "port-one up remains visible to the guest after a release edge");
    }
  }

  memset(control_frame, 0x5A, sizeof(control_frame));
  memset(control_audio, 0x6B, sizeof(control_audio));
  {
    lf_run_request zero = make_run_request(
        0U, control_frame, sizeof(control_frame), A64_PADDED_STRIDE,
        control_audio, A64_MAX_AUDIO_SAMPLES);
    CHECK(lf_advance(control, &zero, &control_result) == LF_OK &&
              control_result.cumulative_units == 1U,
          "one instance advances independently of its peer");
  }
  ok = 1;

done:
  lf_destroy(&subject);
  lf_destroy(&control);
  return ok;
}

static int test_media_and_snapshot_refusal(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t media_output[64];
  uint8_t media_source[64];
  uint8_t snapshot_output[64];
  uint8_t subject_frame[A64_FRAME_BYTES];
  uint8_t control_frame[A64_FRAME_BYTES];
  int16_t subject_audio[A64_MAX_AUDIO_SAMPLES];
  int16_t control_audio[A64_MAX_AUDIO_SAMPLES];
  size_t payload_size = 0U;
  size_t required = (size_t)0x1234U;
  lf_media_info media_info = {
      .struct_size = sizeof(media_info),
      .identity = "sentinel-media-identity",
      .extent_bytes = (size_t)0x4567U,
      .guest_generation = UINT64_C(0x12345678),
  };
  lf_media_info media_before = media_info;
  lf_run_result subject_result = {.struct_size = sizeof(subject_result)};
  lf_run_result control_result = {.struct_size = sizeof(control_result)};
  lf_instance *subject = NULL;
  lf_instance *control = NULL;
  int ok = 0;

  CHECK(generate_payload(payload, sizeof(payload), &payload_size),
        "authored content generates for host-operation refusal tests");
  CHECK(create_loaded_instance(&subject, NULL, payload, NULL) &&
            create_loaded_instance(&control, NULL, payload,
                                   A64_CONFIGURATION_ID),
        "host-operation refusal instances load");
  memset(media_output, 0x5A, sizeof(media_output));
  memset(media_source, 0x6B, sizeof(media_source));
  CHECK(lf_copy_media(subject, media_output, sizeof(media_output),
                      &media_info) == LF_UNSUPPORTED &&
            output_is_byte(media_output, sizeof(media_output), 0x5A) &&
            memcmp(&media_info, &media_before, sizeof(media_info)) == 0,
        "media copy explicitly refuses without changing output or result metadata");
  CHECK(lf_import_media(subject, "admiral64-media-v1", media_source,
                        sizeof(media_source)) == LF_UNSUPPORTED,
        "media import explicitly refuses a well-formed writable-media request");
  CHECK(lf_get_snapshot_size(subject, &required) == LF_UNSUPPORTED &&
            required == (size_t)0x1234U,
        "snapshot size explicitly refuses without changing the output extent");
  memset(snapshot_output, 0x5A, sizeof(snapshot_output));
  CHECK(lf_capture_snapshot(subject, snapshot_output,
                            sizeof(snapshot_output)) == LF_UNSUPPORTED &&
            output_is_byte(snapshot_output, sizeof(snapshot_output), 0x5A),
        "snapshot capture explicitly refuses without touching caller bytes");
  CHECK(lf_restore_snapshot(subject, media_source, sizeof(media_source)) ==
            LF_UNSUPPORTED,
        "snapshot restore explicitly refuses a well-formed snapshot span");

  CHECK(run_with_buttons(subject, 0U, subject_frame, sizeof(subject_frame),
                         A64_FRAME_ROW_BYTES, subject_audio,
                         A64_MAX_AUDIO_SAMPLES, &subject_result) == LF_OK &&
            run_with_buttons(control, 0U, control_frame, sizeof(control_frame),
                             A64_FRAME_ROW_BYTES, control_audio,
                             A64_MAX_AUDIO_SAMPLES, &control_result) == LF_OK &&
            subject_result.cumulative_units == 1U &&
            control_result.cumulative_units == 1U &&
            memcmp(subject_frame, control_frame, sizeof(subject_frame)) == 0 &&
            memcmp(subject_audio, control_audio,
                   samples_for_frame(1U) * sizeof(subject_audio[0])) == 0,
        "media and snapshot refusals leave the loaded machine session usable");
  ok = 1;

done:
  lf_destroy(&subject);
  lf_destroy(&control);
  return ok;
}

int main(void) {
  if (!test_profile_contract() || !test_allocator_lifecycle() ||
      !test_fresh_load_refusals() ||
      !test_active_load_rollback_and_ownership() ||
      !test_video_audio_input_and_preflight() ||
      !test_media_and_snapshot_refusal()) {
    return 1;
  }
  (void)printf(
      "admiral64_installed: profile=%s configuration=%s build_id=%s frames=12 pixel=88,00,00 pcm=48000/1Hz-mono result=pass\n",
      A64_PROFILE_ID, A64_CONFIGURATION_ID, EXPECTED_BUILD_ID);
  return 0;
}
