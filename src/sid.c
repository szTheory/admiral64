#include "machine_internal.h"

#include <stdint.h>
#include <string.h>

/*
 * Envelope steps are original and deliberately simple: each rate setting
 * halves the step of the one before it, from 2048 (attack) or 1024 (decay and
 * release) per tick down to a floor of one. They are not the chip's
 * rate-counter periods and are not taken from another emulator.
 */
uint16_t a64_sid_attack_step(unsigned rate) {
  const unsigned shifted = 2048U >> (rate & 15U);
  return (uint16_t)(shifted > 1U ? shifted : 1U);
}

uint16_t a64_sid_decay_step(unsigned rate) {
  const unsigned shifted = 1024U >> (rate & 15U);
  return (uint16_t)(shifted > 1U ? shifted : 1U);
}

void a64_sid_reset(a64_sid *sid) {
  memset(sid, 0, sizeof(*sid));
}

void a64_sid_write(a64_machine *machine, uint8_t reg, uint8_t value) {
  a64_sid *sid = &machine->sid;
  reg &= UINT8_C(0x1F);
  sid->registers[reg] = value;
  if (reg == 0U || reg == 1U) {
    sid->frequency = (uint16_t)((uint16_t)sid->registers[0U] |
                                ((uint16_t)sid->registers[1U] << 8U));
  } else if (reg == 4U) {
    const uint8_t gate = (uint8_t)(value & 1U);
    sid->waveform = (uint8_t)(value & UINT8_C(0xF0));
    if (gate != sid->gate) {
      sid->gate = gate;
      sid->envelope_stage = gate != 0U ? 1U : 4U;
    }
  } else if (reg == 5U) {
    sid->attack = (uint8_t)(value >> 4U);
  } else if (reg == 6U) {
    sid->release = (uint8_t)(value & UINT8_C(0x0F));
  }
}

uint8_t a64_sid_read(const a64_machine *machine, uint8_t reg) {
  reg &= UINT8_C(0x1F);
  return machine->sid.registers[reg];
}

void a64_sid_tick(a64_machine *machine) {
  a64_sid *sid = &machine->sid;
  const uint8_t decay = (uint8_t)(sid->registers[5U] & UINT8_C(0x0F));
  const uint8_t sustain = (uint8_t)(sid->registers[6U] >> 4U);
  const uint16_t sustain_level = (uint16_t)((uint16_t)sustain * UINT16_C(4369));
  sid->phase = (sid->phase + sid->frequency) & UINT32_C(0x00FFFFFF);
  if (sid->envelope_stage == 1U) {
    const uint32_t next = (uint32_t)sid->envelope + a64_sid_attack_step(sid->attack);
    if (next >= UINT16_MAX) {
      sid->envelope = UINT16_MAX;
      sid->envelope_stage = 2U;
    } else {
      sid->envelope = (uint16_t)next;
    }
  } else if (sid->envelope_stage == 2U) {
    if (sid->envelope > sustain_level) {
      const uint16_t step = a64_sid_decay_step(decay);
      sid->envelope = sid->envelope - sustain_level < step
                          ? sustain_level
                          : (uint16_t)(sid->envelope - step);
    } else {
      sid->envelope_stage = 3U;
    }
  } else if (sid->envelope_stage == 4U) {
    const uint16_t step = a64_sid_decay_step(sid->release);
    sid->envelope = sid->envelope < step
                        ? 0U
                        : (uint16_t)(sid->envelope - step);
    if (sid->envelope == 0U) {
      sid->envelope_stage = 0U;
    }
  }
}

int16_t a64_sid_sample(const a64_machine *machine) {
  const a64_sid *sid = &machine->sid;
  const uint16_t phase = (uint16_t)(sid->phase >> 8U);
  const int32_t volume = (int32_t)(sid->registers[0x18U] & UINT8_C(0x0F));
  int32_t waveform = 0;
  if ((sid->waveform & UINT8_C(0x10)) != 0U) {
    const uint16_t triangle_phase = (uint16_t)(sid->phase >> 12U);
    waveform = triangle_phase < UINT16_C(2048)
                   ? (int32_t)triangle_phase * 32 - INT32_C(32768)
                   : INT32_C(98303) - (int32_t)triangle_phase * 32;
  } else if ((sid->waveform & UINT8_C(0x20)) != 0U) {
    waveform = (int32_t)phase - INT32_C(32768);
  } else if ((sid->waveform & UINT8_C(0x40)) != 0U) {
    const uint16_t pulse = (uint16_t)(sid->registers[2U] |
                                      ((uint16_t)(sid->registers[3U] & 0x0FU)
                                       << 8U));
    waveform = (uint16_t)(sid->phase >> 12U) < pulse ? INT32_C(32767)
                                                     : -INT32_C(32768);
  } else if ((sid->waveform & UINT8_C(0x80)) != 0U) {
    waveform = (sid->phase & UINT32_C(0x00800000)) != 0U ? INT32_C(32767)
                                                        : -INT32_C(32768);
  }
  waveform = (waveform * (int32_t)sid->envelope) / INT32_C(65535);
  return (int16_t)(waveform * volume / INT32_C(15));
}
