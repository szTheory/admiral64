/* SPDX-License-Identifier: MIT */

#include <stdint.h>

#define SCREEN ((volatile uint8_t *)UINT16_C(0x0400))
#define COLOR_RAM ((volatile uint8_t *)UINT16_C(0xD800))
#define JOYSTICK_PORT_2 (*(volatile uint8_t *)UINT16_C(0xDC00))
#define JOYSTICK_PORT_2_DDR (*(volatile uint8_t *)UINT16_C(0xDC02))

#define SCREEN_WIDTH 40U
#define SCREEN_CELLS 1000U
#define PLAYER_ROW 14U
#define PLAYER_START 20U
#define PLAYER_GOAL 22U

static const uint8_t title[] = {20U, 18U, 1U, 9U, 12U, 32U,
                                17U, 21U, 5U, 19U, 20U};
static const uint8_t start_prompt[] = {6U, 9U, 18U, 5U, 32U, 20U, 15U,
                                       32U, 19U, 20U, 1U, 18U, 20U};
static const uint8_t play_hint[] = {18U, 9U, 7U, 8U, 20U, 32U, 20U, 15U,
                                    32U, 18U, 5U, 1U, 3U, 8U, 32U, 19U,
                                    20U, 1U, 18U};
static const uint8_t win_message[] = {25U, 15U, 21U, 32U, 23U, 9U, 14U};

static uint8_t player_column = PLAYER_START;
static uint8_t won = 0U;

static uint8_t joystick_pressed(void) {
  return (uint8_t)(~JOYSTICK_PORT_2);
}

static void clear_screen(void) {
  unsigned int cell;
  for (cell = 0U; cell < SCREEN_CELLS; ++cell) {
    SCREEN[cell] = UINT8_C(0x20);
    COLOR_RAM[cell] = UINT8_C(0x01);
  }
}

static void put_text(uint8_t row, uint8_t column, const uint8_t *text,
                     uint8_t length) {
  uint8_t index;
  const uint16_t offset =
      (uint16_t)row * (uint16_t)SCREEN_WIDTH + (uint16_t)column;
  for (index = 0U; index < length; ++index) {
    SCREEN[offset + index] = text[index];
  }
}

static void draw_title(void) {
  clear_screen();
  put_text(4U, 14U, title, (uint8_t)sizeof(title));
  put_text(8U, 13U, start_prompt, (uint8_t)sizeof(start_prompt));
}

static void draw_playfield(void) {
  const uint16_t row_start = (uint16_t)PLAYER_ROW * (uint16_t)SCREEN_WIDTH;
  clear_screen();
  put_text(4U, 14U, title, (uint8_t)sizeof(title));
  put_text(8U, 10U, play_hint, (uint8_t)sizeof(play_hint));
  SCREEN[row_start + PLAYER_START] = UINT8_C(0x00); /* @ */
  SCREEN[row_start + PLAYER_START + 1U] = UINT8_C(0x20);
  SCREEN[row_start + PLAYER_GOAL] = UINT8_C(0x2A); /* * */
}

static void move_right(void) {
  const uint16_t row_start = (uint16_t)PLAYER_ROW * (uint16_t)SCREEN_WIDTH;
  if (player_column < PLAYER_GOAL) {
    SCREEN[row_start + player_column] = UINT8_C(0x20);
    ++player_column;
    SCREEN[row_start + player_column] = UINT8_C(0x00);
    if (player_column == PLAYER_GOAL && won == 0U) {
      put_text(6U, 16U, win_message, (uint8_t)sizeof(win_message));
      won = 1U;
    }
  }
}

int main(void) {
  JOYSTICK_PORT_2_DDR = UINT8_C(0x00);
  draw_title();
  while ((joystick_pressed() & UINT8_C(0x10)) == 0U) {
  }
  while ((joystick_pressed() & UINT8_C(0x10)) != 0U) {
  }
  draw_playfield();
  for (;;) {
    if ((joystick_pressed() & UINT8_C(0x08)) != 0U) {
      move_right();
      while ((joystick_pressed() & UINT8_C(0x08)) != 0U) {
      }
    }
  }
  return 0;
}
