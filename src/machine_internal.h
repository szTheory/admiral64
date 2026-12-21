#ifndef ADMIRAL64_MACHINE_INTERNAL_H
#define ADMIRAL64_MACHINE_INTERNAL_H

#include <admiral64/machine.h>

#include <stddef.h>
#include <stdint.h>

#define A64_TRACE_CAPACITY A64_PAL_CYCLES_PER_FRAME
#define A64_DISPLAY_X UINT32_C(32)
#define A64_DISPLAY_Y UINT32_C(36)
/* PAL raster lines: the 25-row window is 51..250 and bad lines can occur on
 * $30..$F7. YSCROLL places text row 0 on line 48 + YSCROLL. */
#define A64_DISPLAY_FIRST_RASTER UINT32_C(51)
#define A64_VIC_FIRST_MATRIX_LINE UINT32_C(48)
#define A64_VIC_LAST_MATRIX_LINE UINT32_C(247)

/* Frame row of a text row's first line; YSCROLL 3 fills the window exactly. */
static inline uint32_t a64_text_row_frame_y(uint32_t row, uint32_t y_scroll) {
  return A64_DISPLAY_Y + row * 8U + y_scroll - 3U;
}

typedef enum a64_bus_owner {
  A64_BUS_OWNER_NONE = 0,
  A64_BUS_OWNER_CPU = 1,
  A64_BUS_OWNER_VIC = 2
} a64_bus_owner;

typedef enum a64_cpu_phase {
  A64_CPU_PHASE_NONE = 0,
  A64_CPU_PHASE_RESET_VECTOR,
  A64_CPU_PHASE_OPCODE_FETCH,
  A64_CPU_PHASE_OPERAND,
  A64_CPU_PHASE_DATA_READ,
  A64_CPU_PHASE_DATA_WRITE,
  A64_CPU_PHASE_DUMMY_READ,
  A64_CPU_PHASE_STACK,
  A64_CPU_PHASE_IRQ_VECTOR,
  A64_CPU_PHASE_NMI_VECTOR
} a64_cpu_phase;

typedef struct a64_trace_event {
  uint64_t guest_cycle;
  uint16_t address;
  uint8_t value;
  uint8_t requested_phase;
  uint8_t owner;
  uint8_t ba_low;
  uint8_t aec_low;
  uint8_t sprite_dma;
  uint8_t irq_asserted;
  uint8_t nmi_pending;
  uint16_t cia1_timer_a;
  uint16_t cia2_timer_a;
  uint8_t cia1_icr_flags;
  uint8_t cia2_icr_flags;
  uint8_t cia1_control_a;
  uint8_t cia2_control_a;
  uint8_t cia1_irq;
  uint8_t cia2_irq;
  uint8_t vic_irq_flags;
  uint32_t sid_phase;
  uint16_t sid_envelope;
} a64_trace_event;

typedef struct a64_scheduled_input {
  uint64_t guest_cycle;
  a64_input_state input;
} a64_scheduled_input;

typedef enum a64_cpu_state {
  A64_CPU_RESET_LOW = 0,
  A64_CPU_RESET_HIGH,
  A64_CPU_FETCH,
  A64_CPU_IMMEDIATE,
  A64_CPU_ZERO_PAGE_ADDRESS,
  A64_CPU_ZERO_PAGE_INDEXED_DUMMY,
  A64_CPU_ZERO_PAGE_RMW_READ,
  A64_CPU_ZERO_PAGE_RMW_WRITE_OLD,
  A64_CPU_ZERO_PAGE_RMW_WRITE_NEW,
  A64_CPU_ABSOLUTE_RMW_READ,
  A64_CPU_ABSOLUTE_RMW_WRITE_OLD,
  A64_CPU_ABSOLUTE_RMW_WRITE_NEW,
  A64_CPU_INDIRECT_Y_OPERAND,
  A64_CPU_INDIRECT_Y_LOW,
  A64_CPU_INDIRECT_Y_HIGH,
  A64_CPU_INDIRECT_X_OPERAND,
  A64_CPU_INDIRECT_X_DUMMY,
  A64_CPU_INDIRECT_X_LOW,
  A64_CPU_INDIRECT_X_HIGH,
  A64_CPU_ABSOLUTE_LOW,
  A64_CPU_ABSOLUTE_HIGH,
  A64_CPU_JMP_INDIRECT_TARGET_LOW,
  A64_CPU_JMP_INDIRECT_TARGET_HIGH,
  A64_CPU_ABSOLUTE_INDEXED_READ,
  A64_CPU_ABSOLUTE_INDEXED_WRITE_DUMMY,
  A64_CPU_JSR_LOW,
  A64_CPU_JSR_STACK_DUMMY,
  A64_CPU_JSR_PUSH_HIGH,
  A64_CPU_JSR_PUSH_LOW,
  A64_CPU_JSR_HIGH,
  A64_CPU_RTS_DUMMY_PC,
  A64_CPU_RTS_STACK_DUMMY,
  A64_CPU_RTS_PULL_LOW,
  A64_CPU_RTS_PULL_HIGH,
  A64_CPU_RTS_FINAL_DUMMY,
  A64_CPU_PHA_DUMMY,
  A64_CPU_PHA_PUSH,
  A64_CPU_PHP_DUMMY,
  A64_CPU_PHP_PUSH,
  A64_CPU_PLA_DUMMY_PC,
  A64_CPU_PLA_DUMMY_STACK,
  A64_CPU_PLA_PULL,
  A64_CPU_PLP_DUMMY_PC,
  A64_CPU_PLP_DUMMY_STACK,
  A64_CPU_PLP_PULL,
  A64_CPU_DATA_READ,
  A64_CPU_DATA_WRITE,
  A64_CPU_BRANCH_OFFSET,
  A64_CPU_BRANCH_DUMMY,
  A64_CPU_BRANCH_PAGE_CROSS_DUMMY,
  A64_CPU_IMPLIED,
  A64_CPU_BRK_PADDING,
  A64_CPU_IRQ_DUMMY_ONE,
  A64_CPU_IRQ_DUMMY_TWO,
  A64_CPU_IRQ_PUSH_HIGH,
  A64_CPU_IRQ_PUSH_LOW,
  A64_CPU_IRQ_PUSH_STATUS,
  A64_CPU_IRQ_VECTOR_LOW,
  A64_CPU_IRQ_VECTOR_HIGH,
  A64_CPU_RTI_STACK_DUMMY,
  A64_CPU_RTI_STATUS,
  A64_CPU_RTI_LOW,
  A64_CPU_RTI_HIGH,
  A64_CPU_HALTED
} a64_cpu_state;

typedef struct a64_cpu {
  uint16_t pc;
  uint16_t effective_address;
  uint8_t a;
  uint8_t x;
  uint8_t y;
  uint8_t p;
  uint8_t sp;
  uint8_t opcode;
  uint8_t operand_low;
  uint8_t operand_high;
  uint8_t irq_vector_low;
  uint8_t state;
  uint8_t phase;
  uint8_t halted;
  uint8_t nmi_seen;
  /* The B bit of the next interrupt-sequence status push: 1 for BRK. */
  uint8_t push_break;
  /* BA low finished one cycle and stopped the CPU before the next access. */
  uint8_t ba_stalled;
} a64_cpu;

typedef struct a64_cia {
  uint8_t registers[16];
  uint16_t timer_a_latch;
  uint16_t timer_b_latch;
  uint16_t timer_a;
  uint16_t timer_b;
  uint8_t icr_flags;
  uint8_t icr_mask;
  uint8_t irq;
} a64_cia;

typedef struct a64_sid_voice {
  uint32_t phase;
  uint32_t noise_lfsr;
  uint16_t frequency;
  uint16_t envelope;
  uint16_t noise_reset;   /* TEST shift-register fade countdown */
  uint8_t gate;
  uint8_t attack;
  uint8_t release;
  uint8_t waveform;
  uint8_t envelope_stage;
  uint8_t test;
  uint8_t noise_pipeline; /* reSID's two-cycle shift pipeline */
} a64_sid_voice;

typedef struct a64_sid {
  uint8_t registers[32];
  a64_sid_voice voices[3];
} a64_sid;

typedef struct a64_bus {
  uint8_t *basic_rom;
  uint8_t *kernal_rom;
  uint8_t *character_rom;
  uint8_t *roml;
  uint8_t *romh;
  uint8_t *cartridge_banks; /* one contiguous bank_count * 8192 block */
  size_t cartridge_bank_count;
  size_t cartridge_bank_selected;
  size_t cartridge_romh_selected;
  a64_cartridge_descriptor cartridge_descriptor;
  a64_cartridge_layout cartridge_layout;
  uint8_t cartridge_present;
  uint8_t ram[65536];
  uint8_t color_ram[1024];
  uint8_t cpu_port_ddr;
  uint8_t cpu_port_data;
} a64_bus;

typedef struct a64_vic {
  uint8_t registers[64];
  uint8_t bank;
  uint8_t border_color;
  uint8_t background_color;
  uint8_t matrix[40];
  uint8_t matrix_color[40];
  uint8_t sprite_active; /* One bit per sprite between start and last row. */
  uint8_t sprite_row[8]; /* Row shown on this line, below 21 while active. */
  uint8_t den_latched; /* Display-enable bit sampled at raster cycle 1 of
                          line $30, once per frame. */
  uint8_t frame[A64_FRAME_WIDTH * A64_FRAME_HEIGHT * 3U];
  uint16_t raster_line;
  uint8_t raster_irq_latched;
} a64_vic;

struct a64_machine {
  a64_allocate_fn allocate;
  a64_deallocate_fn deallocate;
  void *allocator_context;
  a64_bus bus;
  a64_vic vic;
  a64_cpu cpu;
  a64_cia cia1;
  a64_cia cia2;
  uint8_t palette[16][3];
  a64_sid sid;
  uint64_t guest_cycles;
  uint64_t instructions_retired;
  uint32_t frame_cycle;
  uint64_t cpu_halt_cycle;
  uint8_t cpu_halt_observed;
  uint8_t prg_loaded;
  a64_trace_event cpu_halt_trace;
  uint8_t irq_asserted;
  uint8_t nmi_pending;
  uint8_t trace_enabled;
  size_t trace_count;
  a64_trace_event trace[A64_TRACE_CAPACITY];
  a64_trace_event current_trace;
  uint64_t audio_phase;
  a64_input_state current_input;
  a64_scheduled_input input_events[A64_MAX_SCHEDULED_INPUT_EVENTS];
  size_t input_event_count;
  size_t next_input_event;
};

uint8_t a64_bus_read_cpu(a64_machine *machine, uint16_t address);
void a64_bus_write_cpu(a64_machine *machine, uint16_t address, uint8_t value);
const uint8_t *a64_bus_cartridge_last_bank(const a64_bus *bus);
uint8_t a64_bus_read_vic(a64_machine *machine, uint16_t address);
void a64_cpu6510_cycle(a64_machine *machine, uint8_t ba_low,
                       uint8_t aec_low);
void a64_cpu6510_reset(a64_machine *machine);
void a64_cia_tick(a64_machine *machine);
void a64_palette_rgb(unsigned color, uint8_t rgb[3]);
uint16_t a64_sid_attack_step(unsigned rate);
uint16_t a64_sid_decay_step(unsigned rate);
void a64_sid_reset(a64_sid *sid);
void a64_sid_write(a64_machine *machine, uint8_t reg, uint8_t value);
uint8_t a64_sid_read(const a64_machine *machine, uint8_t reg);
void a64_sid_tick(a64_machine *machine);
int16_t a64_sid_sample(const a64_machine *machine);
void a64_machine_trace_commit(a64_machine *machine);

/* Test-only, read-only scheduler witness; intentionally not in the installed
 * public include tree. */
size_t a64_machine_test_trace_count(const a64_machine *machine);
int a64_machine_test_trace_get(const a64_machine *machine, size_t index,
                               a64_trace_event *out_event);
uint64_t a64_machine_test_instructions_retired(const a64_machine *machine);

#endif
