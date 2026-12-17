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

static int cpu_read(a64_machine *machine, uint16_t address,
                    a64_cpu_phase phase, uint8_t ba_low, uint8_t aec_low,
                    uint8_t *value) {
  a64_cpu *cpu = &machine->cpu;
  machine->current_trace.requested_phase = (uint8_t)phase;
  if (aec_low != 0U || ba_low != 0U) {
    if (aec_low == 0U && machine->current_trace.owner != A64_BUS_OWNER_VIC) {
      machine->current_trace.address = address;
    }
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

static uint8_t calculate_rmw_result(const a64_cpu *cpu, uint8_t value) {
  switch (cpu->opcode) {
  case UINT8_C(0xE6):
  case UINT8_C(0xEE):
    return (uint8_t)(value + UINT8_C(1));
  case UINT8_C(0xC6):
  case UINT8_C(0xCE):
    return (uint8_t)(value - UINT8_C(1));
  case UINT8_C(0x06):
  case UINT8_C(0x0E):
  case UINT8_C(0x0A):
    return (uint8_t)(value << 1U);
  case UINT8_C(0x2A):
  case UINT8_C(0x26):
  case UINT8_C(0x2E):
    return (uint8_t)((value << 1U) |
                     ((cpu->p & FLAG_CARRY) != 0U ? UINT8_C(0x01)
                                                  : UINT8_C(0x00)));
  case UINT8_C(0x46):
  case UINT8_C(0x4E):
  case UINT8_C(0x4A):
    return (uint8_t)(value >> 1U);
  case UINT8_C(0x6A):
  case UINT8_C(0x66):
  case UINT8_C(0x76):
  case UINT8_C(0x6E):
    return (uint8_t)((value >> 1U) |
                     ((cpu->p & FLAG_CARRY) != 0U ? UINT8_C(0x80)
                                                  : UINT8_C(0x00)));
  default:
    return value;
  }
}

static void complete_rmw(a64_cpu *cpu, uint8_t before, uint8_t after) {
  uint8_t carry;
  switch (cpu->opcode) {
  case UINT8_C(0x06):
  case UINT8_C(0x0E):
  case UINT8_C(0x0A):
  case UINT8_C(0x2A):
  case UINT8_C(0x26):
  case UINT8_C(0x2E):
    carry = (uint8_t)((before >> 7U) & UINT8_C(0x01));
    cpu->p = (uint8_t)((cpu->p & (uint8_t)~FLAG_CARRY) | carry);
    break;
  case UINT8_C(0x46):
  case UINT8_C(0x4E):
  case UINT8_C(0x4A):
  case UINT8_C(0x6A):
  case UINT8_C(0x66):
  case UINT8_C(0x76):
  case UINT8_C(0x6E):
    carry = (uint8_t)(before & UINT8_C(0x01));
    cpu->p = (uint8_t)((cpu->p & (uint8_t)~FLAG_CARRY) | carry);
    break;
  default:
    break;
  }
  set_nz(cpu, after);
}

static int branch_condition(const a64_cpu *cpu) {
  switch (cpu->opcode) {
  case UINT8_C(0x10):
    return (cpu->p & FLAG_NEGATIVE) == 0U;
  case UINT8_C(0x30):
    return (cpu->p & FLAG_NEGATIVE) != 0U;
  case UINT8_C(0x50):
    return (cpu->p & FLAG_OVERFLOW) == 0U;
  case UINT8_C(0x70):
    return (cpu->p & FLAG_OVERFLOW) != 0U;
  case UINT8_C(0x90):
    return (cpu->p & FLAG_CARRY) == 0U;
  case UINT8_C(0xB0):
    return (cpu->p & FLAG_CARRY) != 0U;
  case UINT8_C(0xD0):
    return (cpu->p & FLAG_ZERO) == 0U;
  case UINT8_C(0xF0):
    return (cpu->p & FLAG_ZERO) != 0U;
  default:
    return 0;
  }
}

static void apply_immediate(a64_cpu *cpu, uint8_t value) {
  switch (cpu->opcode) {
  case UINT8_C(0xA9):
    cpu->a = value;
    set_nz(cpu, cpu->a);
    break;
  case UINT8_C(0xA2):
    cpu->x = value;
    set_nz(cpu, cpu->x);
    break;
  case UINT8_C(0xA0):
    cpu->y = value;
    set_nz(cpu, cpu->y);
    break;
  case UINT8_C(0x29):
    and_accumulator(cpu, value);
    break;
  case UINT8_C(0x09):
    cpu->a = (uint8_t)(cpu->a | value);
    set_nz(cpu, cpu->a);
    break;
  case UINT8_C(0x49):
    eor_accumulator(cpu, value);
    break;
  case UINT8_C(0xC9): {
    compare_register(cpu, cpu->a, value);
    break;
  }
  case UINT8_C(0xE0):
    compare_register(cpu, cpu->x, value);
    break;
  case UINT8_C(0xC0):
    compare_register(cpu, cpu->y, value);
    break;
  case UINT8_C(0x69):
    add_accumulator(cpu, value);
    break;
  case UINT8_C(0xE9):
    subtract_accumulator(cpu, value);
    break;
  default:
    break;
  }
}

static void decode_opcode(a64_cpu *cpu) {
  switch (cpu->opcode) {
  case UINT8_C(0xA9):
  case UINT8_C(0xA2):
  case UINT8_C(0xA0):
  case UINT8_C(0x29):
  case UINT8_C(0x09):
  case UINT8_C(0x49):
  case UINT8_C(0x69):
  case UINT8_C(0xE9):
  case UINT8_C(0xC9):
  case UINT8_C(0xE0):
  case UINT8_C(0xC0):
    cpu->state = (uint8_t)A64_CPU_IMMEDIATE;
    break;
  case UINT8_C(0xAD):
  case UINT8_C(0xAE):
  case UINT8_C(0xAC):
  case UINT8_C(0x2D):
  case UINT8_C(0x4D):
  case UINT8_C(0x0D):
  case UINT8_C(0x2C):
  case UINT8_C(0xEC):
  case UINT8_C(0xCC):
  case UINT8_C(0xCD):
  case UINT8_C(0xED):
  case UINT8_C(0x6D):
  case UINT8_C(0x8D):
  case UINT8_C(0x8E):
  case UINT8_C(0x8C):
  case UINT8_C(0x4C):
  case UINT8_C(0x6C):
  case UINT8_C(0xEE):
  case UINT8_C(0xCE):
  case UINT8_C(0x6E):
  case UINT8_C(0x0E):
  case UINT8_C(0x2E):
  case UINT8_C(0x4E):
    cpu->state = (uint8_t)A64_CPU_ABSOLUTE_LOW;
    break;
  case UINT8_C(0xBD):
  case UINT8_C(0x7D):
  case UINT8_C(0x79):
  case UINT8_C(0xB9):
  case UINT8_C(0xDD):
  case UINT8_C(0xD9):
  case UINT8_C(0xF9):
  case UINT8_C(0x19):
  case UINT8_C(0x99):
  case UINT8_C(0x9D):
    cpu->state = (uint8_t)A64_CPU_ABSOLUTE_LOW;
    break;
  case UINT8_C(0xB1):
  case UINT8_C(0x71):
  case UINT8_C(0xF1):
  case UINT8_C(0xD1):
  case UINT8_C(0x91):
    cpu->state = (uint8_t)A64_CPU_INDIRECT_Y_OPERAND;
    break;
  case UINT8_C(0x84):
  case UINT8_C(0x85):
  case UINT8_C(0x86):
  case UINT8_C(0x94):
  case UINT8_C(0x95):
  case UINT8_C(0xB4):
  case UINT8_C(0x24):
  case UINT8_C(0xA4):
  case UINT8_C(0x65):
  case UINT8_C(0x75):
  case UINT8_C(0x05):
  case UINT8_C(0x25):
  case UINT8_C(0x45):
  case UINT8_C(0xC4):
  case UINT8_C(0xC5):
  case UINT8_C(0xE4):
  case UINT8_C(0xE5):
  case UINT8_C(0xE6):
  case UINT8_C(0xC6):
  case UINT8_C(0x06):
  case UINT8_C(0x26):
  case UINT8_C(0x46):
  case UINT8_C(0x66):
  case UINT8_C(0x76):
  case UINT8_C(0xA5):
  case UINT8_C(0xA6):
  case UINT8_C(0xB5):
  case UINT8_C(0xF5):
    cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_ADDRESS;
    break;
  case UINT8_C(0x20):
    cpu->state = (uint8_t)A64_CPU_JSR_LOW;
    break;
  case UINT8_C(0x60):
    cpu->state = (uint8_t)A64_CPU_RTS_DUMMY_PC;
    break;
  case UINT8_C(0x48):
    cpu->state = (uint8_t)A64_CPU_PHA_DUMMY;
    break;
  case UINT8_C(0x68):
    cpu->state = (uint8_t)A64_CPU_PLA_DUMMY_PC;
    break;
  case UINT8_C(0x08):
    cpu->state = (uint8_t)A64_CPU_PHP_DUMMY;
    break;
  case UINT8_C(0x28):
    cpu->state = (uint8_t)A64_CPU_PLP_DUMMY_PC;
    break;
  case UINT8_C(0x10):
  case UINT8_C(0x30):
  case UINT8_C(0x50):
  case UINT8_C(0x70):
  case UINT8_C(0x90):
  case UINT8_C(0xB0):
  case UINT8_C(0xD0):
  case UINT8_C(0xF0):
    cpu->state = (uint8_t)A64_CPU_BRANCH_OFFSET;
    break;
  case UINT8_C(0x18):
  case UINT8_C(0x38):
  case UINT8_C(0x58):
  case UINT8_C(0x78):
  case UINT8_C(0x8A):
  case UINT8_C(0x98):
  case UINT8_C(0xA8):
  case UINT8_C(0xAA):
  case UINT8_C(0xBA):
  case UINT8_C(0x9A):
  case UINT8_C(0xCA):
  case UINT8_C(0x88):
  case UINT8_C(0x0A):
  case UINT8_C(0x2A):
  case UINT8_C(0x4A):
  case UINT8_C(0x6A):
  case UINT8_C(0xE8):
  case UINT8_C(0xC8):
  case UINT8_C(0xEA):
  case UINT8_C(0xD8):
  case UINT8_C(0xF8):
  case UINT8_C(0x40):
    cpu->state = (uint8_t)A64_CPU_IMPLIED;
    break;
  default:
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

  if (cpu->state == (uint8_t)A64_CPU_HALTED) {
    return;
  }

  if (cpu->state == (uint8_t)A64_CPU_FETCH) {
    if (machine->nmi_pending != 0U) {
      machine->nmi_pending = 0U;
      cpu->nmi_seen = 1U;
      cpu->effective_address = UINT16_C(0xFFFA);
      cpu->state = (uint8_t)A64_CPU_IRQ_DUMMY_ONE;
    } else if (machine->irq_asserted != 0U &&
               (cpu->p & FLAG_INTERRUPT) == 0U) {
      cpu->effective_address = UINT16_C(0xFFFE);
      cpu->state = (uint8_t)A64_CPU_IRQ_DUMMY_ONE;
    }
  }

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
    }
    break;
  case A64_CPU_IMMEDIATE:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      apply_immediate(cpu, value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_ZERO_PAGE_ADDRESS:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_OPERAND, ba_low, aec_low,
                 &value)) {
      cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
      if (cpu->opcode == UINT8_C(0x94) || cpu->opcode == UINT8_C(0x95) ||
          cpu->opcode == UINT8_C(0x75) || cpu->opcode == UINT8_C(0x76) ||
          cpu->opcode == UINT8_C(0xB4) ||
          cpu->opcode == UINT8_C(0xB5) || cpu->opcode == UINT8_C(0xF5)) {
        cpu->operand_low = value;
        cpu->effective_address = (uint16_t)(uint8_t)(value + cpu->x);
        cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_INDEXED_DUMMY;
        break;
      }
      cpu->effective_address = (uint16_t)value;
      if (cpu->opcode == UINT8_C(0x05) ||
          cpu->opcode == UINT8_C(0x25) ||
          cpu->opcode == UINT8_C(0x45) ||
          cpu->opcode == UINT8_C(0x24) ||
          cpu->opcode == UINT8_C(0x65) ||
          cpu->opcode == UINT8_C(0xC4) || cpu->opcode == UINT8_C(0xC5) ||
          cpu->opcode == UINT8_C(0xE4) ||
          cpu->opcode == UINT8_C(0xE5) ||
          cpu->opcode == UINT8_C(0xA5) ||
          cpu->opcode == UINT8_C(0xA6) || cpu->opcode == UINT8_C(0xA4)) {
        cpu->state = (uint8_t)A64_CPU_DATA_READ;
      } else if (cpu->opcode == UINT8_C(0xE6) ||
                 cpu->opcode == UINT8_C(0xC6) ||
                 cpu->opcode == UINT8_C(0x06) ||
                 cpu->opcode == UINT8_C(0x26) ||
                 cpu->opcode == UINT8_C(0x46) ||
                 cpu->opcode == UINT8_C(0x66)) {
        cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_RMW_READ;
      } else {
        cpu->state = (uint8_t)A64_CPU_DATA_WRITE;
      }
    }
    break;
  case A64_CPU_ZERO_PAGE_INDEXED_DUMMY:
    if (cpu_read(machine, (uint16_t)cpu->operand_low,
                 A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low, &value)) {
      if (cpu->opcode == UINT8_C(0xB4) || cpu->opcode == UINT8_C(0xB5) ||
          cpu->opcode == UINT8_C(0xF5) || cpu->opcode == UINT8_C(0x75)) {
        cpu->state = (uint8_t)A64_CPU_DATA_READ;
      } else if (cpu->opcode == UINT8_C(0x76)) {
        cpu->state = (uint8_t)A64_CPU_ZERO_PAGE_RMW_READ;
      } else {
        cpu->state = (uint8_t)A64_CPU_DATA_WRITE;
      }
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
    write_value = calculate_rmw_result(cpu, cpu->operand_high);
    if (cpu_write(machine, cpu->effective_address, write_value,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      complete_rmw(cpu, cpu->operand_high, write_value);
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
    write_value = calculate_rmw_result(cpu, cpu->operand_high);
    if (cpu_write(machine, cpu->effective_address, write_value,
                  A64_CPU_PHASE_DATA_WRITE, aec_low)) {
      complete_rmw(cpu, cpu->operand_high, write_value);
      cpu->state = (uint8_t)A64_CPU_FETCH;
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
      cpu->state = (uint8_t)(cpu->opcode == UINT8_C(0x91)
                                 ? A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY
                                 : A64_CPU_ABSOLUTE_INDEXED_READ);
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
      if (cpu->opcode == UINT8_C(0x4C)) {
        cpu->pc = cpu->effective_address;
        cpu->state = (uint8_t)A64_CPU_FETCH;
      } else if (cpu->opcode == UINT8_C(0x6C)) {
        cpu->state = (uint8_t)A64_CPU_JMP_INDIRECT_TARGET_LOW;
      } else if (cpu->opcode == UINT8_C(0xEE) ||
                 cpu->opcode == UINT8_C(0xCE) ||
                 cpu->opcode == UINT8_C(0x6E) ||
                 cpu->opcode == UINT8_C(0x0E) ||
                 cpu->opcode == UINT8_C(0x2E) ||
                 cpu->opcode == UINT8_C(0x4E)) {
        cpu->state = (uint8_t)A64_CPU_ABSOLUTE_RMW_READ;
      } else if (cpu->opcode == UINT8_C(0xBD) ||
                 cpu->opcode == UINT8_C(0x7D) ||
                 cpu->opcode == UINT8_C(0x79) ||
                 cpu->opcode == UINT8_C(0xB9) ||
                 cpu->opcode == UINT8_C(0xDD) ||
                 cpu->opcode == UINT8_C(0xD9) ||
                 cpu->opcode == UINT8_C(0xF9) ||
                 cpu->opcode == UINT8_C(0x19)) {
        const uint16_t base = cpu->effective_address;
        const uint8_t index = cpu->opcode == UINT8_C(0x79) ||
                                      cpu->opcode == UINT8_C(0xB9) ||
                                      cpu->opcode == UINT8_C(0xD9) ||
                                      cpu->opcode == UINT8_C(0xF9) ||
                                      cpu->opcode == UINT8_C(0x19)
                                  ? cpu->y
                                  : cpu->x;
        cpu->effective_address =
            (uint16_t)(base + (uint16_t)index);
        cpu->state = (uint8_t)A64_CPU_ABSOLUTE_INDEXED_READ;
      } else if (cpu->opcode == UINT8_C(0x99) ||
                 cpu->opcode == UINT8_C(0x9D)) {
        const uint16_t base = cpu->effective_address;
        const uint8_t index =
            cpu->opcode == UINT8_C(0x9D) ? cpu->x : cpu->y;
        cpu->effective_address =
            (uint16_t)(base + (uint16_t)index);
        cpu->state = (uint8_t)A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY;
      } else if (cpu->opcode == UINT8_C(0x8D) ||
                 cpu->opcode == UINT8_C(0x8E) ||
                 cpu->opcode == UINT8_C(0x8C)) {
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
    const uint8_t index = cpu->opcode == UINT8_C(0xB1) ||
                                  cpu->opcode == UINT8_C(0x71) ||
                                  cpu->opcode == UINT8_C(0xB9) ||
                                  cpu->opcode == UINT8_C(0x79) ||
                                  cpu->opcode == UINT8_C(0xD9) ||
                                  cpu->opcode == UINT8_C(0xF9) ||
                                  cpu->opcode == UINT8_C(0xF1) ||
                                  cpu->opcode == UINT8_C(0xD1) ||
                                  cpu->opcode == UINT8_C(0x19)
                              ? cpu->y
                              : cpu->x;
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
      if (cpu->opcode == UINT8_C(0xDD) || cpu->opcode == UINT8_C(0xD9) ||
          cpu->opcode == UINT8_C(0xD1)) {
        compare_register(cpu, cpu->a, value);
      } else if (cpu->opcode == UINT8_C(0xF9) ||
                 cpu->opcode == UINT8_C(0xF1)) {
        subtract_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0x7D) ||
                 cpu->opcode == UINT8_C(0x79) ||
                 cpu->opcode == UINT8_C(0x71)) {
        add_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0x19)) {
        cpu->a = (uint8_t)(cpu->a | value);
        set_nz(cpu, cpu->a);
      } else {
        cpu->a = value;
        set_nz(cpu, cpu->a);
      }
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  }
  case A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY: {
    const uint8_t index =
        cpu->opcode == UINT8_C(0x9D) ? cpu->x : cpu->y;
    const uint16_t base =
        (uint16_t)((uint16_t)cpu->operand_low |
                   ((uint16_t)cpu->operand_high << 8U));
    const uint16_t provisional =
        (uint16_t)((base & UINT16_C(0xFF00)) |
                   (uint8_t)(cpu->operand_low + index));
    if (cpu_read(machine, provisional, A64_CPU_PHASE_DUMMY_READ, ba_low,
                 aec_low, &value)) {
      cpu->state = (uint8_t)A64_CPU_DATA_WRITE;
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
      if (cpu->opcode == UINT8_C(0xAD) || cpu->opcode == UINT8_C(0xBD) ||
          cpu->opcode == UINT8_C(0xB1) || cpu->opcode == UINT8_C(0xB9) ||
          cpu->opcode == UINT8_C(0xA5) || cpu->opcode == UINT8_C(0xB5)) {
        cpu->a = value;
        set_nz(cpu, cpu->a);
      } else if (cpu->opcode == UINT8_C(0x2D) ||
                 cpu->opcode == UINT8_C(0x25)) {
        and_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0x4D) ||
                 cpu->opcode == UINT8_C(0x45)) {
        eor_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0x19)) {
        cpu->a = (uint8_t)(cpu->a | value);
        set_nz(cpu, cpu->a);
      } else if (cpu->opcode == UINT8_C(0x0D)) {
        cpu->a = (uint8_t)(cpu->a | value);
        set_nz(cpu, cpu->a);
      } else if (cpu->opcode == UINT8_C(0xDD)) {
        compare_register(cpu, cpu->a, value);
      } else if (cpu->opcode == UINT8_C(0xCD)) {
        compare_register(cpu, cpu->a, value);
      } else if (cpu->opcode == UINT8_C(0xD9) ||
                 cpu->opcode == UINT8_C(0xD1)) {
        compare_register(cpu, cpu->a, value);
      } else if (cpu->opcode == UINT8_C(0xEC)) {
        compare_register(cpu, cpu->x, value);
      } else if (cpu->opcode == UINT8_C(0xE4)) {
        compare_register(cpu, cpu->x, value);
      } else if (cpu->opcode == UINT8_C(0xCC)) {
        compare_register(cpu, cpu->y, value);
      } else if (cpu->opcode == UINT8_C(0xC4)) {
        compare_register(cpu, cpu->y, value);
      } else if (cpu->opcode == UINT8_C(0xC5)) {
        compare_register(cpu, cpu->a, value);
      } else if (cpu->opcode == UINT8_C(0x65) ||
                 cpu->opcode == UINT8_C(0x75) ||
                 cpu->opcode == UINT8_C(0x6D) ||
                 cpu->opcode == UINT8_C(0x7D) ||
                 cpu->opcode == UINT8_C(0x79) ||
                 cpu->opcode == UINT8_C(0x71)) {
        add_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0x05)) {
        cpu->a = (uint8_t)(cpu->a | value);
        set_nz(cpu, cpu->a);
      } else if (cpu->opcode == UINT8_C(0xED) ||
                 cpu->opcode == UINT8_C(0xF5)) {
        subtract_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0xF9) ||
                 cpu->opcode == UINT8_C(0xF1)) {
        subtract_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0xE5)) {
        subtract_accumulator(cpu, value);
      } else if (cpu->opcode == UINT8_C(0xAE) ||
                 cpu->opcode == UINT8_C(0xA6)) {
        cpu->x = value;
        set_nz(cpu, cpu->x);
      } else if (cpu->opcode == UINT8_C(0xAC) ||
                 cpu->opcode == UINT8_C(0xA4) ||
                 cpu->opcode == UINT8_C(0xB4)) {
        cpu->y = value;
        set_nz(cpu, cpu->y);
      } else if (cpu->opcode == UINT8_C(0x2C) ||
                 cpu->opcode == UINT8_C(0x24)) {
        test_bit(cpu, value);
      }
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_DATA_WRITE:
    write_value = cpu->opcode == UINT8_C(0x86) ||
                          cpu->opcode == UINT8_C(0x8E)
                      ? cpu->x
                      : (cpu->opcode == UINT8_C(0x84) ||
                                 cpu->opcode == UINT8_C(0x8C) ||
                                 cpu->opcode == UINT8_C(0x94)
                             ? cpu->y
                             : cpu->a);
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
      if (branch_condition(cpu) != 0) {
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
      switch (cpu->opcode) {
      case UINT8_C(0x18):
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_CARRY);
        break;
      case UINT8_C(0x38):
        cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
        break;
      case UINT8_C(0x58):
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_INTERRUPT);
        break;
      case UINT8_C(0x78):
        cpu->p = (uint8_t)(cpu->p | FLAG_INTERRUPT);
        break;
      case UINT8_C(0x8A):
        cpu->a = cpu->x;
        set_nz(cpu, cpu->a);
        break;
      case UINT8_C(0x98):
        cpu->a = cpu->y;
        set_nz(cpu, cpu->a);
        break;
      case UINT8_C(0xA8):
        cpu->y = cpu->a;
        set_nz(cpu, cpu->y);
        break;
      case UINT8_C(0xAA):
        cpu->x = cpu->a;
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0xBA):
        cpu->x = cpu->sp;
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0x9A):
        cpu->sp = cpu->x;
        break;
      case UINT8_C(0x0A):
      case UINT8_C(0x2A):
      case UINT8_C(0x4A):
      case UINT8_C(0x6A): {
        const uint8_t before = cpu->a;
        const uint8_t after = calculate_rmw_result(cpu, before);
        cpu->a = after;
        complete_rmw(cpu, before, after);
        break;
      }
      case UINT8_C(0xCA):
        cpu->x = (uint8_t)(cpu->x - UINT8_C(1));
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0x88):
        cpu->y = (uint8_t)(cpu->y - UINT8_C(1));
        set_nz(cpu, cpu->y);
        break;
      case UINT8_C(0xE8):
        cpu->x = (uint8_t)(cpu->x + UINT8_C(1));
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0xC8):
        cpu->y = (uint8_t)(cpu->y + UINT8_C(1));
        set_nz(cpu, cpu->y);
        break;
      case UINT8_C(0xEA):
        break;
      case UINT8_C(0xD8):
        cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_DECIMAL);
        break;
      case UINT8_C(0xF8):
        cpu->p = (uint8_t)(cpu->p | FLAG_DECIMAL);
        break;
      case UINT8_C(0x40):
        cpu->state = (uint8_t)A64_CPU_RTI_STACK_DUMMY;
        break;
      default:
        break;
      }
      if (cpu->opcode != UINT8_C(0x40)) {
        cpu->state = (uint8_t)A64_CPU_FETCH;
      }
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
    if (cpu_write(machine, stack_address,
                  (uint8_t)((cpu->p | FLAG_UNUSED) & (uint8_t)~FLAG_BREAK),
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
  case A64_CPU_RTI_DUMMY:
    if (cpu_read(machine, cpu->pc, A64_CPU_PHASE_DUMMY_READ, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_RTI_STACK_DUMMY;
    }
    break;
  case A64_CPU_RTI_STACK_DUMMY:
    stack_address = (uint16_t)(UINT16_C(0x0100) |
                               (uint8_t)(cpu->sp + UINT8_C(1)));
    if (cpu_read(machine, stack_address, A64_CPU_PHASE_STACK, ba_low, aec_low,
                 &value)) {
      cpu->state = (uint8_t)A64_CPU_RTI_STATUS;
    }
    break;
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
