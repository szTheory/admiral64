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

#define EXPECTED_OPCODES 150U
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

static int mismatch(const a64_cpu_vector *vector, const char *field,
                    unsigned expected, unsigned actual) {
  printf("FAIL: CPU_VECTOR opcode=$%02X case=%s field=%s expected=%u "
         "actual=%u\n",
         (unsigned)vector->opcode, vector->name, field, expected, actual);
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
  printf("FAIL: CPU_VECTOR opcode=$%02X case=%s field=phase expected=%s "
         "actual=%s\n",
         (unsigned)vector->opcode, vector->name, expected, label_log);
  return 0;
}

static int run_vector(a64_machine *machine, const a64_cpu_vector *vector) {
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
    a64_cpu6510_cycle(machine, 0U, 0U);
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

int main(void) {
  const size_t count = sizeof(a64_cpu_vectors) / sizeof(a64_cpu_vectors[0]);
  uint8_t seen[256] = {0};
  uint8_t failed[256] = {0};
  unsigned opcodes = 0U;
  unsigned failures = 0U;
  a64_machine *machine = calloc(1U, sizeof(*machine));

  if (machine == NULL) {
    fputs("cpu_vectors: out of memory\n", stderr);
    return 1;
  }
  /* Vectors are in opcode order, so failures print in opcode order. */
  for (size_t index = 0; index < count; ++index) {
    const a64_cpu_vector *vector = &a64_cpu_vectors[index];
    if (seen[vector->opcode] == 0U) {
      seen[vector->opcode] = 1U;
      ++opcodes;
    }
    if (failed[vector->opcode] == 0U && !run_vector(machine, vector)) {
      failed[vector->opcode] = 1U;
      ++failures;
    }
  }
  free(machine);

  printf("cpu_vectors: opcodes=%u vectors=%zu failed=%u\n", opcodes, count,
         failures);
  if (opcodes != EXPECTED_OPCODES) {
    printf("FAIL: CPU_VECTOR coverage expected=%u actual=%u\n",
           EXPECTED_OPCODES, opcodes);
    return 1;
  }
  return failures == 0U ? 0 : 1;
}
