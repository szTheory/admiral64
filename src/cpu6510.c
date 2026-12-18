#include "machine_internal.h"

#include <stdint.h>

#define FLAG_CARRY UINT8_C(0x01)
#define FLAG_ZERO UINT8_C(0x02)
#define FLAG_INTERRUPT UINT8_C(0x04)
#define FLAG_DECIMAL UINT8_C(0x08)
#define FLAG_BREAK UINT8_C(0x10)
#define FLAG_UNUSED UINT8_C(0x20)
#define FLAG_OVERFLOW UINT8_C(0x40)
#define FLAG_NEGATIVE UINT8_C(0x80)

typedef enum a64_mode {
  MODE_NONE = 0,
  MODE_IMPLIED,
  MODE_ACCUMULATOR,
  MODE_IMMEDIATE,
  MODE_ZERO_PAGE,
  MODE_ZERO_PAGE_X,
  MODE_ZERO_PAGE_Y,
  MODE_ABSOLUTE,
  MODE_ABSOLUTE_X,
  MODE_ABSOLUTE_Y,
  MODE_INDIRECT,
  MODE_INDIRECT_X,
  MODE_INDIRECT_Y,
  MODE_RELATIVE,
  MODE_JSR,
  MODE_RTS,
  MODE_PUSH,
  MODE_PULL,
  MODE_BRK
} a64_mode;

typedef enum a64_access {
  ACCESS_NONE = 0,
  ACCESS_READ,
  ACCESS_WRITE,
  ACCESS_RMW
} a64_access;

typedef enum a64_operation {
  OP_NONE = 0,
  OP_ADC,
  OP_AND,
  OP_ASL,
  OP_BCC,
  OP_BCS,
  OP_BEQ,
  OP_BIT,
  OP_BMI,
  OP_BNE,
  OP_BPL,
  OP_BRK,
  OP_BVC,
  OP_BVS,
  OP_CLC,
  OP_CLD,
  OP_CLI,
  OP_CLV,
  OP_CMP,
  OP_CPX,
  OP_CPY,
  OP_DEC,
  OP_DEX,
  OP_DEY,
  OP_EOR,
  OP_INC,
  OP_INX,
  OP_INY,
  OP_JMP,
  OP_JSR,
  OP_LDA,
  OP_LDX,
  OP_LDY,
  OP_LSR,
  OP_NOP,
  OP_ORA,
  OP_PHA,
  OP_PHP,
  OP_PLA,
  OP_PLP,
  OP_ROL,
  OP_ROR,
  OP_RTI,
  OP_RTS,
  OP_SBC,
  OP_SEC,
  OP_SED,
  OP_SEI,
  OP_STA,
  OP_STX,
  OP_STY,
  OP_TAX,
  OP_TAY,
  OP_TSX,
  OP_TXA,
  OP_TXS,
  OP_TYA
} a64_operation;

/* MODE_NONE is zero, so every index without an entry is undocumented. */
typedef struct a64_decode {
  uint8_t mode;
  uint8_t access;
  uint8_t op;
} a64_decode;

static const a64_decode decode_table[256] = {
    [0x00] = {MODE_BRK, ACCESS_NONE, OP_BRK},
    [0x01] = {MODE_INDIRECT_X, ACCESS_READ, OP_ORA},
    [0x05] = {MODE_ZERO_PAGE, ACCESS_READ, OP_ORA},
    [0x06] = {MODE_ZERO_PAGE, ACCESS_RMW, OP_ASL},
    [0x08] = {MODE_PUSH, ACCESS_NONE, OP_PHP},
    [0x09] = {MODE_IMMEDIATE, ACCESS_READ, OP_ORA},
    [0x0A] = {MODE_ACCUMULATOR, ACCESS_NONE, OP_ASL},
    [0x0D] = {MODE_ABSOLUTE, ACCESS_READ, OP_ORA},
    [0x0E] = {MODE_ABSOLUTE, ACCESS_RMW, OP_ASL},
    [0x10] = {MODE_RELATIVE, ACCESS_NONE, OP_BPL},
    [0x11] = {MODE_INDIRECT_Y, ACCESS_READ, OP_ORA},
    [0x15] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_ORA},
    [0x16] = {MODE_ZERO_PAGE_X, ACCESS_RMW, OP_ASL},
    [0x18] = {MODE_IMPLIED, ACCESS_NONE, OP_CLC},
    [0x19] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_ORA},
    [0x1D] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_ORA},
    [0x1E] = {MODE_ABSOLUTE_X, ACCESS_RMW, OP_ASL},
    [0x20] = {MODE_JSR, ACCESS_NONE, OP_JSR},
    [0x21] = {MODE_INDIRECT_X, ACCESS_READ, OP_AND},
    [0x24] = {MODE_ZERO_PAGE, ACCESS_READ, OP_BIT},
    [0x25] = {MODE_ZERO_PAGE, ACCESS_READ, OP_AND},
    [0x26] = {MODE_ZERO_PAGE, ACCESS_RMW, OP_ROL},
    [0x28] = {MODE_PULL, ACCESS_NONE, OP_PLP},
    [0x29] = {MODE_IMMEDIATE, ACCESS_READ, OP_AND},
    [0x2A] = {MODE_ACCUMULATOR, ACCESS_NONE, OP_ROL},
    [0x2C] = {MODE_ABSOLUTE, ACCESS_READ, OP_BIT},
    [0x2D] = {MODE_ABSOLUTE, ACCESS_READ, OP_AND},
    [0x2E] = {MODE_ABSOLUTE, ACCESS_RMW, OP_ROL},
    [0x30] = {MODE_RELATIVE, ACCESS_NONE, OP_BMI},
    [0x31] = {MODE_INDIRECT_Y, ACCESS_READ, OP_AND},
    [0x35] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_AND},
    [0x36] = {MODE_ZERO_PAGE_X, ACCESS_RMW, OP_ROL},
    [0x38] = {MODE_IMPLIED, ACCESS_NONE, OP_SEC},
    [0x39] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_AND},
    [0x3D] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_AND},
    [0x3E] = {MODE_ABSOLUTE_X, ACCESS_RMW, OP_ROL},
    [0x40] = {MODE_IMPLIED, ACCESS_NONE, OP_RTI},
    [0x41] = {MODE_INDIRECT_X, ACCESS_READ, OP_EOR},
    [0x45] = {MODE_ZERO_PAGE, ACCESS_READ, OP_EOR},
    [0x46] = {MODE_ZERO_PAGE, ACCESS_RMW, OP_LSR},
    [0x48] = {MODE_PUSH, ACCESS_NONE, OP_PHA},
    [0x49] = {MODE_IMMEDIATE, ACCESS_READ, OP_EOR},
    [0x4A] = {MODE_ACCUMULATOR, ACCESS_NONE, OP_LSR},
    [0x4C] = {MODE_ABSOLUTE, ACCESS_NONE, OP_JMP},
    [0x4D] = {MODE_ABSOLUTE, ACCESS_READ, OP_EOR},
    [0x4E] = {MODE_ABSOLUTE, ACCESS_RMW, OP_LSR},
    [0x50] = {MODE_RELATIVE, ACCESS_NONE, OP_BVC},
    [0x51] = {MODE_INDIRECT_Y, ACCESS_READ, OP_EOR},
    [0x55] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_EOR},
    [0x56] = {MODE_ZERO_PAGE_X, ACCESS_RMW, OP_LSR},
    [0x58] = {MODE_IMPLIED, ACCESS_NONE, OP_CLI},
    [0x59] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_EOR},
    [0x5D] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_EOR},
    [0x5E] = {MODE_ABSOLUTE_X, ACCESS_RMW, OP_LSR},
    [0x60] = {MODE_RTS, ACCESS_NONE, OP_RTS},
    [0x61] = {MODE_INDIRECT_X, ACCESS_READ, OP_ADC},
    [0x65] = {MODE_ZERO_PAGE, ACCESS_READ, OP_ADC},
    [0x66] = {MODE_ZERO_PAGE, ACCESS_RMW, OP_ROR},
    [0x68] = {MODE_PULL, ACCESS_NONE, OP_PLA},
    [0x69] = {MODE_IMMEDIATE, ACCESS_READ, OP_ADC},
    [0x6A] = {MODE_ACCUMULATOR, ACCESS_NONE, OP_ROR},
    [0x6C] = {MODE_INDIRECT, ACCESS_NONE, OP_JMP},
    [0x6D] = {MODE_ABSOLUTE, ACCESS_READ, OP_ADC},
    [0x6E] = {MODE_ABSOLUTE, ACCESS_RMW, OP_ROR},
    [0x70] = {MODE_RELATIVE, ACCESS_NONE, OP_BVS},
    [0x71] = {MODE_INDIRECT_Y, ACCESS_READ, OP_ADC},
    [0x75] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_ADC},
    [0x76] = {MODE_ZERO_PAGE_X, ACCESS_RMW, OP_ROR},
    [0x78] = {MODE_IMPLIED, ACCESS_NONE, OP_SEI},
    [0x79] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_ADC},
    [0x7D] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_ADC},
    [0x7E] = {MODE_ABSOLUTE_X, ACCESS_RMW, OP_ROR},
    [0x81] = {MODE_INDIRECT_X, ACCESS_WRITE, OP_STA},
    [0x84] = {MODE_ZERO_PAGE, ACCESS_WRITE, OP_STY},
    [0x85] = {MODE_ZERO_PAGE, ACCESS_WRITE, OP_STA},
    [0x86] = {MODE_ZERO_PAGE, ACCESS_WRITE, OP_STX},
    [0x88] = {MODE_IMPLIED, ACCESS_NONE, OP_DEY},
    [0x8A] = {MODE_IMPLIED, ACCESS_NONE, OP_TXA},
    [0x8C] = {MODE_ABSOLUTE, ACCESS_WRITE, OP_STY},
    [0x8D] = {MODE_ABSOLUTE, ACCESS_WRITE, OP_STA},
    [0x8E] = {MODE_ABSOLUTE, ACCESS_WRITE, OP_STX},
    [0x90] = {MODE_RELATIVE, ACCESS_NONE, OP_BCC},
    [0x91] = {MODE_INDIRECT_Y, ACCESS_WRITE, OP_STA},
    [0x94] = {MODE_ZERO_PAGE_X, ACCESS_WRITE, OP_STY},
    [0x95] = {MODE_ZERO_PAGE_X, ACCESS_WRITE, OP_STA},
    [0x96] = {MODE_ZERO_PAGE_Y, ACCESS_WRITE, OP_STX},
    [0x98] = {MODE_IMPLIED, ACCESS_NONE, OP_TYA},
    [0x99] = {MODE_ABSOLUTE_Y, ACCESS_WRITE, OP_STA},
    [0x9A] = {MODE_IMPLIED, ACCESS_NONE, OP_TXS},
    [0x9D] = {MODE_ABSOLUTE_X, ACCESS_WRITE, OP_STA},
    [0xA0] = {MODE_IMMEDIATE, ACCESS_READ, OP_LDY},
    [0xA1] = {MODE_INDIRECT_X, ACCESS_READ, OP_LDA},
    [0xA2] = {MODE_IMMEDIATE, ACCESS_READ, OP_LDX},
    [0xA4] = {MODE_ZERO_PAGE, ACCESS_READ, OP_LDY},
    [0xA5] = {MODE_ZERO_PAGE, ACCESS_READ, OP_LDA},
    [0xA6] = {MODE_ZERO_PAGE, ACCESS_READ, OP_LDX},
    [0xA8] = {MODE_IMPLIED, ACCESS_NONE, OP_TAY},
    [0xA9] = {MODE_IMMEDIATE, ACCESS_READ, OP_LDA},
    [0xAA] = {MODE_IMPLIED, ACCESS_NONE, OP_TAX},
    [0xAC] = {MODE_ABSOLUTE, ACCESS_READ, OP_LDY},
    [0xAD] = {MODE_ABSOLUTE, ACCESS_READ, OP_LDA},
    [0xAE] = {MODE_ABSOLUTE, ACCESS_READ, OP_LDX},
    [0xB0] = {MODE_RELATIVE, ACCESS_NONE, OP_BCS},
    [0xB1] = {MODE_INDIRECT_Y, ACCESS_READ, OP_LDA},
    [0xB4] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_LDY},
    [0xB5] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_LDA},
    [0xB6] = {MODE_ZERO_PAGE_Y, ACCESS_READ, OP_LDX},
    [0xB8] = {MODE_IMPLIED, ACCESS_NONE, OP_CLV},
    [0xB9] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_LDA},
    [0xBA] = {MODE_IMPLIED, ACCESS_NONE, OP_TSX},
    [0xBC] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_LDY},
    [0xBD] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_LDA},
    [0xBE] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_LDX},
    [0xC0] = {MODE_IMMEDIATE, ACCESS_READ, OP_CPY},
    [0xC1] = {MODE_INDIRECT_X, ACCESS_READ, OP_CMP},
    [0xC4] = {MODE_ZERO_PAGE, ACCESS_READ, OP_CPY},
    [0xC5] = {MODE_ZERO_PAGE, ACCESS_READ, OP_CMP},
    [0xC6] = {MODE_ZERO_PAGE, ACCESS_RMW, OP_DEC},
    [0xC8] = {MODE_IMPLIED, ACCESS_NONE, OP_INY},
    [0xC9] = {MODE_IMMEDIATE, ACCESS_READ, OP_CMP},
    [0xCA] = {MODE_IMPLIED, ACCESS_NONE, OP_DEX},
    [0xCC] = {MODE_ABSOLUTE, ACCESS_READ, OP_CPY},
    [0xCD] = {MODE_ABSOLUTE, ACCESS_READ, OP_CMP},
    [0xCE] = {MODE_ABSOLUTE, ACCESS_RMW, OP_DEC},
    [0xD0] = {MODE_RELATIVE, ACCESS_NONE, OP_BNE},
    [0xD1] = {MODE_INDIRECT_Y, ACCESS_READ, OP_CMP},
    [0xD5] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_CMP},
    [0xD6] = {MODE_ZERO_PAGE_X, ACCESS_RMW, OP_DEC},
    [0xD8] = {MODE_IMPLIED, ACCESS_NONE, OP_CLD},
    [0xD9] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_CMP},
    [0xDD] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_CMP},
    [0xDE] = {MODE_ABSOLUTE_X, ACCESS_RMW, OP_DEC},
    [0xE0] = {MODE_IMMEDIATE, ACCESS_READ, OP_CPX},
    [0xE1] = {MODE_INDIRECT_X, ACCESS_READ, OP_SBC},
    [0xE4] = {MODE_ZERO_PAGE, ACCESS_READ, OP_CPX},
    [0xE5] = {MODE_ZERO_PAGE, ACCESS_READ, OP_SBC},
    [0xE6] = {MODE_ZERO_PAGE, ACCESS_RMW, OP_INC},
    [0xE8] = {MODE_IMPLIED, ACCESS_NONE, OP_INX},
    [0xE9] = {MODE_IMMEDIATE, ACCESS_READ, OP_SBC},
    [0xEA] = {MODE_IMPLIED, ACCESS_NONE, OP_NOP},
    [0xEC] = {MODE_ABSOLUTE, ACCESS_READ, OP_CPX},
    [0xED] = {MODE_ABSOLUTE, ACCESS_READ, OP_SBC},
    [0xEE] = {MODE_ABSOLUTE, ACCESS_RMW, OP_INC},
    [0xF0] = {MODE_RELATIVE, ACCESS_NONE, OP_BEQ},
    [0xF1] = {MODE_INDIRECT_Y, ACCESS_READ, OP_SBC},
    [0xF5] = {MODE_ZERO_PAGE_X, ACCESS_READ, OP_SBC},
    [0xF6] = {MODE_ZERO_PAGE_X, ACCESS_RMW, OP_INC},
    [0xF8] = {MODE_IMPLIED, ACCESS_NONE, OP_SED},
    [0xF9] = {MODE_ABSOLUTE_Y, ACCESS_READ, OP_SBC},
    [0xFD] = {MODE_ABSOLUTE_X, ACCESS_READ, OP_SBC},
    [0xFE] = {MODE_ABSOLUTE_X, ACCESS_RMW, OP_INC},
};

static int cpu_read(a64_machine *machine, uint16_t address,
                    a64_cpu_phase phase, uint8_t ba_low, uint8_t aec_low,
                    uint8_t *value) {
  a64_cpu *cpu = &machine->cpu;
  /* BA low no longer refuses the read: the cycle helper lets one access
   * finish, then stalls. AEC low still blocks the cycle entirely. */
  (void)ba_low;
  machine->current_trace.requested_phase = (uint8_t)phase;
  if (aec_low != 0U) {
    return 0;
  }
  machine->current_trace.address = address;
  *value = a64_bus_read_cpu(machine, address);
  machine->current_trace.value = *value;
  machine->current_trace.owner = (uint8_t)A64_BUS_OWNER_CPU;
  cpu->phase = (uint8_t)phase;
  return 1;
}

static int cpu_write(a64_machine *machine, uint16_t address, uint8_t value,
                     a64_cpu_phase phase, uint8_t aec_low) {
  a64_cpu *cpu = &machine->cpu;
  machine->current_trace.requested_phase = (uint8_t)phase;
  if (aec_low != 0U) {
    return 0;
  }
  machine->current_trace.address = address;
  machine->current_trace.value = value;
  a64_bus_write_cpu(machine, address, value);
  machine->current_trace.owner = (uint8_t)A64_BUS_OWNER_CPU;
  cpu->phase = (uint8_t)phase;
  return 1;
}

static void set_nz(a64_cpu *cpu, uint8_t value) {
  cpu->p = (uint8_t)(cpu->p & (uint8_t)~(FLAG_NEGATIVE | FLAG_ZERO));
  if (value == 0U) {
    cpu->p = (uint8_t)(cpu->p | FLAG_ZERO);
  }
  cpu->p = (uint8_t)(cpu->p | (value & FLAG_NEGATIVE));
}

static void compare_register(a64_cpu *cpu, uint8_t register_value,
                             uint8_t value) {
  const uint8_t result = (uint8_t)(register_value - value);
  cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_CARRY);
  if (register_value >= value) {
    cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
  }
  set_nz(cpu, result);
}

static void add_accumulator(a64_cpu *cpu, uint8_t value) {
  const unsigned carry = (cpu->p & FLAG_CARRY) != 0U ? 1U : 0U;
  const unsigned sum = (unsigned)cpu->a + value + carry;
  unsigned adjusted = sum;
  unsigned flag_sum = sum;
  if ((cpu->p & FLAG_DECIMAL) != 0U) {
    unsigned low = (cpu->a & 15U) + (value & 15U) + carry;
    if (low >= 10U) {
      low = ((low + 6U) & 15U) + 16U;
    }
    /* NMOS samples N and V after the low digit's carry, before high adjust. */
    flag_sum = (cpu->a & 240U) + (value & 240U) + low;
    adjusted = flag_sum >= 160U ? flag_sum + 96U : flag_sum;
  }
  const uint8_t overflow =
      (uint8_t)((~(cpu->a ^ value) & (cpu->a ^ flag_sum) & 0x80U) != 0U);
  cpu->p = (uint8_t)(cpu->p & (uint8_t)~(FLAG_CARRY | FLAG_OVERFLOW));
  if (adjusted > 255U) {
    cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
  }
  if (overflow != 0U) {
    cpu->p = (uint8_t)(cpu->p | FLAG_OVERFLOW);
  }
  cpu->a = (uint8_t)adjusted;
  set_nz(cpu, (uint8_t)sum);
  cpu->p = (uint8_t)((cpu->p & (uint8_t)~FLAG_NEGATIVE) |
                     (flag_sum & FLAG_NEGATIVE));
}

static void subtract_accumulator(a64_cpu *cpu, uint8_t value) {
  const int borrow = (cpu->p & FLAG_CARRY) != 0U ? 0 : 1;
  const int16_t difference =
      (int16_t)cpu->a - (int16_t)value - borrow;
  const uint8_t result = (uint8_t)difference;
  const uint8_t overflow =
      (uint8_t)(((cpu->a ^ value) & (cpu->a ^ result) & 0x80U) != 0U);
  cpu->p = (uint8_t)(cpu->p & (uint8_t)~(FLAG_CARRY | FLAG_OVERFLOW));
  if (difference >= 0) {
    cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
  }
  if (overflow != 0U) {
    cpu->p = (uint8_t)(cpu->p | FLAG_OVERFLOW);
  }
  if ((cpu->p & FLAG_DECIMAL) != 0U) {
    int low = (int)(cpu->a & 15U) - (int)(value & 15U) - borrow;
    int high = (int)(cpu->a >> 4U) - (int)(value >> 4U);
    if (low < 0) {
      low -= 6;
      --high;
    }
    if (high < 0) {
      high -= 6;
    }
    cpu->a = (uint8_t)(((unsigned)high << 4U) | ((unsigned)low & 15U));
  } else {
    cpu->a = result;
  }
  set_nz(cpu, result);
}

static void and_accumulator(a64_cpu *cpu, uint8_t value) {
  cpu->a = (uint8_t)(cpu->a & value);
  set_nz(cpu, cpu->a);
}

static void eor_accumulator(a64_cpu *cpu, uint8_t value) {
  cpu->a = (uint8_t)(cpu->a ^ value);
  set_nz(cpu, cpu->a);
}

static void test_bit(a64_cpu *cpu, uint8_t value) {
  cpu->p = (uint8_t)(cpu->p &
                     (uint8_t)~(FLAG_NEGATIVE | FLAG_OVERFLOW | FLAG_ZERO));
  cpu->p = (uint8_t)(cpu->p | (value & (FLAG_NEGATIVE | FLAG_OVERFLOW)));
  if ((cpu->a & value) == 0U) {
    cpu->p = (uint8_t)(cpu->p | FLAG_ZERO);
  }
}

static uint8_t calculate_rmw_result(const a64_cpu *cpu, uint8_t op,
                                    uint8_t value) {
  const unsigned carry = (cpu->p & FLAG_CARRY) != 0U ? 1U : 0U;
  switch ((a64_operation)op) {
  case OP_INC:
    return (uint8_t)(value + UINT8_C(1));
  case OP_DEC:
    return (uint8_t)(value - UINT8_C(1));
  case OP_ASL:
    return (uint8_t)(value << 1U);
  case OP_ROL:
    return (uint8_t)((value << 1U) | carry);
  case OP_LSR:
    return (uint8_t)(value >> 1U);
  case OP_ROR:
    return (uint8_t)((value >> 1U) | (carry << 7U));
  default:
    return value;
  }
}

static void complete_rmw(a64_cpu *cpu, uint8_t op, uint8_t before,
                         uint8_t after) {
  if (op == (uint8_t)OP_ASL || op == (uint8_t)OP_ROL) {
    const uint8_t carry = (uint8_t)((before >> 7U) & UINT8_C(0x01));
    cpu->p = (uint8_t)((cpu->p & (uint8_t)~FLAG_CARRY) | carry);
  } else if (op == (uint8_t)OP_LSR || op == (uint8_t)OP_ROR) {
    const uint8_t carry = (uint8_t)(before & UINT8_C(0x01));
    cpu->p = (uint8_t)((cpu->p & (uint8_t)~FLAG_CARRY) | carry);
  }
  set_nz(cpu, after);
}

static int branch_condition(const a64_cpu *cpu, uint8_t op) {
  switch ((a64_operation)op) {
  case OP_BPL:
    return (cpu->p & FLAG_NEGATIVE) == 0U;
  case OP_BMI:
    return (cpu->p & FLAG_NEGATIVE) != 0U;
  case OP_BVC:
    return (cpu->p & FLAG_OVERFLOW) == 0U;
  case OP_BVS:
    return (cpu->p & FLAG_OVERFLOW) != 0U;
  case OP_BCC:
    return (cpu->p & FLAG_CARRY) == 0U;
  case OP_BCS:
    return (cpu->p & FLAG_CARRY) != 0U;
  case OP_BNE:
    return (cpu->p & FLAG_ZERO) == 0U;
  case OP_BEQ:
    return (cpu->p & FLAG_ZERO) != 0U;
  default:
    return 0;
  }
}

/* The one place a value read by an instruction takes effect. */
static void apply_read(a64_cpu *cpu, uint8_t op, uint8_t value) {
  switch ((a64_operation)op) {
  case OP_LDA:
    cpu->a = value;
    set_nz(cpu, cpu->a);
    break;
  case OP_LDX:
    cpu->x = value;
    set_nz(cpu, cpu->x);
    break;
  case OP_LDY:
    cpu->y = value;
    set_nz(cpu, cpu->y);
    break;
  case OP_AND:
    and_accumulator(cpu, value);
    break;
  case OP_ORA:
    cpu->a = (uint8_t)(cpu->a | value);
    set_nz(cpu, cpu->a);
    break;
  case OP_EOR:
    eor_accumulator(cpu, value);
    break;
  case OP_ADC:
    add_accumulator(cpu, value);
    break;
  case OP_SBC:
    subtract_accumulator(cpu, value);
    break;
  case OP_CMP:
    compare_register(cpu, cpu->a, value);
    break;
  case OP_CPX:
    compare_register(cpu, cpu->x, value);
    break;
  case OP_CPY:
    compare_register(cpu, cpu->y, value);
    break;
  case OP_BIT:
    test_bit(cpu, value);
    break;
  default:
    break;
  }
}

static uint8_t index_register(const a64_cpu *cpu, uint8_t mode) {
  return mode == (uint8_t)MODE_ZERO_PAGE_Y ||
                 mode == (uint8_t)MODE_ABSOLUTE_Y ||
                 mode == (uint8_t)MODE_INDIRECT_Y
             ? cpu->y
             : cpu->x;
}

/* The state that follows a zero-page effective address. */
static uint8_t zero_page_access_state(uint8_t access) {
  if (access == (uint8_t)ACCESS_READ) {
    return (uint8_t)A64_CPU_DATA_READ;
  }
  if (access == (uint8_t)ACCESS_RMW) {
    return (uint8_t)A64_CPU_ZERO_PAGE_RMW_READ;
  }
  return (uint8_t)A64_CPU_DATA_WRITE;
}

static void decode_opcode(a64_cpu *cpu) {
  const a64_decode entry = decode_table[cpu->opcode];
  switch ((a64_mode)entry.mode) {
  case MODE_IMPLIED:
  case MODE_ACCUMULATOR:
    cpu->state = (uint8_t)A64_CPU_IMPLIED;
    break;
  case MODE_IMMEDIATE:
    cpu->state = (uint8_t)A64_CPU_IMMEDIATE;
    break;
  case MODE_ZERO_PAGE:
  case MODE_ZERO_PAGE_X:
  case MODE_ZERO_PAGE_Y:
    cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_ADDRESS;
    break;
  case MODE_ABSOLUTE:
  case MODE_ABSOLUTE_X:
  case MODE_ABSOLUTE_Y:
  case MODE_INDIRECT:
    cpu->state = (uint8_t)A64_CPU_ABSOLUTE_LOW;
    break;
  case MODE_INDIRECT_X:
    cpu->state = (uint8_t)A64_CPU_INDIRECT_X_OPERAND;
    break;
  case MODE_INDIRECT_Y:
    cpu->state = (uint8_t)A64_CPU_INDIRECT_Y_OPERAND;
    break;
  case MODE_RELATIVE:
    cpu->state = (uint8_t)A64_CPU_BRANCH_OFFSET;
    break;
  case MODE_JSR:
    cpu->state = (uint8_t)A64_CPU_JSR_LOW;
    break;
  case MODE_RTS:
    cpu->state = (uint8_t)A64_CPU_RTS_DUMMY_PC;
    break;
  case MODE_PUSH:
    cpu->state = (uint8_t)(entry.op == (uint8_t)OP_PHA ? A64_CPU_PHA_DUMMY
                                                       : A64_CPU_PHP_DUMMY);
    break;
  case MODE_PULL:
    cpu->state = (uint8_t)(entry.op == (uint8_t)OP_PLA ? A64_CPU_PLA_DUMMY_PC
                                                       : A64_CPU_PLP_DUMMY_PC);
    break;
  case MODE_BRK:
    /* NMI hijack of a running BRK sequence is not modelled. */
    cpu->push_break = 1U;
    cpu->effective_address = UINT16_C(0xFFFE);
    cpu->state = (uint8_t)A64_CPU_BRK_PADDING;
    break;
  case MODE_NONE:
    cpu->halted = 1U;
    cpu->state = (uint8_t)A64_CPU_HALTED;
    break;
  }
}

void a64_cpu6510_reset(a64_machine *machine) {
  a64_cpu *cpu = &machine->cpu;
  *cpu = (a64_cpu){0};
  cpu->sp = UINT8_C(0xFD);
  cpu->p = (uint8_t)(FLAG_UNUSED | FLAG_INTERRUPT);
  cpu->state = (uint8_t)A64_CPU_RESET_LOW;
}

void a64_cpu6510_cycle(a64_machine *machine, uint8_t ba_low,
                       uint8_t aec_low) {
  a64_cpu *cpu = &machine->cpu;
  uint8_t value;
  uint8_t write_value;
  uint16_t stack_address;
  a64_decode entry;

  if (cpu->state == (uint8_t)A64_CPU_HALTED) {
    return;
  }

  /* BA low lets this cycle's access finish, then stops the CPU before the
   * next cycle; AEC low blocks the cycle entirely. The stall flag clears as
   * soon as BA is released so the CPU can never stay stopped. */
  if (ba_low == 0U) {
    cpu->ba_stalled = 0U;
  }
  if (aec_low != 0U) {
    return;
  }
  if (ba_low != 0U) {
    if (cpu->ba_stalled != 0U) {
      return;
    }
    cpu->ba_stalled = 1U;
  }

  if (cpu->state == (uint8_t)A64_CPU_FETCH) {
    if (machine->nmi_pending != 0U) {
      machine->nmi_pending = 0U;
      cpu->nmi_seen = 1U;
      cpu->effective_address = UINT16_C(0xFFFA);
      cpu->push_break = 0U;
      cpu->state = (uint8_t)A64_CPU_IRQ_DUMMY_ONE;
    } else if (machine->irq_asserted != 0U &&
               (cpu->p & FLAG_INTERRUPT) == 0U) {
      cpu->effective_address = UINT16_C(0xFFFE);
      cpu->push_break = 0U;
      cpu->state = (uint8_t)A64_CPU_IRQ_DUMMY_ONE;
    }
  }

  /* The executing instruction. The fetch state decodes its own new opcode. */
  entry = decode_table[cpu->opcode];

  switch ((a64_cpu_state)cpu->state) {
  case A64_CPU_RESET_LOW:
    if (cpu_read(machine, UINT16_C(0xFFFC), A64_CPU_PHASE_RESET_VECTOR,
                 ba_low, aec_low, &value)) {
      cpu->operand_low = value;
      cpu->state = (uint8_t)A64_CPU_RESET_HIGH;
    }
    break;
  case A64_CPU_RESET_HIGH:
    if (cpu_read(machine, UINT16_C(0xFFFD), A64_CPU_PHASE_RESET_VECTOR,
                 ba_low, aec_low, &value)) {
      cpu->pc = (uint16_t)((uint16_t)cpu->operand_low |
                           ((uint16_t)value << 8U));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_FETCH:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPCODE_FETCH, ba_low,
                 aec_low, &value)) {
      cpu->opcode = value;
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      decode_opcode(cpu);
      ++machine->instructions_retired;
    }
    break;
  case A64_CPU_IMMEDIATE:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      apply_read(cpu, entry.op, value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_ZERO_PAGE_ADDRESS:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      if (entry.mode == (uint8_t)MODE_ZERO_PAGE) {
        cpu->effective_address = (uint16_t)value;
        cpu->state = zero_page_access_state(entry.access);
      } else {
        cpu->operand_low = value;
        cpu->effective_address =
            (uint16_t)(uint8_t)(value + index_register(cpu, entry.mode));
        cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_INDEXED_DUMMY;
      }
    }
    break;
  case A64_CPU_ZERO_PAGE_INDEXED_DUMMY:
    if (cpu_read(machine, (uint16_t)cpu->operand_low,
                 A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low, &value)) {
      cpu->state = zero_page_access_state(entry.access);
    }
    break;
  case A64_CPU_ZERO_PAGE_RMW_READ:
    if (cpu_read(machine, cpu->effective_address, A64_CPU_PHASE_DATA_READ,
                 ba_low, aec_low, &value)) {
      cpu->operand_high = value;
      cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_RMW_WRITE_OLD;
    }
    break;
  case A64_CPU_ZERO_PAGE_RMW_WRITE_OLD:
    if (cpu_write(machine, cpu->effective_address, cpu->operand_high,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_RMW_WRITE_NEW;
    }
    break;
  case A64_CPU_ZERO_PAGE_RMW_WRITE_NEW:
    write_value = calculate_rmw_result(cpu, entry.op, cpu->operand_high);
    if (cpu_write(machine, cpu->effective_address, write_value,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      complete_rmw(cpu, entry.op, cpu->operand_high, write_value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_ABSOLUTE_RMW_READ:
    if (cpu_read(machine, cpu->effective_address, A64_CPU_PHASE_DATA_READ,
                 ba_low, aec_low, &value)) {
      cpu->operand_high = value;
      cpu->state = (uint8_t)A64_CPU_ABSOLUTE_RMW_WRITE_OLD;
    }
    break;
  case A64_CPU_ABSOLUTE_RMW_WRITE_OLD:
    if (cpu_write(machine, cpu->effective_address, cpu->operand_high,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      cpu->state = (uint8_t)A64_CPU_ABSOLUTE_RMW_WRITE_NEW;
    }
    break;
  case A64_CPU_ABSOLUTE_RMW_WRITE_NEW:
    write_value = calculate_rmw_result(cpu, entry.op, cpu->operand_high);
    if (cpu_write(machine, cpu->effective_address, write_value,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      complete_rmw(cpu, entry.op, cpu->operand_high, write_value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_INDIRECT_X_OPERAND:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->operand_low = value;
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->state = (uint8_t)A64_CPU_INDIRECT_X_DUMMY;
    }
    break;
  case A64_CPU_INDIRECT_X_DUMMY:
    if (cpu_read(machine, (uint16_t)cpu->operand_low,
                 A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low, &value)) {
      cpu->operand_low = (uint8_t)(cpu->operand_low + cpu->x);
      cpu->state = (uint8_t)A64_CPU_INDIRECT_X_LOW;
    }
    break;
  case A64_CPU_INDIRECT_X_LOW:
    if (cpu_read(machine, (uint16_t)cpu->operand_low,
                 A64_CPU_PHASE_DATA_READ, ba_low, aec_low, &value)) {
      cpu->operand_high = value;
      cpu->state = (uint8_t)A64_CPU_INDIRECT_X_HIGH;
    }
    break;
  case A64_CPU_INDIRECT_X_HIGH:
    if (cpu_read(machine,
                 (uint16_t)(uint8_t)(cpu->operand_low + UINT8_C(1)),
                 A64_CPU_PHASE_DATA_READ, ba_low, aec_low, &value)) {
      cpu->effective_address = (uint16_t)((uint16_t)cpu->operand_high |
                                          ((uint16_t)value << 8U));
      cpu->state = (uint8_t)(entry.access == (uint8_t)ACCESS_READ
                                 ? A64_CPU_DATA_READ
                                 : A64_CPU_DATA_WRITE);
    }
    break;
  case A64_CPU_INDIRECT_Y_OPERAND:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->operand_low = value;
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->state = (uint8_t)A64_CPU_INDIRECT_Y_LOW;
    }
    break;
  case A64_CPU_INDIRECT_Y_LOW:
    if (cpu_read(machine, (uint16_t)cpu->operand_low,
                 A64_CPU_PHASE_DATA_READ, ba_low, aec_low, &value)) {
      cpu->operand_high = value;
      cpu->state = (uint8_t)A64_CPU_INDIRECT_Y_HIGH;
    }
    break;
  case A64_CPU_INDIRECT_Y_HIGH:
    if (cpu_read(machine,
                 (uint16_t)(uint8_t)(cpu->operand_low + UINT8_C(1)),
                 A64_CPU_PHASE_DATA_READ, ba_low, aec_low, &value)) {
      const uint16_t base =
          (uint16_t)((uint16_t)cpu->operand_high | ((uint16_t)value << 8U));
      cpu->operand_low = (uint8_t)base;
      cpu->operand_high = (uint8_t)(base >> 8U);
      cpu->effective_address = (uint16_t)(base + (uint16_t)cpu->y);
      cpu->state = (uint8_t)(entry.access == (uint8_t)ACCESS_READ
                                 ? A64_CPU_ABSOLUTE_INDEXED_READ
                                 : A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY);
    }
    break;
  case A64_CPU_ABSOLUTE_LOW:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->operand_low = value;
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->state = (uint8_t)A64_CPU_ABSOLUTE_HIGH;
    }
    break;
  case A64_CPU_ABSOLUTE_HIGH:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->operand_high = value;
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->effective_address =
          (uint16_t)((uint16_t)cpu->operand_low |
                     ((uint16_t)cpu->operand_high << 8U));
      if (entry.mode == (uint8_t)MODE_INDIRECT) {
        cpu->state = (uint8_t)A64_CPU_JMP_INDIRECT_TARGET_LOW;
      } else if (entry.mode != (uint8_t)MODE_ABSOLUTE) {
        cpu->effective_address = (uint16_t)(cpu->effective_address +
                                            index_register(cpu, entry.mode));
        cpu->state = (uint8_t)(entry.access == (uint8_t)ACCESS_READ
                                   ? A64_CPU_ABSOLUTE_INDEXED_READ
                                   : A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY);
      } else if (entry.op == (uint8_t)OP_JMP) {
        cpu->pc = cpu->effective_address;
        cpu->state = (uint8_t)A64_CPU_FETCH;
      } else if (entry.access == (uint8_t)ACCESS_RMW) {
        cpu->state = (uint8_t)A64_CPU_ABSOLUTE_RMW_READ;
      } else if (entry.access == (uint8_t)ACCESS_WRITE) {
        cpu->state = (uint8_t)A64_CPU_DATA_WRITE;
      } else {
        cpu->state = (uint8_t)A64_CPU_DATA_READ;
      }
    }
    break;
  case A64_CPU_JMP_INDIRECT_TARGET_LOW:
    if (cpu_read(machine, cpu->effective_address, A64_CPU_PHASE_DATA_READ,
                 ba_low, aec_low, &value)) {
      cpu->operand_low = value;
      cpu->state = (uint8_t)A64_CPU_JMP_INDIRECT_TARGET_HIGH;
    }
    break;
  case A64_CPU_JMP_INDIRECT_TARGET_HIGH: {
    const uint16_t high_address =
        (uint16_t)((cpu->effective_address & UINT16_C(0xFF00)) |
                   (uint8_t)(cpu->effective_address + UINT16_C(1)));
    if (cpu_read(machine, high_address, A64_CPU_PHASE_DATA_READ, ba_low,
                 aec_low, &value)) {
      cpu->pc = (uint16_t)((uint16_t)cpu->operand_low |
                           ((uint16_t)value << 8U));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  }
  case A64_CPU_ABSOLUTE_INDEXED_READ: {
    const uint16_t base =
        (uint16_t)((uint16_t)cpu->operand_low |
                   ((uint16_t)cpu->operand_high << 8U));
    const uint8_t index = index_register(cpu, entry.mode);
    const uint16_t provisional =
        (uint16_t)((base & UINT16_C(0xFF00)) |
                   (uint8_t)(cpu->operand_low + index));
    if (provisional != cpu->effective_address) {
      if (cpu_read(machine, provisional, A64_CPU_PHASE_DUMMY_READ, ba_low,
                   aec_low, &value)) {
        cpu->state = (uint8_t)A64_CPU_DATA_READ;
      }
    } else if (cpu_read(machine, cpu->effective_address,
                        A64_CPU_PHASE_DATA_READ, ba_low, aec_low, &value)) {
      apply_read(cpu, entry.op, value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  }
  case A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY: {
    const uint8_t index = index_register(cpu, entry.mode);
    const uint16_t base =
        (uint16_t)((uint16_t)cpu->operand_low |
                   ((uint16_t)cpu->operand_high << 8U));
    const uint16_t provisional =
        (uint16_t)((base & UINT16_C(0xFF00)) |
                   (uint8_t)(cpu->operand_low + index));
    if (cpu_read(machine, provisional, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)(entry.access == (uint8_t)ACCESS_RMW
                                 ? A64_CPU_ABSOLUTE_RMW_READ
                                 : A64_CPU_DATA_WRITE);
    }
    break;
  }
  case A64_CPU_JSR_LOW:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->operand_low = value;
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->state = (uint8_t)A64_CPU_JSR_STACK_DUMMY;
    }
    break;
  case A64_CPU_JSR_STACK_DUMMY:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)A64_CPU_JSR_PUSH_HIGH;
    }
    break;
  case A64_CPU_JSR_PUSH_HIGH:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_write(machine, stack_address, (uint8_t)(cpu->pc >> 8U),
                  A64_CPU_PHASE_STACK, aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->state = (uint8_t)A64_CPU_JSR_PUSH_LOW;
    }
    break;
  case A64_CPU_JSR_PUSH_LOW:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_write(machine, stack_address, (uint8_t)cpu->pc,
                  A64_CPU_PHASE_STACK, aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->state = (uint8_t)A64_CPU_JSR_HIGH;
    }
    break;
  case A64_CPU_JSR_HIGH:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->effective_address =
          (uint16_t)((uint16_t)cpu->operand_low | ((uint16_t)value << 8U));
      cpu->pc = cpu->effective_address;
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_RTS_DUMMY_PC:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_RTS_STACK_DUMMY;
    }
    break;
  case A64_CPU_RTS_STACK_DUMMY:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)A64_CPU_RTS_PULL_LOW;
    }
    break;
  case A64_CPU_RTS_PULL_LOW:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->operand_low = value;
      cpu->state = (uint8_t)A64_CPU_RTS_PULL_HIGH;
    }
    break;
  case A64_CPU_RTS_PULL_HIGH:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->effective_address =
          (uint16_t)((uint16_t)cpu->operand_low | ((uint16_t)value << 8U));
      cpu->pc = cpu->effective_address;
      cpu->state = (uint8_t)A64_CPU_RTS_FINAL_DUMMY;
    }
    break;
  case A64_CPU_RTS_FINAL_DUMMY:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_PHA_DUMMY:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_PHA_PUSH;
    }
    break;
  case A64_CPU_PHA_PUSH:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_write(machine, stack_address, cpu->a, A64_CPU_PHASE_STACK,
                  aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_PHP_DUMMY:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_PHP_PUSH;
    }
    break;
  case A64_CPU_PHP_PUSH:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_write(machine, stack_address,
                  (uint8_t)(cpu->p | FLAG_BREAK | FLAG_UNUSED),
                  A64_CPU_PHASE_STACK, aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_PLA_DUMMY_PC:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_PLA_DUMMY_STACK;
    }
    break;
  case A64_CPU_PLA_DUMMY_STACK:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)A64_CPU_PLA_PULL;
    }
    break;
  case A64_CPU_PLA_PULL:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->a = value;
      set_nz(cpu, cpu->a);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_PLP_DUMMY_PC:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_PLP_DUMMY_STACK;
    }
    break;
  case A64_CPU_PLP_DUMMY_STACK:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)A64_CPU_PLP_PULL;
    }
    break;
  case A64_CPU_PLP_PULL:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->p = (uint8_t)((value | FLAG_UNUSED) & (uint8_t)~FLAG_BREAK);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_DATA_READ:
    if (cpu_read(machine, cpu->effective_address, A64_CPU_PHASE_DATA_READ,
                 ba_low, aec_low, &value)) {
      apply_read(cpu, entry.op, value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_DATA_WRITE:
    write_value = entry.op == (uint8_t)OP_STX
                      ? cpu->x
                      : (entry.op == (uint8_t)OP_STY ? cpu->y : cpu->a);
    if (cpu_write(machine, cpu->effective_address, write_value,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_BRANCH_OFFSET:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->operand_low = value;
      if (branch_condition(cpu, entry.op) != 0) {
        cpu->effective_address =
            (uint16_t)(cpu->pc + (int8_t)cpu->operand_low);
        cpu->state = (uint8_t)A64_CPU_BRANCH_DUMMY;
      } else {
        cpu->state = (uint8_t)A64_CPU_FETCH;
      }
    }
    break;
  case A64_CPU_BRANCH_DUMMY:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      (void)value;
      if ((cpu->pc & UINT16_C(0xFF00)) !=
          (cpu->effective_address & UINT16_C(0xFF00))) {
        cpu->pc = (uint16_t)((cpu->pc & UINT16_C(0xFF00)) |
                             (cpu->effective_address & UINT16_C(0x00FF)));
        cpu->state = (uint8_t)A64_CPU_BRANCH_PAGE_CROSS_DUMMY;
      } else {
        cpu->pc = cpu->effective_address;
        cpu->state = (uint8_t)A64_CPU_FETCH;
      }
    }
    break;
  case A64_CPU_BRANCH_PAGE_CROSS_DUMMY:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      (void)value;
      cpu->pc = cpu->effective_address;
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_IMPLIED:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      (void)value;
      if (entry.mode == (uint8_t)MODE_ACCUMULATOR) {
        const uint8_t before = cpu->a;
        const uint8_t after = calculate_rmw_result(cpu, entry.op, before);
        cpu->a = after;
        complete_rmw(cpu, entry.op, before, after);
      }
      switch ((a64_operation)entry.op) {
      case OP_CLC:
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_CARRY);
        break;
      case OP_SEC:
        cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
        break;
      case OP_CLI:
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_INTERRUPT);
        break;
      case OP_SEI:
        cpu->p = (uint8_t)(cpu->p | FLAG_INTERRUPT);
        break;
      case OP_TXA:
        cpu->a = cpu->x;
        set_nz(cpu, cpu->a);
        break;
      case OP_TYA:
        cpu->a = cpu->y;
        set_nz(cpu, cpu->a);
        break;
      case OP_TAY:
        cpu->y = cpu->a;
        set_nz(cpu, cpu->y);
        break;
      case OP_TAX:
        cpu->x = cpu->a;
        set_nz(cpu, cpu->x);
        break;
      case OP_TSX:
        cpu->x = cpu->sp;
        set_nz(cpu, cpu->x);
        break;
      case OP_TXS:
        cpu->sp = cpu->x;
        break;
      case OP_DEX:
        cpu->x = (uint8_t)(cpu->x - UINT8_C(1));
        set_nz(cpu, cpu->x);
        break;
      case OP_DEY:
        cpu->y = (uint8_t)(cpu->y - UINT8_C(1));
        set_nz(cpu, cpu->y);
        break;
      case OP_INX:
        cpu->x = (uint8_t)(cpu->x + UINT8_C(1));
        set_nz(cpu, cpu->x);
        break;
      case OP_INY:
        cpu->y = (uint8_t)(cpu->y + UINT8_C(1));
        set_nz(cpu, cpu->y);
        break;
      case OP_CLV:
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_OVERFLOW);
        break;
      case OP_CLD:
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_DECIMAL);
        break;
      case OP_SED:
        cpu->p = (uint8_t)(cpu->p | FLAG_DECIMAL);
        break;
      default:
        break;
      }
      cpu->state = (uint8_t)(entry.op == (uint8_t)OP_RTI
                                 ? A64_CPU_RTI_STACK_DUMMY
                                 : A64_CPU_FETCH);
    }
    break;
  case A64_CPU_BRK_PADDING:
    /* The byte after BRK is read and skipped, then the interrupt pushes. */
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      cpu->state = (uint8_t)A64_CPU_IRQ_PUSH_HIGH;
    }
    break;
  case A64_CPU_IRQ_DUMMY_ONE:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_IRQ_DUMMY_TWO;
    }
    break;
  case A64_CPU_IRQ_DUMMY_TWO:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_IRQ_PUSH_HIGH;
    }
    break;
  case A64_CPU_IRQ_PUSH_HIGH:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_write(machine, stack_address, (uint8_t)(cpu->pc >> 8U),
                  A64_CPU_PHASE_STACK, aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->state = (uint8_t)A64_CPU_IRQ_PUSH_LOW;
    }
    break;
  case A64_CPU_IRQ_PUSH_LOW:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    if (cpu_write(machine, stack_address, (uint8_t)cpu->pc,
                  A64_CPU_PHASE_STACK, aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->state = (uint8_t)A64_CPU_IRQ_PUSH_STATUS;
    }
    break;
  case A64_CPU_IRQ_PUSH_STATUS:
    stack_address = (uint16_t)(UINT16_C(0x0100) | cpu->sp);
    write_value = (uint8_t)((cpu->p | FLAG_UNUSED) & (uint8_t)~FLAG_BREAK);
    if (cpu->push_break != 0U) {
      write_value = (uint8_t)(write_value | FLAG_BREAK);
    }
    if (cpu_write(machine, stack_address, write_value,
                  A64_CPU_PHASE_STACK, aec_low)) {
      cpu->sp = (uint8_t)(cpu->sp - UINT8_C(1));
      cpu->p = (uint8_t)(cpu->p | FLAG_INTERRUPT);
      cpu->state = (uint8_t)A64_CPU_IRQ_VECTOR_LOW;
    }
    break;
  case A64_CPU_IRQ_VECTOR_LOW:
    if (cpu_read(machine, cpu->effective_address,
                 cpu->effective_address == UINT16_C(0xFFFA)
                     ? A64_CPU_PHASE_NMI_VECTOR
                     : A64_CPU_PHASE_IRQ_VECTOR,
                 ba_low, aec_low, &value)) {
      cpu->irq_vector_low = value;
      cpu->state = (uint8_t)A64_CPU_IRQ_VECTOR_HIGH;
    }
    break;
  case A64_CPU_IRQ_VECTOR_HIGH:
    if (cpu_read(machine, (uint16_t)(cpu->effective_address + UINT16_C(1)),
                 cpu->effective_address == UINT16_C(0xFFFA)
                     ? A64_CPU_PHASE_NMI_VECTOR
                     : A64_CPU_PHASE_IRQ_VECTOR,
                 ba_low, aec_low, &value)) {
      cpu->pc = (uint16_t)((uint16_t)cpu->irq_vector_low |
                           ((uint16_t)value << 8U));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_RTI_STACK_DUMMY: {
    /* The stack dummy read is at the unincremented stack address. */
    const uint8_t rti_dummy_sp = cpu->sp;
    stack_address = (uint16_t)(UINT16_C(0x0100) | rti_dummy_sp);
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)A64_CPU_RTI_STATUS;
    }
    break;
  }
  case A64_CPU_RTI_STATUS:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->p = (uint8_t)((value | FLAG_UNUSED) & (uint8_t)~FLAG_BREAK);
      cpu->state = (uint8_t)A64_CPU_RTI_LOW;
    }
    break;
  case A64_CPU_RTI_LOW:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->operand_low = value;
      cpu->state = (uint8_t)A64_CPU_RTI_HIGH;
    }
    break;
  case A64_CPU_RTI_HIGH:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->sp = (uint8_t)(cpu->sp + UINT8_C(1));
      cpu->pc = (uint16_t)((uint16_t)cpu->operand_low |
                           ((uint16_t)value << 8U));
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_HALTED:
    break;
  }
}
