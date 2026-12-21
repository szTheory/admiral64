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

/*
 * Palette provenance: generated, not transcribed. Each colour is a luma level
 * and a chroma phase, the two quantities that define a VIC-II colour, run
 * through the standard PAL YUV-to-RGB weights. The luma levels (1/32 of white)
 * and the 22.5 degree hue steps are facts about the chip, checked against
 * one published analysis (see the citations in RIGHTS.md); the saturation, the
 * weights' fixed-point form and every output
 * byte are produced by this code. tools/release/RIGHTS.md has the statement.
 */
static const uint8_t palette_luma[16] = {
    0U, 32U, 10U, 20U, 12U, 16U, 8U, 24U, 12U, 8U, 16U, 10U, 15U, 24U, 15U, 20U,
};
/* Hue sector k at 11.25 + 22.5 * k degrees, or 0xFF for the colours without chroma. */
static const uint8_t palette_hue[16] = {
    0xFFU, 0xFFU, 4U, 12U, 2U, 10U, 15U, 7U, 5U, 6U, 4U, 0xFFU, 0xFFU, 10U, 15U, 0xFFU,
};
/* 1024 * sin(k * 11.25 degrees) for k = 0..8; the other quadrants mirror it. */
static const int16_t palette_sine_quadrant[9] = {0,   200, 392, 569, 724,
                                                 851, 946, 1004, 1024};

/* Sine of `unit` eighths of a quarter turn, that is of unit * 11.25 degrees. */
static int32_t palette_sine(unsigned unit) {
  const unsigned k = unit & 31U;
  const unsigned quadrant = k / 8U;
  const unsigned offset = k % 8U;
  const int32_t value = quadrant % 2U == 0U
                            ? palette_sine_quadrant[offset]
                            : palette_sine_quadrant[8U - offset];
  return quadrant < 2U ? value : -value;
}

void a64_palette_rgb(unsigned color, uint8_t rgb[3]) {
  enum { SATURATION = 205 }; /* chroma amplitude, 0.2 of full scale, over 1024 */
  const unsigned index = color & 15U;
  const int32_t luma = (int32_t)palette_luma[index] * 32; /* 0..1024 */
  int32_t u = 0;
  int32_t v = 0;
  int32_t channel[3];
  if (palette_hue[index] != 0xFFU) {
    /* Sector k sits at 11.25 + 22.5 * k degrees: 2k + 1 units of 11.25. */
    const unsigned unit = 2U * palette_hue[index] + 1U;
    u = SATURATION * palette_sine(unit + 8U) / 1024; /* cosine */
    v = SATURATION * palette_sine(unit) / 1024;
  }
  /* R = Y + 1.140 V, G = Y - 0.395 U - 0.581 V, B = Y + 2.032 U */
  channel[0] = luma + (1167 * v) / 1024;
  channel[1] = luma - (404 * u) / 1024 - (595 * v) / 1024;
  channel[2] = luma + (2081 * u) / 1024;
  for (unsigned i = 0U; i < 3U; ++i) {
    const int32_t clamped =
        channel[i] < 0 ? 0 : (channel[i] > 1024 ? 1024 : channel[i]);
    rgb[i] = (uint8_t)((clamped * 255 + 512) / 1024);
  }
}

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
  const uint8_t *rgb = machine->palette[color & UINT8_C(0x0F)];
  if (x < A64_FRAME_WIDTH && y < A64_FRAME_HEIGHT) {
    machine->vic.frame[offset] = rgb[0];
    machine->vic.frame[offset + 1U] = rgb[1];
    machine->vic.frame[offset + 2U] = rgb[2];
  }
}

static void render_border_column(a64_machine *machine, uint32_t x,
                                 uint32_t y) {
  for (uint32_t bit = 0U; bit < 8U; ++bit) {
    put_pixel(machine, x + bit, y, machine->vic.border_color);
  }
}

static void recompute_irq(a64_machine *machine) {
  const uint8_t vic_pending = (uint8_t)(machine->vic.registers[0x19U] &
                                        machine->vic.registers[0x1AU] & 0x0FU);
  machine->irq_asserted =
      (uint8_t)(vic_pending != 0U || machine->cia1.irq != 0U);
}

static uint8_t cia_port_read(const a64_machine *machine, const a64_cia *cia,
                             uint8_t port) {
  const uint8_t data_reg = port == 0U ? 0U : 1U;
  const uint8_t ddr_reg = port == 0U ? 2U : 3U;
  const uint8_t other_data = port == 0U ? 1U : 0U;
  const uint8_t other_ddr = port == 0U ? 3U : 2U;
  const uint8_t latch = cia->registers[data_reg];
  const uint8_t ddr = cia->registers[ddr_reg];
  uint8_t pins = UINT8_C(0xFF);
  unsigned row;
  unsigned column;
  if (cia == &machine->cia1) {
    const uint8_t joystick = port == 0U ? machine->current_input.joystick_port2
                                        : machine->current_input.joystick_port1;
    pins = (uint8_t)(pins & (uint8_t)~(joystick & UINT8_C(0x1F)));
    if (port == 0U) {
      const uint8_t driven = cia->registers[other_data];
      const uint8_t driven_ddr = cia->registers[other_ddr];
      for (column = 0U; column < 8U; ++column) {
        if ((driven_ddr & (uint8_t)(1U << column)) != 0U &&
            (driven & (uint8_t)(1U << column)) == 0U) {
          for (row = 0U; row < 8U; ++row) {
            if ((machine->current_input.keyboard_rows[row] &
                 (uint8_t)(1U << column)) != 0U) {
              pins = (uint8_t)(pins & (uint8_t)~(uint8_t)(1U << row));
            }
          }
        }
      }
    } else {
      const uint8_t driven = cia->registers[other_data];
      const uint8_t driven_ddr = cia->registers[other_ddr];
      for (row = 0U; row < 8U; ++row) {
        if ((driven_ddr & (uint8_t)(1U << row)) != 0U &&
            (driven & (uint8_t)(1U << row)) == 0U) {
          pins = (uint8_t)(pins &
                           (uint8_t)~machine->current_input.keyboard_rows[row]);
        }
      }
    }
  }
  /* CIA port reads observe the pin level. An attached joystick or a closed
   * keyboard switch can pull a pin low even while the output latch is high. */
  return (uint8_t)(pins & (uint8_t)((latch & ddr) | (uint8_t)~ddr));
}

static uint8_t cia_read(a64_machine *machine, a64_cia *cia, uint8_t reg) {
  reg &= UINT8_C(0x0F);
  if (reg == 0U) {
    return cia_port_read(machine, cia, 0U);
  }
  if (reg == 1U) {
    return cia_port_read(machine, cia, 1U);
  }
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
  const uint8_t previous_irq = cia->irq;
  reg &= UINT8_C(0x0F);
  if (reg == 4U) {
    cia->timer_a_latch =
        (uint16_t)((cia->timer_a_latch & UINT16_C(0xFF00)) | value);
  } else if (reg == 5U) {
    cia->timer_a_latch = (uint16_t)((cia->timer_a_latch & UINT16_C(0x00FF)) |
                                    ((uint16_t)value << 8U));
    if ((cia->registers[14U] & 1U) == 0U) {
      cia->timer_a = cia->timer_a_latch;
    }
  } else if (reg == 6U) {
    cia->timer_b_latch =
        (uint16_t)((cia->timer_b_latch & UINT16_C(0xFF00)) | value);
  } else if (reg == 7U) {
    cia->timer_b_latch = (uint16_t)((cia->timer_b_latch & UINT16_C(0x00FF)) |
                                    ((uint16_t)value << 8U));
    if ((cia->registers[15U] & 1U) == 0U) {
      cia->timer_b = cia->timer_b_latch;
    }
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
      cia->registers[14U] = (uint8_t)(value & (uint8_t)~UINT8_C(0x10));
    }
    if (reg == 15U && (value & UINT8_C(0x10)) != 0U) {
      cia->timer_b = cia->timer_b_latch;
      cia->registers[15U] = (uint8_t)(value & (uint8_t)~UINT8_C(0x10));
    }
  }
  if (is_cia2 != 0 && (reg == 0U || reg == 2U)) {
    machine->vic.bank =
        (uint8_t)(~cia_port_read(machine, cia, 0U) & UINT8_C(0x03));
  }
  recompute_irq(machine);
  if (is_cia2 != 0 && previous_irq == 0U && cia->irq != 0U) {
    machine->nmi_pending = 1U;
  }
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
  if (reg == 0x1EU) {
    /* Sprite-sprite collisions accumulate until the guest reads them. */
    const uint8_t collisions = machine->vic.registers[reg];
    machine->vic.registers[reg] = 0U;
    return collisions;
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
  } else if (reg != 0x1EU) { /* The collision latch is read-only. */
    machine->vic.registers[reg] = value;
    if (reg == 0x20U) {
      machine->vic.border_color = (uint8_t)(value & UINT8_C(0x0F));
    } else if (reg == 0x21U) {
      machine->vic.background_color = (uint8_t)(value & UINT8_C(0x0F));
    }
  }
  recompute_irq(machine);
}

static uint8_t cpu_port_pins(const a64_bus *bus) {
  return (uint8_t)(bus->cpu_port_data | (uint8_t)~bus->cpu_port_ddr);
}

static uint8_t read_io_region(a64_machine *machine, uint16_t address) {
  if (address < UINT16_C(0xD400)) {
    return vic_register_read(machine, (uint8_t)(address & 0x3FU));
  }
  if (address < UINT16_C(0xD800)) {
    return a64_sid_read(machine,
                        (uint8_t)((address - UINT16_C(0xD400)) & 31U));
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
  return UINT8_C(0xFF);
}

/* The project's bank mask: the largest all-ones value below the next power of
 * two. 3 banks give 3 (so a write of 3 selects index 3, not bank 0), 2 give 1,
 * 5 give 7 and 64 give 63. A modulo would wrap a write of 3 back to bank 0.
 * VICE's Ocean io1_mask = (rom_size >> 13) - 1 equals this mask only for
 * power-of-two counts, which is what the corpus has; a non-power-of-two count
 * would diverge, so the 3-bank rule is this machine's declared rule, not a
 * VICE claim. */
static size_t cartridge_bank_mask(size_t count) {
  size_t mask = 0U;
  while (mask + 1U < count) {
    mask = mask * 2U + 1U;
  }
  return mask;
}

/* Defined with the boot validator below; declared here because the read and
 * write paths gate on the banked layouts. */
static int cartridge_layout_is_banked(a64_cartridge_layout layout);

/* Required-high gate: a 1 bit means the window requires that $01 line high; a
 * 0 bit is a don't-care. */
static int cartridge_gate_satisfied(const a64_cartridge_gate *gate,
                                    uint8_t loram, uint8_t hiram,
                                    uint8_t charen) {
  return (gate->loram == 0U || loram != 0U) &&
         (gate->hiram == 0U || hiram != 0U) &&
         (gate->charen == 0U || charen != 0U);
}

/* Bus-level latch: called for every access that reaches a visible banked
 * window, including CPU dummy reads, because the CPU phase is not part of the
 * bus contract. A real mapper sees the bus cycle, so a dummy read latches too. */
static void cartridge_apply_latch(a64_bus *bus, uint16_t address, uint8_t value,
                                  int is_write) {
  const a64_cartridge_descriptor *descriptor = &bus->cartridge_descriptor;
  size_t source;
  size_t selected;

  /* GS3's read side effect: a visible I/O-1 read clears the selected bank to 0
   * and re-applies the 8K window. It is limited to the declared latch range,
   * so a ROML read at $8000-$9FFF never resets, and it fires only on the read
   * path the caller already gated on the visible $01 state. */
  if (!is_write && descriptor->io_read_resets_bank != 0U &&
      descriptor->latch_space == A64_CARTRIDGE_LATCH_SPACE_IO1 &&
      address >= descriptor->latch_first &&
      address <= descriptor->latch_last) {
    bus->cartridge_bank_selected = 0U;
    return;
  }
  switch (descriptor->latch_trigger) {
    case A64_CARTRIDGE_LATCH_WRITE_VALUE:
    case A64_CARTRIDGE_LATCH_WRITE_ADDRESS:
      if (!is_write) {
        return;
      }
      break;
    case A64_CARTRIDGE_LATCH_READ_ADDRESS:
      if (is_write) {
        return;
      }
      break;
    case A64_CARTRIDGE_LATCH_NONE:
    default:
      return;
  }
  if (address < descriptor->latch_first || address > descriptor->latch_last) {
    return;
  }
  source = descriptor->latch_trigger == A64_CARTRIDGE_LATCH_WRITE_VALUE
               ? (size_t)value
               : (size_t)address;
  if (descriptor->select == A64_CARTRIDGE_SELECT_ADDRESS_BIT) {
    selected = ((size_t)address >> descriptor->select_bit) & 1U;
  } else {
    selected = source & cartridge_bank_mask(bus->cartridge_bank_count);
  }
  if (descriptor->window == A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH) {
    bus->cartridge_romh_selected = selected;
  } else {
    bus->cartridge_bank_selected = selected;
  }
}

/* A banked ROML read: Zaxxon serves its fixed mirrored ROML; the others serve
 * the selected bank. An out-of-range selection reads open bus, never indexes
 * the bank block. */
static uint8_t banked_roml_byte(const a64_machine *machine,
                                const a64_cartridge_descriptor *descriptor,
                                uint16_t address) {
  size_t selected;
  if (descriptor->window == A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH) {
    return machine->bus.roml[(size_t)(address - UINT16_C(0x8000))];
  }
  selected = machine->bus.cartridge_bank_selected;
  if (selected < machine->bus.cartridge_bank_count) {
    return machine->bus.cartridge_banks[selected * A64_ROML_ROM_BYTES +
                                        (size_t)(address - UINT16_C(0x8000))];
  }
  return UINT8_C(0xFF);
}

/* A banked ROMH read: Ocean mirrors the selected bank, Zaxxon serves the bank
 * selected by the ROML read address, and an out-of-range selection reads $FF. */
static uint8_t banked_romh_byte(const a64_machine *machine,
                                const a64_cartridge_descriptor *descriptor,
                                uint16_t address) {
  const size_t selected =
      descriptor->window == A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH
          ? machine->bus.cartridge_romh_selected
          : machine->bus.cartridge_bank_selected;
  if (selected < machine->bus.cartridge_bank_count) {
    return machine->bus.cartridge_banks[selected * A64_ROML_ROM_BYTES +
                                        (size_t)(address - UINT16_C(0xA000))];
  }
  return UINT8_C(0xFF);
}

const uint8_t *a64_bus_cartridge_last_bank(const a64_bus *bus) {
  if (bus == NULL || bus->cartridge_bank_count == 0U) {
    return NULL;
  }
  return bus->cartridge_banks + (bus->cartridge_bank_count - 1U) * A64_ROML_ROM_BYTES;
}

uint8_t a64_bus_read_cpu(a64_machine *machine, uint16_t address) {
  const uint8_t port = cpu_port_pins(&machine->bus);
  const uint8_t loram = (uint8_t)(port & 1U);
  const uint8_t hiram = (uint8_t)(port & 2U);
  const uint8_t charen = (uint8_t)(port & 4U);
  if (address == UINT16_C(0x0000)) {
    return machine->bus.cpu_port_ddr;
  }
  if (address == UINT16_C(0x0001)) {
    return port;
  }
  if (machine->bus.cartridge_present != 0U &&
      machine->bus.cartridge_layout == A64_CARTRIDGE_LAYOUT_ULTIMAX) {
    /* Ultimax ignores LORAM, HIRAM and CHAREN: ROML owns $8000-$9FFF,
     * ROMH owns $E000-$FFFF, I/O answers for every $01 value, and
     * $A000-$BFFF is open bus (never ROMH, never BASIC). */
    if (address >= UINT16_C(0x8000) && address < UINT16_C(0xA000)) {
      if (machine->bus.roml != NULL) {
        return machine->bus.roml[address - UINT16_C(0x8000)];
      }
    } else if (address >= UINT16_C(0xE000)) {
      if (machine->bus.romh != NULL) {
        return machine->bus.romh[(size_t)(address - UINT16_C(0xE000))];
      }
    } else if (address >= UINT16_C(0xD000) && address < UINT16_C(0xE000)) {
      return read_io_region(machine, address);
    }
    return machine->bus.ram[address];
  }
  if (machine->bus.cartridge_present != 0U &&
      machine->bus.cartridge_layout == A64_CARTRIDGE_LAYOUT_MAGIC_DESK) {
    /* Magic Desk maps only $8000-$9FFF: the selected bank answers there and
     * $A000-$BFFF stays BASIC, as the pinned capture shows. The latch is
     * write-only, so $DE00-$DFFF falls through to the I/O open bus. LORAM and
     * HIRAM still gate the cartridge, exactly as on the normal ROML route: a
     * $01 write that deselects both exposes RAM at $8000, which the committed
     * 8 KiB and 16 KiB capture tables show (ROML answers only for $01 values
     * 3 and 7) and a fresh VICE 3.9 type-19 probe confirms. */
    if (address >= UINT16_C(0x8000) && address < UINT16_C(0xA000) &&
        loram != 0U && hiram != 0U) {
      const size_t selected = machine->bus.cartridge_bank_selected;
      if (selected < machine->bus.cartridge_bank_count) {
        return machine->bus.cartridge_banks[selected * A64_ROML_ROM_BYTES +
                                            (size_t)(address -
                                                     UINT16_C(0x8000))];
      }
      return UINT8_C(0xFF);
    }
  }
  if (machine->bus.cartridge_present != 0U &&
      cartridge_layout_is_banked(machine->bus.cartridge_layout)) {
    const a64_cartridge_descriptor *descriptor =
        &machine->bus.cartridge_descriptor;
    if (address >= UINT16_C(0x8000) && address < UINT16_C(0xA000) &&
        cartridge_gate_satisfied(&descriptor->roml_gate, loram, hiram,
                                 charen)) {
      /* The read latch fires before byte selection: Dinamic's I/O read below
       * still returns open bus, and Zaxxon returns the ROML mirror byte. */
      cartridge_apply_latch(&machine->bus, address, 0U, 0);
      return banked_roml_byte(machine, descriptor, address);
    }
    if (address >= UINT16_C(0xA000) && address < UINT16_C(0xC000) &&
        descriptor->window != A64_CARTRIDGE_WINDOW_ROML_ONLY &&
        cartridge_gate_satisfied(&descriptor->romh_gate, loram, hiram,
                                 charen)) {
      return banked_romh_byte(machine, descriptor, address);
    }
  }
  if (address >= UINT16_C(0x8000) && address < UINT16_C(0xA000) &&
      loram != 0U && hiram != 0U && machine->bus.roml != NULL) {
    return machine->bus.roml[address - UINT16_C(0x8000)];
  }
  if (address >= UINT16_C(0xE000) && hiram != 0U &&
      machine->bus.kernal_rom != NULL) {
    return machine->bus.kernal_rom[(size_t)(address - UINT16_C(0xE000))];
  }
  if (address >= UINT16_C(0xA000) && address < UINT16_C(0xC000) &&
      machine->bus.romh != NULL && hiram != 0U) {
    /* Normal 16 KiB cartridge: ROMH answers with HIRAM alone; LORAM and
     * CHAREN do not matter. The 8 KiB route owns no ROMH, so this branch is
     * skipped and the BASIC read below stays byte-identical. */
    return machine->bus.romh[(size_t)(address - UINT16_C(0xA000))];
  }
  if (address >= UINT16_C(0xA000) && address < UINT16_C(0xC000) &&
      loram != 0U && hiram != 0U && machine->bus.basic_rom != NULL) {
    return machine->bus.basic_rom[(size_t)(address - UINT16_C(0xA000))];
  }
  if (address >= UINT16_C(0xD000) && address < UINT16_C(0xE000) &&
      (loram != 0U || hiram != 0U)) {
    if (charen != 0U) {
      if (machine->bus.cartridge_present != 0U &&
          cartridge_layout_is_banked(machine->bus.cartridge_layout)) {
        cartridge_apply_latch(&machine->bus, address, 0U, 0);
      }
      return read_io_region(machine, address);
    }
    if (machine->bus.character_rom != NULL) {
      return machine->bus.character_rom[(size_t)(address - UINT16_C(0xD000)) %
                                        A64_CHARACTER_ROM_BYTES];
    }
  }
  return machine->bus.ram[address];
}

void a64_bus_write_cpu(a64_machine *machine, uint16_t address, uint8_t value) {
  const uint8_t port = cpu_port_pins(&machine->bus);
  const int ultimax =
      machine->bus.cartridge_present != 0U &&
      machine->bus.cartridge_layout == A64_CARTRIDGE_LAYOUT_ULTIMAX;
  if (address == UINT16_C(0x0000)) {
    machine->bus.cpu_port_ddr = value;
    return;
  }
  if (address == UINT16_C(0x0001)) {
    machine->bus.cpu_port_data = value;
    return;
  }
  if (address >= UINT16_C(0xD000) && address < UINT16_C(0xE000) &&
      (ultimax || ((port & 3U) != 0U && (port & 4U) != 0U))) {
    if (address < UINT16_C(0xD400)) {
      vic_register_write(machine, (uint8_t)(address & 0x3FU), value);
    } else if (address < UINT16_C(0xD800)) {
      const uint8_t reg = (uint8_t)((address - UINT16_C(0xD400)) & 31U);
      a64_sid_write(machine, reg, value);
    } else if (address < UINT16_C(0xDC00)) {
      machine->bus.color_ram[(size_t)(address - UINT16_C(0xD800)) & 1023U] =
          (uint8_t)(value & UINT8_C(0x0F));
    } else if (address < UINT16_C(0xDD00)) {
      cia_write(machine, &machine->cia1,
                (uint8_t)(address & UINT16_C(0x000F)), value, 0);
    } else if (address < UINT16_C(0xDE00)) {
      cia_write(machine, &machine->cia2,
                (uint8_t)(address & UINT16_C(0x000F)), value, 1);
    } else if (machine->bus.cartridge_present != 0U &&
               machine->bus.cartridge_layout ==
                   A64_CARTRIDGE_LAYOUT_MAGIC_DESK) {
      machine->bus.cartridge_bank_selected = (size_t)value & cartridge_bank_mask(machine->bus.cartridge_bank_count);
    } else if (machine->bus.cartridge_present != 0U &&
               cartridge_layout_is_banked(machine->bus.cartridge_layout)) {
      cartridge_apply_latch(&machine->bus, address, value, 1);
    }
    return;
  }
  machine->bus.ram[address] = value;
}

static uint8_t vic_read_address(a64_machine *machine, uint16_t address) {
  const uint8_t bank = machine->vic.bank;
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

static int is_bad_line(uint16_t raster_line, uint8_t den_latched, uint8_t d011) {
  const uint8_t y_scroll = (uint8_t)(d011 & UINT8_C(0x07));
  /* Badline DMA follows the display-enable bit latched once per frame. */
  return den_latched != 0U &&
         raster_line >= A64_VIC_FIRST_MATRIX_LINE &&
         raster_line <= A64_VIC_LAST_MATRIX_LINE &&
         ((raster_line & UINT16_C(0x0007)) == y_scroll);
}

static void render_character_column(a64_machine *machine, uint32_t x_column,
                                    uint16_t raster_line) {
  const uint32_t first_row_line =
      A64_VIC_FIRST_MATRIX_LINE + (machine->vic.registers[0x11U] & 7U);
  /* Window lines before or after the 25 matrix rows show background. */
  const int in_rows = raster_line >= first_row_line &&
                      raster_line < first_row_line + A64_DISPLAY_HEIGHT;
  const uint8_t glyph_row =
      (uint8_t)((raster_line - first_row_line) & UINT32_C(0x07));
  const uint8_t code = machine->vic.matrix[x_column];
  const uint8_t color = machine->vic.matrix_color[x_column];
  const uint8_t bank = machine->vic.bank;
  const uint16_t bank_base = (uint16_t)((uint16_t)bank << 14U);
  const uint16_t charset_offset =
      (uint16_t)((uint16_t)(machine->vic.registers[0x18U] & 0x0EU) << 10U);
  const uint16_t glyph_address =
      (uint16_t)(bank_base + charset_offset + (uint16_t)code * 8U + glyph_row);
  const uint8_t bits =
      in_rows ? vic_read_address(machine, glyph_address) : UINT8_C(0);
  uint32_t bit;
  for (bit = 0U; bit < 8U; ++bit) {
    const uint8_t pixel_color =
        (bits & (uint8_t)(UINT8_C(0x80) >> bit)) != 0U
            ? color
            : machine->vic.background_color;
    put_pixel(machine, A64_DISPLAY_X + x_column * 8U + bit,
              A64_DISPLAY_Y + raster_line - A64_DISPLAY_FIRST_RASTER, pixel_color);
  }
}

static void render_sprite_column(a64_machine *machine, uint32_t x_column,
                                 uint32_t y_pixel) {
  const uint8_t *registers = machine->vic.registers;
  /* Compose unexpanded, single-color sprites in front of character pixels.
   * The existing PAL bus schedule still covers character fetches only. */
  const uint8_t shown = (uint8_t)(machine->vic.sprite_active &
      ~(registers[0x17U] | registers[0x1BU] | registers[0x1CU] |
        registers[0x1DU]));
  if (shown == 0U) {
    return;
  }

  const uint32_t column_x = x_column * 8U;
  const uint32_t vic_x = column_x + 24U; /* Left edge in VIC sprite coordinates. */
  const uint16_t bank_base = (uint16_t)((uint16_t)machine->vic.bank << 14U);
  const uint16_t pointers =
      (uint16_t)(bank_base + ((registers[0x18U] & 0xF0U) << 6U) + 0x03F8U);

  uint8_t opaque[8] = {0}; /* Sprites with an opaque pixel at each position. */

  /* Lower-numbered sprites cover higher-numbered sprites at opaque pixels. */
  for (unsigned index = 8U; index > 0U; --index) {
    const unsigned sprite = index - 1U;
    const unsigned mask = 1U << sprite;
    if ((shown & mask) == 0U) {
      continue;
    }
    const uint32_t sprite_x = registers[2U * sprite] +
        ((registers[0x10U] & mask) != 0U ? 256U : 0U);
    const uint32_t row = machine->vic.sprite_row[sprite];
    if (sprite_x >= vic_x + 8U || vic_x >= sprite_x + 24U) {
      continue;
    }
    const uint8_t pointer =
        vic_read_address(machine, (uint16_t)(pointers + sprite));
    const uint16_t address = (uint16_t)(bank_base + pointer * 64U + row * 3U);
    const uint32_t bits =
        ((uint32_t)vic_read_address(machine, address) << 16U) |
        ((uint32_t)vic_read_address(machine, (uint16_t)(address + 1U)) << 8U) |
        vic_read_address(machine, (uint16_t)(address + 2U));
    for (uint32_t bit = 0U; bit < 8U; ++bit) {
      const uint32_t sprite_bit = vic_x + bit - sprite_x;
      if (sprite_bit < 24U && (bits & (UINT32_C(0x800000) >> sprite_bit)) != 0U) {
        put_pixel(machine, A64_DISPLAY_X + column_x + bit,
                  A64_DISPLAY_Y + y_pixel, registers[0x27U + sprite]);
        opaque[bit] = (uint8_t)(opaque[bit] | mask);
      }
    }
  }
  /* Collisions are detected only for the sprites and pixels composed here.
   * The collision interrupt is not raised. */
  for (uint32_t bit = 0U; bit < 8U; ++bit) {
    if ((opaque[bit] & (uint8_t)(opaque[bit] - 1U)) != 0U) {
      machine->vic.registers[0x1EU] =
          (uint8_t)(machine->vic.registers[0x1EU] | opaque[bit]);
    }
  }
}

/* Runs once a line, after the display columns. A sprite starts only if it is
 * enabled while the raster matches its Y, shows its first row on the next line
 * and then counts 21 rows, whatever Y and the enable bit say meanwhile. */
static void step_sprites(a64_vic *vic, uint16_t raster_line) {
  for (unsigned sprite = 0U; sprite < 8U; ++sprite) {
    const uint8_t mask = (uint8_t)(1U << sprite);
    if ((vic->sprite_active & mask) != 0U && ++vic->sprite_row[sprite] >= 21U) {
      vic->sprite_active = (uint8_t)(vic->sprite_active & ~mask);
    }
    if ((vic->sprite_active & mask) == 0U &&
        (vic->registers[0x15U] & mask) != 0U &&
        vic->registers[2U * sprite + 1U] == (uint8_t)raster_line) {
      vic->sprite_active = (uint8_t)(vic->sprite_active | mask);
      vic->sprite_row[sprite] = 0U;
    }
  }
}

static uint8_t vic_cycle(a64_machine *machine, uint16_t raster_line,
                         uint32_t raster_cycle, uint8_t *sprite_dma_out) {
  const uint32_t first_crop_line =
      A64_DISPLAY_FIRST_RASTER - A64_DISPLAY_Y;
  const uint32_t first_crop_cycle =
      A64_VIC_BAD_LINE_AEC_FIRST - A64_DISPLAY_X / 8U;
  /* DEN has exactly one sample point per frame: raster cycle 1 of line $30.
   * Sampling a single fixed cycle makes a bad line all-or-nothing — a write
   * later on line $30 cannot open a partial window or affect this frame — and
   * every later line reads the latch, so a mid-frame $D011 change cannot
   * re-gate bad lines until the next frame. */
  if (raster_line == UINT16_C(0x0030) && raster_cycle == UINT16_C(1) &&
      (machine->vic.registers[0x11U] & UINT8_C(0x10)) != 0U) {
    machine->vic.den_latched = 1U;
  }
  const int bad_line = is_bad_line(raster_line, machine->vic.den_latched,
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
    const uint8_t bank = machine->vic.bank;
    const uint32_t row = (uint32_t)(raster_line - A64_VIC_FIRST_MATRIX_LINE) / 8U;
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
    const uint32_t column = raster_cycle - A64_VIC_BAD_LINE_AEC_FIRST;
    render_character_column(machine, column, raster_line);
    render_sprite_column(machine, column, y);
  } else if (raster_line >= first_crop_line &&
             raster_line < first_crop_line + A64_FRAME_HEIGHT &&
             raster_cycle >= first_crop_cycle &&
             raster_cycle < first_crop_cycle + A64_FRAME_WIDTH / 8U) {
    render_border_column(machine, (raster_cycle - first_crop_cycle) * 8U,
                         raster_line - first_crop_line);
  }
  if (raster_cycle == A64_VIC_BAD_LINE_LAST + 1U) {
    step_sprites(&machine->vic, raster_line);
  }
  /* Sprite DMA steals cycles through the same arbiter as bad lines. Each
   * active sprite opens a five-cycle BA/AEC window. The window base
   * p = (57 + 2n) mod 63 with a three-cycle lead: BA and AEC are low for the
   * whole window at (p-3 .. p+1) mod 63. Candidate B calibration accepts AEC
   * over the full window (187/439 vs the fresh 189/442), which is within three
   * cycles of the pinned reference; the narrow AEC shape measured 167/419 and
   * was rejected. Modulo arithmetic lets sprite 3 (p = 0) cross cycle 62 to
   * cycle 0 without a special case. Gate on the run state, never $D015. */
  {
    uint8_t ba = ba_low;
    uint8_t aec = aec_low;
    uint8_t sprite_dma = 0U;
    for (unsigned n = 0U; n < 8U; ++n) {
      if ((machine->vic.sprite_active & (uint8_t)(1U << n)) == 0U) {
        continue;
      }
      const uint32_t p = (57U + 2U * n) % 63U;
      const uint32_t d = (raster_cycle + 63U - p + 3U) % 63U; /* 0 = BA first */
      if (d < 5U) {
        ba = 1U;
        aec = 1U;
        sprite_dma = (uint8_t)(sprite_dma | (1U << n));
      }
    }
    *sprite_dma_out = sprite_dma;
    return (uint8_t)((ba << 1U) | aec);
  }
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

static void set_firmware_diagnostic(a64_firmware_diagnostic *out_diagnostic,
                                    a64_firmware_role role,
                                    a64_firmware_issue issue) {
  if (out_diagnostic != NULL) {
    *out_diagnostic = (a64_firmware_diagnostic){.role = role,
                                                 .issue = issue};
  }
}

static a64_status load_firmware_internal(a64_machine *machine,
                                         const a64_firmware_set *firmware,
                                         a64_firmware_role *out_failed_role) {
  uint8_t *basic;
  uint8_t *kernal;
  uint8_t *character;
  if (out_failed_role != NULL) {
    *out_failed_role = A64_FIRMWARE_ROLE_NONE;
  }
  if (machine == NULL || firmware == NULL ||
      !valid_span(&firmware->basic, A64_BASIC_ROM_BYTES) ||
      !valid_span(&firmware->kernal, A64_KERNAL_ROM_BYTES) ||
      !valid_span(&firmware->character, A64_CHARACTER_ROM_BYTES)) {
    return A64_INVALID_ARGUMENT;
  }
  basic = machine->allocate(machine->allocator_context, A64_BASIC_ROM_BYTES);
  if (basic == NULL) {
    if (out_failed_role != NULL) {
      *out_failed_role = A64_FIRMWARE_ROLE_BASIC;
    }
    return A64_RESOURCE_EXHAUSTED;
  }
  kernal = machine->allocate(machine->allocator_context, A64_KERNAL_ROM_BYTES);
  if (kernal == NULL) {
    machine->deallocate(machine->allocator_context, basic);
    if (out_failed_role != NULL) {
      *out_failed_role = A64_FIRMWARE_ROLE_KERNAL;
    }
    return A64_RESOURCE_EXHAUSTED;
  }
  character =
      machine->allocate(machine->allocator_context, A64_CHARACTER_ROM_BYTES);
  if (character == NULL) {
    machine->deallocate(machine->allocator_context, kernal);
    machine->deallocate(machine->allocator_context, basic);
    if (out_failed_role != NULL) {
      *out_failed_role = A64_FIRMWARE_ROLE_CHARACTER;
    }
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

static int find_ready_text(a64_machine *machine, uint16_t *out_row,
                           uint16_t *out_column) {
  static const uint8_t ready_codes[6] = {18U, 5U, 1U, 4U, 25U, 46U};
  const uint16_t bank_base = (uint16_t)((uint16_t)machine->vic.bank << 14U);
  const uint16_t screen_base =
      (uint16_t)((uint16_t)(machine->vic.registers[0x18U] & 0xF0U) << 6U);
  unsigned cell;
  for (cell = 0U; cell + 6U <= 1000U; ++cell) {
    const unsigned column = cell % 40U;
    unsigned index;
    if (column + 6U > 40U) {
      continue;
    }
    for (index = 0U; index < 6U; ++index) {
      const uint16_t address =
          (uint16_t)(bank_base + screen_base + (uint16_t)(cell + index));
      if (a64_bus_read_vic(machine, address) != ready_codes[index]) {
        break;
      }
    }
    if (index == 6U) {
      *out_row = (uint16_t)(cell / 40U);
      *out_column = (uint16_t)column;
      return 1;
    }
  }
  return 0;
}

static int ready_glyphs_are_visible(a64_machine *machine, uint16_t row,
                                    uint16_t column) {
  unsigned index;
  for (index = 0U; index < 6U; ++index) {
    const size_t cell = (size_t)row * 40U + (size_t)column + index;
    const uint16_t bank_base = (uint16_t)((uint16_t)machine->vic.bank << 14U);
    const uint16_t screen_base =
        (uint16_t)((uint16_t)(machine->vic.registers[0x18U] & 0xF0U) << 6U);
    const uint8_t code = a64_bus_read_vic(
        machine, (uint16_t)(bank_base + screen_base + (uint16_t)cell));
    const uint8_t color =
        (uint8_t)(machine->bus.color_ram[cell & 1023U] & UINT8_C(0x0F));
    const uint8_t background = machine->vic.background_color;
    const uint8_t y_scroll =
        (uint8_t)(machine->vic.registers[0x11U] & UINT8_C(0x07));
    unsigned glyph_y;
    int found_foreground = 0;
    if (color == background) {
      return 0;
    }
    for (glyph_y = 0U; glyph_y < 8U; ++glyph_y) {
      const uint8_t bits = machine->bus.character_rom[(size_t)code * 8U + glyph_y];
      unsigned glyph_x;
      for (glyph_x = 0U; glyph_x < 8U; ++glyph_x) {
        const uint32_t x = A64_DISPLAY_X +
                           ((uint32_t)column + index) * 8U + glyph_x;
        const uint32_t y = a64_text_row_frame_y(row, y_scroll) + glyph_y;
        const size_t pixel =
            ((size_t)y * (size_t)A64_FRAME_WIDTH + (size_t)x) * 3U;
        const uint8_t *expected = machine->palette[color];
        if ((bits & (uint8_t)(UINT8_C(0x80) >> glyph_x)) != 0U &&
            x < A64_FRAME_WIDTH && y < A64_FRAME_HEIGHT &&
            memcmp(machine->vic.frame + pixel, expected, 3U) == 0) {
          found_foreground = 1;
          break;
        }
      }
      if (found_foreground != 0) {
        break;
      }
    }
    if (found_foreground == 0) {
      return 0;
    }
  }
  return 1;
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
  for (unsigned color = 0U; color < 16U; ++color) {
    a64_palette_rgb(color, machine->palette[color]);
  }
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
  if (machine->bus.roml != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.roml);
  }
  if (machine->bus.romh != NULL) {
    machine->deallocate(machine->allocator_context, machine->bus.romh);
  }
  if (machine->bus.cartridge_banks != NULL) {
    machine->deallocate(machine->allocator_context,
                        machine->bus.cartridge_banks);
  }
  machine->deallocate(machine->allocator_context, machine);
  *owned_machine = NULL;
}

a64_status a64_machine_load_firmware(a64_machine *machine,
                                     const a64_firmware_set *firmware) {
  return load_firmware_internal(machine, firmware, NULL);
}

static a64_status create_boot_candidate(
    a64_machine **owned_machine, const a64_firmware_set *firmware,
    const a64_cartridge_image *image, a64_machine **out_candidate,
    a64_firmware_diagnostic *out_diagnostic) {
  a64_firmware_role failed_role = A64_FIRMWARE_ROLE_NONE;
  a64_machine *candidate = NULL;
  a64_machine *previous;
  a64_allocator allocator;
  const a64_allocator *allocator_pointer = NULL;
  a64_status status;
  set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                          A64_FIRMWARE_ISSUE_NONE);
  if (owned_machine == NULL) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                            A64_FIRMWARE_ISSUE_MISSING);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware == NULL) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                            A64_FIRMWARE_ISSUE_MISSING);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware->basic.data == NULL) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_BASIC,
                            A64_FIRMWARE_ISSUE_MISSING);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware->basic.size_bytes != A64_BASIC_ROM_BYTES) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_BASIC,
                            A64_FIRMWARE_ISSUE_BAD_SIZE);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware->kernal.data == NULL) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_KERNAL,
                            A64_FIRMWARE_ISSUE_MISSING);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware->kernal.size_bytes != A64_KERNAL_ROM_BYTES) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_KERNAL,
                            A64_FIRMWARE_ISSUE_BAD_SIZE);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware->character.data == NULL) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_CHARACTER,
                            A64_FIRMWARE_ISSUE_MISSING);
    return A64_INVALID_ARGUMENT;
  }
  if (firmware->character.size_bytes != A64_CHARACTER_ROM_BYTES) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_CHARACTER,
                            A64_FIRMWARE_ISSUE_BAD_SIZE);
    return A64_INVALID_ARGUMENT;
  }
  previous = *owned_machine;
  if (previous != NULL) {
    allocator = (a64_allocator){.allocate = previous->allocate,
                                .deallocate = previous->deallocate,
                                .context = previous->allocator_context};
    allocator_pointer = &allocator;
  }
  status = a64_machine_create(allocator_pointer, &candidate);
  if (status != A64_OK) {
    set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                            A64_FIRMWARE_ISSUE_ALLOCATION);
    return status;
  }
  if (image != NULL) {
    candidate->bus.roml = candidate->allocate(candidate->allocator_context,
                                              A64_ROML_ROM_BYTES);
    if (candidate->bus.roml == NULL) {
      set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                              A64_FIRMWARE_ISSUE_ALLOCATION);
      a64_machine_destroy(&candidate);
      return A64_RESOURCE_EXHAUSTED;
    }
    /* Zaxxon carries a 4 KiB ROML view; copy it twice into the 8 KiB machine
     * buffer so every read path stays in bounds (T-26-07). Every other route
     * copies its full 8 KiB view once. */
    if (image->descriptor.roml_size_bytes == UINT16_C(4096)) {
      memcpy(candidate->bus.roml, image->roml.data, 4096U);
      memcpy(candidate->bus.roml + 4096U, image->roml.data, 4096U);
    } else {
      memcpy(candidate->bus.roml, image->roml.data, A64_ROML_ROM_BYTES);
    }
    if (image->layout == A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K) {
      candidate->bus.romh = candidate->allocate(candidate->allocator_context,
                                                A64_ROMH_ROM_BYTES);
      if (candidate->bus.romh == NULL) {
        set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                                A64_FIRMWARE_ISSUE_ALLOCATION);
        a64_machine_destroy(&candidate);
        return A64_RESOURCE_EXHAUSTED;
      }
      memcpy(candidate->bus.romh, image->romh.data, A64_ROMH_ROM_BYTES);
    } else if (image->layout == A64_CARTRIDGE_LAYOUT_ULTIMAX) {
      candidate->bus.romh = candidate->allocate(candidate->allocator_context,
                                                A64_ROMH_ROM_BYTES);
      if (candidate->bus.romh == NULL) {
        set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                                A64_FIRMWARE_ISSUE_ALLOCATION);
        a64_machine_destroy(&candidate);
        return A64_RESOURCE_EXHAUSTED;
      }
      memcpy(candidate->bus.romh, image->romh.data, A64_ROMH_ROM_BYTES);
    }
    candidate->bus.cartridge_present = 1U;
    candidate->bus.cartridge_layout = image->layout;
    candidate->bus.cartridge_descriptor = image->descriptor;
    if (image->bank_count != 0U) {
      size_t bank;
      candidate->bus.cartridge_banks = candidate->allocate(
          candidate->allocator_context,
          image->bank_count * A64_ROML_ROM_BYTES);
      if (candidate->bus.cartridge_banks == NULL) {
        set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                                A64_FIRMWARE_ISSUE_ALLOCATION);
        a64_machine_destroy(&candidate);
        return A64_RESOURCE_EXHAUSTED;
      }
      for (bank = 0U; bank < image->bank_count; ++bank) {
        memcpy(candidate->bus.cartridge_banks + bank * A64_ROML_ROM_BYTES,
               image->banks[bank].data, A64_ROML_ROM_BYTES);
      }
      candidate->bus.cartridge_bank_count = image->bank_count;
    }
  }
  status = load_firmware_internal(candidate, firmware, &failed_role);
  if (status != A64_OK) {
    set_firmware_diagnostic(out_diagnostic, failed_role,
                            A64_FIRMWARE_ISSUE_ALLOCATION);
    a64_machine_destroy(&candidate);
    return status;
  }
  *out_candidate = candidate;
  return A64_OK;
}

a64_status a64_machine_boot_firmware(a64_machine **owned_machine,
                                     const a64_firmware_set *firmware,
                                     a64_firmware_diagnostic *out_diagnostic) {
  a64_machine *candidate = NULL;
  unsigned frame;
  a64_status status = create_boot_candidate(owned_machine, firmware, NULL,
                                            &candidate, out_diagnostic);
  if (status != A64_OK) {
    return status;
  }
  for (frame = 0U; frame < A64_FIRMWARE_BOOT_MAX_PAL_FRAMES; ++frame) {
    uint16_t ready_row = 0U;
    uint16_t ready_column = 0U;
    status = a64_machine_advance_cycles(candidate,
                                        (uint64_t)A64_PAL_CYCLES_PER_FRAME);
    if (status != A64_OK) {
      set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                              A64_FIRMWARE_ISSUE_READY_TIMEOUT);
      a64_machine_destroy(&candidate);
      return status;
    }
    if (candidate->cpu.halted != 0U) {
      set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                              A64_FIRMWARE_ISSUE_HALTED);
      a64_machine_destroy(&candidate);
      return A64_NOT_LOADED;
    }
    if (find_ready_text(candidate, &ready_row, &ready_column)) {
      int all_glyphs_nonblank = 1;
      unsigned index;
      for (index = 0U; index < 6U; ++index) {
        const size_t cell =
            (size_t)ready_row * 40U + (size_t)ready_column + index;
        const uint16_t bank_base =
            (uint16_t)((uint16_t)candidate->vic.bank << 14U);
        const uint16_t screen_base =
            (uint16_t)((uint16_t)(candidate->vic.registers[0x18U] & 0xF0U)
                       << 6U);
        const uint8_t code = a64_bus_read_vic(
            candidate, (uint16_t)(bank_base + screen_base + (uint16_t)cell));
        const uint8_t color = (uint8_t)(candidate->bus.color_ram[cell & 1023U] &
                                        UINT8_C(0x0F));
        unsigned row;
        int glyph_nonblank = 0;
        if (color == candidate->vic.background_color) {
          all_glyphs_nonblank = 0;
          break;
        }
        for (row = 0U; row < 8U; ++row) {
          if (candidate->bus.character_rom[(size_t)code * 8U + row] != 0U) {
            glyph_nonblank = 1;
            break;
          }
        }
        if (glyph_nonblank == 0) {
          all_glyphs_nonblank = 0;
          break;
        }
      }
      if (all_glyphs_nonblank == 0) {
        set_firmware_diagnostic(out_diagnostic,
                                A64_FIRMWARE_ROLE_CHARACTER,
                                A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE);
        a64_machine_destroy(&candidate);
        return A64_NOT_LOADED;
      }
      if (ready_glyphs_are_visible(candidate, ready_row, ready_column)) {
        a64_machine *previous = *owned_machine;
        *owned_machine = candidate;
        a64_machine_destroy(&previous);
        set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                                A64_FIRMWARE_ISSUE_NONE);
        return A64_OK;
      }
    }
  }
  set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE,
                          A64_FIRMWARE_ISSUE_READY_TIMEOUT);
  a64_machine_destroy(&candidate);
  return A64_NOT_LOADED;
}

static uint16_t read_le16(const uint8_t *bytes) {
  return (uint16_t)((uint16_t)bytes[0] |
                    ((uint16_t)bytes[1] << 8U));
}

static int is_cartridge_entry(uint16_t address) {
  return address >= UINT16_C(0x8009) && address < UINT16_C(0xA000);
}

static void cartridge_layout_exrom_game(a64_cartridge_layout layout,
                                        uint8_t *exrom, uint8_t *game) {
  switch (layout) {
    case A64_CARTRIDGE_LAYOUT_ROML_8K:
      *exrom = UINT8_C(0);
      *game = UINT8_C(1);
      return;
    case A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K:
      *exrom = UINT8_C(0);
      *game = UINT8_C(0);
      return;
    case A64_CARTRIDGE_LAYOUT_ULTIMAX:
      *exrom = UINT8_C(1);
      *game = UINT8_C(0);
      return;
    case A64_CARTRIDGE_LAYOUT_MAGIC_DESK:
      *exrom = UINT8_C(0);
      *game = UINT8_C(0);
      return;
    case A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1:
      *exrom = UINT8_C(0);
      *game = UINT8_C(0);
      return;
    case A64_CARTRIDGE_LAYOUT_GS3:
    case A64_CARTRIDGE_LAYOUT_DINAMIC:
      *exrom = UINT8_C(0);
      *game = UINT8_C(1);
      return;
    case A64_CARTRIDGE_LAYOUT_ZAXXON:
      *exrom = UINT8_C(0);
      *game = UINT8_C(0);
      return;
    default:
      *exrom = UINT8_C(0);
      *game = UINT8_C(0);
      return;
  }
}

a64_cartridge_image a64_cartridge_image_initialize(
    a64_cartridge_layout layout, a64_rom_view roml, a64_rom_view romh,
    const a64_rom_view *banks, size_t bank_count) {
  a64_cartridge_image image;
  image.layout = layout;
  cartridge_layout_exrom_game(layout, &image.exrom, &image.game);
  image.roml = roml;
  image.romh = romh;
  image.banks = banks;
  image.bank_count = bank_count;
  image.descriptor = (a64_cartridge_descriptor){0};
  return image;
}

a64_cartridge_image a64_cartridge_image_initialize_banked(
    a64_cartridge_layout layout, a64_rom_view roml, const a64_rom_view *banks,
    size_t bank_count, const a64_cartridge_descriptor *descriptor) {
  a64_cartridge_image image;
  image.layout = layout;
  cartridge_layout_exrom_game(layout, &image.exrom, &image.game);
  image.roml = roml;
  image.romh = (a64_rom_view){NULL, 0U};
  image.banks = banks;
  image.bank_count = bank_count;
  image.descriptor = descriptor != NULL ? *descriptor
                                        : (a64_cartridge_descriptor){0};
  return image;
}

static int cartridge_header_is_plausible(const a64_rom_view *roml,
                                         size_t expected_size) {
  static const uint8_t signature[] = {0xC3U, 0xC2U, 0xCDU, 0x38U, 0x30U};
  return roml->data != NULL && roml->size_bytes == expected_size &&
         memcmp(roml->data + 4U, signature, sizeof(signature)) == 0 &&
         is_cartridge_entry(read_le16(roml->data));
}

static a64_status refuse_cartridge_image(
    a64_firmware_diagnostic *out_diagnostic, a64_firmware_issue issue) {
  set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_NONE, issue);
  return A64_INVALID_ARGUMENT;
}

static int cartridge_layout_is_banked(a64_cartridge_layout layout) {
  return layout == A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1 ||
         layout == A64_CARTRIDGE_LAYOUT_GS3 ||
         layout == A64_CARTRIDGE_LAYOUT_DINAMIC ||
         layout == A64_CARTRIDGE_LAYOUT_ZAXXON;
}

static int descriptor_is_all_none(const a64_cartridge_descriptor *descriptor) {
  return descriptor->latch_trigger == A64_CARTRIDGE_LATCH_NONE &&
         descriptor->latch_space == A64_CARTRIDGE_LATCH_SPACE_NONE &&
         descriptor->latch_first == 0U && descriptor->latch_last == 0U &&
         descriptor->window == A64_CARTRIDGE_WINDOW_NONE &&
         descriptor->roml_gate.loram == 0U &&
         descriptor->roml_gate.hiram == 0U &&
         descriptor->roml_gate.charen == 0U &&
         descriptor->romh_gate.loram == 0U &&
         descriptor->romh_gate.hiram == 0U &&
         descriptor->romh_gate.charen == 0U && descriptor->exrom == 0U &&
         descriptor->game == 0U && descriptor->roml_size_bytes == 0U &&
         descriptor->select == A64_CARTRIDGE_SELECT_NONE &&
         descriptor->select_bit == 0U && descriptor->reset_selectors == 0U &&
         descriptor->io_read_resets_bank == 0U;
}

static int descriptor_gate_matches(const a64_cartridge_gate *gate,
                                   uint8_t loram, uint8_t hiram,
                                   uint8_t charen) {
  return gate->loram == loram && gate->hiram == hiram &&
         gate->charen == charen;
}

static int descriptor_enums_are_declared(
    const a64_cartridge_descriptor *descriptor) {
  switch (descriptor->latch_trigger) {
    case A64_CARTRIDGE_LATCH_NONE:
    case A64_CARTRIDGE_LATCH_WRITE_VALUE:
    case A64_CARTRIDGE_LATCH_WRITE_ADDRESS:
    case A64_CARTRIDGE_LATCH_READ_ADDRESS:
      break;
    default:
      return 0;
  }
  switch (descriptor->latch_space) {
    case A64_CARTRIDGE_LATCH_SPACE_NONE:
    case A64_CARTRIDGE_LATCH_SPACE_IO1:
    case A64_CARTRIDGE_LATCH_SPACE_ROML:
      break;
    default:
      return 0;
  }
  switch (descriptor->window) {
    case A64_CARTRIDGE_WINDOW_NONE:
    case A64_CARTRIDGE_WINDOW_ROML_ONLY:
    case A64_CARTRIDGE_WINDOW_ROML_ROMH_MIRROR:
    case A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH:
      break;
    default:
      return 0;
  }
  switch (descriptor->select) {
    case A64_CARTRIDGE_SELECT_NONE:
    case A64_CARTRIDGE_SELECT_MASK:
    case A64_CARTRIDGE_SELECT_ADDRESS_BIT:
      break;
    default:
      return 0;
  }
  return 1;
}

/* Validate a banked-mapper descriptor against its layout, spans and banks
 * before a candidate machine exists. A contradictory descriptor is refused by
 * name rather than mapping a wrong bank or over-reading a span. The check that
 * a descriptor's latch range, window and select rule match the layout's named
 * mapper is deliberately at the adapter edge, where the canonical descriptor
 * is produced. */
static int validate_cartridge_descriptor(const a64_cartridge_image *image) {
  const a64_cartridge_descriptor *descriptor = &image->descriptor;
  uint8_t expected_exrom;
  uint8_t expected_game;
  size_t bank;

  if (!cartridge_layout_is_banked(image->layout)) {
    /* The four existing layouts must stay on an inert descriptor, so a
     * zero-initialized image can never enter the banked path. */
    return descriptor_is_all_none(descriptor);
  }
  if (descriptor_is_all_none(descriptor) ||
      !descriptor_enums_are_declared(descriptor)) {
    return 0;
  }
  if (descriptor->latch_trigger == A64_CARTRIDGE_LATCH_NONE ||
      descriptor->latch_space == A64_CARTRIDGE_LATCH_SPACE_NONE ||
      descriptor->latch_first > descriptor->latch_last) {
    return 0;
  }
  if (descriptor->latch_space == A64_CARTRIDGE_LATCH_SPACE_IO1) {
    if (descriptor->latch_first < UINT16_C(0xDE00) ||
        descriptor->latch_last > UINT16_C(0xDFFF)) {
      return 0;
    }
  } else if (descriptor->latch_first < UINT16_C(0x8000) ||
             descriptor->latch_last > UINT16_C(0x9FFF)) {
    return 0;
  }
  if ((descriptor->latch_trigger == A64_CARTRIDGE_LATCH_WRITE_VALUE ||
       descriptor->latch_trigger == A64_CARTRIDGE_LATCH_WRITE_ADDRESS) &&
      descriptor->latch_space != A64_CARTRIDGE_LATCH_SPACE_IO1) {
    return 0;
  }
  if (descriptor->window == A64_CARTRIDGE_WINDOW_NONE) {
    return 0;
  }
  if (!descriptor_gate_matches(&descriptor->roml_gate, UINT8_C(1),
                               UINT8_C(1), UINT8_C(0))) {
    return 0;
  }
  if (descriptor->window == A64_CARTRIDGE_WINDOW_ROML_ONLY) {
    if (!descriptor_gate_matches(&descriptor->romh_gate, UINT8_C(0),
                                 UINT8_C(0), UINT8_C(0)) ||
        (descriptor->reset_selectors & A64_CARTRIDGE_RESET_ROMH) != 0U) {
      return 0;
    }
  } else if (!descriptor_gate_matches(&descriptor->romh_gate, UINT8_C(0),
                                      UINT8_C(1), UINT8_C(0))) {
    return 0;
  }
  /* The GS3 read-reset is coherent only on a write-address latch in I/O-1 with
   * a ROML-only window, and only GS3 may carry it: the flag and the layout must
   * agree in both directions. */
  if (descriptor->io_read_resets_bank != 0U &&
      (descriptor->latch_trigger != A64_CARTRIDGE_LATCH_WRITE_ADDRESS ||
       descriptor->latch_space != A64_CARTRIDGE_LATCH_SPACE_IO1 ||
       descriptor->window != A64_CARTRIDGE_WINDOW_ROML_ONLY)) {
    return 0;
  }
  if ((image->layout == A64_CARTRIDGE_LAYOUT_GS3) !=
      (descriptor->io_read_resets_bank != 0U)) {
    return 0;
  }
  if (descriptor->roml_size_bytes != UINT16_C(4096) &&
      descriptor->roml_size_bytes != UINT16_C(8192)) {
    return 0;
  }
  if (descriptor->roml_size_bytes != image->roml.size_bytes) {
    return 0;
  }
  if (descriptor->select == A64_CARTRIDGE_SELECT_NONE) {
    /* A banked descriptor must declare how a latch selects a bank; without a
     * rule the runtime would silently apply the mask, a rule the descriptor
     * never named. */
    return 0;
  }
  if (descriptor->select == A64_CARTRIDGE_SELECT_ADDRESS_BIT &&
      descriptor->select_bit >= 16U) {
    return 0;
  }
  if ((descriptor->reset_selectors & A64_CARTRIDGE_RESET_BANK) == 0U ||
      (descriptor->reset_selectors &
       (uint8_t)~(A64_CARTRIDGE_RESET_BANK | A64_CARTRIDGE_RESET_ROMH)) !=
          0U) {
    return 0;
  }
  if ((descriptor->reset_selectors & A64_CARTRIDGE_RESET_ROMH) != 0U &&
      descriptor->window != A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH) {
    return 0;
  }
  cartridge_layout_exrom_game(image->layout, &expected_exrom, &expected_game);
  if (descriptor->exrom != expected_exrom ||
      descriptor->game != expected_game || image->exrom != descriptor->exrom ||
      image->game != descriptor->game) {
    return 0;
  }
  if (image->bank_count < 1U ||
      image->bank_count > A64_CARTRIDGE_MAX_BANKS || image->banks == NULL) {
    return 0;
  }
  for (bank = 0U; bank < image->bank_count; ++bank) {
    if (image->banks[bank].data == NULL ||
        image->banks[bank].size_bytes != A64_ROML_ROM_BYTES) {
      return 0;
    }
  }
  if (image->romh.data != NULL || image->romh.size_bytes != 0U) {
    return 0;
  }
  if (image->layout == A64_CARTRIDGE_LAYOUT_ZAXXON) {
    return descriptor->roml_size_bytes == UINT16_C(4096);
  }
  return descriptor->roml_size_bytes == UINT16_C(8192);
}

a64_status a64_machine_boot_cartridge_image(
    a64_machine **owned_machine, const a64_firmware_set *firmware,
    const a64_cartridge_image *image,
    a64_firmware_diagnostic *out_diagnostic) {
  const uint64_t cycle_limit =
      (uint64_t)A64_FIRMWARE_BOOT_MAX_PAL_FRAMES * A64_PAL_CYCLES_PER_FRAME;
  const uint8_t *roml;
  a64_machine *candidate = NULL;
  a64_firmware_issue issue = A64_FIRMWARE_ISSUE_CARTRIDGE_ENTRY_TIMEOUT;
  uint16_t cold_entry;
  unsigned vector_bytes = 0U;
  a64_status status;
  if (image == NULL) {
    return refuse_cartridge_image(out_diagnostic, A64_FIRMWARE_ISSUE_MISSING);
  }
  if (!validate_cartridge_descriptor(image)) {
    return refuse_cartridge_image(out_diagnostic,
                                  A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR);
  }
  const int ultimax = image->layout == A64_CARTRIDGE_LAYOUT_ULTIMAX;
  if (image->layout == A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K) {
    if (image->romh.data == NULL ||
        image->romh.size_bytes != A64_ROMH_ROM_BYTES) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
    if (image->banks != NULL || image->bank_count != 0U) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
  } else if (image->layout == A64_CARTRIDGE_LAYOUT_ROML_8K) {
    if (image->romh.data != NULL || image->romh.size_bytes != 0U) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
    if (image->banks != NULL || image->bank_count != 0U) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
  } else if (image->layout == A64_CARTRIDGE_LAYOUT_MAGIC_DESK) {
    if (image->romh.data != NULL || image->romh.size_bytes != 0U ||
        image->banks == NULL || image->bank_count < 1U) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
  } else if (cartridge_layout_is_banked(image->layout)) {
    /* The descriptor validator above already enforced the bank count, every
     * bank view and the empty ROMH view, so this arm only admits the layout
     * past the unknown-layout refusal below. */
  } else if (ultimax) {
    /* An Ultimax image has no CBM80 contract, so this arm is the only check
     * between a NULL or short ROML/ROMH view and the unconditional copy in
     * create_boot_candidate(). */
    if (image->roml.data == NULL ||
        image->roml.size_bytes != A64_ROML_ROM_BYTES ||
        image->romh.data == NULL ||
        image->romh.size_bytes != A64_ROMH_ROM_BYTES ||
        image->banks != NULL || image->bank_count != 0U) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
  } else {
    return refuse_cartridge_image(out_diagnostic,
                                  A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
  }
  if (!ultimax &&
      !cartridge_header_is_plausible(
          &image->roml,
          image->layout == A64_CARTRIDGE_LAYOUT_ZAXXON
              ? (size_t)image->descriptor.roml_size_bytes
              : A64_ROML_ROM_BYTES)) {
    return refuse_cartridge_image(out_diagnostic,
                                  A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
  }
  if (image->layout == A64_CARTRIDGE_LAYOUT_MAGIC_DESK) {
    size_t bank;
    if (image->bank_count > A64_CARTRIDGE_MAX_BANKS) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
    for (bank = 0U; bank < image->bank_count; ++bank) {
      if (image->banks[bank].data == NULL ||
          image->banks[bank].size_bytes != A64_ROML_ROM_BYTES) {
        return refuse_cartridge_image(out_diagnostic,
                                      A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
      }
    }
  }
  {
    uint8_t expected_exrom;
    uint8_t expected_game;
    cartridge_layout_exrom_game(image->layout, &expected_exrom,
                                &expected_game);
    if (image->exrom != expected_exrom || image->game != expected_game) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_BAD_CARTRIDGE);
    }
  }
  if (ultimax) {
    /* The shape arm above guarantees a non-NULL, 8192-byte ROMH view, so this
     * read is in bounds. A vector into RAM, open bus or I/O can never be
     * served by the owned ROM, so refuse it by name before a candidate
     * exists. is_cartridge_entry() is not reused here: its window starts at
     * $8009 and never reaches $E000. */
    cold_entry = read_le16(image->romh.data + 0x1FFCU);
    if (!((cold_entry >= UINT16_C(0x8000) &&
           cold_entry < UINT16_C(0xA000)) ||
          cold_entry >= UINT16_C(0xE000))) {
      return refuse_cartridge_image(out_diagnostic,
                                    A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR);
    }
  }
  status = create_boot_candidate(owned_machine, firmware, image, &candidate,
                                 out_diagnostic);
  if (status != A64_OK) {
    return status;
  }
  if (!ultimax) {
    if (read_le16(candidate->bus.kernal_rom + 0x1FFCU) < UINT16_C(0xE000)) {
      a64_machine_destroy(&candidate);
      set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_KERNAL, issue);
      return A64_NOT_LOADED;
    }
    roml = image->roml.data;
    cold_entry = read_le16(roml);
  }
  while (candidate->guest_cycles < cycle_limit) {
    const a64_trace_event *event = &candidate->current_trace;
    (void)a64_machine_advance_cycles(candidate, 1U);
    if (candidate->cpu.halted != 0U) {
      issue = A64_FIRMWARE_ISSUE_HALTED;
      break;
    }
    if (event->owner != A64_BUS_OWNER_CPU) {
      continue;
    }
    if (!ultimax && (cpu_port_pins(&candidate->bus) & 3U) != 3U) {
      continue;
    }
    if (ultimax) {
      if (event->requested_phase == A64_CPU_PHASE_RESET_VECTOR) {
        if (event->address == UINT16_C(0xFFFC)) {
          vector_bytes = 1U;
        } else if (vector_bytes == 1U &&
                   event->address == UINT16_C(0xFFFD)) {
          vector_bytes = 2U;
        }
      }
    } else if (event->requested_phase == A64_CPU_PHASE_DATA_READ) {
      if (event->address == UINT16_C(0x8000)) {
        vector_bytes = 1U;
      } else if (vector_bytes == 1U && event->address == UINT16_C(0x8001)) {
        vector_bytes = 2U;
      }
    }
    if (event->requested_phase == A64_CPU_PHASE_OPCODE_FETCH) {
      int matched = vector_bytes == 2U && event->address == cold_entry;
      if (matched && ultimax) {
        /* The first fetch must be served by the owned cartridge ROM, not by
         * a RAM write that happens to share the vector target. */
        const uint8_t owned =
            event->address >= UINT16_C(0xE000)
                ? candidate->bus.romh[(size_t)(event->address -
                                               UINT16_C(0xE000))]
                : candidate->bus.roml[(size_t)(event->address -
                                               UINT16_C(0x8000))];
        matched = event->value == owned;
      }
      if (matched) {
        /* Frontends advance complete PAL frames. Finish this frame so the
         * next advance leaves a completed raster in the output buffer. */
        if (candidate->frame_cycle != 0U) {
          (void)a64_machine_advance_cycles(
              candidate, A64_PAL_CYCLES_PER_FRAME - candidate->frame_cycle);
        }
        if (candidate->cpu.halted != 0U) {
          issue = A64_FIRMWARE_ISSUE_HALTED;
          break;
        }
        a64_machine *previous = *owned_machine;
        *owned_machine = candidate;
        a64_machine_destroy(&previous);
        return A64_OK;
      }
      vector_bytes = 0U;
    }
  }
  a64_machine_destroy(&candidate);
  set_firmware_diagnostic(out_diagnostic, A64_FIRMWARE_ROLE_KERNAL, issue);
  return A64_NOT_LOADED;
}

a64_status a64_machine_boot_cartridge(a64_machine **owned_machine,
                                      const a64_firmware_set *firmware,
                                      const uint8_t *roml, size_t roml_size,
                                      a64_firmware_diagnostic *out_diagnostic) {
  const a64_cartridge_image image = a64_cartridge_image_initialize(
      A64_CARTRIDGE_LAYOUT_ROML_8K, (a64_rom_view){roml, roml_size},
      (a64_rom_view){NULL, 0U}, NULL, 0U);
  return a64_machine_boot_cartridge_image(owned_machine, firmware, &image,
                                          out_diagnostic);
}

static uint16_t read_ram_word(const a64_machine *machine, uint16_t address) {
  return (uint16_t)((uint16_t)machine->bus.ram[address] |
                    ((uint16_t)machine->bus.ram[(uint16_t)(address + 1U)]
                     << 8U));
}

static void write_ram_word(a64_machine *machine, uint16_t address,
                           uint16_t value) {
  machine->bus.ram[address] = (uint8_t)value;
  machine->bus.ram[(uint16_t)(address + 1U)] = (uint8_t)(value >> 8U);
}

static int machine_is_fresh_basic_session(a64_machine *machine) {
  uint16_t ready_row = 0U;
  uint16_t ready_column = 0U;
  unsigned row;
  if (machine == NULL || machine->bus.basic_rom == NULL ||
      machine->bus.kernal_rom == NULL || machine->bus.character_rom == NULL ||
      machine->bus.roml != NULL ||
      /* Defense in depth: every reachable 16 KiB session also owns ROML, so
       * the ROML clause alone refuses it; keep the ROMH disjunct for a future
       * layout that owns ROMH without ROML. */
      machine->bus.romh != NULL ||
      machine->bus.cartridge_present != 0U ||
      machine->cpu.halted != 0U || machine->prg_loaded != 0U ||
      machine->input_event_count != 0U ||
      machine->next_input_event != 0U ||
      machine->current_input.joystick_port1 != 0U ||
      machine->current_input.joystick_port2 != 0U ||
      read_ram_word(machine, UINT16_C(0x002B)) !=
          A64_BASIC_PRG_LOAD_ADDRESS ||
      read_ram_word(machine, UINT16_C(0x002D)) != UINT16_C(0x0803) ||
      read_ram_word(machine, UINT16_C(0x002F)) != UINT16_C(0x0803) ||
      read_ram_word(machine, UINT16_C(0x0031)) != UINT16_C(0x0803) ||
      /* Open ROMs keep MEMSIZ at $D000; PRG writes remain capped at $A000. */
      read_ram_word(machine, UINT16_C(0x0037)) != UINT16_C(0xD000) ||
      machine->bus.ram[A64_BASIC_PRG_LOAD_ADDRESS] != 0U ||
      machine->bus.ram[A64_BASIC_PRG_LOAD_ADDRESS + 1U] != 0U) {
    return 0;
  }
  for (row = 0U; row < 8U; ++row) {
    if (machine->current_input.keyboard_rows[row] != 0U) {
      return 0;
    }
  }
  return find_ready_text(machine, &ready_row, &ready_column) &&
         ready_glyphs_are_visible(machine, ready_row, ready_column);
}

static a64_status media_refusal(a64_media_diagnostic *out_diagnostic,
                                a64_media_issue issue, a64_status status) {
  if (out_diagnostic != NULL) {
    out_diagnostic->issue = issue;
  }
  return status;
}

static int petscii_space(uint8_t value) {
  return value == UINT8_C(0x20) || value == UINT8_C(0xA0);
}

a64_status a64_machine_load_prg(a64_machine *machine, const uint8_t *prg_data,
                                 size_t prg_size_bytes,
                                 a64_media_diagnostic *out_diagnostic) {
  const size_t maximum_payload =
      (size_t)(A64_BASIC_PRG_RAM_END - A64_BASIC_PRG_LOAD_ADDRESS);
  size_t payload_size;
  size_t index;
  size_t digit_count = 0U;
  size_t end_marker_index;
  size_t executable_file_index;
  uint32_t sys_target = 0U;
  uint16_t load_address;
  uint16_t next_line;
  uint16_t expected_next_line;
  uint16_t executable_start;
  uint16_t payload_end;
  if (out_diagnostic != NULL) {
    out_diagnostic->issue = A64_MEDIA_ISSUE_NONE;
  }
  if (machine == NULL || prg_data == NULL) {
    return media_refusal(out_diagnostic, A64_MEDIA_ISSUE_MISSING_INPUT,
                         A64_INVALID_ARGUMENT);
  }
  if (prg_size_bytes < 2U) {
    return media_refusal(out_diagnostic, A64_MEDIA_ISSUE_TRUNCATED,
                         A64_INVALID_ARGUMENT);
  }
  payload_size = prg_size_bytes - 2U;
  if (payload_size > maximum_payload) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_PAYLOAD_TOO_LARGE,
                         A64_LIMIT_EXCEEDED);
  }
  if (!machine_is_fresh_basic_session(machine)) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_SESSION_NOT_READY,
                         A64_NOT_LOADED);
  }
  load_address = read_le16(prg_data);
  if (load_address != A64_BASIC_PRG_LOAD_ADDRESS) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_UNSUPPORTED_LOAD_ADDRESS,
                         A64_INVALID_ARGUMENT);
  }
  if (prg_size_bytes < 7U) {
    return media_refusal(out_diagnostic, A64_MEDIA_ISSUE_TRUNCATED,
                         A64_INVALID_ARGUMENT);
  }
  if (prg_data[6U] != UINT8_C(0x9E)) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_UNSUPPORTED_TOKEN,
                         A64_INVALID_ARGUMENT);
  }
  next_line = read_le16(prg_data + 2U);
  index = 7U;
  while (index < prg_size_bytes && petscii_space(prg_data[index])) {
    ++index;
  }
  while (index < prg_size_bytes && prg_data[index] >= UINT8_C(0x30) &&
         prg_data[index] <= UINT8_C(0x39)) {
    const uint32_t digit = (uint32_t)(prg_data[index] - UINT8_C(0x30));
    if (sys_target > (UINT16_MAX - digit) / 10U) {
      return media_refusal(out_diagnostic,
                           A64_MEDIA_ISSUE_DECIMAL_OVERFLOW,
                           A64_INVALID_ARGUMENT);
    }
    sys_target = sys_target * 10U + digit;
    ++digit_count;
    ++index;
  }
  if (digit_count == 0U) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_UNSUPPORTED_FORMAT,
                         A64_INVALID_ARGUMENT);
  }
  while (index < prg_size_bytes && petscii_space(prg_data[index])) {
    ++index;
  }
  if (index >= prg_size_bytes) {
    return media_refusal(out_diagnostic, A64_MEDIA_ISSUE_TRUNCATED,
                         A64_INVALID_ARGUMENT);
  }
  if (prg_data[index] != 0U) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_MALFORMED_TERMINATOR,
                         A64_INVALID_ARGUMENT);
  }
  end_marker_index = index + 1U;
  if (prg_size_bytes - end_marker_index < 2U) {
    return media_refusal(out_diagnostic, A64_MEDIA_ISSUE_TRUNCATED,
                         A64_INVALID_ARGUMENT);
  }
  if (prg_data[end_marker_index] != 0U ||
      prg_data[end_marker_index + 1U] != 0U) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_MALFORMED_END_MARKER,
                         A64_INVALID_ARGUMENT);
  }
  expected_next_line = (uint16_t)(UINT16_C(0x0800) + (uint16_t)index);
  if (next_line != expected_next_line) {
    return media_refusal(out_diagnostic, A64_MEDIA_ISSUE_MALFORMED_LINK,
                         A64_INVALID_ARGUMENT);
  }
  executable_file_index = end_marker_index + 2U;
  executable_start = (uint16_t)(A64_BASIC_PRG_LOAD_ADDRESS +
                                (uint16_t)(executable_file_index - 2U));
  payload_end = (uint16_t)(A64_BASIC_PRG_LOAD_ADDRESS + payload_size);
  if (sys_target < executable_start || sys_target >= payload_end) {
    return media_refusal(out_diagnostic,
                         A64_MEDIA_ISSUE_ENTRY_OUTSIDE_PAYLOAD,
                         A64_INVALID_ARGUMENT);
  }
  memmove(machine->bus.ram + A64_BASIC_PRG_LOAD_ADDRESS, prg_data + 2U,
          payload_size);
  write_ram_word(machine, UINT16_C(0x002B), A64_BASIC_PRG_LOAD_ADDRESS);
  write_ram_word(machine, UINT16_C(0x002D), payload_end);
  write_ram_word(machine, UINT16_C(0x002F), payload_end);
  write_ram_word(machine, UINT16_C(0x0031), payload_end);
  machine->prg_loaded = 1U;
  return A64_OK;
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
  a64_sid_reset(&machine->sid);
  machine->bus.cpu_port_ddr = UINT8_C(0x2F);
  machine->bus.cpu_port_data = UINT8_C(0x37);
  machine->bus.cartridge_bank_selected = 0U;
  machine->bus.cartridge_romh_selected = 0U;
  machine->vic.registers[0x18U] = UINT8_C(0x14);
  machine->cia1.registers[0U] = UINT8_C(0xFF);
  machine->cia1.registers[1U] = UINT8_C(0xFF);
  machine->cia2.registers[0U] = UINT8_C(0x03);
  machine->cia2.registers[2U] = UINT8_C(0x03);
  a64_cpu6510_reset(machine);
  machine->irq_asserted = 0U;
  machine->nmi_pending = 0U;
  machine->cpu_halt_cycle = 0U;
  machine->cpu_halt_observed = 0U;
  machine->prg_loaded = 0U;
  machine->cpu_halt_trace = (a64_trace_event){0};
  machine->guest_cycles = 0U;
  machine->instructions_retired = 0U;
  machine->frame_cycle = 0U;
  machine->audio_phase = 0U;
  machine->current_input = (a64_input_state){
      .joystick_port1 = 0U,
      .joystick_port2 = 0U,
  };
  machine->input_event_count = 0U;
  machine->next_input_event = 0U;
  machine->trace_count = 0U;
  clear_frame(machine);
  return A64_OK;
}

a64_status a64_machine_cpu_halt(const a64_machine *machine,
                                a64_cpu_halt *out_halt) {
  if (machine == NULL || out_halt == NULL) {
    return A64_INVALID_ARGUMENT;
  }
  *out_halt = (a64_cpu_halt){0};
  if (machine->cpu_halt_observed != 0U) {
    out_halt->halted = 1U;
    out_halt->opcode = machine->cpu_halt_trace.value;
    out_halt->address = machine->cpu_halt_trace.address;
    out_halt->guest_cycle = machine->cpu_halt_cycle;
  }
  return A64_OK;
}

static int machine_is_loaded(const a64_machine *machine) {
  return machine->bus.basic_rom != NULL && machine->bus.kernal_rom != NULL &&
         machine->bus.character_rom != NULL;
}

static a64_status validate_advance(const a64_machine *machine,
                                   uint64_t guest_cycles) {
  if (machine == NULL) {
    return A64_INVALID_ARGUMENT;
  }
  if (!machine_is_loaded(machine)) {
    return A64_NOT_LOADED;
  }
  if (guest_cycles > (uint64_t)A64_PAL_CYCLES_PER_FRAME ||
      guest_cycles > UINT64_MAX - machine->guest_cycles) {
    return A64_LIMIT_EXCEEDED;
  }
  return A64_OK;
}

static void apply_input_event(a64_machine *machine) {
  while (machine->next_input_event < machine->input_event_count &&
         machine->input_events[machine->next_input_event].guest_cycle ==
             machine->guest_cycles) {
    machine->current_input =
        machine->input_events[machine->next_input_event].input;
    ++machine->next_input_event;
  }
  if (machine->next_input_event == machine->input_event_count) {
    machine->next_input_event = 0U;
    machine->input_event_count = 0U;
  }
}

static void machine_cycle(a64_machine *machine, int16_t *audio,
                          size_t *audio_index) {
  const uint8_t cpu_was_halted = machine->cpu.halted;
  const uint16_t raster_line =
      (uint16_t)(machine->frame_cycle / A64_PAL_CYCLES_PER_LINE);
  const uint32_t raster_cycle =
      machine->frame_cycle % A64_PAL_CYCLES_PER_LINE;
  uint8_t ownership;
  uint8_t sprite_dma = 0U;
  if (machine->frame_cycle == 0U && machine->guest_cycles != 0U) {
    clear_frame(machine);
    memset(machine->vic.matrix, 0, sizeof(machine->vic.matrix));
    machine->vic.den_latched = 0U; /* Sampled again at line $30 cycle 1. */
  }
  machine->vic.raster_line = raster_line;
  machine->current_trace = (a64_trace_event){
      .guest_cycle = machine->guest_cycles,
      .address = UINT16_C(0xFFFF),
      .owner = (uint8_t)A64_BUS_OWNER_NONE,
  };
  apply_input_event(machine);
  a64_cia_tick(machine);
  a64_sid_tick(machine);
  machine->audio_phase += A64_AUDIO_SAMPLE_RATE_HZ;
  if (machine->audio_phase >= A64_GUEST_CLOCK_HZ) {
    machine->audio_phase -= A64_GUEST_CLOCK_HZ;
    if (audio != NULL) {
      audio[*audio_index] = a64_sid_sample(machine);
    }
    ++(*audio_index);
  }
  check_raster_irq(machine, raster_line, raster_cycle);
  ownership = vic_cycle(machine, raster_line, raster_cycle, &sprite_dma);
  machine->current_trace.ba_low = (uint8_t)((ownership >> 1U) & 1U);
  machine->current_trace.aec_low = (uint8_t)(ownership & 1U);
  machine->current_trace.sprite_dma = sprite_dma;
  machine->current_trace.irq_asserted = machine->irq_asserted;
  machine->current_trace.nmi_pending = machine->nmi_pending;
  a64_cpu6510_cycle(machine, machine->current_trace.ba_low,
                    machine->current_trace.aec_low);
  machine->current_trace.irq_asserted = machine->irq_asserted;
  machine->current_trace.nmi_pending = machine->nmi_pending;
  machine->current_trace.cia1_timer_a = machine->cia1.timer_a;
  machine->current_trace.cia2_timer_a = machine->cia2.timer_a;
  machine->current_trace.cia1_icr_flags = machine->cia1.icr_flags;
  machine->current_trace.cia2_icr_flags = machine->cia2.icr_flags;
  machine->current_trace.cia1_control_a = machine->cia1.registers[14U];
  machine->current_trace.cia2_control_a = machine->cia2.registers[14U];
  machine->current_trace.cia1_irq = machine->cia1.irq;
  machine->current_trace.cia2_irq = machine->cia2.irq;
  machine->current_trace.vic_irq_flags =
      (uint8_t)(machine->vic.registers[0x19U] & UINT8_C(0x0F));
  machine->current_trace.sid_phase = machine->sid.voices[0].phase;
  machine->current_trace.sid_envelope = machine->sid.voices[0].envelope;
  if (cpu_was_halted == 0U && machine->cpu.halted != 0U) {
    machine->cpu_halt_observed = 1U;
    machine->cpu_halt_cycle = machine->guest_cycles;
    machine->cpu_halt_trace = machine->current_trace;
  }
  a64_machine_trace_commit(machine);
  ++machine->guest_cycles;
  ++machine->frame_cycle;
  if (machine->frame_cycle == A64_PAL_CYCLES_PER_FRAME) {
    machine->frame_cycle = 0U;
  }
}

a64_status a64_machine_schedule_input(a64_machine *machine,
                                      uint64_t guest_cycle,
                                      const a64_input_state *input) {
  size_t pending;
  if (machine == NULL || input == NULL ||
      (input->joystick_port1 & UINT8_C(0xE0)) != 0U ||
      (input->joystick_port2 & UINT8_C(0xE0)) != 0U) {
    return A64_INVALID_ARGUMENT;
  }
  if (!machine_is_loaded(machine)) {
    return A64_NOT_LOADED;
  }
  if (guest_cycle < machine->guest_cycles) {
    return A64_INVALID_ARGUMENT;
  }
  if (machine->next_input_event == machine->input_event_count) {
    machine->next_input_event = 0U;
    machine->input_event_count = 0U;
  }
  pending = machine->input_event_count - machine->next_input_event;
  if (pending > 0U &&
      machine->input_events[machine->input_event_count - 1U].guest_cycle >
          guest_cycle) {
    return A64_INVALID_ARGUMENT;
  }
  if (pending > 0U &&
      machine->input_events[machine->input_event_count - 1U].guest_cycle ==
          guest_cycle) {
    machine->input_events[machine->input_event_count - 1U].input = *input;
    return A64_OK;
  }
  if (machine->input_event_count >= A64_MAX_SCHEDULED_INPUT_EVENTS &&
      machine->next_input_event > 0U) {
    const size_t remaining = machine->input_event_count -
                             machine->next_input_event;
    memmove(machine->input_events,
            machine->input_events + machine->next_input_event,
            remaining * sizeof(machine->input_events[0]));
    machine->input_event_count = remaining;
    machine->next_input_event = 0U;
  }
  if (machine->input_event_count >= A64_MAX_SCHEDULED_INPUT_EVENTS) {
    return A64_LIMIT_EXCEEDED;
  }
  machine->input_events[machine->input_event_count++] =
      (a64_scheduled_input){.guest_cycle = guest_cycle, .input = *input};
  return A64_OK;
}

a64_status a64_machine_advance_cycles(a64_machine *machine,
                                      uint64_t guest_cycles) {
  uint64_t cycle;
  size_t discarded_samples = 0U;
  const a64_status status = validate_advance(machine, guest_cycles);
  if (status != A64_OK) {
    return status;
  }
  for (cycle = 0U; cycle < guest_cycles; ++cycle) {
    machine_cycle(machine, NULL, &discarded_samples);
  }
  return A64_OK;
}

a64_status a64_machine_advance_av(a64_machine *machine,
                                  uint64_t guest_cycles,
                                  int16_t *audio_destination,
                                  size_t audio_capacity_samples,
                                  a64_advance_result *out_result) {
  uint64_t cycle;
  uint64_t frames_before;
  uint64_t samples_numerator;
  size_t expected_samples;
  size_t audio_index = 0U;
  a64_status status;
  if (out_result == NULL || (audio_destination == NULL &&
                             audio_capacity_samples != 0U)) {
    return A64_INVALID_ARGUMENT;
  }
  status = validate_advance(machine, guest_cycles);
  if (status != A64_OK) {
    return status;
  }
  samples_numerator = machine->audio_phase +
                      guest_cycles * (uint64_t)A64_AUDIO_SAMPLE_RATE_HZ;
  expected_samples =
      (size_t)(samples_numerator / (uint64_t)A64_GUEST_CLOCK_HZ);
  if (expected_samples > audio_capacity_samples ||
      (expected_samples != 0U && audio_destination == NULL)) {
    return A64_LIMIT_EXCEEDED;
  }
  frames_before = a64_machine_frame_count(machine);
  for (cycle = 0U; cycle < guest_cycles; ++cycle) {
    machine_cycle(machine, audio_destination, &audio_index);
  }
  if (audio_index != expected_samples) {
    return A64_LIMIT_EXCEEDED;
  }
  *out_result = (a64_advance_result){
      .audio_samples_produced = audio_index,
      .frame_valid = (uint8_t)(a64_machine_frame_count(machine) > frames_before),
      .elapsed_guest_cycles = guest_cycles,
  };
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
  a64_cia *cias[2] = {&machine->cia1, &machine->cia2};
  const uint8_t previous_cia2_irq = machine->cia2.irq;
  unsigned index;
  for (index = 0U; index < 2U; ++index) {
    a64_cia *cia = cias[index];
    const uint8_t control_a = cia->registers[14U];
    const uint8_t control_b = cia->registers[15U];
    if ((control_a & 1U) != 0U) {
      if (cia->timer_a == 0U) {
        cia->icr_flags = (uint8_t)(cia->icr_flags | CIA_ICR_TIMER_A);
        if ((control_a & UINT8_C(0x08)) != 0U) {
          cia->registers[14U] = (uint8_t)(control_a & (uint8_t)~1U);
        } else {
          cia->timer_a = cia->timer_a_latch;
        }
      } else {
        cia->timer_a = (uint16_t)(cia->timer_a - UINT16_C(1));
      }
    }
    if ((control_b & 1U) != 0U && (control_b & UINT8_C(0x60)) == 0U) {
      if (cia->timer_b == 0U) {
        cia->icr_flags = (uint8_t)(cia->icr_flags | CIA_ICR_TIMER_B);
        if ((control_b & UINT8_C(0x08)) != 0U) {
          cia->registers[15U] = (uint8_t)(control_b & (uint8_t)~1U);
        } else {
          cia->timer_b = cia->timer_b_latch;
        }
      } else {
        cia->timer_b = (uint16_t)(cia->timer_b - UINT16_C(1));
      }
    }
    cia->irq = (uint8_t)((cia->icr_flags & cia->icr_mask) != 0U);
  }
  if (previous_cia2_irq == 0U && machine->cia2.irq != 0U) {
    machine->nmi_pending = 1U;
  }
  recompute_irq(machine);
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

uint64_t a64_machine_test_instructions_retired(const a64_machine *machine) {
  return machine == NULL ? 0U : machine->instructions_retired;
}
