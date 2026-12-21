#include <admiral64/machine.h>

#include "fixtures/cartridge_decode.h"
#include "fixtures/cartridge_decode_ultimax.h"
#include "fixtures/cartridge_decode_magic_desk.h"
#include "fixtures/cartridge_decode_ocean.h"
#include "fixtures/cartridge_decode_gs3.h"
#include "fixtures/cartridge_decode_dinamic.h"
#include "fixtures/cartridge_decode_zaxxon.h"
#include "fixtures/cartridge_kernal.h"
#include "../src/machine_internal.h"
#include "../integrations/libretro/crt_decode.h"

#ifndef A64_CARTRIDGE_DECODE_PRESENT
#error "capture the pinned VICE 3.9 $01 decode table: tests/fixtures/cartridge_decode.h lacks A64_CARTRIDGE_DECODE_PRESENT"
#endif

#ifndef A64_CARTRIDGE_DECODE_ULTIMAX_PRESENT
#error "capture the pinned VICE 3.9 Ultimax decode table: tests/fixtures/cartridge_decode_ultimax.h lacks A64_CARTRIDGE_DECODE_ULTIMAX_PRESENT; re-derive it with tools/capture-cartridge-decode-ultimax.sh"
#endif

#ifndef A64_CARTRIDGE_DECODE_MAGIC_DESK_PRESENT
#error "capture the pinned VICE 3.9 Magic Desk decode table: tests/fixtures/cartridge_decode_magic_desk.h lacks A64_CARTRIDGE_DECODE_MAGIC_DESK_PRESENT; re-derive it with tools/capture-cartridge-decode-magic-desk.sh"
#endif

#ifndef A64_CARTRIDGE_DECODE_OCEAN_PRESENT
#error "capture the pinned VICE 3.9 Ocean decode table: tests/fixtures/cartridge_decode_ocean.h lacks A64_CARTRIDGE_DECODE_OCEAN_PRESENT; re-derive it with tools/capture-cartridge-decode-ocean.sh"
#endif

#ifndef A64_CARTRIDGE_DECODE_GS3_PRESENT
#error "capture the pinned VICE 3.9 GS3 decode table: tests/fixtures/cartridge_decode_gs3.h lacks A64_CARTRIDGE_DECODE_GS3_PRESENT; re-derive it with tools/capture-cartridge-decode-gs3.sh"
#endif

#ifndef A64_CARTRIDGE_DECODE_DINAMIC_PRESENT
#error "capture the pinned VICE 3.9 Dinamic decode table: tests/fixtures/cartridge_decode_dinamic.h lacks A64_CARTRIDGE_DECODE_DINAMIC_PRESENT; re-derive it with tools/capture-cartridge-decode-dinamic.sh"
#endif

#ifndef A64_CARTRIDGE_DECODE_ZAXXON_PRESENT
#error "capture the pinned VICE 3.9 Zaxxon decode table: tests/fixtures/cartridge_decode_zaxxon.h lacks A64_CARTRIDGE_DECODE_ZAXXON_PRESENT; re-derive it with tools/capture-cartridge-decode-zaxxon.sh"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int require(int condition, const char *description) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s\n", description);
  }
  return condition;
}

static int trace_dispatch(const a64_machine *machine) {
  static const struct {
    uint16_t address;
    uint8_t value;
    uint8_t phase;
  } path[] = {
      {0xFFFCU, 0x00U, A64_CPU_PHASE_RESET_VECTOR},
      {0xFFFDU, 0xE0U, A64_CPU_PHASE_RESET_VECTOR},
      {0x8000U, 0x09U, A64_CPU_PHASE_DATA_READ},
      {0x8001U, 0x80U, A64_CPU_PHASE_DATA_READ},
      {0x8009U, 0x4CU, A64_CPU_PHASE_OPCODE_FETCH},
  };
  unsigned signature_reads = 0U;
  size_t position = 0U;
  for (size_t index = 0U; index < a64_machine_test_trace_count(machine);
       ++index) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, index, &event) ||
        event.owner != A64_BUS_OWNER_CPU) {
      continue;
    }
    if (event.requested_phase == A64_CPU_PHASE_DATA_READ &&
        event.address >= 0x8004U && event.address <= 0x8008U) {
      signature_reads |= 1U << (event.address - 0x8004U);
    }
    if (event.address == path[position].address &&
        event.value == path[position].value &&
        event.requested_phase == path[position].phase &&
        ++position == sizeof(path) / sizeof(path[0])) {
      return signature_reads == 0x1FU;
    }
  }
  return 0;
}

/* The Ultimax boot reads its reset vector from ROMH and then fetches the
 * first opcode from ROMH[0] ($78, SEI), in that order. */
static int traced_ultimax_entry(const a64_machine *machine) {
  static const struct {
    uint16_t address;
    uint8_t value;
    uint8_t phase;
  } path[] = {
      {0xFFFCU, 0x00U, A64_CPU_PHASE_RESET_VECTOR},
      {0xFFFDU, 0xE0U, A64_CPU_PHASE_RESET_VECTOR},
      {0xE000U, 0x78U, A64_CPU_PHASE_OPCODE_FETCH},
  };
  size_t position = 0U;
  for (size_t index = 0U; index < a64_machine_test_trace_count(machine);
       ++index) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, index, &event) ||
        event.owner != A64_BUS_OWNER_CPU) {
      continue;
    }
    if (event.address == path[position].address &&
        event.value == path[position].value &&
        event.requested_phase == path[position].phase &&
        ++position == sizeof(path) / sizeof(path[0])) {
      return 1;
    }
  }
  return 0;
}

/* The first opcode fetch after the ROMH reset-vector pair, and its value. */
static int traced_vector_fetch(const a64_machine *machine,
                               uint16_t expected_address,
                               uint8_t expected_value) {
  unsigned vector_reads = 0U;
  for (size_t index = 0U; index < a64_machine_test_trace_count(machine);
       ++index) {
    a64_trace_event event;
    if (!a64_machine_test_trace_get(machine, index, &event) ||
        event.owner != A64_BUS_OWNER_CPU) {
      continue;
    }
    if (event.requested_phase == A64_CPU_PHASE_RESET_VECTOR &&
        event.address == 0xFFFCU) {
      vector_reads = 1U;
    } else if (vector_reads == 1U &&
               event.requested_phase == A64_CPU_PHASE_RESET_VECTOR &&
               event.address == 0xFFFDU) {
      vector_reads = 2U;
    } else if (vector_reads == 2U &&
               event.requested_phase == A64_CPU_PHASE_OPCODE_FETCH) {
      return event.address == expected_address &&
             event.value == expected_value;
    }
  }
  return 0;
}

static int check_banking(a64_machine *machine) {
  a64_bus_write_cpu(machine, 0x8009U, 0xA5U);
  for (unsigned port = 0U; port < 8U; ++port) {
    const uint8_t expected = (port & 3U) == 3U ? 0x4CU : 0xA5U;
    a64_bus_write_cpu(machine, 0x0001U, (uint8_t)port);
    if (!require(a64_bus_read_cpu(machine, 0x8009U) == expected,
                 "LORAM and HIRAM both select ROML; writes reach RAM")) {
      return 0;
    }
  }
  return 1;
}

static int test_boot(void) {
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES] = {
      0x09U, 0x80U, 0x5EU, 0xFEU, 0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U,
      0x4CU, 0x09U, 0x80U, /* JMP $8009 */
  };
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_machine *machine = NULL;
  a64_machine *previous;
  uint64_t cycles;
  int passed = 0;

  a64_cartridge_firmware_initialize(system, character);
  if (!require(a64_machine_boot_cartridge(&machine, &firmware, roml,
                                          sizeof(roml), &diagnostic) == A64_OK,
               "authored KERNAL cold-boots ROML") ||
      !require(trace_dispatch(machine),
               "reset, signature detection and indirect entry are bus events")) {
    goto done;
  }

  system[A64_BASIC_ROM_BYTES] = 0x02U; /* JAM during candidate boot. */
  previous = machine;
  cycles = a64_machine_guest_cycles(machine);
  if (!require(a64_machine_boot_cartridge(&machine, &firmware, roml,
                                          sizeof(roml), &diagnostic) ==
                       A64_NOT_LOADED &&
                   diagnostic.issue == A64_FIRMWARE_ISSUE_HALTED,
               "unbootable firmware is diagnosed") ||
      !require(machine == previous && a64_machine_guest_cycles(machine) == cycles,
               "failed candidate preserves the active session")) {
    goto done;
  }

  system[0x3FFCU] = 0x09U;
  system[0x3FFDU] = 0x80U;
  if (!require(a64_machine_boot_cartridge(&machine, &firmware, roml,
                                          sizeof(roml), &diagnostic) ==
                       A64_NOT_LOADED &&
                   diagnostic.issue == A64_FIRMWARE_ISSUE_CARTRIDGE_ENTRY_TIMEOUT &&
                   machine == previous,
               "a reset vector pointing directly at ROML cannot qualify")) {
    goto done;
  }

  memset(roml, 0, sizeof(roml));
  if (!require(a64_machine_boot_cartridge(&machine, &firmware, roml,
                                          sizeof(roml), &diagnostic) ==
                       A64_INVALID_ARGUMENT &&
                   diagnostic.issue == A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
               "invalid cold-start header is refused") ||
      !require(machine == previous && a64_machine_guest_cycles(machine) == cycles,
               "bad media preserves guest state") ||
      !check_banking(machine) ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   a64_machine_advance_cycles(machine, 150U) == A64_OK &&
                   trace_dispatch(machine),
               "reset returns through owned KERNAL and cartridge bytes")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* A valid cold vector at $8000 pointing at a JMP loop at $8009. */
static void image_roml_initialize(uint8_t roml[A64_ROML_ROM_BYTES]) {
  memset(roml, 0, A64_ROML_ROM_BYTES);
  roml[0U] = 0x09U;
  roml[1U] = 0x80U;
  roml[2U] = 0x09U;
  roml[3U] = 0x80U;
  roml[4U] = 0xC3U; /* CBM80 */
  roml[5U] = 0xC2U;
  roml[6U] = 0xCDU;
  roml[7U] = 0x38U;
  roml[8U] = 0x30U;
  roml[9U] = 0x4CU; /* JMP $8009 */
  roml[10U] = 0x09U;
  roml[11U] = 0x80U;
}

/* Stable per-port witnesses: the mutant gate greps one literal per rule. */
static const char *const decode_16k_8000_witness[8] = {
    "DECODE_8000_PORT_0", "DECODE_8000_PORT_1", "DECODE_8000_PORT_2",
    "DECODE_8000_PORT_3", "DECODE_8000_PORT_4", "DECODE_8000_PORT_5",
    "DECODE_8000_PORT_6", "DECODE_8000_PORT_7"};
static const char *const decode_16k_a000_witness[8] = {
    "DECODE_A000_PORT_0", "DECODE_A000_PORT_1", "DECODE_A000_PORT_2",
    "DECODE_A000_PORT_3", "DECODE_A000_PORT_4", "DECODE_A000_PORT_5",
    "DECODE_A000_PORT_6", "DECODE_A000_PORT_7"};
static const char *const decode_8k_8000_witness[8] = {
    "DECODE_8K_8000_PORT_0", "DECODE_8K_8000_PORT_1", "DECODE_8K_8000_PORT_2",
    "DECODE_8K_8000_PORT_3", "DECODE_8K_8000_PORT_4", "DECODE_8K_8000_PORT_5",
    "DECODE_8K_8000_PORT_6", "DECODE_8K_8000_PORT_7"};
static const char *const decode_8k_a000_witness[8] = {
    "DECODE_8K_A000_PORT_0", "DECODE_8K_A000_PORT_1", "DECODE_8K_A000_PORT_2",
    "DECODE_8K_A000_PORT_3", "DECODE_8K_A000_PORT_4", "DECODE_8K_A000_PORT_5",
    "DECODE_8K_A000_PORT_6", "DECODE_8K_A000_PORT_7"};

/* Sweep $01 = 0..7 and compare $8000/$A000 against the committed table.
 * $00 = $2F makes the three low port bits outputs, as the VICE probe does;
 * without it STA $01 would have no effect. Writes to $8000/$A000 always reach
 * RAM, so the sentinels survive whatever the port selects. */
static int decode_sweep(a64_machine *machine, const uint8_t table[16],
                        const char *const witness_8000[8],
                        const char *const witness_a000[8]) {
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x00U);
  a64_bus_write_cpu(machine, 0x8000U, 0xAAU);
  a64_bus_write_cpu(machine, 0xA000U, 0xBBU);
  for (unsigned port = 0U; port < 8U; ++port) {
    a64_bus_write_cpu(machine, 0x0001U, (uint8_t)port);
    if (!require(a64_bus_read_cpu(machine, 0x8000U) == table[port * 2U],
                 witness_8000[port]) ||
        !require(a64_bus_read_cpu(machine, 0xA000U) == table[port * 2U + 1U],
                 witness_a000[port])) {
      return 0;
    }
  }
  return 1;
}

/* Stable per-port witnesses for the Ultimax sweep: the mutant gate greps one
 * literal per rule. The TABLE_* names cover the committed capture's own column
 * invariants, so a re-capture with a different fact fails by name. */
static const char *const decode_ultimax_table_8000_witness[8] = {
    "DECODE_ULTIMAX_TABLE_8000_PORT_0", "DECODE_ULTIMAX_TABLE_8000_PORT_1",
    "DECODE_ULTIMAX_TABLE_8000_PORT_2", "DECODE_ULTIMAX_TABLE_8000_PORT_3",
    "DECODE_ULTIMAX_TABLE_8000_PORT_4", "DECODE_ULTIMAX_TABLE_8000_PORT_5",
    "DECODE_ULTIMAX_TABLE_8000_PORT_6", "DECODE_ULTIMAX_TABLE_8000_PORT_7"};
static const char *const decode_ultimax_table_e000_witness[8] = {
    "DECODE_ULTIMAX_TABLE_E000_PORT_0", "DECODE_ULTIMAX_TABLE_E000_PORT_1",
    "DECODE_ULTIMAX_TABLE_E000_PORT_2", "DECODE_ULTIMAX_TABLE_E000_PORT_3",
    "DECODE_ULTIMAX_TABLE_E000_PORT_4", "DECODE_ULTIMAX_TABLE_E000_PORT_5",
    "DECODE_ULTIMAX_TABLE_E000_PORT_6", "DECODE_ULTIMAX_TABLE_E000_PORT_7"};
static const char *const decode_ultimax_table_a000_witness[8] = {
    "DECODE_ULTIMAX_TABLE_A000_PORT_0", "DECODE_ULTIMAX_TABLE_A000_PORT_1",
    "DECODE_ULTIMAX_TABLE_A000_PORT_2", "DECODE_ULTIMAX_TABLE_A000_PORT_3",
    "DECODE_ULTIMAX_TABLE_A000_PORT_4", "DECODE_ULTIMAX_TABLE_A000_PORT_5",
    "DECODE_ULTIMAX_TABLE_A000_PORT_6", "DECODE_ULTIMAX_TABLE_A000_PORT_7"};
static const char *const decode_ultimax_table_d020_witness[8] = {
    "DECODE_ULTIMAX_TABLE_D020_PORT_0", "DECODE_ULTIMAX_TABLE_D020_PORT_1",
    "DECODE_ULTIMAX_TABLE_D020_PORT_2", "DECODE_ULTIMAX_TABLE_D020_PORT_3",
    "DECODE_ULTIMAX_TABLE_D020_PORT_4", "DECODE_ULTIMAX_TABLE_D020_PORT_5",
    "DECODE_ULTIMAX_TABLE_D020_PORT_6", "DECODE_ULTIMAX_TABLE_D020_PORT_7"};
static const char *const decode_ultimax_8000_witness[8] = {
    "DECODE_ULTIMAX_8000_PORT_0", "DECODE_ULTIMAX_8000_PORT_1",
    "DECODE_ULTIMAX_8000_PORT_2", "DECODE_ULTIMAX_8000_PORT_3",
    "DECODE_ULTIMAX_8000_PORT_4", "DECODE_ULTIMAX_8000_PORT_5",
    "DECODE_ULTIMAX_8000_PORT_6", "DECODE_ULTIMAX_8000_PORT_7"};
static const char *const decode_ultimax_a000_witness[8] = {
    "DECODE_ULTIMAX_A000_PORT_0", "DECODE_ULTIMAX_A000_PORT_1",
    "DECODE_ULTIMAX_A000_PORT_2", "DECODE_ULTIMAX_A000_PORT_3",
    "DECODE_ULTIMAX_A000_PORT_4", "DECODE_ULTIMAX_A000_PORT_5",
    "DECODE_ULTIMAX_A000_PORT_6", "DECODE_ULTIMAX_A000_PORT_7"};
static const char *const decode_ultimax_e000_witness[8] = {
    "DECODE_ULTIMAX_E000_PORT_0", "DECODE_ULTIMAX_E000_PORT_1",
    "DECODE_ULTIMAX_E000_PORT_2", "DECODE_ULTIMAX_E000_PORT_3",
    "DECODE_ULTIMAX_E000_PORT_4", "DECODE_ULTIMAX_E000_PORT_5",
    "DECODE_ULTIMAX_E000_PORT_6", "DECODE_ULTIMAX_E000_PORT_7"};
static const char *const decode_ultimax_d020_witness[8] = {
    "DECODE_ULTIMAX_D020_PORT_0", "DECODE_ULTIMAX_D020_PORT_1",
    "DECODE_ULTIMAX_D020_PORT_2", "DECODE_ULTIMAX_D020_PORT_3",
    "DECODE_ULTIMAX_D020_PORT_4", "DECODE_ULTIMAX_D020_PORT_5",
    "DECODE_ULTIMAX_D020_PORT_6", "DECODE_ULTIMAX_D020_PORT_7"};
static const char *const decode_ultimax_d400_witness[8] = {
    "DECODE_ULTIMAX_D400_PORT_0", "DECODE_ULTIMAX_D400_PORT_1",
    "DECODE_ULTIMAX_D400_PORT_2", "DECODE_ULTIMAX_D400_PORT_3",
    "DECODE_ULTIMAX_D400_PORT_4", "DECODE_ULTIMAX_D400_PORT_5",
    "DECODE_ULTIMAX_D400_PORT_6", "DECODE_ULTIMAX_D400_PORT_7"};
static const char *const decode_ultimax_d800_witness[8] = {
    "DECODE_ULTIMAX_D800_PORT_0", "DECODE_ULTIMAX_D800_PORT_1",
    "DECODE_ULTIMAX_D800_PORT_2", "DECODE_ULTIMAX_D800_PORT_3",
    "DECODE_ULTIMAX_D800_PORT_4", "DECODE_ULTIMAX_D800_PORT_5",
    "DECODE_ULTIMAX_D800_PORT_6", "DECODE_ULTIMAX_D800_PORT_7"};
static const char *const decode_ultimax_dfff_witness[8] = {
    "DECODE_ULTIMAX_DFFF_PORT_0", "DECODE_ULTIMAX_DFFF_PORT_1",
    "DECODE_ULTIMAX_DFFF_PORT_2", "DECODE_ULTIMAX_DFFF_PORT_3",
    "DECODE_ULTIMAX_DFFF_PORT_4", "DECODE_ULTIMAX_DFFF_PORT_5",
    "DECODE_ULTIMAX_DFFF_PORT_6", "DECODE_ULTIMAX_DFFF_PORT_7"};

/* The committed capture is the independent reference: assert its own column
 * invariants first, then drive the machine for every $01. The probe writes
 * $AA to the I/O witnesses and $BB to the $A000 sentinel, exactly as the
 * capture did, so the open-bus and CHAREN witnesses are comparable. */
static int decode_sweep_ultimax(a64_machine *machine, const uint8_t table[64]) {
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x00U);
  a64_bus_write_cpu(machine, 0xD020U, 0xAAU);
  a64_bus_write_cpu(machine, 0xD400U, 0xAAU);
  a64_bus_write_cpu(machine, 0xD800U, 0xAAU);
  a64_bus_write_cpu(machine, 0xA000U, 0xBBU);
  for (unsigned port = 0U; port < 8U; ++port) {
    const uint8_t *const row = table + port * 8U;
    if (!require(row[0U] == 0x09U,
                 decode_ultimax_table_8000_witness[port]) ||
        !require(row[2U] == 0x78U,
                 decode_ultimax_table_e000_witness[port]) ||
        !require(row[1U] != 0x78U,
                 decode_ultimax_table_a000_witness[port]) ||
        !require((row[4U] & 0x0FU) == 0x0AU && row[4U] != 0x7CU,
                 decode_ultimax_table_d020_witness[port])) {
      return 0;
    }
    a64_bus_write_cpu(machine, 0x0001U, (uint8_t)port);
    if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
                 decode_ultimax_8000_witness[port]) ||
        !require(a64_bus_read_cpu(machine, 0xA000U) == 0xBBU &&
                     a64_bus_read_cpu(machine, 0xA000U) != 0x78U,
                 decode_ultimax_a000_witness[port]) ||
        !require(a64_bus_read_cpu(machine, 0xE000U) == 0x78U,
                 decode_ultimax_e000_witness[port]) ||
        !require((a64_bus_read_cpu(machine, 0xD020U) & 0x0FU) == 0x0AU &&
                     a64_bus_read_cpu(machine, 0xD020U) != 0x7CU,
                 decode_ultimax_d020_witness[port]) ||
        !require(a64_bus_read_cpu(machine, 0xD400U) == 0xAAU,
                 decode_ultimax_d400_witness[port]) ||
        !require((a64_bus_read_cpu(machine, 0xD800U) & 0x0FU) == 0x0AU,
                 decode_ultimax_d800_witness[port]) ||
        !require(a64_bus_read_cpu(machine, 0xDFFFU) == 0xFFU,
                 decode_ultimax_dfff_witness[port])) {
      return 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x00U);
  return require(a64_bus_read_cpu(machine, 0x9FFFU) ==
                     machine->bus.roml[0x1FFFU],
                 "DECODE_ULTIMAX_9FFF") &&
         require(a64_bus_read_cpu(machine, 0xA000U) == 0xBBU,
                 "DECODE_ULTIMAX_A000_BOUNDARY") &&
         require(a64_bus_read_cpu(machine, 0xDFFFU) == 0xFFU,
                 "DECODE_ULTIMAX_DFFF") &&
         require(a64_bus_read_cpu(machine, 0xE000U) == 0x78U,
                 "DECODE_ULTIMAX_E000_BOUNDARY");
}

/* Stable per-row witnesses for the Magic Desk table's own column invariants.
 * The machine sweep below uses one literal per fact so the mutant gate has a
 * unique anchor for each rule. */
static const char *const decode_magic_desk_table_8000_witness[4] = {
    "DECODE_MAGIC_DESK_TABLE_8000_ROW_0",
    "DECODE_MAGIC_DESK_TABLE_8000_ROW_1",
    "DECODE_MAGIC_DESK_TABLE_8000_ROW_2",
    "DECODE_MAGIC_DESK_TABLE_8000_ROW_3"};
static const char *const decode_magic_desk_table_a000_witness[4] = {
    "DECODE_MAGIC_DESK_TABLE_A000_ROW_0",
    "DECODE_MAGIC_DESK_TABLE_A000_ROW_1",
    "DECODE_MAGIC_DESK_TABLE_A000_ROW_2",
    "DECODE_MAGIC_DESK_TABLE_A000_ROW_3"};
static const char *const decode_magic_desk_table_d020_witness[4] = {
    "DECODE_MAGIC_DESK_TABLE_D020_ROW_0",
    "DECODE_MAGIC_DESK_TABLE_D020_ROW_1",
    "DECODE_MAGIC_DESK_TABLE_D020_ROW_2",
    "DECODE_MAGIC_DESK_TABLE_D020_ROW_3"};

/* Stable per-row witnesses for the Ocean table's own column invariants. */
static const char *const decode_ocean_table_8000_witness[6] = {
    "DECODE_OCEAN_TABLE_8000_ROW_0", "DECODE_OCEAN_TABLE_8000_ROW_1",
    "DECODE_OCEAN_TABLE_8000_ROW_2", "DECODE_OCEAN_TABLE_8000_ROW_3",
    "DECODE_OCEAN_TABLE_8000_ROW_4", "DECODE_OCEAN_TABLE_8000_ROW_5"};
static const char *const decode_ocean_table_a000_witness[6] = {
    "DECODE_OCEAN_TABLE_A000_ROW_0", "DECODE_OCEAN_TABLE_A000_ROW_1",
    "DECODE_OCEAN_TABLE_A000_ROW_2", "DECODE_OCEAN_TABLE_A000_ROW_3",
    "DECODE_OCEAN_TABLE_A000_ROW_4", "DECODE_OCEAN_TABLE_A000_ROW_5"};
static const char *const decode_ocean_table_d020_witness[6] = {
    "DECODE_OCEAN_TABLE_D020_ROW_0", "DECODE_OCEAN_TABLE_D020_ROW_1",
    "DECODE_OCEAN_TABLE_D020_ROW_2", "DECODE_OCEAN_TABLE_D020_ROW_3",
    "DECODE_OCEAN_TABLE_D020_ROW_4", "DECODE_OCEAN_TABLE_D020_ROW_5"};

/* The committed capture is the independent reference: assert its own column
 * invariants first, then drive the machine through the same six writes. The
 * $DE00 column is recorded but never asserted because the latch is write-only
 * and the capture reads open bus there. Row 0 is the no-trigger reset; rows 1
 * and 2 select bank 0 and bank 15 by value; row 3 masks $FF to 15; row 4 is the
 * $DEFF range-top write; row 5 is the $DF00 out-of-range-address no-latch. */
static int decode_sweep_ocean(a64_machine *machine, const uint8_t table[24]) {
  static const uint8_t bank_8000[6] = {0x09U, 0x09U, 0x4FU,
                                       0x4FU, 0x09U, 0x09U};
  for (unsigned row = 0U; row < 6U; ++row) {
    if (!require(table[row * 4U] == bank_8000[row],
                 decode_ocean_table_8000_witness[row]) ||
        !require(table[row * 4U + 1U] == bank_8000[row],
                 decode_ocean_table_a000_witness[row]) ||
        !require((table[row * 4U + 2U] & 0x0FU) == 0x0AU &&
                     table[row * 4U + 2U] != 0x7CU,
                 decode_ocean_table_d020_witness[row])) {
      return 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_OCEAN_RESET_BANK_0") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x09U,
               "DECODE_OCEAN_MIRROR")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_OCEAN_BANK_0")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 15U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x4FU,
               "DECODE_OCEAN_VALUE") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x4FU,
               "DECODE_OCEAN_A000")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x4FU,
               "DECODE_OCEAN_MASK")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDEFFU, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_OCEAN_RANGE_TOP")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDF00U, 5U);
  return require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
                 "DECODE_OCEAN_NO_LATCH");
}

/* Stable per-row witnesses for the GS3 table's own column invariants. */
static const char *const decode_gs3_table_8000_witness[9] = {
    "DECODE_GS3_TABLE_8000_ROW_0", "DECODE_GS3_TABLE_8000_ROW_1",
    "DECODE_GS3_TABLE_8000_ROW_2", "DECODE_GS3_TABLE_8000_ROW_3",
    "DECODE_GS3_TABLE_8000_ROW_4", "DECODE_GS3_TABLE_8000_ROW_5",
    "DECODE_GS3_TABLE_8000_ROW_6", "DECODE_GS3_TABLE_8000_ROW_7",
    "DECODE_GS3_TABLE_8000_ROW_8"};
static const char *const decode_gs3_table_a000_witness[9] = {
    "DECODE_GS3_TABLE_A000_ROW_0", "DECODE_GS3_TABLE_A000_ROW_1",
    "DECODE_GS3_TABLE_A000_ROW_2", "DECODE_GS3_TABLE_A000_ROW_3",
    "DECODE_GS3_TABLE_A000_ROW_4", "DECODE_GS3_TABLE_A000_ROW_5",
    "DECODE_GS3_TABLE_A000_ROW_6", "DECODE_GS3_TABLE_A000_ROW_7",
    "DECODE_GS3_TABLE_A000_ROW_8"};
static const char *const decode_gs3_table_d020_witness[9] = {
    "DECODE_GS3_TABLE_D020_ROW_0", "DECODE_GS3_TABLE_D020_ROW_1",
    "DECODE_GS3_TABLE_D020_ROW_2", "DECODE_GS3_TABLE_D020_ROW_3",
    "DECODE_GS3_TABLE_D020_ROW_4", "DECODE_GS3_TABLE_D020_ROW_5",
    "DECODE_GS3_TABLE_D020_ROW_6", "DECODE_GS3_TABLE_D020_ROW_7",
    "DECODE_GS3_TABLE_D020_ROW_8"};

/* The committed capture is the independent reference: assert its own column
 * invariants first, then drive the machine through the same nine writes and
 * reads. The $DE00 column is recorded but never asserted: VICE returns 0 on a
 * read while the machine returns open bus, and a read resets the bank, so the
 * witness is the post-read bank in the $8000 column. */
static int decode_sweep_gs3(a64_machine *machine, const uint8_t table[36]) {
  static const uint8_t bank_8000[9] = {0x09U, 0x09U, 0x7FU, 0x41U, 0x09U,
                                       0x7FU, 0x7FU, 0x7FU, 0x09U};
  for (unsigned row = 0U; row < 9U; ++row) {
    if (!require(table[row * 4U] == bank_8000[row],
                 decode_gs3_table_8000_witness[row]) ||
        !require(table[row * 4U + 1U] == 0x94U,
                 decode_gs3_table_a000_witness[row]) ||
        !require((table[row * 4U + 2U] & 0x0FU) == 0x0AU &&
                     table[row * 4U + 2U] != 0x7CU,
                 decode_gs3_table_d020_witness[row])) {
      return 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_GS3_RESET_BANK_0") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x94U,
               "DECODE_GS3_A000_BASIC")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_GS3_BANK_0")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE3FU, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "DECODE_GS3_ADDRESS")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE01U, 0xFFU);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x41U,
               "DECODE_GS3_VALUE_IGNORED")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE40U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_GS3_MIRROR")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE7FU, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "DECODE_GS3_MIRROR_HIGH")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDF00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "DECODE_GS3_NO_LATCH")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE3FU, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x7FU,
               "DECODE_GS3_BANK_63")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE3FU, 0U);
  (void)a64_bus_read_cpu(machine, 0xDE00U);
  return require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
                 "DECODE_GS3_READ_RESET");
}

/* Stable per-row witnesses for the Dinamic table's own column invariants. */
static const char *const decode_dinamic_table_8000_witness[8] = {
    "DECODE_DINAMIC_TABLE_8000_ROW_0", "DECODE_DINAMIC_TABLE_8000_ROW_1",
    "DECODE_DINAMIC_TABLE_8000_ROW_2", "DECODE_DINAMIC_TABLE_8000_ROW_3",
    "DECODE_DINAMIC_TABLE_8000_ROW_4", "DECODE_DINAMIC_TABLE_8000_ROW_5",
    "DECODE_DINAMIC_TABLE_8000_ROW_6", "DECODE_DINAMIC_TABLE_8000_ROW_7"};
static const char *const decode_dinamic_table_d020_witness[8] = {
    "DECODE_DINAMIC_TABLE_D020_ROW_0", "DECODE_DINAMIC_TABLE_D020_ROW_1",
    "DECODE_DINAMIC_TABLE_D020_ROW_2", "DECODE_DINAMIC_TABLE_D020_ROW_3",
    "DECODE_DINAMIC_TABLE_D020_ROW_4", "DECODE_DINAMIC_TABLE_D020_ROW_5",
    "DECODE_DINAMIC_TABLE_D020_ROW_6", "DECODE_DINAMIC_TABLE_D020_ROW_7"};

/* The committed capture is the independent reference: assert its own column
 * invariants first, then drive the machine through the same eight rows. The
 * trigger read-return column is recorded but never asserted because the latch
 * is a read side effect, VICE returns open bus there, and the machine returns
 * its own open bus value. Row 0 is the no-trigger reset; rows 1-3 select banks
 * 0, 15 and 3 by the read address; row 4 is $DE10 (outside the latch range);
 * row 5 is $DF00 (outside the device); row 6 is a write that must not latch;
 * row 7 reselects bank 15. */
static int decode_sweep_dinamic(a64_machine *machine, const uint8_t table[32]) {
  static const uint8_t bank_8000[8] = {0x09U, 0x09U, 0x4FU, 0x43U,
                                       0x43U, 0x43U, 0x43U, 0x4FU};
  for (unsigned row = 0U; row < 8U; ++row) {
    if (!require(table[row * 4U] == bank_8000[row],
                 decode_dinamic_table_8000_witness[row]) ||
        !require((table[row * 4U + 1U] & 0x0FU) == 0x0AU &&
                     table[row * 4U + 1U] != 0x7CU,
                 decode_dinamic_table_d020_witness[row])) {
      return 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_DINAMIC_RESET_BANK_0") ||
      !require(a64_bus_read_cpu(machine, 0xDE00U) == 0xFFU,
               "DECODE_DINAMIC_READ_FF") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_DINAMIC_BANK_0")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0xDE0FU) == 0xFFU,
               "DECODE_DINAMIC_BANK_15_READ_FF") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x4FU,
               "DECODE_DINAMIC_BANK_15")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0xDE03U) == 0xFFU,
               "DECODE_DINAMIC_BANK_3_READ_FF") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "DECODE_DINAMIC_BANK_3")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0xDE10U) == 0xFFU,
               "DECODE_DINAMIC_DE10_READ_FF") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "DECODE_DINAMIC_DE10_NO_LATCH")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0xDF00U) == 0xFFU,
               "DECODE_DINAMIC_DF00_READ_FF") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "DECODE_DINAMIC_DF00_NO_LATCH")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 15U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x43U,
               "DECODE_DINAMIC_NO_WRITE_LATCH")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0xDE0FU) == 0xFFU,
               "DECODE_DINAMIC_BANK_15_AGAIN_READ_FF") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x4FU,
               "DECODE_DINAMIC_BANK_15_AGAIN")) {
    return 0;
  }
  return 1;
}

/* Stable per-row witnesses for the Zaxxon table's own column invariants. */
static const char *const decode_zaxxon_table_a000_witness[6] = {
    "DECODE_ZAXXON_TABLE_A000_ROW_0", "DECODE_ZAXXON_TABLE_A000_ROW_1",
    "DECODE_ZAXXON_TABLE_A000_ROW_2", "DECODE_ZAXXON_TABLE_A000_ROW_3",
    "DECODE_ZAXXON_TABLE_A000_ROW_4", "DECODE_ZAXXON_TABLE_A000_ROW_5"};
static const char *const decode_zaxxon_table_select_witness[6] = {
    "DECODE_ZAXXON_TABLE_SELECT_ROW_0", "DECODE_ZAXXON_TABLE_SELECT_ROW_1",
    "DECODE_ZAXXON_TABLE_SELECT_ROW_2", "DECODE_ZAXXON_TABLE_SELECT_ROW_3",
    "DECODE_ZAXXON_TABLE_SELECT_ROW_4", "DECODE_ZAXXON_TABLE_SELECT_ROW_5"};

/* The committed capture is the independent reference: assert its own column
 * invariants first, then drive the machine through the same six rows. The
 * $A000 column proves the ROMH select; the equal row 1/2 and row 3/4 select
 * bytes prove the 4 KiB ROML mirror. Row 0 is the no-trigger reset; rows 1 and
 * 3 select ROMH bank 0 by address bit 12 clear; rows 2 and 4 select bank 1 by
 * bit 12 set; row 5 reads $A000 with no select read, so the bank stays 1. */
static int decode_sweep_zaxxon(a64_machine *machine, const uint8_t table[24]) {
  static const uint8_t romh_a000[6] = {0x50U, 0x50U, 0x51U,
                                       0x50U, 0x51U, 0x51U};
  static const uint8_t select_read[6] = {0x00U, 0x09U, 0x09U,
                                         0x00U, 0x00U, 0x00U};
  for (unsigned row = 0U; row < 6U; ++row) {
    if (!require(table[row * 4U + 1U] == romh_a000[row],
                 decode_zaxxon_table_a000_witness[row]) ||
        !require(table[row * 4U] == select_read[row],
                 decode_zaxxon_table_select_witness[row])) {
      return 0;
    }
  }
  if (!require(table[1U * 4U] == table[2U * 4U],
               decode_zaxxon_table_select_witness[2]) ||
      !require(table[3U * 4U] == table[4U * 4U],
               decode_zaxxon_table_select_witness[4])) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0xA000U) == 0x50U,
               "DECODE_ZAXXON_RESET_ROMH_0") ||
      !require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_ZAXXON_SELECT_0_READ") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x50U,
               "DECODE_ZAXXON_ROMH_0")) {
    return 0;
  }
  /* Assert the mirror before the select-1 row: both observe the high half's
   * first byte, so a broken mirror must fail at DECODE_ZAXXON_MIRROR rather
   * than being masked by the subsuming select-1 read. */
  {
    const uint8_t low = a64_bus_read_cpu(machine, 0x8000U);
    const uint8_t high = a64_bus_read_cpu(machine, 0x9000U);
    if (!require(low == high && low == 0x09U, "DECODE_ZAXXON_MIRROR")) {
      return 0;
    }
  }
  if (!require(a64_bus_read_cpu(machine, 0x9000U) == 0x09U,
               "DECODE_ZAXXON_SELECT_1_READ") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x51U,
               "DECODE_ZAXXON_ROMH_SELECT")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0x8FFFU) == 0x00U,
               "DECODE_ZAXXON_SELECT_0_READ_LOW") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x50U,
               "DECODE_ZAXXON_ROMH_0_AGAIN")) {
    return 0;
  }
  if (!require(a64_bus_read_cpu(machine, 0x9FFFU) == 0x00U,
               "DECODE_ZAXXON_SELECT_1_READ_LOW") ||
      !require(a64_bus_read_cpu(machine, 0xA000U) == 0x51U,
               "DECODE_ZAXXON_ROMH_1_AGAIN")) {
    return 0;
  }
  return require(a64_bus_read_cpu(machine, 0xA000U) == 0x51U,
                 "DECODE_ZAXXON_NO_SELECT");
}

/* The committed capture is the independent reference: assert its own column
 * invariants first, then drive the machine. The $DE00 column is recorded but
 * never asserted because the latch is write-only and the capture reads open
 * bus there. */
static int decode_sweep_magic_desk(a64_machine *machine,
                                   const uint8_t table[16]) {
  static const uint8_t bank_8000[4] = {0x09U, 0x11U, 0x12U, 0x09U};
  for (unsigned row = 0U; row < 4U; ++row) {
    if (!require(table[row * 4U] == bank_8000[row],
                 decode_magic_desk_table_8000_witness[row]) ||
        !require(table[row * 4U + 1U] == 0x94U,
                 decode_magic_desk_table_a000_witness[row]) ||
        !require((table[row * 4U + 2U] & 0x0FU) == 0x0AU &&
                     table[row * 4U + 2U] != 0x7CU,
                 decode_magic_desk_table_d020_witness[row])) {
      return 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0000U, 0x2FU);
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_MAGIC_DESK_RESET_BANK_0")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 1U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x11U,
               "DECODE_MAGIC_DESK_BANK_1")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE80U, 2U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x12U,
               "DECODE_MAGIC_DESK_BANK_2")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_MAGIC_DESK_BANK_0")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 3U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0xFFU,
               "DECODE_MAGIC_DESK_MASK_3_OPEN_BUS")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0xDE00U, 0U);
  if (!require(a64_bus_read_cpu(machine, 0xA000U) == 0x94U,
               "DECODE_MAGIC_DESK_A000_BASIC") ||
      !require(a64_bus_read_cpu(machine, 0xDE00U) == 0xFFU,
               "DECODE_MAGIC_DESK_DE00_READS_FF") ||
      !require(a64_bus_cartridge_last_bank(&machine->bus)[0x100U] == 0x12U,
               "DECODE_MAGIC_DESK_LAST_BANK")) {
    return 0;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x30U);
  a64_bus_write_cpu(machine, 0xDE00U, 1U);
  /* With LORAM and HIRAM both low the cartridge is deselected, so $8000 must
   * expose RAM rather than any bank — the committed 8 KiB and 16 KiB capture
   * tables show ROML answering only for $01 values 3 and 7. */
  {
    const uint8_t deselected = a64_bus_read_cpu(machine, 0x8000U);
    if (!require(deselected != 0x09U && deselected != 0x11U &&
                     deselected != 0x12U,
                 "DECODE_MAGIC_DESK_LATCH_NEEDS_IO")) {
      return 0;
    }
  }
  /* The latch write above was dropped, so restoring the I/O window leaves
   * bank 0 selected: a latch that had taken effect would read 0x11 here. */
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == 0x09U,
               "DECODE_MAGIC_DESK_LATCH_NEEDS_IO_RESTORED")) {
    return 0;
  }
  return 1;
}

static int test_decode(void) {
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t romh[A64_ROMH_ROM_BYTES];
  uint8_t magic_banks[3][A64_ROML_ROM_BYTES];
  a64_rom_view magic_views[3];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int passed = 0;

  a64_cartridge_firmware_initialize(system, character);
  system[0] = 0x94U;           /* The table's BASIC[0] witness. */
  image_roml_initialize(roml); /* ROML[0] = $09, vectors, CBM80, JMP loop. */
  memset(romh, 0, sizeof(romh));
  romh[0] = 0xC2U; /* The table's ROMH[0] witness; distinct from the fixture. */

  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_8K, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){NULL, 0U}, NULL, 0U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the 8 KiB image boots for the decode sweep") ||
      !decode_sweep(machine, a64_cartridge_decode_8k, decode_8k_8000_witness,
                    decode_8k_a000_witness)) {
    goto done;
  }

  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){romh, sizeof(romh)}, NULL, 0U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the 16 KiB image boots for the decode sweep") ||
      !decode_sweep(machine, a64_cartridge_decode_16k, decode_16k_8000_witness,
                    decode_16k_a000_witness)) {
    goto done;
  }

  memset(romh, 0, sizeof(romh));
  romh[0U] = 0x78U; /* SEI */
  romh[1U] = 0x4CU; /* JMP $E000 */
  romh[2U] = 0x00U;
  romh[3U] = 0xE0U;
  romh[0x1FFCU] = 0x00U;
  romh[0x1FFDU] = 0xE0U;
  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ULTIMAX, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){romh, sizeof(romh)}, NULL, 0U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the Ultimax image boots for the decode sweep") ||
      !decode_sweep_ultimax(machine, a64_cartridge_decode_ultimax)) {
    goto done;
  }

  memset(magic_banks, 0, sizeof(magic_banks));
  image_roml_initialize(magic_banks[0]);
  magic_banks[0][0U] = 0x09U;
  magic_banks[1][0U] = 0x11U;
  magic_banks[2][0U] = 0x12U;
  for (unsigned bank = 0U; bank < 3U; ++bank) {
    magic_banks[bank][0x100U] = (uint8_t)(0x10U + bank);
    magic_views[bank] = (a64_rom_view){magic_banks[bank], A64_ROML_ROM_BYTES};
  }
  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK,
      (a64_rom_view){magic_banks[0], A64_ROML_ROM_BYTES},
      (a64_rom_view){NULL, 0U}, magic_views, 3U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the Magic Desk image boots for the decode sweep") ||
      !decode_sweep_magic_desk(machine, a64_cartridge_decode_magic_desk)) {
    goto done;
  }

  {
    /* A 16-bank Ocean block is 128 KiB, so it is a static local, never a stack
     * array. Bank 0 carries the boot vectors, CBM80 and JMP loop; banks 1..15
     * carry 0x40 + bank at offset 0, so bank 15 reads 0x4F. */
    static uint8_t ocean_banks[16][A64_ROML_ROM_BYTES];
    a64_rom_view ocean_views[16];
    a64_cartridge_descriptor ocean_descriptor;
    image_roml_initialize(ocean_banks[0]);
    for (unsigned bank = 1U; bank < 16U; ++bank) {
      memset(ocean_banks[bank], 0, A64_ROML_ROM_BYTES);
      ocean_banks[bank][0U] = (uint8_t)(0x40U + bank);
    }
    for (unsigned bank = 0U; bank < 16U; ++bank) {
      ocean_views[bank] =
          (a64_rom_view){ocean_banks[bank], A64_ROML_ROM_BYTES};
    }
    if (!require(a64_crt_descriptor_for_layout(
                     A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1, &ocean_descriptor) == 1,
                 "the Ocean layout has a production descriptor")) {
      goto done;
    }
    image = a64_cartridge_image_initialize_banked(
        A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1,
        (a64_rom_view){ocean_banks[0], A64_ROML_ROM_BYTES}, ocean_views, 16U,
        &ocean_descriptor);
    if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                  &diagnostic) == A64_OK,
                 "the Ocean image boots for the decode sweep") ||
        !decode_sweep_ocean(machine, a64_cartridge_decode_ocean)) {
      goto done;
    }
  }

  {
    /* A 64-bank GS3 block is 512 KiB, so it is a static local, never a stack
     * array. Bank 0 carries the boot vectors, CBM80 and JMP loop; banks 1..63
     * carry 0x40 + bank at offset 0, so bank 63 reads 0x7F. */
    static uint8_t gs3_banks[64][A64_ROML_ROM_BYTES];
    a64_rom_view gs3_views[64];
    a64_cartridge_descriptor gs3_descriptor;
    image_roml_initialize(gs3_banks[0]);
    for (unsigned bank = 1U; bank < 64U; ++bank) {
      memset(gs3_banks[bank], 0, A64_ROML_ROM_BYTES);
      gs3_banks[bank][0U] = (uint8_t)(0x40U + bank);
    }
    for (unsigned bank = 0U; bank < 64U; ++bank) {
      gs3_views[bank] = (a64_rom_view){gs3_banks[bank], A64_ROML_ROM_BYTES};
    }
    if (!require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_GS3,
                                               &gs3_descriptor) == 1,
                 "the GS3 layout has a production descriptor")) {
      goto done;
    }
    image = a64_cartridge_image_initialize_banked(
        A64_CARTRIDGE_LAYOUT_GS3,
        (a64_rom_view){gs3_banks[0], A64_ROML_ROM_BYTES}, gs3_views, 64U,
        &gs3_descriptor);
    if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                  &diagnostic) == A64_OK,
                 "the GS3 image boots for the decode sweep") ||
        !decode_sweep_gs3(machine, a64_cartridge_decode_gs3)) {
      goto done;
    }
  }

  {
    /* A 16-bank Dinamic block is 128 KiB, so it is a static local, never a
     * stack array. Bank 0 carries the boot vectors, CBM80 and JMP loop; banks
     * 1..15 carry 0x40 + bank at offset 0, so bank 15 reads 0x4F and bank 3
     * reads 0x43. */
    static uint8_t dinamic_banks[16][A64_ROML_ROM_BYTES];
    a64_rom_view dinamic_views[16];
    a64_cartridge_descriptor dinamic_descriptor;
    image_roml_initialize(dinamic_banks[0]);
    for (unsigned bank = 1U; bank < 16U; ++bank) {
      memset(dinamic_banks[bank], 0, A64_ROML_ROM_BYTES);
      dinamic_banks[bank][0U] = (uint8_t)(0x40U + bank);
    }
    for (unsigned bank = 0U; bank < 16U; ++bank) {
      dinamic_views[bank] =
          (a64_rom_view){dinamic_banks[bank], A64_ROML_ROM_BYTES};
    }
    if (!require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_DINAMIC,
                                               &dinamic_descriptor) == 1,
                 "the Dinamic layout has a production descriptor")) {
      goto done;
    }
    image = a64_cartridge_image_initialize_banked(
        A64_CARTRIDGE_LAYOUT_DINAMIC,
        (a64_rom_view){dinamic_banks[0], A64_ROML_ROM_BYTES}, dinamic_views,
        16U, &dinamic_descriptor);
    if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                  &diagnostic) == A64_OK,
                 "the Dinamic image boots for the decode sweep") ||
        !decode_sweep_dinamic(machine, a64_cartridge_decode_dinamic)) {
      goto done;
    }
  }

  {
    /* The Zaxxon image is a 4 KiB ROML mirrored at $8000-$9FFF plus two 8 KiB
     * ROMH banks at $A000. The ROML is a static 4 KiB block, never an 8 KiB
     * view; the machine copies it twice at boot. ROMH bank 0 reads 0x50 and
     * bank 1 reads 0x51 at $A000. */
    static uint8_t zaxxon_roml[4096U];
    static uint8_t zaxxon_banks[2][A64_ROML_ROM_BYTES];
    a64_rom_view zaxxon_views[2];
    a64_cartridge_descriptor zaxxon_descriptor;
    memset(zaxxon_roml, 0, sizeof(zaxxon_roml));
    zaxxon_roml[0U] = 0x09U;
    zaxxon_roml[1U] = 0x80U;
    zaxxon_roml[2U] = 0x09U;
    zaxxon_roml[3U] = 0x80U;
    zaxxon_roml[4U] = 0xC3U; /* CBM80 */
    zaxxon_roml[5U] = 0xC2U;
    zaxxon_roml[6U] = 0xCDU;
    zaxxon_roml[7U] = 0x38U;
    zaxxon_roml[8U] = 0x30U;
    zaxxon_roml[9U] = 0x4CU; /* JMP $8009 */
    zaxxon_roml[10U] = 0x09U;
    zaxxon_roml[11U] = 0x80U;
    memset(zaxxon_banks[0], 0, A64_ROML_ROM_BYTES);
    memset(zaxxon_banks[1], 0, A64_ROML_ROM_BYTES);
    zaxxon_banks[0][0U] = 0x50U;
    zaxxon_banks[1][0U] = 0x51U;
    zaxxon_views[0] = (a64_rom_view){zaxxon_banks[0], A64_ROML_ROM_BYTES};
    zaxxon_views[1] = (a64_rom_view){zaxxon_banks[1], A64_ROML_ROM_BYTES};
    if (!require(a64_crt_descriptor_for_layout(A64_CARTRIDGE_LAYOUT_ZAXXON,
                                               &zaxxon_descriptor) == 1 &&
                     zaxxon_descriptor.roml_size_bytes == 4096U,
                 "the Zaxxon layout has a 4096-byte ROML descriptor")) {
      goto done;
    }
    image = a64_cartridge_image_initialize_banked(
        A64_CARTRIDGE_LAYOUT_ZAXXON,
        (a64_rom_view){zaxxon_roml, sizeof(zaxxon_roml)}, zaxxon_views, 2U,
        &zaxxon_descriptor);
    if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                  &diagnostic) == A64_OK,
                 "the Zaxxon image boots for the decode sweep") ||
        !decode_sweep_zaxxon(machine, a64_cartridge_decode_zaxxon)) {
      goto done;
    }
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* Pointer-to-size table: the public deallocator callback is pointer-only, so
 * the table is how the witness learns the freed byte count without changing
 * the allocation header or alignment. */
#define COUNTING_ALLOCATOR_SLOTS 32U

typedef struct counting_allocator {
  void *pointers[COUNTING_ALLOCATOR_SLOTS];
  size_t sizes[COUNTING_ALLOCATOR_SLOTS];
  size_t outstanding_bytes;
  size_t live_count;
  size_t allocations;
  size_t deallocations;
  int unmatched_free;
} counting_allocator;

static void *counting_allocate(void *context, size_t bytes) {
  counting_allocator *state = context;
  void *pointer = malloc(bytes);
  size_t slot;
  if (pointer == NULL) {
    return NULL;
  }
  for (slot = 0U; slot < COUNTING_ALLOCATOR_SLOTS; ++slot) {
    if (state->pointers[slot] == NULL) {
      break;
    }
  }
  if (slot == COUNTING_ALLOCATOR_SLOTS) {
    free(pointer);
    return NULL;
  }
  state->pointers[slot] = pointer;
  state->sizes[slot] = bytes;
  state->outstanding_bytes += bytes;
  ++state->live_count;
  ++state->allocations;
  return pointer;
}

static void counting_deallocate(void *context, void *allocation) {
  counting_allocator *state = context;
  size_t slot;
  for (slot = 0U; slot < COUNTING_ALLOCATOR_SLOTS; ++slot) {
    if (state->pointers[slot] == allocation) {
      break;
    }
  }
  if (slot == COUNTING_ALLOCATOR_SLOTS) {
    state->unmatched_free = 1;
    return;
  }
  state->outstanding_bytes -= state->sizes[slot];
  state->pointers[slot] = NULL;
  state->sizes[slot] = 0U;
  --state->live_count;
  ++state->deallocations;
  free(allocation);
}

static int expect_image_refusal(a64_machine **machine,
                                a64_machine *expected_machine,
                                uint64_t expected_cycles,
                                const a64_firmware_set *firmware,
                                const a64_cartridge_image *image,
                                a64_firmware_issue expected_issue,
                                const char *description) {
  a64_firmware_diagnostic diagnostic = {A64_FIRMWARE_ROLE_NONE,
                                        A64_FIRMWARE_ISSUE_NONE};
  const a64_status status = a64_machine_boot_cartridge_image(
      machine, firmware, image, &diagnostic);
  return require(status == A64_INVALID_ARGUMENT &&
                     diagnostic.issue == expected_issue &&
                     *machine == expected_machine &&
                     a64_machine_guest_cycles(*machine) == expected_cycles,
                 description);
}

static int test_image_allocator_balanced(const a64_firmware_set *firmware,
                                         const a64_cartridge_image *image,
                                         const char *description) {
  counting_allocator state = {0};
  const a64_allocator allocator = {
      .allocate = counting_allocate,
      .deallocate = counting_deallocate,
      .context = &state,
  };
  a64_machine *machine = NULL;
  int passed = 0;

  if (!require(a64_machine_create(&allocator, &machine) == A64_OK,
               "the counting allocator creates a machine") ||
      !require(a64_machine_boot_cartridge_image(&machine, firmware, image,
                                                NULL) == A64_OK,
               "the counting allocator boots the image")) {
    a64_machine_destroy(&machine);
    return 0;
  }
  a64_machine_destroy(&machine);
  passed =
      require(machine == NULL &&
                  state.allocations == state.deallocations &&
                  state.live_count == 0U && state.outstanding_bytes == 0U &&
                  state.unmatched_free == 0,
              description);
  return passed;
}

static int test_image(void) {
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES];
  uint8_t romh[A64_ROMH_ROM_BYTES];
  uint8_t ultimax_romh[A64_ROMH_ROM_BYTES];
  uint8_t bank_bytes[3][A64_ROML_ROM_BYTES];
  a64_rom_view banks[3];
  a64_rom_view over_cap_banks[A64_CARTRIDGE_MAX_BANKS + 1U];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_cartridge_image image;
  a64_cartridge_image malformed;
  a64_cartridge_image magic_desk_image;
  a64_firmware_diagnostic diagnostic;
  a64_media_diagnostic media_diagnostic = {A64_MEDIA_ISSUE_NONE};
  a64_machine *machine = NULL;
  a64_machine *booted;
  uint64_t cycles;
  const uint8_t prg[2] = {0x01U, 0x08U};
  int passed = 0;

  a64_cartridge_firmware_initialize(system, character);
  image_roml_initialize(roml);
  memset(romh, 0, sizeof(romh));
  romh[0U] = 0x02U;
  for (unsigned bank = 0U; bank < 3U; ++bank) {
    memset(bank_bytes[bank], 0, sizeof(bank_bytes[bank]));
  }
  image_roml_initialize(bank_bytes[0]);
  for (unsigned bank = 0U; bank < 3U; ++bank) {
    bank_bytes[bank][0x100U] = (uint8_t)(0x10U + bank);
    banks[bank] = (a64_rom_view){bank_bytes[bank], A64_ROML_ROM_BYTES};
  }
  for (size_t bank = 0U; bank < A64_CARTRIDGE_MAX_BANKS + 1U; ++bank) {
    over_cap_banks[bank] = (a64_rom_view){bank_bytes[0], A64_ROML_ROM_BYTES};
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_8K, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){NULL, 0U}, NULL, 0U);
  if (!require(malformed.exrom == 0U && malformed.game == 1U,
               "the 8 KiB layout derives EXROM low and GAME high")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){romh, sizeof(romh)}, NULL, 0U);
  if (!require(malformed.exrom == 0U && malformed.game == 0U,
               "the 16 KiB layout derives EXROM low and GAME low")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ULTIMAX, (a64_rom_view){romh, sizeof(romh)},
      (a64_rom_view){roml, sizeof(roml)}, NULL, 0U);
  if (!require(malformed.exrom == 1U && malformed.game == 0U,
               "the Ultimax layout derives EXROM high and GAME low")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){NULL, 0U}, NULL, 0U);
  if (!require(malformed.exrom == 0U && malformed.game == 0U,
               "the Magic Desk layout derives EXROM low and GAME low")) {
    goto done;
  }
  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){romh, sizeof(romh)}, NULL, 0U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "16 KiB image cold-boots through the public API") ||
      !require(trace_dispatch(machine),
               "the 16 KiB image boots through the same cold vector") ||
      !require(machine->bus.roml != NULL && machine->bus.romh != NULL &&
                   memcmp(machine->bus.roml, roml, sizeof(roml)) == 0 &&
                   memcmp(machine->bus.romh, romh, sizeof(romh)) == 0,
               "the machine owns byte-equal copies of ROML and ROMH")) {
    goto done;
  }
  booted = machine;
  cycles = a64_machine_guest_cycles(machine);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, NULL,
                                                &diagnostic) ==
                       A64_INVALID_ARGUMENT &&
                   diagnostic.issue == A64_FIRMWARE_ISSUE_MISSING &&
                   machine == booted &&
                   a64_machine_guest_cycles(machine) == cycles,
               "a null image descriptor is refused as missing") ||
      !require(a64_machine_load_prg(machine, prg, sizeof(prg),
                                     &media_diagnostic) == A64_NOT_LOADED &&
                   media_diagnostic.issue == A64_MEDIA_ISSUE_SESSION_NOT_READY,
               "a cartridge session is not a fresh BASIC session")) {
    goto done;
  }
  malformed = image;
  malformed.layout = (a64_cartridge_layout)99;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "an unknown layout is refused")) {
    goto done;
  }
  malformed = image;
  malformed.layout = A64_CARTRIDGE_LAYOUT_ROML_8K;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "an 8 KiB image with a ROMH pointer is refused")) {
    goto done;
  }
  malformed = image;
  malformed.layout = A64_CARTRIDGE_LAYOUT_ROML_8K;
  malformed.romh = (a64_rom_view){NULL, 1U};
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "an 8 KiB image with a ROMH size is refused")) {
    goto done;
  }
  malformed = image;
  malformed.romh = (a64_rom_view){NULL, 0U};
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a 16 KiB image without ROMH is refused")) {
    goto done;
  }
  malformed = image;
  malformed.romh.size_bytes = A64_ROMH_ROM_BYTES - 1U;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a 16 KiB image with a short ROMH is refused")) {
    goto done;
  }
  malformed = image;
  malformed.roml.size_bytes = A64_ROML_ROM_BYTES - 1U;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a 16 KiB image with a short ROML is refused")) {
    goto done;
  }
  malformed = image;
  malformed.game = 1U;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a contradictory EXROM/GAME pair is refused")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ULTIMAX, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){NULL, 0U}, NULL, 0U);
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "an Ultimax image without ROMH is refused")) {
    goto done;
  }
  /* A ROMH reset vector that cannot be served by cartridge ROM is refused by
   * name before a candidate exists. The three classes are RAM ($0400), open
   * bus ($A000) and I/O ($C000). A local ROMH copy keeps the shared array
   * untouched for the later cases. */
  memset(ultimax_romh, 0, sizeof(ultimax_romh));
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ULTIMAX, (a64_rom_view){roml, sizeof(roml)},
      (a64_rom_view){ultimax_romh, sizeof(ultimax_romh)}, NULL, 0U);
  ultimax_romh[0x1FFCU] = 0x00U;
  ultimax_romh[0x1FFDU] = 0x04U;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR,
                            "an Ultimax vector into RAM is refused")) {
    goto done;
  }
  ultimax_romh[0x1FFCU] = 0x00U;
  ultimax_romh[0x1FFDU] = 0xA0U;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR,
                            "an Ultimax vector into open bus is refused")) {
    goto done;
  }
  ultimax_romh[0x1FFCU] = 0x00U;
  ultimax_romh[0x1FFDU] = 0xC0U;
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR,
                            "an Ultimax vector into I/O is refused")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK, banks[0], (a64_rom_view){NULL, 0U},
      over_cap_banks, A64_CARTRIDGE_MAX_BANKS + 1U);
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "an over-cap bank count is refused")) {
    goto done;
  }
  banks[1].data = NULL;
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK, banks[0], (a64_rom_view){NULL, 0U},
      banks, 3U);
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a Magic Desk image with a NULL bank view is "
                            "refused")) {
    goto done;
  }
  banks[1] = (a64_rom_view){bank_bytes[1], A64_ROML_ROM_BYTES};
  banks[1].size_bytes = A64_ROML_ROM_BYTES - 1U;
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK, banks[0], (a64_rom_view){NULL, 0U},
      banks, 3U);
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a Magic Desk image with a short bank view is "
                            "refused")) {
    goto done;
  }
  banks[1] = (a64_rom_view){bank_bytes[1], A64_ROML_ROM_BYTES};
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK, banks[0], (a64_rom_view){NULL, 0U},
      NULL, 0U);
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "a Magic Desk image with no banks is refused")) {
    goto done;
  }
  malformed = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_8K, banks[0], (a64_rom_view){NULL, 0U},
      banks, 3U);
  if (!expect_image_refusal(&machine, booted, cycles, &firmware, &malformed,
                            A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
                            "an 8 KiB image carrying banks is refused")) {
    goto done;
  }
  if (!require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.romh != NULL &&
                   memcmp(machine->bus.romh, romh, sizeof(romh)) == 0,
               "reset preserves the owned ROMH bytes")) {
    goto done;
  }
  magic_desk_image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK, banks[0], (a64_rom_view){NULL, 0U},
      banks, 3U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware,
                                                &magic_desk_image,
                                                &diagnostic) == A64_OK,
               "a Magic Desk image boots through the same cold vector") ||
      !require(machine->bus.cartridge_present == 1U &&
                   machine->bus.cartridge_layout ==
                       A64_CARTRIDGE_LAYOUT_MAGIC_DESK &&
                   machine->bus.cartridge_bank_count == 3U &&
                   machine->bus.cartridge_banks[0x100U] == 0x10U &&
                   machine->bus.cartridge_banks[A64_ROML_ROM_BYTES + 0x100U] ==
                       0x11U &&
                   machine->bus.cartridge_banks[2U * A64_ROML_ROM_BYTES +
                                                0x100U] == 0x12U,
               "the machine owns the ordered bank array") ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.cartridge_present == 1U &&
                   machine->bus.cartridge_layout ==
                       A64_CARTRIDGE_LAYOUT_MAGIC_DESK &&
                   machine->bus.cartridge_bank_count == 3U &&
                   machine->bus.cartridge_banks[0x100U] == 0x10U &&
                   machine->bus.cartridge_banks[A64_ROML_ROM_BYTES + 0x100U] ==
                       0x11U &&
                   machine->bus.cartridge_banks[2U * A64_ROML_ROM_BYTES +
                                                0x100U] == 0x12U,
               "reset preserves the ordered bank array")) {
    goto done;
  }
  if (!require(a64_machine_boot_cartridge(&machine, &firmware, roml,
                                          sizeof(roml), &diagnostic) == A64_OK &&
                   machine->bus.roml != NULL && machine->bus.romh == NULL,
               "the 8 KiB wrapper forwards an image with no ROMH") ||
      !test_image_allocator_balanced(
          &firmware, &image,
          "destroy frees ROML and ROMH with nothing outstanding") ||
      !test_image_allocator_balanced(
          &firmware, &magic_desk_image,
          "destroy frees the bank block with nothing outstanding")) {
    goto done;
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int play_frames(a64_machine *machine, uint8_t joystick, int *heard) {
  const a64_input_state input = {.joystick_port2 = joystick};
  int16_t audio[1024U];
  a64_advance_result result;
  if (a64_machine_schedule_input(machine, a64_machine_guest_cycles(machine),
                                 &input) != A64_OK) {
    return 0;
  }
  for (unsigned frame = 0U; frame < 3U; ++frame) {
    if (a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME, audio,
                               sizeof(audio) / sizeof(audio[0]),
                               &result) != A64_OK ||
        result.frame_valid == 0U) {
      return 0;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced; ++sample) {
      *heard |= audio[sample] != 0;
    }
  }
  return 1;
}

/* Beacon draws its own font in bank 0 and sets the VIC Y scroll to three. */
static int cell_color(a64_machine *machine, unsigned row, unsigned column,
                      unsigned x, unsigned y, const uint8_t expected[3]) {
  const unsigned frame_y = a64_text_row_frame_y(row, 3U) + y;
  const unsigned frame_x = A64_DISPLAY_X + column * 8U + x;
  const size_t offset = 3U * (frame_y * A64_FRAME_WIDTH + frame_x);
  const size_t cell = row * 40U + column;
  const uint8_t code = machine->bus.ram[0x0400U + cell];
  const uint8_t *actual = machine->vic.frame + offset;
  if (memcmp(actual, expected, 3U) == 0) {
    return 1;
  }
  (void)fprintf(stderr,
                "cell %u,%u pixel %u,%u: RGB %02x,%02x,%02x, "
                "screen code %u, color %u, font %02x, bank %u, "
                "D011 %02x, D018 %02x, PC %04x, opcode %02x, halted %u\n",
                row, column, x, y, actual[0], actual[1], actual[2],
                code, machine->bus.color_ram[cell],
                machine->bus.ram[0x2000U + code * 8U + y],
                machine->vic.bank, machine->vic.registers[0x11U],
                machine->vic.registers[0x18U],
                machine->cpu.pc, machine->cpu.opcode, machine->cpu.halted);
  return 0;
}

static uint64_t hash_rgb24(const uint8_t *bytes, size_t size) {
  uint64_t hash = UINT64_C(1469598103934665603);
  size_t index;
  for (index = 0U; index < size; ++index) {
    hash = (hash ^ bytes[index]) * UINT64_C(1099511628211);
  }
  return hash;
}

/* Captured from the detached merge base 2743c4de5d71606bd25756159bb4536990ad56fa
 * (the v0.3.0 source). beacon.crt sha256
 * fd7b118424f0def4bff0674dbc65649c176b9a71d41e8fe88537e96bc8667745,
 * built with ca65/ld65 V2.18 from the authored Beacon source only. */
static const uint64_t beacon_boot_hashes[3] = {
    UINT64_C(10869472657324008323),
    UINT64_C(9679558056969008752),
    UINT64_C(9679558056969008752),
};
/* FNV-1a 64 of the 8192-byte authored ROML at capture time. */
static const uint64_t beacon_roml_fnv = UINT64_C(14087077975627116433);

/* Captured from the detached v0.4.0 source a1d4e55 (the pre-Phase-17 baseline)
 * with the authored normal-16k.crt fixture, sha256
 * af6af1a5c2b21d520dbd3c545b46bc14b654f20227c3ce8b69aa76b6c059a95e, booted
 * through the authored text KERNAL. The fixture paints a static screen, so all
 * three boot frames hash identically. */
static const uint64_t fixture_16k_boot_hashes[3] = {
    UINT64_C(4986787799295245774),
    UINT64_C(4986787799295245774),
    UINT64_C(4986787799295245774),
};
/* FNV-1a 64 of the 8192-byte ROML and ROMH spans at capture time; a fixture
 * with different bytes skips the golden comparison instead of failing. */
static const uint64_t fixture_16k_roml_fnv = UINT64_C(2245109821304276707);
static const uint64_t fixture_16k_romh_fnv = UINT64_C(1600155958363652993);

static int expect_boot_frames(a64_machine *machine, const uint64_t hashes[3],
                              const char *label) {
  const size_t frame_bytes =
      (size_t)A64_FRAME_WIDTH * A64_FRAME_HEIGHT * 3U;
  uint8_t frame[A64_FRAME_WIDTH * A64_FRAME_HEIGHT * 3U];
  int16_t audio[4096];
  char message[128];
  unsigned frame_index;
  for (frame_index = 0U; frame_index < 3U; ++frame_index) {
    a64_advance_result result;
    uint64_t actual;
    (void)snprintf(message, sizeof(message),
                   "%s boot frame advances completely", label);
    if (!require(a64_machine_advance_av(
                     machine, A64_PAL_CYCLES_PER_FRAME, audio,
                     sizeof(audio) / sizeof(audio[0]), &result) == A64_OK &&
                     result.frame_valid != 0U,
                 message)) {
      return 0;
    }
    (void)snprintf(message, sizeof(message), "%s boot frame copies as RGB24",
                   label);
    if (!require(a64_machine_copy_frame_rgb24(machine, frame, sizeof(frame),
                                              A64_FRAME_WIDTH * 3U) == A64_OK,
                 message)) {
      return 0;
    }
    actual = hash_rgb24(frame, frame_bytes);
    (void)snprintf(message, sizeof(message),
                   "%s boot frame matches the captured hashes", label);
    if (!require(actual == hashes[frame_index], message)) {
      (void)fprintf(stderr,
                    "FAIL: boot frame %u (%s) hash %llu, expected %llu\n",
                    frame_index, label, (unsigned long long)actual,
                    (unsigned long long)hashes[frame_index]);
      return 0;
    }
  }
  return 1;
}

static int test_beacon(const char *crt_path) {  uint8_t black[3];
  uint8_t cyan[3];
  uint8_t yellow[3];
  uint8_t white[3];
  uint8_t container[80U + A64_ROML_ROM_BYTES];
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  a64_machine *machine = NULL;
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  int heard = 0;
  int passed = 0;
  FILE *file;
  a64_palette_rgb(0U, black);
  a64_palette_rgb(3U, cyan);
  a64_palette_rgb(7U, yellow);
  a64_palette_rgb(1U, white);
  file = fopen(crt_path, "rb");
  if (!require(file != NULL, "Beacon fixture opens")) {
    return 0;
  }
  const size_t size = fread(container, 1U, sizeof(container), file);
  const int eof = fgetc(file);
  const int good_read = !ferror(file);
  const int closed = fclose(file);
  if (!require(size == sizeof(container) && eof == EOF && good_read &&
                   closed == 0,
               "Beacon fixture fits the normal CRT layout")) {
    return 0;
  }
  a64_cartridge_firmware_initialize(system, character);
  if (!require(a64_machine_boot_cartridge(&machine, &firmware, container + 80U,
                                          A64_ROML_ROM_BYTES, NULL) == A64_OK,
               "Beacon boots through the authored KERNAL")) {
    goto done;
  }
  if (hash_rgb24(container + 80U, A64_ROML_ROM_BYTES) == beacon_roml_fnv) {
    if (!expect_boot_frames(machine, beacon_boot_hashes, "Beacon")) {
      goto done;
    }
  } else {
    (void)printf(
        "NOTE: Beacon golden comparison skipped: input ROML differs from the "
        "capture\n");
  }
  if (!require(play_frames(machine, 0U, &heard) &&
                   cell_color(machine, 2U, 17U, 2U, 0U, yellow) &&
                   cell_color(machine, 21U, 22U, 2U, 0U, cyan),
               "title paints its yellow B and the port number") ||
      !require(play_frames(machine, 16U, &heard) &&
                   cell_color(machine, 11U, 14U, 3U, 2U, white) &&
                   cell_color(machine, 8U, 18U, 3U, 2U, yellow),
               "port 2 fire paints the initial player and goal") ||
      !require(play_frames(machine, 8U, &heard) &&
                   cell_color(machine, 11U, 15U, 3U, 2U, white) &&
                   play_frames(machine, 8U, &heard) &&
                   play_frames(machine, 0U, &heard) &&
                   cell_color(machine, 11U, 15U, 3U, 2U, white) && !heard,
               "one right press moves one cell, then release holds position")) {
    goto done;
  }
  for (unsigned move = 0U; move < 6U; ++move) {
    const uint8_t direction = move < 3U ? 8U : 1U;
    if (!play_frames(machine, direction, &heard) ||
        !play_frames(machine, 0U, &heard)) {
      goto done;
    }
  }
  if (!require(cell_color(machine, 17U, 17U, 1U, 0U, yellow) &&
                   cell_color(machine, 19U, 26U, 1U, 0U, black) && heard,
               "goal paints YOU WIN, clears old instructions and produces PCM")) {
    goto done;
  }
  heard = 0;
  passed = require(a64_machine_reset(machine) == A64_OK &&
                       play_frames(machine, 0U, &heard) &&
                       cell_color(machine, 2U, 17U, 2U, 0U, yellow) && !heard,
                   "reset restores the quiet title");

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int test_16k(const char *crt_path) {
  uint8_t container[16480U];
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int passed = 0;
  FILE *file = fopen(crt_path, "rb");
  if (!require(file != NULL, "16 KiB fixture opens")) {
    return 0;
  }
  const size_t size = fread(container, 1U, sizeof(container), file);
  const int eof = fgetc(file);
  const int good_read = !ferror(file);
  const int closed = fclose(file);
  if (!require(size == sizeof(container) && eof == EOF && good_read &&
                   closed == 0,
               "16 KiB fixture is exactly 16480 bytes plus EOF")) {
    return 0;
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K,
      (a64_rom_view){container + 80U, A64_ROML_ROM_BYTES},
      (a64_rom_view){container + 8288U, A64_ROMH_ROM_BYTES}, NULL, 0U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the 16 KiB fixture boots through the authored text KERNAL")) {
    goto done;
  }
  if (hash_rgb24(container + 80U, A64_ROML_ROM_BYTES) == fixture_16k_roml_fnv &&
      hash_rgb24(container + 8288U, A64_ROMH_ROM_BYTES) ==
          fixture_16k_romh_fnv) {
    if (!expect_boot_frames(machine, fixture_16k_boot_hashes,
                            "16 KiB fixture")) {
      goto done;
    }
  } else {
    (void)printf(
        "NOTE: 16 KiB golden comparison skipped: input ROML or ROMH differs "
        "from the capture\n");
  }
  passed = 1;

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* The authored Ultimax fixture: two ROM CHIPs at $8000 and $E000, a ROMH
 * program that paints the 16K OK first screen, and a gated SID voice. */
static int test_ultimax(const char *crt_path) {
  static const uint8_t screen_codes[6] = {0x31U, 0x36U, 0x0BU,
                                          0x20U, 0x0FU, 0x0BU};
  uint8_t container[16480U];
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int heard = 0;
  int passed = 0;
  FILE *file = fopen(crt_path, "rb");
  if (!require(file != NULL, "Ultimax fixture opens")) {
    return 0;
  }
  const size_t size = fread(container, 1U, sizeof(container), file);
  const int eof = fgetc(file);
  const int good_read = !ferror(file);
  const int closed = fclose(file);
  if (!require(size == sizeof(container) && eof == EOF && good_read &&
                   closed == 0,
               "Ultimax fixture is exactly 16480 bytes plus EOF")) {
    return 0;
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ULTIMAX,
      (a64_rom_view){container + 80U, A64_ROML_ROM_BYTES},
      (a64_rom_view){container + 8288U, A64_ROMH_ROM_BYTES}, NULL, 0U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the Ultimax fixture boots from its ROMH vector") ||
      !require(traced_ultimax_entry(machine),
               "the reset vector and first fetch come from ROMH")) {
    goto done;
  }
  for (unsigned index = 0U; index < 6U; ++index) {
    if (!require(machine->bus.ram[0x0400U + index] == screen_codes[index],
                 "the Ultimax first screen holds the 16K OK codes")) {
      goto done;
    }
  }
  if (!require(a64_bus_read_cpu(machine, 0x8000U) == container[80U],
               "Ultimax $8000 reads the owned ROML bytes") ||
      !require(a64_bus_read_cpu(machine, 0xE000U) == container[8288U],
               "Ultimax $E000 reads the owned ROMH bytes")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0xA000U, 0xBBU);
  if (!require(a64_bus_read_cpu(machine, 0xA000U) == 0xBBU &&
                   a64_bus_read_cpu(machine, 0xA000U) != container[8288U],
               "Ultimax $A000 is open bus, never ROMH")) {
    goto done;
  }
  for (unsigned frame = 0U; frame < 6U; ++frame) {
    int16_t audio[1024U];
    a64_advance_result result;
    if (!require(a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME,
                                        audio,
                                        sizeof(audio) / sizeof(audio[0]),
                                        &result) == A64_OK &&
                     result.frame_valid != 0U,
                 "the Ultimax fixture advances a PAL frame")) {
      goto done;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced;
         ++sample) {
      heard |= audio[sample] != 0;
    }
  }
  {
    /* A ROML reset vector boots too, and its first fetch is ROM-served. The
     * second boot replaces the machine, so every assertion above must already
     * have run. */
    uint8_t roml_copy[A64_ROML_ROM_BYTES];
    uint8_t romh_copy[A64_ROMH_ROM_BYTES];
    memcpy(roml_copy, container + 80U, sizeof(roml_copy));
    memcpy(romh_copy, container + 8288U, sizeof(romh_copy));
    roml_copy[9U] = 0x4CU; /* JMP $8009 */
    roml_copy[10U] = 0x09U;
    roml_copy[11U] = 0x80U;
    romh_copy[0x1FFCU] = 0x09U;
    romh_copy[0x1FFDU] = 0x80U;
    image = a64_cartridge_image_initialize(
        A64_CARTRIDGE_LAYOUT_ULTIMAX,
        (a64_rom_view){roml_copy, sizeof(roml_copy)},
        (a64_rom_view){romh_copy, sizeof(romh_copy)}, NULL, 0U);
    if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                  &diagnostic) == A64_OK,
                 "an Ultimax ROML reset vector boots") ||
        !require(traced_vector_fetch(machine, 0x8009U, roml_copy[9U]),
                 "the first fetch at $8009 is served by the owned ROML byte")) {
      goto done;
    }
  }
  passed = require(heard, "the Ultimax fixture produces nonzero PCM");

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* The authored Magic Desk fixture: three CHIPs at $8000 declaring banks 1, 0
 * and 2. Bank 0's routine selects each bank through $DE00 and copies its
 * $8200 screen code into $0400-$0402. */
static int test_magic_desk(const char *crt_path) {
  static const size_t chip_offsets[3] = {64U, 8272U, 16480U};
  static const uint8_t screen_codes[3] = {0x31U, 0x20U, 0x36U};
  uint8_t container[24688U];
  uint8_t bank_bytes[3][A64_ROML_ROM_BYTES];
  a64_rom_view banks[3];
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int heard = 0;
  int passed = 0;
  FILE *file = fopen(crt_path, "rb");
  if (!require(file != NULL, "Magic Desk fixture opens")) {
    return 0;
  }
  const size_t size = fread(container, 1U, sizeof(container), file);
  const int eof = fgetc(file);
  const int good_read = !ferror(file);
  const int closed = fclose(file);
  if (!require(size == sizeof(container) && eof == EOF && good_read &&
                   closed == 0,
               "Magic Desk fixture is exactly 24688 bytes plus EOF")) {
    return 0;
  }
  for (unsigned index = 0U; index < 3U; ++index) {
    const size_t offset = chip_offsets[index];
    const unsigned declared = ((unsigned)container[offset + 10U] << 8U) |
                              (unsigned)container[offset + 11U];
    if (!require(declared < 3U,
                 "the Magic Desk fixture declares a known bank")) {
      return 0;
    }
    memcpy(bank_bytes[declared], container + offset + 16U,
           A64_ROML_ROM_BYTES);
    banks[declared] =
        (a64_rom_view){bank_bytes[declared], A64_ROML_ROM_BYTES};
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_MAGIC_DESK,
      (a64_rom_view){banks[0].data, A64_ROML_ROM_BYTES},
      (a64_rom_view){NULL, 0U}, banks, 3U);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "the Magic Desk fixture boots through the authored text KERNAL") ||
      !require(machine->bus.cartridge_bank_count == 3U &&
                   machine->bus.cartridge_banks[0U] == 0x09U,
               "the machine owns three ordered Magic Desk banks")) {
    goto done;
  }
  if (!require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.cartridge_bank_selected == 0U,
               "reset selects Magic Desk bank 0")) {
    goto done;
  }
  for (unsigned frame = 0U; frame < 6U; ++frame) {
    int16_t audio[1024U];
    a64_advance_result result;
    if (!require(a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME,
                                        audio,
                                        sizeof(audio) / sizeof(audio[0]),
                                        &result) == A64_OK &&
                     result.frame_valid != 0U,
                 "the Magic Desk fixture advances a PAL frame")) {
      goto done;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced;
         ++sample) {
      heard |= audio[sample] != 0;
    }
  }
  for (unsigned index = 0U; index < 3U; ++index) {
    if (!require(machine->bus.ram[0x0400U + index] == screen_codes[index],
                 "the Magic Desk first screen holds each bank's code")) {
      goto done;
    }
  }
  if (!require(a64_bus_read_cpu(machine, 0xA000U) == 0x00U &&
                   a64_bus_read_cpu(machine, 0xA000U) != screen_codes[0],
               "Magic Desk $A000 stays BASIC, never a cartridge bank")) {
    goto done;
  }
  passed = require(heard, "the Magic Desk fixture produces nonzero PCM");

done:
  a64_machine_destroy(&machine);
  return passed;
}

/* The authored Ocean fixture: four 8 KiB banks selected by a write to $DE00.
 * Every bank carries the raw marker 0x40 + bank at $8200 and glyphs[bank % 4]
 * at $8201; the bank-0 routine paints each selected glyph at $0400-$0403. */
static int test_ocean(const char *crt_path) {
  static const size_t fixture_bytes = 32896U;
  static const uint8_t screen_codes[4] = {0x31U, 0x36U, 0x0BU, 0x0FU};
  uint8_t *container = NULL;
  a64_crt_spans spans;
  a64_cartridge_descriptor descriptor;
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int heard = 0;
  int passed = 0;
  FILE *file;
  size_t size;
  int eof;
  int good_read;
  int closed;

  container = malloc(fixture_bytes);
  if (!require(container != NULL,
               "NATIVE_CARTRIDGE_OCEAN fixture buffer allocates")) {
    return 0;
  }
  file = fopen(crt_path, "rb");
  if (!require(file != NULL, "NATIVE_CARTRIDGE_OCEAN fixture opens")) {
    goto done;
  }
  size = fread(container, 1U, fixture_bytes, file);
  eof = fgetc(file);
  good_read = !ferror(file);
  closed = fclose(file);
  if (!require(size == fixture_bytes && eof == EOF && good_read && closed == 0,
               "NATIVE_CARTRIDGE_OCEAN fixture is exactly 32896 bytes plus "
               "EOF")) {
    goto done;
  }
  if (!require(a64_parse_crt(container, size, &spans) == NULL &&
                   spans.layout == A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1 &&
                   spans.bank_count == 4U && spans.romh == NULL,
               "NATIVE_CARTRIDGE_OCEAN decodes as four type-1 banks") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "NATIVE_CARTRIDGE_OCEAN layout has a production descriptor")) {
    goto done;
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, A64_ROML_ROM_BYTES}, spans.banks,
      spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "NATIVE_CARTRIDGE_OCEAN boots through the text KERNAL") ||
      !require(machine->bus.cartridge_bank_count == 4U,
               "NATIVE_CARTRIDGE_OCEAN owns four ordered banks") ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.cartridge_bank_selected == 0U,
               "NATIVE_CARTRIDGE_OCEAN reset selects bank 0")) {
    goto done;
  }
  for (unsigned frame = 0U; frame < 6U; ++frame) {
    int16_t audio[1024U];
    a64_advance_result result;
    if (!require(a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME,
                                        audio,
                                        sizeof(audio) / sizeof(audio[0]),
                                        &result) == A64_OK &&
                     result.frame_valid != 0U,
                 "NATIVE_CARTRIDGE_OCEAN advances a PAL frame")) {
      goto done;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced; ++sample) {
      heard |= audio[sample] != 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  for (unsigned bank = 0U; bank < 4U; ++bank) {
    a64_bus_write_cpu(machine, 0xDE00U, (uint8_t)bank);
    if (!require(a64_bus_read_cpu(machine, 0x8200U) ==
                     (uint8_t)(0x40U + bank),
                 "NATIVE_CARTRIDGE_OCEAN bank marker")) {
      goto done;
    }
  }
  for (unsigned index = 0U; index < 4U; ++index) {
    if (!require(machine->bus.ram[0x0400U + index] == screen_codes[index],
                 "NATIVE_CARTRIDGE_OCEAN painted glyph column")) {
      goto done;
    }
  }
  if (!require(a64_machine_reset(machine) == A64_OK,
               "NATIVE_CARTRIDGE_OCEAN resets")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x40U,
               "NATIVE_CARTRIDGE_OCEAN reset returns to bank 0")) {
    goto done;
  }
  passed = require(heard, "NATIVE_CARTRIDGE_OCEAN produces nonzero PCM");

done:
  free(container);
  a64_machine_destroy(&machine);
  return passed;
}

/* The authored GS3 fixture: 64 8 KiB banks selected by the write address in
 * $DE00-$DE3F. Every bank carries 0x40 + bank at $8200 and glyphs[bank % 4] at
 * $8201; the routine paints banks 0, 5, 63 and the post-read-reset bank 0 at
 * $0400-$0403. The 512 KiB fixture is a heap block, never a stack local. */
static int test_gs3(const char *crt_path) {
  static const size_t fixture_bytes = 525376U;
  static const uint8_t screen_codes[4] = {0x31U, 0x36U, 0x0FU, 0x31U};
  static const uint16_t sampled_banks[3] = {0U, 5U, 63U};
  uint8_t *container = NULL;
  a64_crt_spans spans;
  a64_cartridge_descriptor descriptor;
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int heard = 0;
  int passed = 0;
  FILE *file;
  size_t size;
  int eof;
  int good_read;
  int closed;

  container = malloc(fixture_bytes);
  if (!require(container != NULL,
               "NATIVE_CARTRIDGE_GS3 fixture buffer allocates")) {
    return 0;
  }
  file = fopen(crt_path, "rb");
  if (!require(file != NULL, "NATIVE_CARTRIDGE_GS3 fixture opens")) {
    goto done;
  }
  size = fread(container, 1U, fixture_bytes, file);
  eof = fgetc(file);
  good_read = !ferror(file);
  closed = fclose(file);
  if (!require(size == fixture_bytes && eof == EOF && good_read && closed == 0,
               "NATIVE_CARTRIDGE_GS3 fixture is exactly 525376 bytes plus "
               "EOF")) {
    goto done;
  }
  if (!require(a64_parse_crt(container, size, &spans) == NULL &&
                   spans.layout == A64_CARTRIDGE_LAYOUT_GS3 &&
                   spans.bank_count == 64U && spans.romh == NULL,
               "NATIVE_CARTRIDGE_GS3 decodes as 64 banks") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "NATIVE_CARTRIDGE_GS3 layout has a production descriptor")) {
    goto done;
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, A64_ROML_ROM_BYTES}, spans.banks,
      spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "NATIVE_CARTRIDGE_GS3 boots through the text KERNAL") ||
      !require(machine->bus.cartridge_bank_count == 64U,
               "NATIVE_CARTRIDGE_GS3 owns 64 ordered banks") ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.cartridge_bank_selected == 0U,
               "NATIVE_CARTRIDGE_GS3 reset selects bank 0")) {
    goto done;
  }
  for (unsigned frame = 0U; frame < 6U; ++frame) {
    int16_t audio[1024U];
    a64_advance_result result;
    if (!require(a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME,
                                        audio,
                                        sizeof(audio) / sizeof(audio[0]),
                                        &result) == A64_OK &&
                     result.frame_valid != 0U,
                 "NATIVE_CARTRIDGE_GS3 advances a PAL frame")) {
      goto done;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced; ++sample) {
      heard |= audio[sample] != 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  for (size_t index = 0U; index < 3U; ++index) {
    const uint16_t bank = sampled_banks[index];
    a64_bus_write_cpu(machine, (uint16_t)(0xDE00U + bank), 0U);
    if (!require(a64_bus_read_cpu(machine, 0x8200U) ==
                     (uint8_t)(0x40U + bank),
                 "NATIVE_CARTRIDGE_GS3 bank marker")) {
      goto done;
    }
  }
  for (unsigned index = 0U; index < 4U; ++index) {
    if (!require(machine->bus.ram[0x0400U + index] == screen_codes[index],
                 "NATIVE_CARTRIDGE_GS3 painted glyph column")) {
      goto done;
    }
  }
  a64_bus_write_cpu(machine, 0xDE3FU, 0U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x7FU,
               "NATIVE_CARTRIDGE_GS3 bank 63 marker before the read reset")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0xDE00U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x40U,
               "NATIVE_CARTRIDGE_GS3 read reset returns to bank 0")) {
    goto done;
  }
  if (!require(a64_machine_reset(machine) == A64_OK,
               "NATIVE_CARTRIDGE_GS3 resets")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x40U,
               "NATIVE_CARTRIDGE_GS3 reset returns to bank 0")) {
    goto done;
  }
  passed = require(heard, "NATIVE_CARTRIDGE_GS3 produces nonzero PCM");

done:
  free(container);
  a64_machine_destroy(&machine);
  return passed;
}

/* The authored Dinamic fixture: 16 8 KiB banks selected by a read of
 * $DE00-$DE0F. Every bank carries the raw marker 0x40 + bank at $8200 and
 * glyphs[bank % 4] at $8201; the bank-0 routine paints banks 0, 1 and 15 and
 * the reselected bank 0 at $0400-$0403. The 128 KiB fixture is a heap block,
 * never a stack local. */
static int test_dinamic(const char *crt_path) {
  static const size_t fixture_bytes = 131392U;
  static const uint8_t screen_codes[4] = {0x31U, 0x36U, 0x0FU, 0x31U};
  uint8_t *container = NULL;
  a64_crt_spans spans;
  a64_cartridge_descriptor descriptor;
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  int heard = 0;
  int passed = 0;
  FILE *file;
  size_t size;
  int eof;
  int good_read;
  int closed;

  container = malloc(fixture_bytes);
  if (!require(container != NULL,
               "NATIVE_CARTRIDGE_DINAMIC fixture buffer allocates")) {
    return 0;
  }
  file = fopen(crt_path, "rb");
  if (!require(file != NULL, "NATIVE_CARTRIDGE_DINAMIC fixture opens")) {
    goto done;
  }
  size = fread(container, 1U, fixture_bytes, file);
  eof = fgetc(file);
  good_read = !ferror(file);
  closed = fclose(file);
  if (!require(size == fixture_bytes && eof == EOF && good_read && closed == 0,
               "NATIVE_CARTRIDGE_DINAMIC fixture is exactly 131392 bytes plus "
               "EOF")) {
    goto done;
  }
  if (!require(a64_parse_crt(container, size, &spans) == NULL &&
                   spans.layout == A64_CARTRIDGE_LAYOUT_DINAMIC &&
                   spans.bank_count == 16U && spans.romh == NULL,
               "NATIVE_CARTRIDGE_DINAMIC decodes as 16 type-17 banks") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1,
               "NATIVE_CARTRIDGE_DINAMIC layout has a production descriptor")) {
    goto done;
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, descriptor.roml_size_bytes},
      spans.banks, spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "NATIVE_CARTRIDGE_DINAMIC boots through the text KERNAL") ||
      !require(machine->bus.cartridge_bank_count == 16U,
               "NATIVE_CARTRIDGE_DINAMIC owns 16 ordered banks") ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.cartridge_bank_selected == 0U,
               "NATIVE_CARTRIDGE_DINAMIC reset selects bank 0")) {
    goto done;
  }
  for (unsigned frame = 0U; frame < 6U; ++frame) {
    int16_t audio[1024U];
    a64_advance_result result;
    if (!require(a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME,
                                        audio,
                                        sizeof(audio) / sizeof(audio[0]),
                                        &result) == A64_OK &&
                     result.frame_valid != 0U,
                 "NATIVE_CARTRIDGE_DINAMIC advances a PAL frame")) {
      goto done;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced; ++sample) {
      heard |= audio[sample] != 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0xDE00U) == 0xFFU,
               "NATIVE_CARTRIDGE_DINAMIC I/O read returns open bus") ||
      !require(a64_bus_read_cpu(machine, 0x8200U) == 0x40U,
               "NATIVE_CARTRIDGE_DINAMIC bank 0 marker")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0xDE01U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x41U,
               "NATIVE_CARTRIDGE_DINAMIC bank 1 marker")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0xDE0FU);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x4FU,
               "NATIVE_CARTRIDGE_DINAMIC bank 15 marker")) {
    goto done;
  }
  for (unsigned index = 0U; index < 4U; ++index) {
    if (!require(machine->bus.ram[0x0400U + index] == screen_codes[index],
                 "NATIVE_CARTRIDGE_DINAMIC painted glyph column")) {
      goto done;
    }
  }
  if (!require(a64_machine_reset(machine) == A64_OK,
               "NATIVE_CARTRIDGE_DINAMIC resets")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(a64_bus_read_cpu(machine, 0x8200U) == 0x40U,
               "NATIVE_CARTRIDGE_DINAMIC reset returns to bank 0")) {
    goto done;
  }
  passed = require(heard, "NATIVE_CARTRIDGE_DINAMIC produces nonzero PCM");

done:
  free(container);
  a64_machine_destroy(&machine);
  return passed;
}

/* The authored Zaxxon fixture: one 4 KiB ROML mirrored at $8000-$9FFF plus two
 * 8 KiB ROMH banks selected by address bit 12. ROMH bank 0 carries 0x40 at
 * $A200 and glyphs[0] at $A201; bank 1 carries 0x41 and glyphs[1]. The routine
 * paints both banks at $0400-$0403. The 20592-byte fixture is a static block,
 * never a stack local. */
static int test_zaxxon(const char *crt_path) {
  static const size_t fixture_bytes = 20592U;
  static const uint8_t screen_codes[4] = {0x31U, 0x36U, 0x31U, 0x36U};
  static uint8_t container[20592U];
  a64_crt_spans spans;
  a64_cartridge_descriptor descriptor;
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  a64_firmware_diagnostic diagnostic;
  a64_cartridge_image image;
  a64_machine *machine = NULL;
  uint8_t roml_byte;
  int heard = 0;
  int passed = 0;
  FILE *file;
  size_t size;
  int eof;
  int good_read;
  int closed;

  file = fopen(crt_path, "rb");
  if (!require(file != NULL, "NATIVE_CARTRIDGE_ZAXXON fixture opens")) {
    goto done;
  }
  size = fread(container, 1U, fixture_bytes, file);
  eof = fgetc(file);
  good_read = !ferror(file);
  closed = fclose(file);
  if (!require(size == fixture_bytes && eof == EOF && good_read && closed == 0,
               "NATIVE_CARTRIDGE_ZAXXON fixture is exactly 20592 bytes plus "
               "EOF")) {
    goto done;
  }
  if (!require(a64_parse_crt(container, size, &spans) == NULL &&
                   spans.layout == A64_CARTRIDGE_LAYOUT_ZAXXON &&
                   spans.bank_count == 2U && spans.romh == NULL,
               "NATIVE_CARTRIDGE_ZAXXON decodes as two type-18 ROMH banks") ||
      !require(a64_crt_descriptor_for_layout(spans.layout, &descriptor) == 1 &&
                   descriptor.roml_size_bytes == 4096U,
               "NATIVE_CARTRIDGE_ZAXXON layout has a 4096-byte ROML "
               "descriptor")) {
    goto done;
  }
  a64_cartridge_firmware_initialize_text(system, character);
  image = a64_cartridge_image_initialize_banked(
      spans.layout, (a64_rom_view){spans.roml, descriptor.roml_size_bytes},
      spans.banks, spans.bank_count, &descriptor);
  if (!require(a64_machine_boot_cartridge_image(&machine, &firmware, &image,
                                                &diagnostic) == A64_OK,
               "NATIVE_CARTRIDGE_ZAXXON boots through the text KERNAL") ||
      !require(machine->bus.cartridge_bank_count == 2U,
               "NATIVE_CARTRIDGE_ZAXXON owns two ordered ROMH banks") ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   machine->bus.cartridge_romh_selected == 0U,
               "NATIVE_CARTRIDGE_ZAXXON reset selects ROMH bank 0")) {
    goto done;
  }
  for (unsigned frame = 0U; frame < 6U; ++frame) {
    int16_t audio[1024U];
    a64_advance_result result;
    if (!require(a64_machine_advance_av(machine, A64_PAL_CYCLES_PER_FRAME,
                                        audio,
                                        sizeof(audio) / sizeof(audio[0]),
                                        &result) == A64_OK &&
                     result.frame_valid != 0U,
                 "NATIVE_CARTRIDGE_ZAXXON advances a PAL frame")) {
      goto done;
    }
    for (size_t sample = 0U; sample < result.audio_samples_produced; ++sample) {
      heard |= audio[sample] != 0;
    }
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  roml_byte = a64_bus_read_cpu(machine, 0x8000U);
  if (!require(a64_bus_read_cpu(machine, 0x9000U) == roml_byte,
               "NATIVE_CARTRIDGE_ZAXXON ROML is mirrored at $9000")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0x8000U);
  if (!require(a64_bus_read_cpu(machine, 0xA200U) == 0x40U,
               "NATIVE_CARTRIDGE_ZAXXON ROMH bank 0 marker")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0x9000U);
  if (!require(a64_bus_read_cpu(machine, 0xA200U) == 0x41U,
               "NATIVE_CARTRIDGE_ZAXXON ROMH bank 1 marker")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0x8000U);
  if (!require(a64_bus_read_cpu(machine, 0xA200U) == 0x40U,
               "NATIVE_CARTRIDGE_ZAXXON ROMH bank 0 reselects")) {
    goto done;
  }
  (void)a64_bus_read_cpu(machine, 0x9000U);
  if (!require(a64_bus_read_cpu(machine, 0xA200U) == 0x41U,
               "NATIVE_CARTRIDGE_ZAXXON ROMH bank 1 reselects")) {
    goto done;
  }
  for (unsigned index = 0U; index < 4U; ++index) {
    if (!require(machine->bus.ram[0x0400U + index] == screen_codes[index],
                 "NATIVE_CARTRIDGE_ZAXXON painted glyph column")) {
      goto done;
    }
  }
  if (!require(a64_machine_reset(machine) == A64_OK,
               "NATIVE_CARTRIDGE_ZAXXON resets")) {
    goto done;
  }
  a64_bus_write_cpu(machine, 0x0001U, 0x37U);
  if (!require(machine->bus.cartridge_romh_selected == 0U &&
                   a64_bus_read_cpu(machine, 0xA200U) == 0x40U,
               "NATIVE_CARTRIDGE_ZAXXON reset returns to ROMH bank 0")) {
    goto done;
  }
  passed = require(heard, "NATIVE_CARTRIDGE_ZAXXON produces nonzero PCM");

done:
  a64_machine_destroy(&machine);
  return passed;
}

static int same_halt(const a64_cpu_halt *left, const a64_cpu_halt *right) {
  return left->halted == right->halted && left->opcode == right->opcode &&
         left->address == right->address &&
         left->guest_cycle == right->guest_cycle;
}

/* True when BRK reached its handler and RTI came back to BRK+2, in order. */
static int traced_brk_return(const a64_machine *machine) {
  static const uint16_t fetches[] = {0x8009U, 0x8040U, 0x800BU};
  size_t position = 0U;
  for (size_t index = 0U; index < a64_machine_test_trace_count(machine);
       ++index) {
    a64_trace_event event;
    if (a64_machine_test_trace_get(machine, index, &event) &&
        event.owner == A64_BUS_OWNER_CPU &&
        event.requested_phase == A64_CPU_PHASE_OPCODE_FETCH &&
        event.address == fetches[position] &&
        ++position == sizeof(fetches) / sizeof(fetches[0])) {
      return 1;
    }
  }
  return 0;
}

static int test_halt(void) {
  uint8_t system[16384];
  uint8_t character[A64_CHARACTER_ROM_BYTES];
  uint8_t roml[A64_ROML_ROM_BYTES] = {
      0x09U, 0x80U, 0x09U, 0x80U, 0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U,
      0x00U, 0x02U,                      /* $8009: BRK and signature byte */
      0xADU, 0x00U, 0xDCU, 0x29U, 0x10U, /* $800B: wait for fire */
      0xD0U, 0xF9U, 0x02U,               /* undocumented opcode at $8012 */
  };
  const a64_firmware_set firmware = {
      .basic = {system, A64_BASIC_ROM_BYTES},
      .kernal = {system + A64_BASIC_ROM_BYTES, A64_KERNAL_ROM_BYTES},
      .character = {character, sizeof(character)},
  };
  const a64_cpu_halt running = {0};
  const a64_cpu_halt untouched = {0xAAU, 0xAAU, 0xAAAAU, 0xAAU};
  a64_cpu_halt report = untouched;
  a64_cpu_halt halted;
  a64_machine *machine = NULL;
  int heard = 0;
  int passed = 0;

  roml[0x40U] = 0x40U; /* RTI */
  a64_cartridge_firmware_initialize(system, character);
  system[0x3FFEU] = 0x40U;
  system[0x3FFFU] = 0x80U;
  if (!require(a64_machine_create(NULL, &machine) == A64_OK &&
                   a64_machine_cpu_halt(NULL, &report) ==
                       A64_INVALID_ARGUMENT &&
                   same_halt(&report, &untouched) &&
                   a64_machine_cpu_halt(machine, NULL) == A64_INVALID_ARGUMENT,
               "halt query rejects null arguments without writing") ||
      !require(a64_machine_cpu_halt(machine, &report) == A64_OK &&
                   same_halt(&report, &running),
               "an unloaded machine reports no halt") ||
      !require(a64_machine_boot_cartridge(&machine, &firmware, roml,
                                          sizeof(roml), NULL) == A64_OK &&
                   play_frames(machine, 0U, &heard) &&
                   machine->cpu.pc >= 0x800BU && machine->cpu.pc <= 0x8012U &&
                   a64_machine_cpu_halt(machine, &report) == A64_OK &&
                   same_halt(&report, &running),
               "cartridge runs on after BRK") ||
      !require(a64_machine_reset(machine) == A64_OK &&
                   a64_machine_advance_cycles(machine, 200U) == A64_OK &&
                   traced_brk_return(machine),
               "BRK reaches its handler and RTI returns to BRK+2")) {
    goto done;
  }
  const a64_input_state fire = {.joystick_port2 = 16U};
  if (!require(a64_machine_schedule_input(
                   machine, a64_machine_guest_cycles(machine), &fire) == A64_OK,
               "fire is scheduled")) {
    goto done;
  }
  uint64_t fetch_cycle = 0U;
  for (unsigned cycle = 0U;
       cycle < A64_PAL_CYCLES_PER_FRAME && report.halted == 0U; ++cycle) {
    fetch_cycle = a64_machine_guest_cycles(machine);
    if (a64_machine_advance_cycles(machine, 1U) != A64_OK ||
        a64_machine_cpu_halt(machine, &report) != A64_OK) {
      goto done;
    }
  }
  halted = report;
  passed =
      require(halted.halted == 1U && halted.opcode == 0x02U &&
                  halted.address == 0x8012U &&
                  halted.guest_cycle == fetch_cycle,
              "halt reports opcode, address and fetch cycle") &&
      require(a64_machine_advance_cycles(machine, A64_PAL_CYCLES_PER_FRAME) ==
                      A64_OK &&
                  a64_machine_cpu_halt(machine, &report) == A64_OK &&
                  same_halt(&report, &halted),
              "a halted machine still advances and keeps its report") &&
      require(a64_machine_reset(machine) == A64_OK &&
                  a64_machine_cpu_halt(machine, &report) == A64_OK &&
                  same_halt(&report, &running),
              "reset clears the halt report");

done:
  a64_machine_destroy(&machine);
  return passed;
}

int main(int argc, char **argv) {
  if (argc == 1) {
    return test_boot() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--halt") == 0) {
    return test_halt() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--image") == 0) {
    return test_image() ? 0 : 1;
  }
  if (argc == 2 && strcmp(argv[1], "--decode") == 0) {
    return test_decode() ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--16k") == 0) {
    return test_16k(argv[2]) ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--ultimax") == 0) {
    return test_ultimax(argv[2]) ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--magic-desk") == 0) {
    return test_magic_desk(argv[2]) ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--ocean") == 0) {
    return test_ocean(argv[2]) ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--gs3") == 0) {
    return test_gs3(argv[2]) ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--dinamic") == 0) {
    return test_dinamic(argv[2]) ? 0 : 1;
  }
  if (argc == 3 && strcmp(argv[1], "--zaxxon") == 0) {
    return test_zaxxon(argv[2]) ? 0 : 1;
  }
  return argc == 2 && test_beacon(argv[1]) ? 0 : 1;
}
