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
    cpu->a = (uint8_t)(cpu->a & value);
    set_nz(cpu, cpu->a);
    break;
  case UINT8_C(0x09):
    cpu->a = (uint8_t)(cpu->a | value);
    set_nz(cpu, cpu->a);
    break;
  case UINT8_C(0xC9): {
    const uint8_t result = (uint8_t)(cpu->a - value);
    cpu->p = (uint8_t)(cpu->p & (uint8_t)~FLAG_CARRY);
    if (cpu->a >= value) {
      cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
    }
    set_nz(cpu, result);
    break;
  }
  case UINT8_C(0x69): {
    const uint16_t sum = (uint16_t)cpu->a + (uint16_t)value +
                         ((cpu->p & FLAG_CARRY) != 0U ? 1U : 0U);
    const uint8_t result = (uint8_t)sum;
    const uint8_t overflow =
        (uint8_t)((~(cpu->a ^ value) & (cpu->a ^ result) & 0x80U) != 0U);
    cpu->p = (uint8_t)(cpu->p & (uint8_t)~(FLAG_CARRY | FLAG_OVERFLOW));
    if (sum > UINT16_C(0x00FF)) {
      cpu->p = (uint8_t)(cpu->p | FLAG_CARRY);
    }
    if (overflow != 0U) {
      cpu->p = (uint8_t)(cpu->p | FLAG_OVERFLOW);
    }
    cpu->a = result;
    set_nz(cpu, result);
    break;
  }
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
  case UINT8_C(0x69):
  case UINT8_C(0xC9):
    cpu->state = (uint8_t)A64_CPU_IMMEDIATE;
    break;
  case UINT8_C(0xAD):
  case UINT8_C(0xAE):
  case UINT8_C(0xAC):
  case UINT8_C(0x8D):
  case UINT8_C(0x8E):
  case UINT8_C(0x8C):
  case UINT8_C(0x4C):
    cpu->state = (uint8_t)A64_CPU_ABSOLUTE_LOW;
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
  case UINT8_C(0xAA):
  case UINT8_C(0xCA):
  case UINT8_C(0xE8):
  case UINT8_C(0xEA):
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
      } else if (cpu->opcode == UINT8_C(0x8D) ||
                 cpu->opcode == UINT8_C(0x8E) ||
                 cpu->opcode == UINT8_C(0x8C)) {
        cpu->state = (uint8_t)A64_CPU_DATA_WRITE;
      } else {
        cpu->state = (uint8_t)A64_CPU_DATA_READ;
      }
    }
    break;
  case A64_CPU_DATA_READ:
    if (cpu_read(machine, cpu->effective_address, A64_CPU_PHASE_DATA_READ,
                 ba_low, aec_low, &value)) {
      if (cpu->opcode == UINT8_C(0xAD)) {
        cpu->a = value;
        set_nz(cpu, cpu->a);
      } else if (cpu->opcode == UINT8_C(0xAE)) {
        cpu->x = value;
        set_nz(cpu, cpu->x);
      } else if (cpu->opcode == UINT8_C(0xAC)) {
        cpu->y = value;
        set_nz(cpu, cpu->y);
      }
      cpu->state = (uint8_t)A64_CPU_FETCH;
    }
    break;
  case A64_CPU_DATA_WRITE:
    write_value = cpu->opcode == UINT8_C(0x8E)
                      ? cpu->x
                      : (cpu->opcode == UINT8_C(0x8C) ? cpu->y : cpu->a);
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
      cpu->pc = (uint16_t)(cpu->pc + (int8_t)cpu->operand_low);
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
      case UINT8_C(0xAA):
        cpu->x = cpu->a;
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0xCA):
        cpu->x = (uint8_t)(cpu->x - UINT8_C(1));
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0xE8):
        cpu->x = (uint8_t)(cpu->x + UINT8_C(1));
        set_nz(cpu, cpu->x);
        break;
      case UINT8_C(0xEA):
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
