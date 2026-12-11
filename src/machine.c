#include <admiral64/machine.h>

#include "machine_internal.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t A64_VIC_BAD_LINE_BA_FIRST = UINT32_C(12);
static const uint32_t A64_VIC_BAD_LINE_AEC_FIRST = UINT32_C(15);
static const uint32_t A64_VIC_BAD_LINE_LAST = UINT32_C(54);

#define A64_RGB_BYTES_PER_PIXEL ((size_t)3U)
#define A64_FRAME_RGB_BYTES \
  ((size_t)A64_FRAME_WIDTH * (size_t)A64_FRAME_HEIGHT * 3U)
#define CIA_ICR_TIMER_A UINT8_C(0x01)
#define CIA_ICR_TIMER_B UINT8_C(0x02)
#define VIC_IRQ_RASTER UINT8_C(0x01)

static const uint8_t c64_palette[16][3] = {
    {0x00U, 0x00U, 0x00U}, {0xFFU, 0xFFU, 0xFFU}, {0x88U, 0x00U, 0x00U},
    {0xAAU, 0xFFU, 0xEEU}, {0xCCU, 0x44U, 0xCCU}, {0x00U, 0xCCU, 0x55U},
    {0x00U, 0x00U, 0xAAU}, {0xEEU, 0xEEU, 0x77U}, {0xDDU, 0x88U, 0x55U},
    {0x66U, 0x44U, 0x00U}, {0xFFU, 0x77U, 0x77U}, {0x33U, 0x33U, 0x33U},
    {0x77U, 0x77U, 0x77U}, {0xAAU, 0xFFU, 0x66U}, {0x00U, 0x88U, 0xFFU},
    {0xBBU, 0xBBU, 0xBBU},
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

static void put_pixel(a64_machine *machine, uint32_t x, uint32_t y,
                      uint8_t color) {
  const size_t offset =
      ((size_t)y * (size_t)A64_FRAME_WIDTH + (size_t)x) * 3U;
  const uint8_t *rgb = c64_palette[color & UINT8_C(0x0F)];
  if (x < A64_FRAME_WIDTH && y < A64_FRAME_HEIGHT) {
    machine->vic.frame[offset] = rgb[0];
    machine->vic.frame[offset + 1U] = rgb[1];
    machine->vic.frame[offset + 2U] = rgb[2];
  }
}

static void paint_border(a64_machine *machine) {
  uint32_t x;
  uint32_t y;
  for (x = 0U; x < A64_FRAME_WIDTH; ++x) {
    put_pixel(machine, x, 0U, machine->vic.border_color);
    put_pixel(machine, x, A64_FRAME_HEIGHT - 1U, machine->vic.border_color);
  }
  for (y = 1U; y + 1U < A64_FRAME_HEIGHT; ++y) {
    put_pixel(machine, 0U, y, machine->vic.border_color);
    put_pixel(machine, A64_FRAME_WIDTH - 1U, y, machine->vic.border_color);
  }
}

static void recompute_irq(a64_machine *machine) {
  const uint8_t vic_pending = (uint8_t)(machine->vic.registers[0x19U] &
                                        machine->vic.registers[0x1AU] & 0x0FU);
  machine->irq_asserted =
      (uint8_t)(vic_pending != 0U || machine->cia1.irq != 0U);
}

static uint8_t cia_read(a64_machine *machine, a64_cia *cia, uint8_t reg) {
  reg &= UINT8_C(0x0F);
  if (reg == 4U) {
    return (uint8_t)cia->timer_a;
  }
  if (reg == 5U) {
    return (uint8_t)(cia->timer_a >> 8U);
  }
  if (reg == 6U) {
    return (uint8_t)cia->timer_b;
  }
  if (reg == 7U) {
    return (uint8_t)(cia->timer_b >> 8U);
  }
  if (reg == 13U) {
    const uint8_t result = (uint8_t)(cia->icr_flags |
                                     (cia->irq != 0U ? UINT8_C(0x80) : 0U));
    cia->icr_flags = 0U;
    cia->irq = 0U;
    recompute_irq(machine);
    return result;
  }
  return cia->registers[reg];
}

static void cia_write(a64_machine *machine, a64_cia *cia, uint8_t reg,
                      uint8_t value, int is_cia2) {
  reg &= UINT8_C(0x0F);
  if (reg == 4U) {
    cia->timer_a_latch =
        (uint16_t)((cia->timer_a_latch & UINT16_C(0xFF00)) | value);
  } else if (reg == 5U) {
    cia->timer_a_latch = (uint16_t)((cia->timer_a_latch & UINT16_C(0x00FF)) |
                                    ((uint16_t)value << 8U));
  } else if (reg == 6U) {
    cia->timer_b_latch =
        (uint16_t)((cia->timer_b_latch & UINT16_C(0xFF00)) | value);
  } else if (reg == 7U) {
    cia->timer_b_latch = (uint16_t)((cia->timer_b_latch & UINT16_C(0x00FF)) |
                                    ((uint16_t)value << 8U));
  } else if (reg == 13U) {
    if ((value & UINT8_C(0x80)) != 0U) {
      cia->icr_mask = (uint8_t)(cia->icr_mask | (value & UINT8_C(0x1F)));
    } else {
      cia->icr_mask = (uint8_t)(cia->icr_mask & (uint8_t)~value);
    }
    cia->irq = (uint8_t)((cia->icr_flags & cia->icr_mask) != 0U);
  } else {
    cia->registers[reg] = value;
    if (reg == 14U && (value & UINT8_C(0x10)) != 0U) {
      cia->timer_a = cia->timer_a_latch;
    }
    if (reg == 15U && (value & UINT8_C(0x10)) != 0U) {
      cia->timer_b = cia->timer_b_latch;
    }
  }
  if (is_cia2 != 0 && reg == 0U) {
    /* A CIA2 bank change alters only the VIC view, never the CPU map. */
    machine->vic.registers[0x3FU] = (uint8_t)(~value & UINT8_C(0x03));
  }
  recompute_irq(machine);
}

static uint8_t vic_register_read(a64_machine *machine, uint8_t reg) {
  if (reg == 0x11U) {
    return (uint8_t)((machine->vic.registers[reg] & UINT8_C(0x7F)) |
                     ((machine->vic.raster_line & UINT16_C(0x0100)) != 0U
                          ? UINT8_C(0x80)
                          : 0U));
  }
  if (reg == 0x12U) {
    return (uint8_t)machine->vic.raster_line;
  }
  if (reg == 0x19U) {
    const uint8_t flags = (uint8_t)(machine->vic.registers[reg] & 0x0FU);
    const uint8_t pending =
        (uint8_t)((flags & machine->vic.registers[0x1AU]) != 0U);
    return (uint8_t)(flags | (pending != 0U ? UINT8_C(0x80) : 0U));
  }
  return machine->vic.registers[reg];
}

static void vic_register_write(a64_machine *machine, uint8_t reg,
                               uint8_t value) {
  if (reg == 0x19U) {
    machine->vic.registers[reg] =
        (uint8_t)(machine->vic.registers[reg] & (uint8_t)~(value & 0x0FU));
  } else if (reg == 0x1AU) {
    machine->vic.registers[reg] = (uint8_t)(value & 0x0FU);
  } else {
    machine->vic.registers[reg] = value;
    if (reg == 0x20U) {
      machine->vic.border_color = (uint8_t)(value & UINT8_C(0x0F));
      paint_border(machine);
    } else if (reg == 0x21U) {
      machine->vic.background_color = (uint8_t)(value & UINT8_C(0x0F));
    }
  }
  recompute_irq(machine);
}

static int io_visible(const a64_machine *machine, uint16_t address) {
  const uint8_t loram = (uint8_t)(machine->bus.cpu_port_data & 1U);
  const uint8_t hiram = (uint8_t)((machine->bus.cpu_port_data >> 1U) & 1U);
  const uint8_t charen = (uint8_t)((machine->bus.cpu_port_data >> 2U) & 1U);
  (void)address;
  return (loram != 0U || hiram != 0U) && charen != 0U;
}

uint8_t a64_bus_read_cpu(a64_machine *machine, uint16_t address) {
  const uint8_t loram = (uint8_t)(machine->bus.cpu_port_data & 1U);
  const uint8_t hiram = (uint8_t)((machine->bus.cpu_port_data >> 1U) & 1U);
  const uint8_t charen = (uint8_t)((machine->bus.cpu_port_data >> 2U) & 1U);
  if (address == UINT16_C(0x0000)) {
    return machine->bus.cpu_port_ddr;
  }
  if (address == UINT16_C(0x0001)) {
    return (uint8_t)((machine->bus.cpu_port_data & machine->bus.cpu_port_ddr) |
                     (uint8_t)~machine->bus.cpu_port_ddr);
  }
  if (address >= UINT16_C(0xE000) && hiram != 0U &&
      machine->bus.kernal_rom != NULL) {
    return machine->bus.kernal_rom[(size_t)(address - UINT16_C(0xE000))];
  }
  if (address >= UINT16_C(0xA000) && address < UINT16_C(0xC000) &&
      loram != 0U && hiram != 0U && machine->bus.basic_rom != NULL) {
    return machine->bus.basic_rom[(size_t)(address - UINT16_C(0xA000))];
  }
  if (address >= UINT16_C(0xD000) && address < UINT16_C(0xE000) &&
      (loram != 0U || hiram != 0U)) {
    if (charen != 0U) {
      const uint16_t io = (uint16_t)(address & UINT16_C(0xFF00));
      if (address < UINT16_C(0xD400)) {
        return vic_register_read(machine, (uint8_t)(address & 0x3FU));
      }
      if (address < UINT16_C(0xD800)) {
        return machine->sid.registers[(size_t)(address - UINT16_C(0xD400)) & 31U];
      }
      if (address < UINT16_C(0xDC00)) {
        return (uint8_t)(machine->bus.color_ram[(size_t)(address -
                                                        UINT16_C(0xD800)) &
                                                 1023U] |
                         UINT8_C(0xF0));
      }
      if (address < UINT16_C(0xDD00)) {
        return cia_read(machine, &machine->cia1,
                        (uint8_t)(address & UINT16_C(0x000F)));
      }
      if (address < UINT16_C(0xDE00)) {
        return cia_read(machine, &machine->cia2,
                        (uint8_t)(address & UINT16_C(0x000F)));
      }
      (void)io;
      return machine->bus.ram[address];
    }
    if (machine->bus.character_rom != NULL) {
      return machine->bus.character_rom[(size_t)(address - UINT16_C(0xD000)) %
                                        A64_CHARACTER_ROM_BYTES];
    }
  }
  return machine->bus.ram[address];
}

void a64_bus_write_cpu(a64_machine *machine, uint16_t address, uint8_t value) {
  if (address == UINT16_C(0x0000)) {
    machine->bus.cpu_port_ddr = value;
    return;
  }
  if (address == UINT16_C(0x0001)) {
    machine->bus.cpu_port_data = value;
    return;
  }
  machine->bus.ram[address] = value;
  if (address >= UINT16_C(0xD000) && address < UINT16_C(0xE000) &&
      io_visible(machine, address)) {
    if (address < UINT16_C(0xD400)) {
      vic_register_write(machine, (uint8_t)(address & 0x3FU), value);
    } else if (address < UINT16_C(0xD800)) {
      const uint8_t reg = (uint8_t)((address - UINT16_C(0xD400)) & 31U);
      machine->sid.registers[reg] = value;
    } else if (address < UINT16_C(0xDC00)) {
      machine->bus.color_ram[(size_t)(address - UINT16_C(0xD800)) & 1023U] =
          (uint8_t)(value & UINT8_C(0x0F));
    } else if (address < UINT16_C(0xDD00)) {
      cia_write(machine, &machine->cia1,
                (uint8_t)(address & UINT16_C(0x000F)), value, 0);
    } else if (address < UINT16_C(0xDE00)) {
      cia_write(machine, &machine->cia2,
                (uint8_t)(address & UINT16_C(0x000F)), value, 1);
    }
  }
}

static uint8_t vic_read_address(a64_machine *machine, uint16_t address) {
  const uint8_t bank = machine->vic.registers[0x3FU];
  const uint16_t bank_base = (uint16_t)((uint16_t)bank << 14U);
  const uint16_t bank_offset = (uint16_t)(address - bank_base);
  if ((bank == 0U && bank_offset >= UINT16_C(0x1000) &&
       bank_offset < UINT16_C(0x2000)) ||
      (bank == 2U && bank_offset >= UINT16_C(0x1000) &&
       bank_offset < UINT16_C(0x2000))) {
    if (machine->bus.character_rom != NULL) {
      return machine->bus.character_rom[(size_t)(bank_offset & 0x0FFFU)];
    }
  }
  return machine->bus.ram[address];
}

uint8_t a64_bus_read_vic(a64_machine *machine, uint16_t address) {
  return vic_read_address(machine, address);
}

static int is_bad_line(uint16_t raster_line, uint8_t d011) {
  const uint8_t y_scroll = (uint8_t)(d011 & UINT8_C(0x07));
  return raster_line >= A64_DISPLAY_FIRST_RASTER && raster_line <= 248U &&
         ((raster_line & UINT16_C(0x0007)) == y_scroll);
}

static void render_character_column(a64_machine *machine, uint32_t x_column,
                                    uint32_t y_pixel) {
  const uint8_t glyph_row = (uint8_t)(y_pixel & 7U);
  const uint8_t code = machine->vic.matrix[x_column];
  const uint8_t color = machine->vic.matrix_color[x_column];
  const uint8_t bank = machine->vic.registers[0x3FU];
  const uint16_t bank_base = (uint16_t)((uint16_t)bank << 14U);
  const uint16_t charset_offset =
      (uint16_t)((uint16_t)(machine->vic.registers[0x18U] & 0x0EU) << 10U);
  const uint16_t glyph_address =
      (uint16_t)(bank_base + charset_offset + (uint16_t)code * 8U + glyph_row);
  const uint8_t bits = vic_read_address(machine, glyph_address);
  uint32_t bit;
  for (bit = 0U; bit < 8U; ++bit) {
    const uint8_t pixel_color =
        (bits & (uint8_t)(UINT8_C(0x80) >> bit)) != 0U
            ? color
            : machine->vic.background_color;
    put_pixel(machine, A64_DISPLAY_X + x_column * 8U + bit,
              A64_DISPLAY_Y + y_pixel, pixel_color);
  }
}

static uint8_t vic_cycle(a64_machine *machine, uint16_t raster_line,
                         uint32_t raster_cycle) {
  const int bad_line = is_bad_line(raster_line,
                                   machine->vic.registers[0x11U]);
  const uint8_t ba_low =
      (uint8_t)(bad_line != 0 &&
                raster_cycle >= A64_VIC_BAD_LINE_BA_FIRST &&
                raster_cycle <= A64_VIC_BAD_LINE_LAST);
  const uint8_t aec_low =
      (uint8_t)(bad_line != 0 &&
                raster_cycle >= A64_VIC_BAD_LINE_AEC_FIRST &&
                raster_cycle <= A64_VIC_BAD_LINE_LAST);
  if (aec_low != 0U) {
    const uint32_t column = raster_cycle - A64_VIC_BAD_LINE_AEC_FIRST;
    const uint32_t screen_base =
        (uint32_t)((machine->vic.registers[0x18U] & 0xF0U) << 6U);
    const uint8_t bank = machine->vic.registers[0x3FU];
    const uint32_t row = (uint32_t)(raster_line - A64_DISPLAY_FIRST_RASTER) / 8U;
    const uint16_t screen_address = (uint16_t)(((uint16_t)bank << 14U) +
                                               (uint16_t)screen_base +
                                               (uint16_t)(row * 40U + column));
    const uint8_t code = a64_bus_read_vic(machine, screen_address);
    machine->vic.matrix[column] = code;
    machine->vic.matrix_color[column] =
        (uint8_t)(machine->bus.color_ram[(size_t)(row * 40U + column) & 1023U] &
                  UINT8_C(0x0F));
    machine->current_trace.address = screen_address;
    machine->current_trace.value = code;
    machine->current_trace.owner = (uint8_t)A64_BUS_OWNER_VIC;
    machine->current_trace.requested_phase = (uint8_t)A64_CPU_PHASE_NONE;
  }
  if (raster_line >= A64_DISPLAY_FIRST_RASTER &&
      raster_line < A64_DISPLAY_FIRST_RASTER + A64_DISPLAY_HEIGHT &&
      raster_cycle >= A64_VIC_BAD_LINE_AEC_FIRST &&
      raster_cycle <= A64_VIC_BAD_LINE_LAST) {
    const uint32_t y = (uint32_t)(raster_line - A64_DISPLAY_FIRST_RASTER);
    render_character_column(machine,
                            raster_cycle - A64_VIC_BAD_LINE_AEC_FIRST, y);
  }
  return (uint8_t)((ba_low << 1U) | aec_low);
}

static void check_raster_irq(a64_machine *machine, uint16_t raster_line,
                             uint32_t raster_cycle) {
  const uint16_t compare =
      (uint16_t)(((uint16_t)(machine->vic.registers[0x11U] & UINT8_C(0x80))
                  << 1U) |
                 machine->vic.registers[0x12U]);
  const uint32_t compare_cycle = raster_line == 0U ? 2U : 1U;
  if (raster_line == compare && raster_cycle == compare_cycle) {
    machine->vic.registers[0x19U] =
        (uint8_t)(machine->vic.registers[0x19U] | VIC_IRQ_RASTER);
    machine->vic.raster_irq_latched = 1U;
    recompute_irq(machine);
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
  machine->trace_enabled = 1U;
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
  memset(machine->bus.ram, 0, sizeof(machine->bus.ram));
  memset(machine->bus.color_ram, 0, sizeof(machine->bus.color_ram));
  memset(&machine->vic, 0, sizeof(machine->vic));
  memset(&machine->cia1, 0, sizeof(machine->cia1));
  memset(&machine->cia2, 0, sizeof(machine->cia2));
  memset(&machine->sid, 0, sizeof(machine->sid));
  machine->bus.cpu_port_ddr = UINT8_C(0x2F);
  machine->bus.cpu_port_data = UINT8_C(0x37);
  machine->vic.registers[0x18U] = UINT8_C(0x14);
  machine->cia1.registers[0U] = UINT8_C(0xFF);
  machine->cia1.registers[1U] = UINT8_C(0xFF);
  machine->cia2.registers[0U] = UINT8_C(0x03);
  machine->vic.registers[0x3FU] = 0U;
  a64_cpu6510_reset(machine);
  machine->irq_asserted = 0U;
  machine->nmi_pending = 0U;
  machine->guest_cycles = 0U;
  machine->frame_cycle = 0U;
  machine->trace_count = 0U;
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
    const uint16_t raster_line =
        (uint16_t)(machine->frame_cycle / A64_PAL_CYCLES_PER_LINE);
    const uint32_t raster_cycle =
        machine->frame_cycle % A64_PAL_CYCLES_PER_LINE;
    uint8_t ownership;
    if (machine->frame_cycle == 0U && machine->guest_cycles != 0U) {
      clear_frame(machine);
      paint_border(machine);
      memset(machine->vic.matrix, 0, sizeof(machine->vic.matrix));
    }
    machine->vic.raster_line = raster_line;
    machine->current_trace = (a64_trace_event){
        .guest_cycle = machine->guest_cycles,
        .address = UINT16_C(0xFFFF),
        .owner = (uint8_t)A64_BUS_OWNER_NONE,
    };
    check_raster_irq(machine, raster_line, raster_cycle);
    ownership = vic_cycle(machine, raster_line, raster_cycle);
    machine->current_trace.ba_low = (uint8_t)((ownership >> 1U) & 1U);
    machine->current_trace.aec_low = (uint8_t)(ownership & 1U);
    machine->current_trace.irq_asserted = machine->irq_asserted;
    machine->current_trace.nmi_pending = machine->nmi_pending;
    a64_cpu6510_cycle(machine, machine->current_trace.ba_low,
                      machine->current_trace.aec_low);
    machine->current_trace.irq_asserted = machine->irq_asserted;
    machine->current_trace.nmi_pending = machine->nmi_pending;
    a64_machine_trace_commit(machine);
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
  const size_t row_bytes = (size_t)A64_FRAME_WIDTH * A64_RGB_BYTES_PER_PIXEL;
  const size_t rows_before_last = (size_t)A64_FRAME_HEIGHT - 1U;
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

void a64_cia_tick(a64_machine *machine) {
  (void)machine;
}

void a64_sid_tick(a64_machine *machine) {
  (void)machine;
}

void a64_machine_trace_commit(a64_machine *machine) {
  if (machine->trace_enabled != 0U &&
      machine->trace_count < (size_t)A64_TRACE_CAPACITY) {
    machine->trace[machine->trace_count++] = machine->current_trace;
  }
}

size_t a64_machine_test_trace_count(const a64_machine *machine) {
  return machine == NULL ? 0U : machine->trace_count;
}

int a64_machine_test_trace_get(const a64_machine *machine, size_t index,
                               a64_trace_event *out_event) {
  if (machine == NULL || out_event == NULL || index >= machine->trace_count) {
    return 0;
  }
  *out_event = machine->trace[index];
  return 1;
}
