/*
 * Checks the CPU core against the reference vectors: result, cycle count and
 * ordered bus accesses. The test defines the CPU bus itself over flat RAM, so
 * it compiles src/cpu6510.c and must not link admiral64::machine.
 */
#include "../src/machine_internal.h"
#include "fixtures/nmos_cpu_vectors.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPECTED_OPCODES 151U
#define MAX_CYCLES 8U

/*
 * Allowed cycle labels, one string per possible cycle count. These are stated
 * here by hand and never derived from the core's decode table.
 * F opcode fetch, o operand, R data read, W data write, d dummy read,
 * S stack, I IRQ vector.
 */
typedef struct opcode_labels {
  uint8_t opcode;
  const char *allowed[3];
} opcode_labels;

static const opcode_labels expected_labels[] = {
    /* BRK */
    {0x00, {"FdSSSII"}},
    /* immediate */
    {0x09, {"Fo"}},          {0x29, {"Fo"}},          {0x49, {"Fo"}},
    {0x69, {"Fo"}},          {0xA0, {"Fo"}},          {0xA2, {"Fo"}},
    {0xA9, {"Fo"}},          {0xC0, {"Fo"}},          {0xC9, {"Fo"}},
    {0xE0, {"Fo"}},          {0xE9, {"Fo"}},
    /* zero-page read */
    {0x05, {"FoR"}},         {0x24, {"FoR"}},         {0x25, {"FoR"}},
    {0x45, {"FoR"}},         {0x65, {"FoR"}},         {0xA4, {"FoR"}},
    {0xA5, {"FoR"}},         {0xA6, {"FoR"}},         {0xC4, {"FoR"}},
    {0xC5, {"FoR"}},         {0xE4, {"FoR"}},         {0xE5, {"FoR"}},
    /* zero-page store */
    {0x84, {"FoW"}},         {0x85, {"FoW"}},         {0x86, {"FoW"}},
    /* zero-page read-modify-write */
    {0x06, {"FoRWW"}},       {0x26, {"FoRWW"}},       {0x46, {"FoRWW"}},
    {0x66, {"FoRWW"}},       {0xC6, {"FoRWW"}},       {0xE6, {"FoRWW"}},
    /* zero-page,X */
    {0x75, {"FodR"}},        {0xB4, {"FodR"}},        {0xB5, {"FodR"}},
    {0xF5, {"FodR"}},        {0x94, {"FodW"}},        {0x95, {"FodW"}},
    {0x76, {"FodRWW"}},
    /* absolute read */
    {0x0D, {"FooR"}},        {0x2C, {"FooR"}},        {0x2D, {"FooR"}},
    {0x4D, {"FooR"}},        {0x6D, {"FooR"}},        {0xAC, {"FooR"}},
    {0xAD, {"FooR"}},        {0xAE, {"FooR"}},        {0xCC, {"FooR"}},
    {0xCD, {"FooR"}},        {0xEC, {"FooR"}},        {0xED, {"FooR"}},
    /* absolute store */
    {0x8C, {"FooW"}},        {0x8D, {"FooW"}},        {0x8E, {"FooW"}},
    /* absolute read-modify-write */
    {0x0E, {"FooRWW"}},      {0x2E, {"FooRWW"}},      {0x4E, {"FooRWW"}},
    {0x6E, {"FooRWW"}},      {0xCE, {"FooRWW"}},      {0xEE, {"FooRWW"}},
    /* JMP and JMP indirect */
    {0x4C, {"Foo"}},         {0x6C, {"FooRR"}},
    /* absolute indexed read */
    {0x19, {"FooR", "FoodR"}}, {0x71, {"FoRRR", "FoRRdR"}},
    {0x79, {"FooR", "FoodR"}}, {0x7D, {"FooR", "FoodR"}},
    {0xB9, {"FooR", "FoodR"}}, {0xBD, {"FooR", "FoodR"}},
    {0xD9, {"FooR", "FoodR"}}, {0xDD, {"FooR", "FoodR"}},
    {0xF9, {"FooR", "FoodR"}},
    /* absolute indexed store */
    {0x99, {"FoodW"}},       {0x9D, {"FoodW"}},
    /* (indirect),Y */
    {0xB1, {"FoRRR", "FoRRdR"}}, {0xD1, {"FoRRR", "FoRRdR"}},
    {0xF1, {"FoRRR", "FoRRdR"}}, {0x91, {"FoRRdW"}},
    /* implied and accumulator */
    {0x0A, {"Fd"}},          {0x18, {"Fd"}},          {0x2A, {"Fd"}},
    {0x38, {"Fd"}},          {0x4A, {"Fd"}},          {0x58, {"Fd"}},
    {0x6A, {"Fd"}},          {0x78, {"Fd"}},          {0x88, {"Fd"}},
    {0x8A, {"Fd"}},          {0x98, {"Fd"}},          {0x9A, {"Fd"}},
    {0xA8, {"Fd"}},          {0xAA, {"Fd"}},          {0xBA, {"Fd"}},
    {0xC8, {"Fd"}},          {0xCA, {"Fd"}},          {0xD8, {"Fd"}},
    {0xE8, {"Fd"}},          {0xEA, {"Fd"}},          {0xF8, {"Fd"}},
    /* branches */
    {0x10, {"Fo", "Fod", "Fodd"}}, {0x30, {"Fo", "Fod", "Fodd"}},
    {0x50, {"Fo", "Fod", "Fodd"}}, {0x70, {"Fo", "Fod", "Fodd"}},
    {0x90, {"Fo", "Fod", "Fodd"}}, {0xB0, {"Fo", "Fod", "Fodd"}},
    {0xD0, {"Fo", "Fod", "Fodd"}}, {0xF0, {"Fo", "Fod", "Fodd"}},
    /* stack and subroutines */
    {0x20, {"FodSSo"}},      {0x60, {"FddSSd"}},      {0x48, {"FdS"}},
    {0x08, {"FdS"}},         {0x68, {"FddS"}},        {0x28, {"FddS"}},
    {0x40, {"FddSSS"}},
    /* (indirect,X) */
    {0x01, {"FodRRR"}}, {0x21, {"FodRRR"}},
    {0x41, {"FodRRR"}}, {0x61, {"FodRRR"}},
    {0xA1, {"FodRRR"}}, {0xC1, {"FodRRR"}},
    {0xE1, {"FodRRR"}},
    {0x81, {"FodRRW"}},
    /* (indirect),Y logic */
    {0x11, {"FoRRR", "FoRRdR"}}, {0x31, {"FoRRR", "FoRRdR"}},
    {0x51, {"FoRRR", "FoRRdR"}},
    /* zero-page,X read and read-modify-write */
    {0x15, {"FodR"}}, {0x35, {"FodR"}},
    {0x55, {"FodR"}}, {0xD5, {"FodR"}},
    {0x16, {"FodRWW"}}, {0x36, {"FodRWW"}},
    {0x56, {"FodRWW"}}, {0xD6, {"FodRWW"}},
    {0xF6, {"FodRWW"}},
    /* zero-page,Y */
    {0x96, {"FodW"}},
    {0xB6, {"FodR"}},
    /* absolute indexed read, the rest */
    {0x1D, {"FooR", "FoodR"}}, {0x39, {"FooR", "FoodR"}},
    {0x3D, {"FooR", "FoodR"}}, {0x59, {"FooR", "FoodR"}},
    {0x5D, {"FooR", "FoodR"}}, {0xBC, {"FooR", "FoodR"}},
    {0xBE, {"FooR", "FoodR"}}, {0xFD, {"FooR", "FoodR"}},
    /* absolute,X read-modify-write */
    {0x1E, {"FoodRWW"}}, {0x3E, {"FoodRWW"}},
    {0x5E, {"FoodRWW"}}, {0x7E, {"FoodRWW"}},
    {0xDE, {"FoodRWW"}}, {0xFE, {"FoodRWW"}},
    /* CLV */
    {0xB8, {"Fd"}},
};

static uint8_t memory[65536];

typedef struct bus_access {
  uint16_t address;
  uint8_t value;
  uint8_t write;
} bus_access;

static bus_access access_log[MAX_CYCLES + 1U];
static char label_log[MAX_CYCLES + 2U];
static size_t access_count;

static char phase_label(uint8_t phase) {
  switch ((a64_cpu_phase)phase) {
  case A64_CPU_PHASE_OPCODE_FETCH:
    return 'F';
  case A64_CPU_PHASE_OPERAND:
    return 'o';
  case A64_CPU_PHASE_DATA_READ:
    return 'R';
  case A64_CPU_PHASE_DATA_WRITE:
    return 'W';
  case A64_CPU_PHASE_DUMMY_READ:
    return 'd';
  case A64_CPU_PHASE_STACK:
    return 'S';
  case A64_CPU_PHASE_IRQ_VECTOR:
    return 'I';
  case A64_CPU_PHASE_NONE:
  case A64_CPU_PHASE_RESET_VECTOR:
  case A64_CPU_PHASE_NMI_VECTOR:
    break;
  }
  return '?';
}

static void log_access(const a64_machine *machine, uint16_t address,
                       uint8_t value, uint8_t write) {
  if (access_count <= MAX_CYCLES) {
    access_log[access_count] = (bus_access){address, value, write};
    label_log[access_count] =
        phase_label(machine->current_trace.requested_phase);
    label_log[access_count + 1U] = '\0';
    ++access_count;
  }
}

uint8_t a64_bus_read_cpu(a64_machine *machine, uint16_t address) {
  log_access(machine, address, memory[address], 0U);
  return memory[address];
}

void a64_bus_write_cpu(a64_machine *machine, uint16_t address, uint8_t value) {
  memory[address] = value;
  log_access(machine, address, value, 1U);
}

/* Names the running mode in every vector failure. */
static const char *vector_failure = "CPU_VECTOR";
static unsigned stalled_writes;

static int mismatch(const a64_cpu_vector *vector, const char *field,
                    unsigned expected, unsigned actual) {
  printf("FAIL: %s opcode=$%02X case=%s field=%s expected=%u actual=%u\n",
         vector_failure, (unsigned)vector->opcode, vector->name, field,
         expected, actual);
  return 0;
}

static int labels_allowed(const a64_cpu_vector *vector) {
  const size_t count = sizeof(expected_labels) / sizeof(expected_labels[0]);
  const char *expected = "none";
  for (size_t entry = 0; entry < count; ++entry) {
    if (expected_labels[entry].opcode != vector->opcode) {
      continue;
    }
    for (size_t index = 0; index < 3U; ++index) {
      const char *allowed = expected_labels[entry].allowed[index];
      if (allowed != NULL && strlen(allowed) == vector->cycle_count) {
        expected = allowed;
      }
    }
  }
  if (strcmp(expected, label_log) == 0) {
    return 1;
  }
  printf("FAIL: %s opcode=$%02X case=%s field=phase expected=%s actual=%s\n",
         vector_failure, (unsigned)vector->opcode, vector->name, expected,
         label_log);
  return 0;
}

/*
 * One real CPU cycle behind VIC stalls. With BA and AEC low nothing may reach
 * the bus. With only BA low the cycle's access completes (read or write), then
 * the CPU stalls before the next cycle. Each probe is an isolated cycle, so the
 * previous probe's stall is released first with AEC keeping the bus idle.
 */
static int stalled_cycle(a64_machine *machine, const a64_cpu_vector *vector) {
  size_t before = access_count;

  a64_cpu6510_cycle(machine, 0U, 1U);
  if (access_count != before) {
    return mismatch(vector, "release_access", (unsigned)before,
                    (unsigned)access_count);
  }
  a64_cpu6510_cycle(machine, 1U, 1U);
  if (access_count != before) {
    return mismatch(vector, "aec_access", (unsigned)before,
                    (unsigned)access_count);
  }
  a64_cpu6510_cycle(machine, 1U, 0U);
  if (access_count != before + 1U) {
    return mismatch(vector, "ba_access", (unsigned)(before + 1U),
                    (unsigned)access_count);
  }
  if (access_log[before].write != 0U) {
    ++stalled_writes;
  }
  return 1;
}

static int run_vector(a64_machine *machine, const a64_cpu_vector *vector,
                      int stalls) {
  const a64_cpu_vector_registers *start = &vector->initial;
  const a64_cpu_vector_registers *end = &vector->final;
  unsigned cycles = 0U;

  memset(memory, 0, sizeof(memory));
  for (size_t index = 0; index < vector->initial_ram_count; ++index) {
    memory[vector->initial_ram[index].address] =
        vector->initial_ram[index].value;
  }
  access_count = 0U;
  label_log[0] = '\0';
  machine->cpu = (a64_cpu){.pc = start->pc,
                           .a = start->a,
                           .x = start->x,
                           .y = start->y,
                           .p = start->p,
                           .sp = start->sp,
                           .state = (uint8_t)A64_CPU_FETCH};

  do {
    if (stalls == 0) {
      a64_cpu6510_cycle(machine, 0U, 0U);
    } else if (!stalled_cycle(machine, vector)) {
      return 0;
    }
    ++cycles;
  } while (machine->cpu.state != (uint8_t)A64_CPU_FETCH &&
           machine->cpu.state != (uint8_t)A64_CPU_HALTED &&
           cycles < MAX_CYCLES);

#define CHECK(field, expected, actual)                                         \
  do {                                                                         \
    if ((unsigned)(expected) != (unsigned)(actual)) {                          \
      return mismatch(vector, field, (unsigned)(expected),                     \
                      (unsigned)(actual));                                     \
    }                                                                          \
  } while (0)

  CHECK("halted", 0U, machine->cpu.halted);
  CHECK("cycles", vector->cycle_count, cycles);
  CHECK("bus", vector->cycle_count, access_count);
  for (size_t index = 0; index < vector->cycle_count; ++index) {
    CHECK("bus", vector->cycles[index].address,
          access_log[index].address);
    CHECK("bus", vector->cycles[index].value, access_log[index].value);
    CHECK("bus", vector->cycles[index].write, access_log[index].write);
  }
  CHECK("pc", end->pc, machine->cpu.pc);
  CHECK("a", end->a, machine->cpu.a);
  CHECK("x", end->x, machine->cpu.x);
  CHECK("y", end->y, machine->cpu.y);
  CHECK("p", end->p, machine->cpu.p);
  CHECK("sp", end->sp, machine->cpu.sp);
  for (size_t index = 0; index < vector->final_ram_count; ++index) {
    CHECK("ram", vector->final_ram[index].value,
          memory[vector->final_ram[index].address]);
  }
#undef CHECK

  return labels_allowed(vector);
}

/*
 * BRK together with RTI, IRQ and NMI. The program is BRK, a padding byte and
 * NOPs at $2000. The IRQ/BRK handler at $3000 is NOP, RTI and the NMI handler
 * is at $4000.
 */
#define BRK_FLAGS UINT8_C(0x29) /* unused, decimal and carry; I clear */
#define BRK_HANDLER_FLAGS UINT8_C(0x2D) /* the same with I set */

static int brk_failed(const char *what) {
  printf("FAIL: CPU_BRK %s\n", what);
  return 0;
}

/* One whole instruction or interrupt entry. Returns the cycles taken. */
static unsigned run_to_fetch(a64_machine *machine) {
  unsigned cycles = 0U;
  do {
    a64_cpu6510_cycle(machine, 0U, 0U);
    ++cycles;
  } while (machine->cpu.state != (uint8_t)A64_CPU_FETCH &&
           machine->cpu.state != (uint8_t)A64_CPU_HALTED &&
           cycles < MAX_CYCLES);
  return cycles;
}

static void brk_setup(a64_machine *machine) {
  memset(memory, 0xEA, sizeof(memory));
  memory[0x2000] = 0x00U;
  memory[0x3001] = 0x40U;
  memory[0xFFFA] = 0x00U;
  memory[0xFFFB] = 0x40U;
  memory[0xFFFC] = 0x00U;
  memory[0xFFFD] = 0x20U;
  memory[0xFFFE] = 0x00U;
  memory[0xFFFF] = 0x30U;
  access_count = 0U;
  machine->irq_asserted = 0U;
  machine->nmi_pending = 0U;
  machine->cpu = (a64_cpu){.pc = 0x2000U,
                           .p = BRK_FLAGS,
                           .sp = 0xFFU,
                           .state = (uint8_t)A64_CPU_FETCH};
}

/* The last three pushes, read from where an entry from SP $FF leaves them. */
static int pushed(uint16_t return_address, uint8_t status) {
  return memory[0x01FF] == (uint8_t)(return_address >> 8U) &&
         memory[0x01FE] == (uint8_t)return_address && memory[0x01FD] == status;
}

static int check_brk_return(a64_machine *machine) {
  brk_setup(machine);
  if (run_to_fetch(machine) != 7U || machine->cpu.halted != 0U ||
      machine->cpu.pc != 0x3000U || machine->cpu.sp != 0xFCU) {
    return brk_failed("did not reach its handler in 7 cycles");
  }
  if (!pushed(0x2002U, BRK_FLAGS | 0x10U)) {
    return brk_failed("pushed the wrong return address or status");
  }
  if (machine->cpu.p != BRK_HANDLER_FLAGS) {
    return brk_failed("handler flags are not the old flags with I set");
  }
  (void)run_to_fetch(machine);
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x2002U || machine->cpu.p != BRK_FLAGS ||
      machine->cpu.sp != 0xFFU) {
    return brk_failed("RTI did not resume at BRK+2 with the old flags");
  }
  return 1;
}

static int check_irq_before_brk(a64_machine *machine) {
  brk_setup(machine);
  machine->irq_asserted = 1U;
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x3000U || !pushed(0x2000U, BRK_FLAGS)) {
    return brk_failed("IRQ at a BRK boundary was not taken first with B clear");
  }
  machine->irq_asserted = 0U;
  (void)run_to_fetch(machine);
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x2000U) {
    return brk_failed("RTI from the IRQ did not return to the BRK");
  }
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x3000U || !pushed(0x2002U, BRK_FLAGS | 0x10U)) {
    return brk_failed("did not run after the IRQ returned");
  }
  return 1;
}

static int check_irq_masked_in_handler(a64_machine *machine) {
  brk_setup(machine);
  (void)run_to_fetch(machine);
  machine->irq_asserted = 1U;
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x3001U || machine->cpu.sp != 0xFCU) {
    return brk_failed("IRQ was taken inside the BRK handler");
  }
  return 1;
}

static int check_nmi_after_brk(a64_machine *machine) {
  brk_setup(machine);
  (void)run_to_fetch(machine);
  machine->cpu.sp = 0xFFU;
  machine->nmi_pending = 1U;
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x4000U || !pushed(0x3000U, BRK_HANDLER_FLAGS)) {
    return brk_failed("NMI after a BRK did not push B clear");
  }
  return 1;
}

static int check_nmi_after_reset(a64_machine *machine) {
  brk_setup(machine);
  a64_cpu6510_reset(machine);
  a64_cpu6510_cycle(machine, 0U, 0U);
  a64_cpu6510_cycle(machine, 0U, 0U);
  machine->cpu.sp = 0xFFU;
  machine->nmi_pending = 1U;
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x4000U || !pushed(0x2000U, 0x24U)) {
    return brk_failed("NMI after reset did not push B clear");
  }
  return 1;
}

/*
 * Pins what this core does with an NMI raised during BRK: the BRK completes
 * and the NMI is served at the next fetch. NMOS hijack of the running sequence
 * is not modelled, so this is not a claim about hardware.
 */
static int check_nmi_during_brk(a64_machine *machine) {
  brk_setup(machine);
  a64_cpu6510_cycle(machine, 0U, 0U);
  a64_cpu6510_cycle(machine, 0U, 0U);
  machine->nmi_pending = 1U;
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x3000U || !pushed(0x2002U, BRK_FLAGS | 0x10U)) {
    return brk_failed("NMI during the sequence changed BRK (hijack is not "
                      "modelled)");
  }
  machine->cpu.sp = 0xFFU;
  (void)run_to_fetch(machine);
  if (machine->cpu.pc != 0x4000U || !pushed(0x3000U, BRK_HANDLER_FLAGS)) {
    return brk_failed("NMI during the sequence was not served at the next "
                      "fetch");
  }
  return 1;
}

static int run_brk(a64_machine *machine) {
  int passed = check_brk_return(machine);
  passed &= check_irq_before_brk(machine);
  passed &= check_irq_masked_in_handler(machine);
  passed &= check_nmi_after_brk(machine);
  passed &= check_nmi_after_reset(machine);
  passed &= check_nmi_during_brk(machine);
  if (passed != 0) {
    puts("cpu_brk: passed");
  }
  return passed != 0 ? 0 : 1;
}

/*
 * The opcodes that must halt, stated by hand and never derived from the core's
 * decode table.
 */
static const uint8_t undocumented_opcodes[] = {
    0x02, 0x12, 0x22, 0x32, 0x42, 0x52, 0x62, 0x72,
    0x92, 0xB2, 0xD2, 0xF2, 0x82, 0xC2, 0xE2,
    0x03, 0x07, 0x0B, 0x0F, 0x13, 0x17, 0x1B, 0x1F,
    0x23, 0x27, 0x2B, 0x2F, 0x33, 0x37, 0x3B, 0x3F,
    0x43, 0x47, 0x4B, 0x4F, 0x53, 0x57, 0x5B, 0x5F,
    0x63, 0x67, 0x6B, 0x6F, 0x73, 0x77, 0x7B, 0x7F,
    0x83, 0x87, 0x8B, 0x8F, 0x93, 0x97, 0x9B, 0x9F,
    0xA3, 0xA7, 0xAB, 0xAF, 0xB3, 0xB7, 0xBB, 0xBF,
    0xC3, 0xC7, 0xCB, 0xCF, 0xD3, 0xD7, 0xDB, 0xDF,
    0xE3, 0xE7, 0xEB, 0xEF, 0xF3, 0xF7, 0xFB, 0xFF,
    0x80,
    0x04, 0x14, 0x34, 0x44, 0x54, 0x64, 0x74, 0xD4,
    0xF4,
    0x89,
    0x1A, 0x3A, 0x5A, 0x7A, 0xDA, 0xFA,
    0x0C, 0x1C, 0x3C, 0x5C, 0x7C, 0x9C, 0xDC, 0xFC,
    0x9E,
};

#define UNDOCUMENTED_COUNT                                                     \
  (sizeof(undocumented_opcodes) / sizeof(undocumented_opcodes[0]))

_Static_assert(UNDOCUMENTED_COUNT == 105U, "105 opcodes are undocumented");

/* One fetch read, then a halted CPU that never touches the bus again. */
static int halts(a64_machine *machine, uint8_t opcode) {
  memset(memory, 0, sizeof(memory));
  memory[0x2000] = opcode;
  access_count = 0U;
  machine->cpu = (a64_cpu){.pc = 0x2000U,
                           .p = 0x24U,
                           .sp = 0xFFU,
                           .state = (uint8_t)A64_CPU_FETCH};
  a64_cpu6510_cycle(machine, 0U, 0U);
  if (access_count != 1U || access_log[0].write != 0U ||
      access_log[0].address != 0x2000U ||
      machine->cpu.state != (uint8_t)A64_CPU_HALTED ||
      machine->cpu.halted == 0U) {
    return 0;
  }
  for (unsigned cycle = 0U; cycle < 8U; ++cycle) {
    a64_cpu6510_cycle(machine, 0U, 0U);
  }
  return access_count == 1U && machine->cpu.halted != 0U;
}

static int run_undocumented(a64_machine *machine) {
  const size_t vectors = sizeof(a64_cpu_vectors) / sizeof(a64_cpu_vectors[0]);
  uint8_t documented[256] = {0};
  uint8_t listed[256] = {0};
  unsigned failures = 0U;

  for (size_t index = 0; index < vectors; ++index) {
    documented[a64_cpu_vectors[index].opcode] = 1U;
  }
  for (size_t index = 0; index < UNDOCUMENTED_COUNT; ++index) {
    const uint8_t opcode = undocumented_opcodes[index];
    ++listed[opcode];
    if (!halts(machine, opcode)) {
      printf("FAIL: CPU_UNDOCUMENTED opcode=$%02X did not halt after one "
             "read\n",
             (unsigned)opcode);
      ++failures;
    }
  }
  for (unsigned opcode = 0U; opcode < 256U; ++opcode) {
    if (documented[opcode] + listed[opcode] != 1) {
      printf("FAIL: CPU_UNDOCUMENTED opcode=$%02X is not exactly one of "
             "documented and undocumented\n",
             opcode);
      ++failures;
    }
  }
  printf("cpu_undocumented: opcodes=%zu failed=%u\n", UNDOCUMENTED_COUNT,
         failures);
  return failures == 0U ? 0 : 1;
}

static int run_vectors(a64_machine *machine, int stalls) {
  const size_t count = sizeof(a64_cpu_vectors) / sizeof(a64_cpu_vectors[0]);
  uint8_t seen[256] = {0};
  uint8_t failed[256] = {0};
  unsigned opcodes = 0U;
  unsigned failures = 0U;
  /* Vectors are in opcode order, so failures print in opcode order. */
  for (size_t index = 0; index < count; ++index) {
    const a64_cpu_vector *vector = &a64_cpu_vectors[index];
    if (seen[vector->opcode] == 0U) {
      seen[vector->opcode] = 1U;
      ++opcodes;
    }
    if (failed[vector->opcode] == 0U && !run_vector(machine, vector, stalls)) {
      failed[vector->opcode] = 1U;
      ++failures;
    }
  }
  if (stalls == 0) {
    printf("cpu_vectors: opcodes=%u vectors=%zu failed=%u\n", opcodes, count,
           failures);
  } else {
    printf("cpu_stalls: opcodes=%u vectors=%zu stalled_writes=%u failed=%u\n",
           opcodes, count, stalled_writes, failures);
  }
  if (opcodes != EXPECTED_OPCODES) {
    printf("FAIL: %s coverage expected=%u actual=%u\n", vector_failure,
           EXPECTED_OPCODES, opcodes);
    return 1;
  }
  return failures == 0U ? 0 : 1;
}

int main(int argc, char **argv) {
  const char *mode = argc == 2 ? argv[1] : "";
  a64_machine *machine = NULL;
  int result = 2;

  if (argc > 2) {
    fputs("usage: cpu_vectors_test [--brk|--stalls|--undocumented]\n", stderr);
    return 2;
  }
  machine = calloc(1U, sizeof(*machine));
  if (machine == NULL) {
    fputs("cpu_vectors: out of memory\n", stderr);
    return 1;
  }
  if (argc == 1) {
    result = run_vectors(machine, 0);
  } else if (strcmp(mode, "--brk") == 0) {
    result = run_brk(machine);
  } else if (strcmp(mode, "--stalls") == 0) {
    vector_failure = "CPU_STALL";
    result = run_vectors(machine, 1);
  } else if (strcmp(mode, "--undocumented") == 0) {
    result = run_undocumented(machine);
  } else {
    fputs("usage: cpu_vectors_test [--brk|--stalls|--undocumented]\n", stderr);
  }
  free(machine);
  return result;
}
