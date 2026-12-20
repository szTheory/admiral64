/* Deterministic core-speed workload for tools/check-speed.sh. It boots the
 * authored diagnostic firmware (no ROMs, no third-party code) and runs a fixed
 * number of complete PAL frames. One machine-readable line carries everything
 * the gate compares, as integers only so POSIX sh needs no floating point.
 *
 * The merge-base build is compiled with -DA64_SPEED_NO_COUNTER because that
 * revision has no retired-instruction counter; it reports instructions and
 * instructions_per_frame_milli as unavailable. The HEAD build reads the
 * test-only accessor from the private header. */

#include <admiral64/machine.h>

#include "fixtures/pal_diagnostic.h"
#include "../src/machine_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define FRAMES 600U

static int fail(const char *message) {
  (void)fprintf(stderr, "core_speed: %s\n", message);
  return 1;
}

static uint64_t elapsed_microseconds(const struct timespec *start,
                                     const struct timespec *finish) {
  const long long seconds =
      (long long)finish->tv_sec - (long long)start->tv_sec;
  const long long nanoseconds =
      (long long)finish->tv_nsec - (long long)start->tv_nsec;
  const long long total = seconds * 1000000000LL + nanoseconds;
  if (total <= 0) {
    return 0U;
  }
  return (uint64_t)(total / 1000LL);
}

int main(void) {
  uint8_t payload[A64_DIAGNOSTIC_PAYLOAD_BYTES];
  a64_firmware_set firmware;
  a64_machine *machine = NULL;
  struct timespec start;
  struct timespec finish;
  size_t written = 0U;
  unsigned frame;
  uint64_t guest_cycles;
  uint64_t wall_microseconds;
  uint64_t guest_microseconds;
  uint64_t rt_milli;
  uint64_t instructions = 0U;
  uint64_t instructions_per_frame_milli = 0U;

  if (!a64_pal_diagnostic_generate(payload, sizeof(payload), &written) ||
      written != sizeof(payload)) {
    return fail("authored firmware generation failed");
  }
  firmware.basic = (a64_firmware_view){payload + A64_DIAGNOSTIC_HEADER_BYTES,
                                       A64_BASIC_ROM_BYTES};
  firmware.kernal =
      (a64_firmware_view){firmware.basic.data + firmware.basic.size_bytes,
                          A64_KERNAL_ROM_BYTES};
  firmware.character =
      (a64_firmware_view){firmware.kernal.data + firmware.kernal.size_bytes,
                          A64_CHARACTER_ROM_BYTES};
  if (a64_machine_create(NULL, &machine) != A64_OK) {
    return fail("machine allocation failed");
  }
  if (a64_machine_load_firmware(machine, &firmware) != A64_OK) {
    a64_machine_destroy(&machine);
    return fail("authored firmware did not load");
  }
  memset(payload, 0, sizeof(payload));

  if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
    a64_machine_destroy(&machine);
    return fail("the monotonic clock is unavailable");
  }
  for (frame = 0U; frame < FRAMES; ++frame) {
    if (a64_machine_advance_cycles(machine,
                                   (uint64_t)A64_PAL_CYCLES_PER_FRAME) !=
        A64_OK) {
      a64_machine_destroy(&machine);
      return fail("a fixed frame did not advance");
    }
  }
  if (clock_gettime(CLOCK_MONOTONIC, &finish) != 0) {
    a64_machine_destroy(&machine);
    return fail("the monotonic clock is unavailable");
  }

  guest_cycles = a64_machine_guest_cycles(machine);
#ifndef A64_SPEED_NO_COUNTER
  instructions = a64_machine_test_instructions_retired(machine);
#endif
  a64_machine_destroy(&machine);

  wall_microseconds = elapsed_microseconds(&start, &finish);
  if (wall_microseconds == 0U) {
    return fail("the wall clock measured zero microseconds");
  }
  if (guest_cycles == 0U) {
    return fail("no guest cycles were consumed");
  }
  guest_microseconds =
      guest_cycles * 1000000U / (uint64_t)A64_GUEST_CLOCK_HZ;
  rt_milli = guest_microseconds * 1000U / wall_microseconds;
#ifndef A64_SPEED_NO_COUNTER
  instructions_per_frame_milli = instructions * 1000U / (uint64_t)FRAMES;
#endif

  (void)printf("core_speed: frames=%u guest_cycles=%llu ", FRAMES,
               (unsigned long long)guest_cycles);
#ifdef A64_SPEED_NO_COUNTER
  (void)printf("instructions=unavailable ");
#else
  (void)printf("instructions=%llu ", (unsigned long long)instructions);
#endif
  (void)printf("wall_microseconds=%llu guest_microseconds=%llu rt_milli=%llu ",
               (unsigned long long)wall_microseconds,
               (unsigned long long)guest_microseconds,
               (unsigned long long)rt_milli);
#ifdef A64_SPEED_NO_COUNTER
  (void)printf("instructions_per_frame_milli=unavailable ");
#else
  (void)printf("instructions_per_frame_milli=%llu ",
               (unsigned long long)instructions_per_frame_milli);
#endif
  (void)printf("result=pass\n");
  return 0;
}
