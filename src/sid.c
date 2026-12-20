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

/* 12-bit noise output from taps 20, 18, 14, 11, 9, 5, 2 and 0, mapped into
 * waveform bits 11 down to 4. The low four waveform bits are grounded. */
static uint16_t a64_sid_noise12(uint32_t sr) {
  return (uint16_t)(
      ((sr & UINT32_C(0x100000)) >> 9) |  /* sr20 -> bit 11 */
      ((sr & UINT32_C(0x040000)) >> 8) |  /* sr18 -> bit 10 */
      ((sr & UINT32_C(0x004000)) >> 5) |  /* sr14 -> bit 9  */
      ((sr & UINT32_C(0x000800)) >> 3) |  /* sr11 -> bit 8  */
      ((sr & UINT32_C(0x000200)) >> 2) |  /* sr9  -> bit 7  */
      ((sr & UINT32_C(0x000020)) << 1) |  /* sr5  -> bit 6  */
      ((sr & UINT32_C(0x000004)) << 3) |  /* sr2  -> bit 5  */
      ((sr & UINT32_C(0x000001)) << 4));  /* sr0  -> bit 4  */
}

static void a64_sid_noise_clock(uint32_t *sr) {
  const uint32_t bit0 = ((*sr >> 22) ^ (*sr >> 17)) & UINT32_C(1);
  *sr = ((*sr << 1) | bit0) & UINT32_C(0x7FFFFF);
}

/* TEST falling completes one shift with the inverted bit 17 fed back. */
static void a64_sid_noise_test_shift(uint32_t *sr) {
  const uint32_t bit0 = ((~*sr) >> 17) & UINT32_C(1);
  *sr = ((*sr << 1U) | bit0) & UINT32_C(0x7FFFFF);
}

void a64_sid_reset(a64_sid *sid) {
  unsigned voice;
  memset(sid, 0, sizeof(*sid));
  for (voice = 0U; voice < 3U; ++voice) {
    sid->voices[voice].noise_lfsr = UINT32_C(0x7FFFFE);
  }
}

void a64_sid_write(a64_machine *machine, uint8_t reg, uint8_t value) {
  a64_sid *sid = &machine->sid;
  reg &= UINT8_C(0x1F);
  if (reg < UINT8_C(0x15)) {
    const unsigned voice = (unsigned)reg / 7U;
    const unsigned offset = (unsigned)reg % 7U;
    a64_sid_voice *entry = &sid->voices[voice];
    sid->registers[reg] = value;
    if (offset == 0U || offset == 1U) {
      const uint16_t base = (uint16_t)(7U * voice);
      entry->frequency = (uint16_t)((uint16_t)sid->registers[base] |
                                    ((uint16_t)sid->registers[base + 1U] << 8U));
    } else if (offset == 4U) {
      const uint8_t gate = (uint8_t)(value & 1U);
      const uint8_t test = (uint8_t)(value & UINT8_C(0x08));
      entry->waveform = (uint8_t)(value & UINT8_C(0xF0));
      if (test != 0U && entry->test == 0U) {
        /* TEST rising holds the oscillator at zero and starts the shift
         * register fade; a bounded TEST pulse avoids the fade entirely. */
        entry->test = 1U;
        entry->phase = 0U;
        entry->noise_pipeline = 0U;
        entry->noise_reset = UINT16_C(0x8000);
      } else if (test == 0U && entry->test != 0U) {
        entry->test = 0U;
        a64_sid_noise_test_shift(&entry->noise_lfsr);
      }
      if (gate != entry->gate) {
        entry->gate = gate;
        entry->envelope_stage = gate != 0U ? 1U : 4U;
      }
    } else if (offset == 5U) {
      entry->attack = (uint8_t)(value >> 4U);
    } else if (offset == 6U) {
      entry->release = (uint8_t)(value & UINT8_C(0x0F));
    }
    return;
  }
  if (reg == UINT8_C(0x18)) {
    sid->registers[reg] = (uint8_t)(value & UINT8_C(0x8F));
    return;
  }
  if (reg == UINT8_C(0x1B) || reg == UINT8_C(0x1C)) {
    /* Live voice-3 reads: writes to these two registers are ignored. */
    return;
  }
  sid->registers[reg] = value;
}

/* 12-bit voice-3 waveform value for the live $D41B read. */
static uint16_t a64_sid_voice3_dac12(const a64_sid *sid) {
  const a64_sid_voice *voice = &sid->voices[2];
  if ((voice->waveform & UINT8_C(0x10)) != 0U) {
    const uint16_t triangle_phase = (uint16_t)(voice->phase >> 12U);
    const int32_t triangle =
        triangle_phase < UINT16_C(2048)
            ? (int32_t)triangle_phase * 32 - INT32_C(32768)
            : INT32_C(98303) - (int32_t)triangle_phase * 32;
    return (uint16_t)((triangle + INT32_C(32768)) >> 4U);
  }
  if ((voice->waveform & UINT8_C(0x20)) != 0U) {
    return (uint16_t)((uint16_t)(voice->phase >> 8U) >> 4U);
  }
  if ((voice->waveform & UINT8_C(0x40)) != 0U) {
    const uint16_t pulse = (uint16_t)(sid->registers[16U] |
                                      ((uint16_t)(sid->registers[17U] & 0x0FU)
                                       << 8U));
    return (uint16_t)(voice->phase >> 12U) < pulse ? UINT16_C(4095) : 0U;
  }
  if ((voice->waveform & UINT8_C(0x80)) != 0U) {
    return a64_sid_noise12(voice->noise_lfsr);
  }
  return 0U;
}

uint8_t a64_sid_read(const a64_machine *machine, uint8_t reg) {
  reg &= UINT8_C(0x1F);
  if (reg == UINT8_C(0x1B)) {
    return (uint8_t)(a64_sid_voice3_dac12(&machine->sid) >> 4U);
  }
  if (reg == UINT8_C(0x1C)) {
    return (uint8_t)(machine->sid.voices[2].envelope >> 8U);
  }
  return machine->sid.registers[reg];
}

void a64_sid_tick(a64_machine *machine) {
  a64_sid *sid = &machine->sid;
  unsigned voice;
  for (voice = 0U; voice < 3U; ++voice) {
    a64_sid_voice *entry = &sid->voices[voice];
    const unsigned base = 7U * voice;
    const uint8_t decay = (uint8_t)(sid->registers[base + 5U] & UINT8_C(0x0F));
    const uint8_t sustain = (uint8_t)(sid->registers[base + 6U] >> 4U);
    const uint16_t sustain_level = (uint16_t)((uint16_t)sustain * UINT16_C(4369));
    if (entry->test != 0U) {
      /* TEST holds the oscillator at zero while the shift register fades. */
      if (entry->noise_reset != 0U) {
        entry->noise_reset--;
        if (entry->noise_reset == 0U) {
          const uint32_t faded =
              (entry->noise_lfsr | UINT32_C(1)) & UINT32_C(0x7FFFFF);
          entry->noise_lfsr =
              (faded | (faded << 1)) & UINT32_C(0x7FFFFF);
          if (entry->noise_lfsr != UINT32_C(0x7FFFFF)) {
            entry->noise_reset = UINT16_C(0x8000);
          }
        }
      }
    } else {
      const uint32_t before = entry->phase;
      const uint32_t noise_selected =
          (uint32_t)((entry->waveform & UINT8_C(0x80)) != 0U &&
                     (entry->waveform & UINT8_C(0x70)) == 0U);
      entry->phase = (entry->phase + entry->frequency) & UINT32_C(0x00FFFFFF);
      if ((~before & entry->phase & UINT32_C(0x080000)) != 0U) {
        /* reSID shifts the noise register two cycles after bit 19 rises. */
        if (noise_selected != 0U) {
          entry->noise_pipeline = 2U;
        }
      } else if (entry->noise_pipeline != 0U) {
        entry->noise_pipeline--;
        if (entry->noise_pipeline == 0U) {
          a64_sid_noise_clock(&entry->noise_lfsr);
        }
      }
    }
    if (entry->envelope_stage == 1U) {
      const uint32_t next = (uint32_t)entry->envelope + a64_sid_attack_step(entry->attack);
      if (next >= UINT16_MAX) {
        entry->envelope = UINT16_MAX;
        entry->envelope_stage = 2U;
      } else {
        entry->envelope = (uint16_t)next;
      }
    } else if (entry->envelope_stage == 2U) {
      if (entry->envelope > sustain_level) {
        const uint16_t step = a64_sid_decay_step(decay);
        entry->envelope = entry->envelope - sustain_level < step
                              ? sustain_level
                              : (uint16_t)(entry->envelope - step);
      } else {
        entry->envelope_stage = 3U;
      }
    } else if (entry->envelope_stage == 4U) {
      const uint16_t step = a64_sid_decay_step(entry->release);
      entry->envelope = entry->envelope < step
                            ? 0U
                            : (uint16_t)(entry->envelope - step);
      if (entry->envelope == 0U) {
        entry->envelope_stage = 0U;
      }
    }
  }
}

/* One voice's waveform scaled by its envelope, before master volume. */
static int32_t a64_sid_voice_sample(const a64_sid *sid, unsigned voice) {
  const a64_sid_voice *entry = &sid->voices[voice];
  const unsigned base = 7U * voice;
  const uint16_t phase = (uint16_t)(entry->phase >> 8U);
  int32_t waveform = 0;
  if ((entry->waveform & UINT8_C(0x10)) != 0U) {
    const uint16_t triangle_phase = (uint16_t)(entry->phase >> 12U);
    waveform = triangle_phase < UINT16_C(2048)
                   ? (int32_t)triangle_phase * 32 - INT32_C(32768)
                   : INT32_C(98303) - (int32_t)triangle_phase * 32;
  } else if ((entry->waveform & UINT8_C(0x20)) != 0U) {
    waveform = (int32_t)phase - INT32_C(32768);
  } else if ((entry->waveform & UINT8_C(0x40)) != 0U) {
    const uint16_t pulse = (uint16_t)(sid->registers[base + 2U] |
                                      ((uint16_t)(sid->registers[base + 3U] &
                                                  UINT8_C(0x0F))
                                       << 8U));
    waveform = (uint16_t)(entry->phase >> 12U) < pulse ? INT32_C(32767)
                                                       : -INT32_C(32768);
  } else if ((entry->waveform & UINT8_C(0x80)) != 0U) {
    waveform = ((int32_t)a64_sid_noise12(entry->noise_lfsr) << 4) -
               INT32_C(32768);
  }
  return (waveform * (int32_t)entry->envelope) / INT32_C(65535);
}

int16_t a64_sid_sample(const a64_machine *machine) {
  const a64_sid *sid = &machine->sid;
  const int32_t volume = (int32_t)(sid->registers[0x18U] & UINT8_C(0x0F));
  int32_t sum = a64_sid_voice_sample(sid, 0U) + a64_sid_voice_sample(sid, 1U);
  int32_t scaled;
  if ((sid->registers[0x18U] & UINT8_C(0x80)) == 0U) {
    sum += a64_sid_voice_sample(sid, 2U);
  }
  scaled = sum * volume / INT32_C(15);
  if (scaled > INT32_C(32767)) {
    return INT16_C(32767);
  }
  if (scaled < -INT32_C(32768)) {
    return -INT16_C(32768);
  }
  return (int16_t)scaled;
}
