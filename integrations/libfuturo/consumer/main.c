#include <libfuturo/libfuturo.h>

#include "pal_diagnostic.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A64_FRAME_WIDTH UINT32_C(384)
#define A64_FRAME_HEIGHT UINT32_C(272)
#define A64_FRAME_STRIDE ((size_t)A64_FRAME_WIDTH * (size_t)3U)
#define A64_FRAME_BYTES (A64_FRAME_STRIDE * (size_t)A64_FRAME_HEIGHT)

#ifndef EXPECTED_BUILD_ID
#error "EXPECTED_BUILD_ID must be supplied by the configure-time receipt"
#endif

typedef struct allocation_counts {
  size_t allocations;
  size_t deallocations;
} allocation_counts;

static void *counted_allocate(void *context, size_t bytes) {
  allocation_counts *counts = context;
  void *allocation = malloc(bytes);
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

static int fail(const char *name, lf_status actual, lf_status expected) {
  (void)fprintf(stderr, "FAIL: %s status=%d expected=%d\n", name,
                (int)actual, (int)expected);
  return 1;
}

static int check_capability(const char *configuration,
                            lf_capability capability,
                            lf_status expected_status,
                            uint32_t expected_supported) {
  uint32_t supported = 99U;
  const lf_status status = lf_get_capability(
      "admiral64-pal-diagnostic", configuration, capability, &supported);
  if (status != expected_status || supported != expected_supported) {
    (void)fprintf(stderr,
                  "FAIL: capability=%d status=%d supported=%u expected=%u\n",
                  (int)capability, (int)status, supported,
                  expected_supported);
    return 0;
  }
  return 1;
}

int main(void) {
  if (getenv("A64_TDD_PROFILE_CADENCE") != NULL) {
    lf_profile cadence_profile = {.struct_size = sizeof(cadence_profile)};
    const lf_status cadence_status = lf_get_profile(
        "admiral64-pal-diagnostic", NULL, &cadence_profile);
    if (cadence_status != LF_OK) {
      (void)fprintf(stderr, "FAIL: PAL cadence profile query status=%d\n",
                    (int)cadence_status);
      return 1;
    }
    if (cadence_profile.frame_rate_numerator != 13684U ||
        cadence_profile.frame_rate_denominator != 273U) {
      (void)fprintf(stderr,
                    "FAIL: exact PAL cadence expected=13684/273 actual=%u/%u\n",
                    cadence_profile.frame_rate_numerator,
                    cadence_profile.frame_rate_denominator);
      return 1;
    }
    (void)printf("PASS: exact PAL cadence=13684/273\n");
    return 0;
  }

  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t alien_payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  uint8_t frame[A64_FRAME_BYTES];
  size_t payload_size = 0U;
  allocation_counts counts = {0U, 0U};
  lf_create_options create_options = {
      .struct_size = sizeof(create_options),
      .allocate = counted_allocate,
      .deallocate = counted_deallocate,
      .allocator_context = &counts,
  };
  lf_profile profile = {.struct_size = sizeof(profile)};
  lf_instance *instance = NULL;
  lf_load_result load_result = {.struct_size = sizeof(load_result)};
  lf_load_result rejected_load = {.struct_size = sizeof(rejected_load)};
  lf_load_request load_request = {
      .struct_size = sizeof(load_request),
      .content_data = payload,
      .content_size_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES,
      .configuration_id = "admiral64-pal-diagnostic-default",
  };
  lf_load_request alien_request = {
      .struct_size = sizeof(alien_request),
      .content_data = alien_payload,
      .content_size_bytes = A64_DIAGNOSTIC_PAYLOAD_BYTES,
      .configuration_id = "admiral64-pal-diagnostic-default",
  };
  lf_run_result run_result = {.struct_size = sizeof(run_result)};
  lf_run_request run_request = {
      .struct_size = sizeof(run_request),
      .work_units = 1U,
      .video_data = frame,
      .video_capacity_bytes = sizeof(frame),
      .video_stride_bytes = A64_FRAME_STRIDE,
      .audio_data = NULL,
      .audio_capacity_samples = 0U,
  };
  lf_status status;
  int exit_code = 1;

  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &payload_size) ||
      payload_size != sizeof(payload) ||
      !a64_pal_diagnostic_generate(alien_payload, sizeof(alien_payload),
                                   &payload_size)) {
    (void)fprintf(stderr, "FAIL: authored fixture generation\n");
    goto done;
  }
  alien_payload[0] = (uint8_t)'X';

  status = lf_get_profile("admiral64-pal-diagnostic",
                          "admiral64-pal-diagnostic-default", &profile);
  if (status != LF_OK) {
    exit_code = fail("profile lookup", status, LF_OK);
    goto done;
  }
  if (strcmp(profile.profile_id, "admiral64-pal-diagnostic") != 0 ||
      strcmp(profile.effective_configuration_id,
             "admiral64-pal-diagnostic-default") != 0 ||
      strcmp(profile.build_id, EXPECTED_BUILD_ID) != 0 ||
      profile.time_unit != LF_TIME_FRAME || profile.video_format != LF_VIDEO_RGB24 ||
      profile.video_width != A64_FRAME_WIDTH ||
      profile.video_height != A64_FRAME_HEIGHT ||
      profile.max_work_units != 1U) {
    (void)fprintf(stderr,
                  "FAIL: profile identity or bounded output declaration\n");
    goto done;
  }
  if (!check_capability("admiral64-pal-diagnostic-default",
                        LF_CAP_BOUNDED_EXECUTION, LF_OK, 1U) ||
      !check_capability("admiral64-pal-diagnostic-default",
                        LF_CAP_SOFTWARE_VIDEO, LF_OK, 1U) ||
      !check_capability("admiral64-pal-diagnostic-default", LF_CAP_AUDIO,
                        LF_UNSUPPORTED, 0U) ||
      !check_capability("admiral64-pal-diagnostic-default",
                        LF_CAP_SNAPSHOT, LF_UNSUPPORTED, 0U)) {
    goto done;
  }

  status = lf_create("admiral64-pal-diagnostic", &create_options, &instance);
  if (status != LF_OK) {
    exit_code = fail("instance creation", status, LF_OK);
    goto done;
  }
  status = lf_load(instance, &load_request, &load_result);
  if (status != LF_OK || load_result.loaded != 1U ||
      load_result.content_size_bytes != A64_DIAGNOSTIC_PAYLOAD_BYTES ||
      strcmp(load_result.effective_configuration_id,
             "admiral64-pal-diagnostic-default") != 0) {
    exit_code = fail("authored diagnostic load", status, LF_OK);
    goto done;
  }
  memset(payload, 0, sizeof(payload));

  status = lf_load(instance, &alien_request, &rejected_load);
  if (status != LF_UNSUPPORTED || rejected_load.loaded != 0U) {
    exit_code = fail("alien replacement refusal", status, LF_UNSUPPORTED);
    goto done;
  }

  memset(frame, 0x5A, sizeof(frame));
  run_request.video_capacity_bytes = sizeof(frame) - 1U;
  status = lf_advance(instance, &run_request, &run_result);
  if (status != LF_BUFFER_TOO_SMALL || frame[0] != 0x5AU) {
    exit_code = fail("short output preflight", status, LF_BUFFER_TOO_SMALL);
    goto done;
  }
  run_request.video_capacity_bytes = sizeof(frame);
  run_result = (lf_run_result){.struct_size = sizeof(run_result)};
  status = lf_advance(instance, &run_request, &run_result);
  if (status != LF_OK || run_result.actual_units != 1U ||
      run_result.cumulative_units != 1U || run_result.video_valid != 1U ||
      run_result.audio_valid != 0U || run_result.video_extent_bytes != sizeof(frame) ||
      run_result.stop_reason != LF_STOP_BUDGET_REACHED) {
    exit_code = fail("bounded frame advance", status, LF_OK);
    goto done;
  }
  if (frame[0] != 0x88U || frame[1] != 0x00U || frame[2] != 0x00U) {
    (void)fprintf(stderr, "FAIL: expected border pixel=88,00,00 actual=%02x,%02x,%02x\n",
                  frame[0], frame[1], frame[2]);
    goto done;
  }
  exit_code = 0;

done:
  if (instance != NULL) {
    status = lf_destroy(&instance);
    if (status != LF_OK && exit_code == 0) {
      exit_code = fail("instance destruction", status, LF_OK);
    }
  }
  if (instance != NULL || counts.allocations != counts.deallocations) {
    (void)fprintf(stderr, "FAIL: allocator lifecycle allocations=%lu frees=%lu\n",
                  (unsigned long)counts.allocations,
                  (unsigned long)counts.deallocations);
    exit_code = 1;
  }
  if (exit_code == 0) {
    (void)printf(
        "admiral64_installed: profile=admiral64-pal-diagnostic configuration=admiral64-pal-diagnostic-default build_id=%s frames=1 pixel=88,00,00 result=pass\n",
        EXPECTED_BUILD_ID);
  }
  return exit_code;
}
