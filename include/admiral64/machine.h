#ifndef ADMIRAL64_MACHINE_H
#define ADMIRAL64_MACHINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define A64_PAL_CYCLES_PER_LINE UINT32_C(63)
#define A64_PAL_LINES_PER_FRAME UINT32_C(312)
#define A64_PAL_CYCLES_PER_FRAME \
  (A64_PAL_CYCLES_PER_LINE * A64_PAL_LINES_PER_FRAME)
#define A64_FRAME_WIDTH UINT32_C(384)
#define A64_FRAME_HEIGHT UINT32_C(272)
#define A64_DISPLAY_WIDTH UINT32_C(320)
#define A64_DISPLAY_HEIGHT UINT32_C(200)
#define A64_GUEST_CLOCK_HZ UINT32_C(985248)
#define A64_AUDIO_SAMPLE_RATE_HZ UINT32_C(48000)
#define A64_MAX_SCHEDULED_INPUT_EVENTS ((size_t)32U)
#define A64_BASIC_ROM_BYTES ((size_t)8192U)
#define A64_KERNAL_ROM_BYTES ((size_t)8192U)
#define A64_CHARACTER_ROM_BYTES ((size_t)4096U)
#define A64_ROML_ROM_BYTES ((size_t)8192U)
#define A64_ROMH_ROM_BYTES ((size_t)8192U)
#define A64_CARTRIDGE_MAX_BANKS ((size_t)64U)
#define A64_BASIC_PRG_LOAD_ADDRESS UINT16_C(0x0801)
#define A64_BASIC_PRG_RAM_END UINT16_C(0xA000)
/* Maximum guest work for qualified boot, measured in complete PAL frames. */
#define A64_FIRMWARE_BOOT_MAX_PAL_FRAMES UINT32_C(300)

typedef struct a64_machine a64_machine;

typedef void *(*a64_allocate_fn)(void *context, size_t bytes);
typedef void (*a64_deallocate_fn)(void *context, void *allocation);

/* Provide both allocator callbacks or neither. Firmware spans are borrowed
 * only for a64_machine_load_firmware/a64_machine_boot_firmware; accepted bytes
 * are copied and owned by the machine.
 */
typedef struct a64_allocator {
  a64_allocate_fn allocate;
  a64_deallocate_fn deallocate;
  void *context;
} a64_allocator;

/* Firmware views are caller-owned and remain borrowed for the call only. */
typedef struct a64_firmware_view {
  const uint8_t *data;
  size_t size_bytes;
} a64_firmware_view;

typedef struct a64_firmware_set {
  a64_firmware_view basic;
  a64_firmware_view kernal;
  a64_firmware_view character;
} a64_firmware_set;

typedef enum a64_firmware_role {
  A64_FIRMWARE_ROLE_NONE = 0,
  A64_FIRMWARE_ROLE_BASIC,
  A64_FIRMWARE_ROLE_KERNAL,
  A64_FIRMWARE_ROLE_CHARACTER
} a64_firmware_role;

typedef enum a64_firmware_issue {
  A64_FIRMWARE_ISSUE_NONE = 0,
  A64_FIRMWARE_ISSUE_MISSING,
  A64_FIRMWARE_ISSUE_BAD_SIZE,
  A64_FIRMWARE_ISSUE_ALLOCATION,
  A64_FIRMWARE_ISSUE_HALTED,
  A64_FIRMWARE_ISSUE_READY_NOT_VISIBLE,
  A64_FIRMWARE_ISSUE_READY_TIMEOUT,
  A64_FIRMWARE_ISSUE_BAD_CARTRIDGE,
  A64_FIRMWARE_ISSUE_CARTRIDGE_ENTRY_TIMEOUT,
  /* The ROMH reset vector of an Ultimax image is outside cartridge ROM:
   * neither ROML ($8000-$9FFF) nor ROMH ($E000-$FFFF). */
  A64_FIRMWARE_ISSUE_ULTIMAX_VECTOR,
  /* A banked-mapper descriptor contradicts the layout, spans or banks it
   * describes. Refused before a candidate machine exists. */
  A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR
} a64_firmware_issue;

typedef struct a64_firmware_diagnostic {
  a64_firmware_role role;
  a64_firmware_issue issue;
} a64_firmware_diagnostic;

/* A banked-mapper descriptor names how a mapper latches a bank, where the
 * latch is visible, which window answers, the mapper's own EXROM/GAME pair,
 * the ROML size, the bank-select rule and the reset selectors. Every enum has
 * an explicit NONE = 0 so a zeroed descriptor is inert and an existing layout
 * cannot accidentally look banked. */
typedef enum a64_cartridge_latch_trigger {
  A64_CARTRIDGE_LATCH_NONE = 0,
  A64_CARTRIDGE_LATCH_WRITE_VALUE,   /* Ocean: the written value selects */
  A64_CARTRIDGE_LATCH_WRITE_ADDRESS, /* GS3: the written address selects */
  A64_CARTRIDGE_LATCH_READ_ADDRESS   /* Dinamic / Zaxxon: the read address */
} a64_cartridge_latch_trigger;

typedef enum a64_cartridge_latch_space {
  A64_CARTRIDGE_LATCH_SPACE_NONE = 0,
  A64_CARTRIDGE_LATCH_SPACE_IO1, /* $DE00-$DFFF */
  A64_CARTRIDGE_LATCH_SPACE_ROML /* $8000-$9FFF */
} a64_cartridge_latch_space;

typedef enum a64_cartridge_bank_window {
  A64_CARTRIDGE_WINDOW_NONE = 0,
  A64_CARTRIDGE_WINDOW_ROML_ONLY, /* GS3, Dinamic: $8000 only */
  A64_CARTRIDGE_WINDOW_ROML_ROMH_MIRROR, /* Ocean: the same bank at both */
  A64_CARTRIDGE_WINDOW_FIXED_ROML_SELECTED_ROMH /* Zaxxon */
} a64_cartridge_bank_window;

typedef enum a64_cartridge_bank_select {
  A64_CARTRIDGE_SELECT_NONE = 0,
  A64_CARTRIDGE_SELECT_MASK,       /* source & bank mask */
  A64_CARTRIDGE_SELECT_ADDRESS_BIT /* (address >> select_bit) & 1 */
} a64_cartridge_bank_select;

/* Each flag is a required-high requirement: 1 means the window requires that
 * $01 bit set and 0 means the bit is a don't-care. The canonical ROML gate is
 * {1, 1, 0} (LORAM and HIRAM high, CHAREN ignored); the canonical ROMH gate is
 * {0, 1, 0} (HIRAM high only). */
typedef struct a64_cartridge_gate {
  uint8_t loram;
  uint8_t hiram;
  uint8_t charen;
} a64_cartridge_gate;

/* Coherence declarations, validated at boot, not control bits: reset clears
 * every banked selector unconditionally. RESET_BANK is required for every
 * banked layout; RESET_ROMH declares the selected-ROMH window. */
#define A64_CARTRIDGE_RESET_BANK UINT8_C(1)
#define A64_CARTRIDGE_RESET_ROMH UINT8_C(2)

typedef struct a64_cartridge_descriptor {
  a64_cartridge_latch_trigger latch_trigger;
  a64_cartridge_latch_space latch_space;
  uint16_t latch_first; /* inclusive */
  uint16_t latch_last;  /* inclusive */
  a64_cartridge_bank_window window;
  a64_cartridge_gate roml_gate;
  a64_cartridge_gate romh_gate;
  uint8_t exrom; /* the mapper's own pair; the single source */
  uint8_t game;
  uint16_t roml_size_bytes; /* 4096 or 8192 */
  a64_cartridge_bank_select select;
  uint8_t select_bit;      /* used by ADDRESS_BIT; Zaxxon = 12 */
  uint8_t reset_selectors; /* A64_CARTRIDGE_RESET_* bits */
  /* GS3-only read side effect in the declared latch space: a visible I/O-1
   * read clears the selected bank to 0 and re-applies the 8K window. This is
   * not a machine reset; it is zero for every other layout. */
  uint8_t io_read_resets_bank;
} a64_cartridge_descriptor;

/* Cartridge layouts the machine accepts. The layout implies the EXROM/GAME
 * pair: EXROM low and GAME high for the 8 KiB route, both low for the 16 KiB
 * route, EXROM high and GAME low for Ultimax, and both low for Magic Desk.
 * Magic Desk shares the 16 KiB pair; hardware type 19, not the pair,
 * distinguishes it. The four banked layouts carry a descriptor that names
 * their latch, window and pair. */
typedef enum a64_cartridge_layout {
  A64_CARTRIDGE_LAYOUT_ROML_8K = 0,
  A64_CARTRIDGE_LAYOUT_ROML_ROMH_16K,
  A64_CARTRIDGE_LAYOUT_ULTIMAX,
  A64_CARTRIDGE_LAYOUT_MAGIC_DESK,
  A64_CARTRIDGE_LAYOUT_OCEAN_TYPE_1,
  A64_CARTRIDGE_LAYOUT_GS3,
  A64_CARTRIDGE_LAYOUT_DINAMIC,
  A64_CARTRIDGE_LAYOUT_ZAXXON
} a64_cartridge_layout;

/* Cartridge views are caller-owned and remain borrowed for the call only. */
typedef struct a64_rom_view {
  const uint8_t *data;
  size_t size_bytes;
} a64_rom_view;

typedef struct a64_cartridge_image {
  a64_cartridge_layout layout;
  uint8_t exrom;
  uint8_t game;
  a64_rom_view roml;
  a64_rom_view romh;
  /* Caller-owned, ordered by bank number, and borrowed for the call only. */
  const a64_rom_view *banks;
  size_t bank_count;
  /* The four existing layouts keep an all-NONE descriptor; the banked
   * initializer sets it. Boot validates it before a candidate exists. */
  a64_cartridge_descriptor descriptor;
} a64_cartridge_image;

/* Build an image whose EXROM/GAME pair is derived from the layout in one
 * place. The ROM and bank views are borrowed for the call only, and the bank
 * array is ordered by bank number. a64_machine_boot_cartridge_image re-derives
 * the pair and refuses a contradictory image before creating a candidate. */
a64_cartridge_image a64_cartridge_image_initialize(
    a64_cartridge_layout layout, a64_rom_view roml, a64_rom_view romh,
    const a64_rom_view *banks, size_t bank_count);

/* Build a banked-mapper image. The descriptor is copied as supplied and the
 * EXROM/GAME pair is derived from the layout; the ROMH view is always empty.
 * Boot checks the descriptor's field coherence, its spans and banks, and the
 * stored EXROM/GAME pair against the layout before a candidate exists,
 * refusing a contradictory one as A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR. The
 * mapper-canonical descriptor is supplied by a64_crt_descriptor_for_layout at
 * the adapter edge; a caller that builds its own descriptor is responsible for
 * matching its layout. */
a64_cartridge_image a64_cartridge_image_initialize_banked(
    a64_cartridge_layout layout, a64_rom_view roml, const a64_rom_view *banks,
    size_t bank_count, const a64_cartridge_descriptor *descriptor);

typedef enum a64_media_issue {
  A64_MEDIA_ISSUE_NONE = 0,
  A64_MEDIA_ISSUE_MISSING_INPUT,
  A64_MEDIA_ISSUE_SESSION_NOT_READY,
  A64_MEDIA_ISSUE_TRUNCATED,
  A64_MEDIA_ISSUE_UNSUPPORTED_LOAD_ADDRESS,
  A64_MEDIA_ISSUE_MALFORMED_LINK,
  A64_MEDIA_ISSUE_UNSUPPORTED_TOKEN,
  A64_MEDIA_ISSUE_UNSUPPORTED_FORMAT,
  A64_MEDIA_ISSUE_MALFORMED_TERMINATOR,
  A64_MEDIA_ISSUE_MALFORMED_END_MARKER,
  A64_MEDIA_ISSUE_DECIMAL_OVERFLOW,
  A64_MEDIA_ISSUE_ENTRY_OUTSIDE_PAYLOAD,
  A64_MEDIA_ISSUE_PAYLOAD_TOO_LARGE
} a64_media_issue;

typedef struct a64_media_diagnostic {
  a64_media_issue issue;
} a64_media_diagnostic;

/* Input edges are scheduled at an absolute guest-cycle boundary. Joystick
 * bits and keyboard row bits use 1 for pressed; the CIA exposes them active
 * low through its normal port and matrix reads. */
typedef struct a64_input_state {
  uint8_t joystick_port1;
  uint8_t joystick_port2;
  uint8_t keyboard_rows[8];
} a64_input_state;

typedef struct a64_advance_result {
  size_t audio_samples_produced;
  uint8_t frame_valid;
  uint64_t elapsed_guest_cycles;
} a64_advance_result;

typedef enum a64_status {
  A64_OK = 0,
  A64_INVALID_ARGUMENT = 1,
  A64_LIMIT_EXCEEDED = 2,
  A64_RESOURCE_EXHAUSTED = 3,
  A64_NOT_LOADED = 4
} a64_status;

/* Record of the CPU stopping on an undocumented instruction. Every field is 0
 * while the CPU is running. guest_cycle is the cycle of the opcode fetch. */
typedef struct a64_cpu_halt {
  uint8_t halted;
  uint8_t opcode;
  uint16_t address;
  uint64_t guest_cycle;
} a64_cpu_halt;

/* Output is RGB24, row-major. The destination remains caller-owned. A short
 * buffer or invalid stride is rejected before any bytes are written. */
a64_status a64_machine_create(const a64_allocator *allocator,
                              a64_machine **out_machine);
void a64_machine_destroy(a64_machine **owned_machine);
a64_status a64_machine_load_firmware(a64_machine *machine,
                                     const a64_firmware_set *firmware);
/* Replace the owned machine only after the borrowed candidate ROMs have
 * booted to visibly rendered BASIC READY within 300 PAL frames. Failure keeps
 * the existing handle and all of its guest state intact. A successful call
 * replaces the whole machine; callers must stage any media again. */
a64_status a64_machine_boot_firmware(a64_machine **owned_machine,
                                     const a64_firmware_set *firmware,
                                     a64_firmware_diagnostic *out_diagnostic);
/* Qualify a borrowed, decoded normal 8 KiB ROML payload by booting the
 * KERNAL from reset and observing its dispatch via the cartridge cold vector.
 * Success replaces the machine and retains a copy of ROML across resets.
 * Failure leaves the previously owned machine and its state intact. */
a64_status a64_machine_boot_cartridge(a64_machine **owned_machine,
                                      const a64_firmware_set *firmware,
                                      const uint8_t *roml, size_t roml_size,
                                      a64_firmware_diagnostic *out_diagnostic);
/* Qualify a borrowed cartridge image by booting the KERNAL from reset and
 * observing its dispatch via the cartridge cold vector. The described spans
 * are borrowed for the call and copied on success; a 16 KiB image keeps its
 * own copy of both ROML and ROMH across resets. Sizes are per layout: the
 * existing routes and the Ocean, GS3 and Dinamic banked routes take a ROML of
 * exactly A64_ROML_ROM_BYTES, the Zaxxon banked route takes a 4096-byte ROML,
 * and the 16 KiB and Ultimax routes take a ROMH of exactly
 * A64_ROMH_ROM_BYTES. The 8 KiB and Magic Desk routes and every banked route
 * carry an empty ROMH view; any other shape is refused as a bad cartridge
 * before a candidate is created. A Magic Desk image carries an ordered banks
 * array of bank_count 8 KiB views; bank_count is between 1 and
 * A64_CARTRIDGE_MAX_BANKS, every bank view must be non-NULL and exactly
 * A64_ROML_ROM_BYTES, and a banked image keeps its banks across reset. The
 * stored EXROM/GAME pair must match the layout. A banked layout must carry a
 * descriptor that names its latch, window, pair, ROML size, bank-select rule
 * and reset selectors; a contradictory descriptor is refused as
 * A64_FIRMWARE_ISSUE_BAD_DESCRIPTOR before a candidate exists. Success
 * replaces the machine. Failure leaves the previously owned machine and its
 * state intact. */
a64_status a64_machine_boot_cartridge_image(
    a64_machine **owned_machine, const a64_firmware_set *firmware,
    const a64_cartridge_image *image,
    a64_firmware_diagnostic *out_diagnostic);
/* Load one linked BASIC SYS line into a fresh compatible READY session. The borrowed
 * PRG span is copied on success; execution still requires the guest to run
 * BASIC RUN. Reset clears the loaded RAM program, so callers reload it after
 * the next qualified boot. The load is bounded to [$0801, $A000). */
a64_status a64_machine_load_prg(a64_machine *machine, const uint8_t *prg_data,
                                 size_t prg_size_bytes,
                                 a64_media_diagnostic *out_diagnostic);
a64_status a64_machine_reset(a64_machine *machine);
/* Ask whether the CPU has halted. Advance calls still return A64_OK after a
 * halt, and the video and audio devices keep running. a64_machine_reset clears
 * the record. A null argument is rejected without writing to out_halt. */
a64_status a64_machine_cpu_halt(const a64_machine *machine,
                                a64_cpu_halt *out_halt);
/* A call is bounded to at most one PAL frame of guest work. */
a64_status a64_machine_advance_cycles(a64_machine *machine,
                                      uint64_t guest_cycles);
/* Queue a complete input snapshot for an absolute guest-cycle boundary. Events
 * must be queued in nondecreasing order and can be no more than 32 deep. */
a64_status a64_machine_schedule_input(a64_machine *machine,
                                      uint64_t guest_cycle,
                                      const a64_input_state *input);
/* Advance with signed 16-bit mono PCM at A64_AUDIO_SAMPLE_RATE_HZ. The exact
 * sample count and guest-work bounds are checked before the machine mutates.
 * SID output models the exercised digital oscillator and gate/envelope path;
 * it does not claim analog filter fidelity. */
a64_status a64_machine_advance_av(a64_machine *machine,
                                  uint64_t guest_cycles,
                                  int16_t *audio_destination,
                                  size_t audio_capacity_samples,
                                  a64_advance_result *out_result);
/* Copies the raster as drawn so far. It holds a complete frame when
 * a64_machine_guest_cycles is a multiple of A64_PAL_CYCLES_PER_FRAME; the next
 * cycle clears it. A host that advances in smaller pieces must stop on that
 * boundary and copy there. */
a64_status a64_machine_copy_frame_rgb24(const a64_machine *machine,
                                        uint8_t *destination,
                                        size_t capacity_bytes,
                                        size_t stride_bytes);
uint64_t a64_machine_guest_cycles(const a64_machine *machine);
uint64_t a64_machine_frame_count(const a64_machine *machine);

#ifdef __cplusplus
}
#endif

#endif
