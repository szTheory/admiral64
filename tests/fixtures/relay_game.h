#ifndef ADMIRAL64_RELAY_GAME_H
#define ADMIRAL64_RELAY_GAME_H

#include <stddef.h>
#include <stdint.h>

/* Relay is original project content: move the marker across a bounded track
 * with either joystick port, then reach the goal for a short SID cue. */
#define A64_RELAY_GAME_ENTRY UINT16_C(0x080D)
#define A64_RELAY_GAME_MAX_BYTES ((size_t)512U)
#define A64_RELAY_TRACK_BASE UINT16_C(0x059A)
#define A64_RELAY_TRACK_GOAL UINT8_C(20)
#define A64_RELAY_PLAYER_GLYPH UINT8_C(42)
#define A64_RELAY_GOAL_GLYPH UINT8_C(7)

enum a64_relay_label {
  A64_RELAY_WAIT = 0,
  A64_RELAY_START,
  A64_RELAY_LOOP,
  A64_RELAY_LEFT,
  A64_RELAY_RIGHT,
  A64_RELAY_WIN,
  A64_RELAY_DONE,
  A64_RELAY_LABEL_COUNT
};

typedef struct a64_relay_fixup {
  size_t operand_offset;
  enum a64_relay_label target;
  uint8_t absolute;
} a64_relay_fixup;

typedef struct a64_relay_builder {
  uint8_t code[A64_RELAY_GAME_MAX_BYTES];
  size_t length;
  size_t labels[A64_RELAY_LABEL_COUNT];
  uint8_t label_set[A64_RELAY_LABEL_COUNT];
  a64_relay_fixup fixups[24];
  size_t fixup_count;
} a64_relay_builder;

static inline int a64_relay_emit(a64_relay_builder *builder, uint8_t value) {
  if (builder->length >= sizeof(builder->code)) {
    return 0;
  }
  builder->code[builder->length++] = value;
  return 1;
}

static inline int a64_relay_emit_immediate(a64_relay_builder *builder,
                                           uint8_t opcode, uint8_t value) {
  return a64_relay_emit(builder, opcode) && a64_relay_emit(builder, value);
}

static inline int a64_relay_emit_absolute(a64_relay_builder *builder,
                                          uint8_t opcode,
                                          uint16_t address) {
  return a64_relay_emit(builder, opcode) &&
         a64_relay_emit(builder, (uint8_t)address) &&
         a64_relay_emit(builder, (uint8_t)(address >> 8U));
}

static inline int a64_relay_emit_fixup(a64_relay_builder *builder,
                                       uint8_t opcode,
                                       enum a64_relay_label target,
                                       uint8_t absolute) {
  size_t operand_bytes = absolute != 0U ? 2U : 1U;
  if (builder->fixup_count >=
          sizeof(builder->fixups) / sizeof(builder->fixups[0]) ||
      !a64_relay_emit(builder, opcode)) {
    return 0;
  }
  builder->fixups[builder->fixup_count++] = (a64_relay_fixup){
      .operand_offset = builder->length,
      .target = target,
      .absolute = absolute,
  };
  while (operand_bytes-- > 0U) {
    if (!a64_relay_emit(builder, 0U)) {
      return 0;
    }
  }
  return 1;
}

static inline int a64_relay_label(a64_relay_builder *builder,
                                  enum a64_relay_label label) {
  if (label >= A64_RELAY_LABEL_COUNT) {
    return 0;
  }
  builder->labels[label] = builder->length;
  builder->label_set[label] = 1U;
  return 1;
}

static inline int a64_relay_emit_store_imm(a64_relay_builder *builder,
                                           uint8_t value,
                                           uint16_t address) {
  return a64_relay_emit_immediate(builder, UINT8_C(0xA9), value) &&
         a64_relay_emit_absolute(builder, UINT8_C(0x8D), address);
}

static inline int a64_relay_emit_text(a64_relay_builder *builder,
                                      uint16_t address,
                                      const uint8_t *codes, size_t length) {
  size_t index;
  for (index = 0U; index < length; ++index) {
    if (!a64_relay_emit_store_imm(builder, codes[index],
                                  (uint16_t)(address + (uint16_t)index))) {
      return 0;
    }
  }
  return 1;
}

static inline int a64_relay_build_code(a64_relay_builder *builder) {
  static const uint8_t title[] = {18U, 5U, 12U, 1U, 25U}; /* RELAY */
  static const uint8_t waiting[] = {23U, 1U, 9U, 20U};   /* WAIT */
  static const uint8_t playing[] = {16U, 12U, 1U, 25U};  /* PLAY */
  static const uint8_t won[] = {23U, 9U, 14U};           /* WIN */
  uint8_t track_index;

  *builder = (a64_relay_builder){0};
  if (!a64_relay_emit_text(builder, UINT16_C(0x0400), title,
                           sizeof(title)) ||
      !a64_relay_emit_text(builder, UINT16_C(0x0428), waiting,
                           sizeof(waiting)) ||
      !a64_relay_label(builder, A64_RELAY_WAIT) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0xFF), UINT16_C(0xDC02)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0xFE), UINT16_C(0xDC00)) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0xAD), UINT16_C(0xDC01)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0x29), UINT8_C(0x02)) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_START, 0U) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0x4C), A64_RELAY_WAIT, 1U) ||
      !a64_relay_label(builder, A64_RELAY_START) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0x00), UINT16_C(0xDC02)) ||
      !a64_relay_emit_text(builder, UINT16_C(0x0428), playing,
                           sizeof(playing))) {
    return 0;
  }

  for (track_index = 0U; track_index <= A64_RELAY_TRACK_GOAL; ++track_index) {
    const uint8_t glyph = track_index == A64_RELAY_TRACK_GOAL
                              ? A64_RELAY_GOAL_GLYPH
                              : UINT8_C(0x20);
    if (!a64_relay_emit_store_imm(
            builder, glyph,
            (uint16_t)(A64_RELAY_TRACK_BASE + (uint16_t)track_index))) {
      return 0;
    }
  }
  if (!a64_relay_emit_immediate(builder, UINT8_C(0xA2), UINT8_C(0x00)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xA9),
                                A64_RELAY_PLAYER_GLYPH) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0x9D),
                               A64_RELAY_TRACK_BASE) ||
      !a64_relay_label(builder, A64_RELAY_LOOP) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xE0),
                                A64_RELAY_TRACK_GOAL) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_WIN, 0U) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0xAD), UINT16_C(0xDC01)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0x29), UINT8_C(0x08)) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_RIGHT, 0U) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0xAD), UINT16_C(0xDC01)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0x29), UINT8_C(0x04)) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_LEFT, 0U) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0xAD), UINT16_C(0xDC00)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0x29), UINT8_C(0x08)) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_RIGHT, 0U) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0xAD), UINT16_C(0xDC00)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0x29), UINT8_C(0x04)) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_LEFT, 0U) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0x4C), A64_RELAY_LOOP, 1U) ||
      !a64_relay_label(builder, A64_RELAY_LEFT) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xE0), UINT8_C(0x00)) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0xF0), A64_RELAY_LOOP, 0U) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xA9), UINT8_C(0x20)) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0x9D), A64_RELAY_TRACK_BASE) ||
      !a64_relay_emit(builder, UINT8_C(0xCA)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xA9),
                                A64_RELAY_PLAYER_GLYPH) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0x9D), A64_RELAY_TRACK_BASE) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0x4C), A64_RELAY_LOOP, 1U) ||
      !a64_relay_label(builder, A64_RELAY_RIGHT) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xA9), UINT8_C(0x20)) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0x9D), A64_RELAY_TRACK_BASE) ||
      !a64_relay_emit(builder, UINT8_C(0xE8)) ||
      !a64_relay_emit_immediate(builder, UINT8_C(0xA9),
                                A64_RELAY_PLAYER_GLYPH) ||
      !a64_relay_emit_absolute(builder, UINT8_C(0x9D), A64_RELAY_TRACK_BASE) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0x4C), A64_RELAY_LOOP, 1U) ||
      !a64_relay_label(builder, A64_RELAY_WIN) ||
      !a64_relay_emit_text(builder, UINT16_C(0x0400), won, sizeof(won)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0x44), UINT16_C(0xD400)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0x1D), UINT16_C(0xD401)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0x00), UINT16_C(0xD405)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0xF0), UINT16_C(0xD406)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0x11), UINT16_C(0xD404)) ||
      !a64_relay_emit_store_imm(builder, UINT8_C(0x0F), UINT16_C(0xD418)) ||
      !a64_relay_label(builder, A64_RELAY_DONE) ||
      !a64_relay_emit_fixup(builder, UINT8_C(0x4C), A64_RELAY_DONE, 1U)) {
    return 0;
  }

  for (track_index = 0U; track_index < builder->fixup_count; ++track_index) {
    const a64_relay_fixup *fixup = &builder->fixups[track_index];
    const size_t target = builder->labels[fixup->target];
    if (builder->label_set[fixup->target] == 0U) {
      return 0;
    }
    if (fixup->absolute != 0U) {
      const uint16_t address = (uint16_t)(A64_RELAY_GAME_ENTRY + target);
      builder->code[fixup->operand_offset] = (uint8_t)address;
      builder->code[fixup->operand_offset + 1U] =
          (uint8_t)(address >> 8U);
    } else {
      const ptrdiff_t displacement =
          (ptrdiff_t)target - (ptrdiff_t)(fixup->operand_offset + 1U);
      if (displacement < -128 || displacement > 127) {
        return 0;
      }
      builder->code[fixup->operand_offset] = (uint8_t)(int8_t)displacement;
    }
  }
  return 1;
}

/* Wrap the authored machine code in the one-line BASIC SYS 2061 envelope. */
static inline int a64_relay_game_generate(uint8_t *destination,
                                          size_t capacity_bytes,
                                          size_t *written_bytes,
                                          uint16_t *out_entry) {
  a64_relay_builder builder;
  const size_t code_offset = 14U;
  size_t index;
  if (destination == NULL || written_bytes == NULL || out_entry == NULL ||
      !a64_relay_build_code(&builder) ||
      builder.length > capacity_bytes || code_offset > capacity_bytes -
                                                     builder.length) {
    return 0;
  }
  destination[0] = UINT8_C(0x01);
  destination[1] = UINT8_C(0x08);
  destination[2] = UINT8_C(0x0B);
  destination[3] = UINT8_C(0x08);
  destination[4] = UINT8_C(0x0A);
  destination[5] = UINT8_C(0x00);
  destination[6] = UINT8_C(0x9E);
  destination[7] = (uint8_t)'2';
  destination[8] = (uint8_t)'0';
  destination[9] = (uint8_t)'6';
  destination[10] = (uint8_t)'1';
  destination[11] = 0U;
  destination[12] = 0U;
  destination[13] = 0U;
  for (index = 0U; index < builder.length; ++index) {
    destination[code_offset + index] = builder.code[index];
  }
  *written_bytes = code_offset + builder.length;
  *out_entry = A64_RELAY_GAME_ENTRY;
  return 1;
}

#endif
