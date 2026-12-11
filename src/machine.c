#include <admiral64/machine.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define A64_BORDER_RED_COLOR UINT8_C(2)
#define A64_BORDER_RED UINT8_C(0x88)
#define A64_BORDER_GREEN UINT8_C(0x00)
#define A64_BORDER_BLUE UINT8_C(0x00)
#define A64_RGB_BYTES_PER_PIXEL ((size_t)3U)
#define A64_FRAME_RGB_BYTES \
  ((size_t)A64_FRAME_WIDTH * (size_t)A64_FRAME_HEIGHT * A64_RGB_BYTES_PER_PIXEL)

typedef struct a64_cpu {
  uint16_t pc;
  uint8_t accumulator;
  uint8_t opcode;
  uint8_t operand_low;
  uint8_t remaining_cycles;
} a64_cpu;

typedef struct a64_bus {
  uint8_t *basic_rom;
  uint8_t *kernal_rom;
  uint8_t *character_rom;
} a64_bus;

typedef struct a64_vic {
  uint8_t border_color;
  uint8_t frame[A64_FRAME_RGB_BYTES];
} a64_vic;

struct a64_machine {
  a64_allocate_fn allocate;
  a64_deallocate_fn deallocate;
  void *allocator_context;
  a64_bus bus;
  a64_vic vic;
  a64_cpu cpu;
  uint64_t guest_cycles;
  uint32_t frame_cycle;
};

static void *default_allocate(void *context, size_t bytes) {
  (void)context;
  return malloc(bytes);
}

static void default_deallocate(void *context, void *allocation) {
  (void)context;
  free(allocation);
}

static void clear_frame(a64_machine *machine) {
  memset(machine->vic.frame, 0, sizeof(machine->vic.frame));
}

static void paint_border(a64_machine *machine) {
  const uint8_t red = A64_BORDER_RED;
  const uint8_t green = A64_BORDER_GREEN;
  const uint8_t blue = A64_BORDER_BLUE;
  const size_t width = (size_t)A64_FRAME_WIDTH;
  const size_t height = (size_t)A64_FRAME_HEIGHT;
  size_t x;
  size_t y;
  for (x = 0U; x < width; ++x) {
    size_t top = x * A64_RGB_BYTES_PER_PIXEL;
    size_t bottom = ((height - 1U) * width + x) * A64_RGB_BYTES_PER_PIXEL;
    machine->vic.frame[top] = red;
    machine->vic.frame[top + 1U] = green;
    machine->vic.frame[top + 2U] = blue;
    machine->vic.frame[bottom] = red;
    machine->vic.frame[bottom + 1U] = green;
    machine->vic.frame[bottom + 2U] = blue;
  }
  for (y = 1U; y + 1U < height; ++y) {
    size_t left = y * width * A64_RGB_BYTES_PER_PIXEL;
    size_t right = (y * width + width - 1U) * A64_RGB_BYTES_PER_PIXEL;
    machine->vic.frame[left] = red;
    machine->vic.frame[left + 1U] = green;
    machine->vic.frame[left + 2U] = blue;
    machine->vic.frame[right] = red;
    machine->vic.frame[right + 1U] = green;
    machine->vic.frame[right + 2U] = blue;
  }
}

static uint8_t bus_read(const a64_machine *machine, uint16_t address) {
  if (address >= UINT16_C(0xE000)) {
    return machine->bus.kernal_rom[(size_t)(address - UINT16_C(0xE000))];
  }
  if (address >= UINT16_C(0xA000) && address < UINT16_C(0xC000)) {
    return machine->bus.basic_rom[(size_t)(address - UINT16_C(0xA000))];
  }
  if (address >= UINT16_C(0xD000) && address < UINT16_C(0xE000)) {
    return machine->bus.character_rom[(size_t)(address - UINT16_C(0xD000)) %
                                      A64_CHARACTER_ROM_BYTES];
  }
  return 0U;
}

static void bus_write(a64_machine *machine, uint16_t address, uint8_t value) {
  if (address == UINT16_C(0xD020)) {
    machine->vic.border_color = (uint8_t)(value & UINT8_C(0x0F));
    if (machine->vic.border_color == A64_BORDER_RED_COLOR) {
      paint_border(machine);
    }
  }
}

static void cpu_execute_instruction(a64_machine *machine) {
  a64_cpu *cpu = &machine->cpu;
  cpu->opcode = bus_read(machine, cpu->pc);
  cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
  switch (cpu->opcode) {
  case UINT8_C(0xA9): /* LDA immediate */
    cpu->accumulator = bus_read(machine, cpu->pc);
    cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
    cpu->remaining_cycles = 2U;
    break;
  case UINT8_C(0x8D): { /* STA absolute */
    uint16_t address;
    cpu->operand_low = bus_read(machine, cpu->pc);
    cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
    address = (uint16_t)((uint16_t)cpu->operand_low |
                         ((uint16_t)bus_read(machine, cpu->pc) << 8U));
    cpu->pc = (uint16_t)(cpu->pc + UINT16_C(1));
    bus_write(machine, address, cpu->accumulator);
    cpu->remaining_cycles = 4U;
    break;
  }
  case UINT8_C(0x4C): { /* JMP absolute */
    const uint8_t low = bus_read(machine, cpu->pc);
    const uint8_t high = bus_read(machine, (uint16_t)(cpu->pc + UINT16_C(1)));
    cpu->pc = (uint16_t)((uint16_t)low | ((uint16_t)high << 8U));
    cpu->remaining_cycles = 3U;
    break;
  }
  default:
    /* Unsupported authored opcodes halt in a stable two-cycle loop. */
    cpu->remaining_cycles = 2U;
    break;
  }
}

static int valid_span(const a64_firmware_view *view, size_t expected_size) {
  return view->data != NULL && view->size_bytes == expected_size;
}

a64_status a64_machine_create(const a64_allocator *allocator,
                              a64_machine **out_machine) {
  a64_allocate_fn allocate = default_allocate;
  a64_deallocate_fn deallocate = default_deallocate;
  void *context = NULL;
  a64_machine *machine;
  if (out_machine == NULL) {
    return A64_INVALID_ARGUMENT;
  }
  *out_machine = NULL;
  if (allocator != NULL) {
    if ((allocator->allocate == NULL) != (allocator->deallocate == NULL)) {
      return A64_INVALID_ARGUMENT;
    }
    if (allocator->allocate != NULL) {
      allocate = allocator->allocate;
      deallocate = allocator->deallocate;
      context = allocator->context;
    }
  }
  machine = allocate(context, sizeof(*machine));
  if (machine == NULL) {
    return A64_RESOURCE_EXHAUSTED;
  }
  memset(machine, 0, sizeof(*machine));
  machine->allocate = allocate;
  machine->deallocate = deallocate;
  machine->allocator_context = context;
  *out_machine = machine;
  return A64_OK;
}

void a64_machine_destroy(a64_machine **owned_machine) {
  a64_machine *machine;
  if (owned_machine == NULL || *owned_machine == NULL) {
    return;
  }
  machine = *owned_machine;
  if (machine->bus.basic_rom != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.basic_rom);
  }
  if (machine->bus.kernal_rom != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.kernal_rom);
  }
  if (machine->bus.character_rom != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.character_rom);
  }
  machine->deallocate(machine->allocator_context, machine);
  *owned_machine = NULL;
}

a64_status a64_machine_load_firmware(a64_machine *machine,
                                     const a64_firmware_set *firmware) {
  uint8_t *basic;
  uint8_t *kernal;
  uint8_t *character;
  if (machine == NULL || firmware == NULL ||
      !valid_span(&firmware->basic, A64_BASIC_ROM_BYTES) ||
      !valid_span(&firmware->kernal, A64_KERNAL_ROM_BYTES) ||
      !valid_span(&firmware->character, A64_CHARACTER_ROM_BYTES)) {
    return A64_INVALID_ARGUMENT;
  }
  basic = machine->allocate(machine->allocator_context, A64_BASIC_ROM_BYTES);
  if (basic == NULL) {
    return A64_RESOURCE_EXHAUSTED;
  }
  kernal = machine->allocate(machine->allocator_context, A64_KERNAL_ROM_BYTES);
  if (kernal == NULL) {
    machine->deallocate(machine->allocator_context, basic);
    return A64_RESOURCE_EXHAUSTED;
  }
  character =
      machine->allocate(machine->allocator_context, A64_CHARACTER_ROM_BYTES);
  if (character == NULL) {
    machine->deallocate(machine->allocator_context, kernal);
    machine->deallocate(machine->allocator_context, basic);
    return A64_RESOURCE_EXHAUSTED;
  }
  memcpy(basic, firmware->basic.data, A64_BASIC_ROM_BYTES);
  memcpy(kernal, firmware->kernal.data, A64_KERNAL_ROM_BYTES);
  memcpy(character, firmware->character.data, A64_CHARACTER_ROM_BYTES);
  if (machine->bus.basic_rom != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.basic_rom);
  }
  if (machine->bus.kernal_rom != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.kernal_rom);
  }
  if (machine->bus.character_rom != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.character_rom);
  }
  machine->bus.basic_rom = basic;
  machine->bus.kernal_rom = kernal;
  machine->bus.character_rom = character;
  return a64_machine_reset(machine);
}

a64_status a64_machine_reset(a64_machine *machine) {
  if (machine == NULL) {
    return A64_INVALID_ARGUMENT;
  }
  if (machine->bus.basic_rom == NULL || machine->bus.kernal_rom == NULL ||
      machine->bus.character_rom == NULL) {
    return A64_NOT_LOADED;
  }
  memset(&machine->cpu, 0, sizeof(machine->cpu));
  machine->cpu.pc = (uint16_t)((uint16_t)bus_read(machine, UINT16_C(0xFFFC)) |
                               ((uint16_t)bus_read(machine,
                                                  UINT16_C(0xFFFD))
                                << 8U));
  machine->vic.border_color = 0U;
  machine->guest_cycles = 0U;
  machine->frame_cycle = 0U;
  clear_frame(machine);
  return A64_OK;
}

a64_status a64_machine_advance_cycles(a64_machine *machine,
                                      uint64_t guest_cycles) {
  uint64_t cycle;
  if (machine == NULL) {
    return A64_INVALID_ARGUMENT;
  }
  if (machine->bus.basic_rom == NULL || machine->bus.kernal_rom == NULL ||
      machine->bus.character_rom == NULL) {
    return A64_NOT_LOADED;
  }
  if (guest_cycles > (uint64_t)A64_PAL_CYCLES_PER_FRAME ||
      guest_cycles > UINT64_MAX - machine->guest_cycles) {
    return A64_LIMIT_EXCEEDED;
  }
  for (cycle = 0U; cycle < guest_cycles; ++cycle) {
    if (machine->frame_cycle == 0U && machine->guest_cycles != 0U) {
      clear_frame(machine);
    }
    if (machine->cpu.remaining_cycles == 0U) {
      cpu_execute_instruction(machine);
    }
    --machine->cpu.remaining_cycles;
    ++machine->guest_cycles;
    ++machine->frame_cycle;
    if (machine->frame_cycle == A64_PAL_CYCLES_PER_FRAME) {
      machine->frame_cycle = 0U;
    }
  }
  return A64_OK;
}

a64_status a64_machine_copy_frame_rgb24(const a64_machine *machine,
                                        uint8_t *destination,
                                        size_t capacity_bytes,
                                        size_t stride_bytes) {
  size_t row_bytes = (size_t)A64_FRAME_WIDTH * A64_RGB_BYTES_PER_PIXEL;
  size_t rows_before_last = (size_t)A64_FRAME_HEIGHT - 1U;
  size_t extent;
  size_t row;
  if (machine == NULL || destination == NULL) {
    return A64_INVALID_ARGUMENT;
  }
  if (machine->bus.basic_rom == NULL || machine->bus.kernal_rom == NULL ||
      machine->bus.character_rom == NULL) {
    return A64_NOT_LOADED;
  }
  if (stride_bytes < row_bytes ||
      (rows_before_last != 0U && stride_bytes > SIZE_MAX / rows_before_last)) {
    return A64_LIMIT_EXCEEDED;
  }
  extent = rows_before_last * stride_bytes;
  if (row_bytes > SIZE_MAX - extent) {
    return A64_LIMIT_EXCEEDED;
  }
  extent += row_bytes;
  if (capacity_bytes < extent) {
    return A64_LIMIT_EXCEEDED;
  }
  for (row = 0U; row < (size_t)A64_FRAME_HEIGHT; ++row) {
    memcpy(destination + row * stride_bytes,
           machine->vic.frame + row * row_bytes, row_bytes);
  }
  return A64_OK;
}

uint64_t a64_machine_guest_cycles(const a64_machine *machine) {
  return machine == NULL ? 0U : machine->guest_cycles;
}

uint64_t a64_machine_frame_count(const a64_machine *machine) {
  return machine == NULL
             ? 0U
             : machine->guest_cycles / (uint64_t)A64_PAL_CYCLES_PER_FRAME;
}
