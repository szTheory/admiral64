#ifndef ADMIRAL64_NMOS_BRANCH_VECTORS_H
#define ADMIRAL64_NMOS_BRANCH_VECTORS_H

#include <stdint.h>

typedef struct a64_nmos_branch_bus_read {
  uint16_t address;
  uint8_t value;
  uint8_t phase;
} a64_nmos_branch_bus_read;

typedef struct a64_nmos_branch_vector {
  const char *name;
  uint16_t pc;
  uint16_t final_pc;
  uint8_t a;
  uint8_t x;
  uint8_t y;
  uint8_t p;
  uint8_t sp;
  uint8_t branch_offset;
  uint8_t target_opcode;
  uint8_t branch_read_count;
  a64_nmos_branch_bus_read branch_reads[4];
} a64_nmos_branch_vector;

/*
 * Minimized D0/BNE observations from SingleStepTests/65x02, pinned at
 * 2f6980a2d95757486c7bee24355c360e40e2a224. Byte addresses and values below
 * are copied from the selected vector's pre-execution RAM and cycle trace;
 * the expected bus phases identify the CPU's interpretation of each access.
 */
static const a64_nmos_branch_vector a64_nmos_branch_vectors[] = {
    {
        "taken-positive-page-cross",
        UINT16_C(0x40DC), UINT16_C(0x4109),
        UINT8_C(0x21), UINT8_C(0xCC), UINT8_C(0xD7), UINT8_C(0xEC),
        UINT8_C(0x8B), UINT8_C(0x2B), UINT8_C(0x62), 4U,
        {{UINT16_C(0x40DC), UINT8_C(0xD0), A64_CPU_PHASE_OPCODE_FETCH},
         {UINT16_C(0x40DD), UINT8_C(0x2B), A64_CPU_PHASE_OPERAND},
         {UINT16_C(0x40DE), UINT8_C(0x3A), A64_CPU_PHASE_DUMMY_READ},
         {UINT16_C(0x4009), UINT8_C(0xC1), A64_CPU_PHASE_DUMMY_READ}},
    },
    {
        "taken-negative-page-cross",
        UINT16_C(0x5C34), UINT16_C(0x5BEB),
        UINT8_C(0xE5), UINT8_C(0x78), UINT8_C(0x8D), UINT8_C(0xE5),
        UINT8_C(0x6D), UINT8_C(0xB5), UINT8_C(0x45), 4U,
        {{UINT16_C(0x5C34), UINT8_C(0xD0), A64_CPU_PHASE_OPCODE_FETCH},
         {UINT16_C(0x5C35), UINT8_C(0xB5), A64_CPU_PHASE_OPERAND},
         {UINT16_C(0x5C36), UINT8_C(0xDE), A64_CPU_PHASE_DUMMY_READ},
         {UINT16_C(0x5CEB), UINT8_C(0x0A), A64_CPU_PHASE_DUMMY_READ}},
    },
    {
        "taken-same-page",
        UINT16_C(0x5EA2), UINT16_C(0x5EBB),
        UINT8_C(0x16), UINT8_C(0x6A), UINT8_C(0x6C), UINT8_C(0xE9),
        UINT8_C(0xC9), UINT8_C(0x17), UINT8_C(0x3E), 3U,
        {{UINT16_C(0x5EA2), UINT8_C(0xD0), A64_CPU_PHASE_OPCODE_FETCH},
         {UINT16_C(0x5EA3), UINT8_C(0x17), A64_CPU_PHASE_OPERAND},
         {UINT16_C(0x5EA4), UINT8_C(0x0D), A64_CPU_PHASE_DUMMY_READ}},
    },
    {
        "untaken",
        UINT16_C(0x5394), UINT16_C(0x5396),
        UINT8_C(0x1A), UINT8_C(0x58), UINT8_C(0x6E), UINT8_C(0xE2),
        UINT8_C(0xD4), UINT8_C(0x16), UINT8_C(0xB3), 2U,
        {{UINT16_C(0x5394), UINT8_C(0xD0), A64_CPU_PHASE_OPCODE_FETCH},
         {UINT16_C(0x5395), UINT8_C(0x16), A64_CPU_PHASE_OPERAND}},
    },
};

#endif
