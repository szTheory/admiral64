/*
 * Checks for the generated palette and the SID envelope step formula. The
 * palette reference below is written independently, in floating point, from
 * the documented luma levels and hue angles; the machine uses fixed point.
 */
#include "../src/machine_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

static void require(int condition, const char *name) {
  if (!condition) {
    (void)fprintf(stderr, "FAIL: %s\n", name);
    ++failures;
  }
}

static double clamp01(double value) {
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

static void reference_rgb(unsigned color, double rgb[3]) {
  /* Luma in 1/32 of white; hue sector below (negative: no chroma). */
  static const double luma[16] = {0, 32, 10, 20, 12, 16, 8, 24,
                                  12, 8, 16, 10, 15, 24, 15, 20};
  /* Hue sectors pinned from the cited analysis (RIGHTS.md, "Palette
   * provenance", item 2: Timmermann, "Calculating the color palette of the VIC
   * II"): purple 2, red and light red 4, orange 5, brown 6, yellow 7, green and
   * light green 10, cyan 12, blue and light blue 15. Angle = 11.25 + 22.5 * k
   * degrees. Orange and brown are one sector apart. */
  static const int sector[16] = {-1, -1, 4, 12, 2, 10, 15, 7,
                                 5,  6,  4, -1, -1, 10, 15, -1};
  const double pi = 3.14159265358979323846;
  const double y = luma[color] / 32.0;
  double u = 0.0;
  double v = 0.0;
  if (sector[color] >= 0) {
    const double angle = (11.25 + 22.5 * sector[color]) * pi / 180.0;
    u = 0.2 * cos(angle);
    v = 0.2 * sin(angle);
  }
  rgb[0] = clamp01(y + 1.140 * v);
  rgb[1] = clamp01(y - 0.395 * u - 0.581 * v);
  rgb[2] = clamp01(y + 2.032 * u);
}

static void test_palette(void) {
  uint8_t seen[16][3];
  for (unsigned color = 0U; color < 16U; ++color) {
    double expected[3];
    uint8_t rgb[3];
    reference_rgb(color, expected);
    a64_palette_rgb(color, rgb);
    memcpy(seen[color], rgb, 3U);
    for (unsigned i = 0U; i < 3U; ++i) {
      const double want = expected[i] * 255.0;
      require(fabs((double)rgb[i] - want) <= 1.5, "palette matches the reference");
    }
    if (color == 0U || color == 1U || color == 11U || color == 12U ||
        color == 15U) {
      require(rgb[0] == rgb[1] && rgb[1] == rgb[2], "greys carry no chroma");
    }
  }
  require(seen[0][0] == 0U && seen[1][0] == 255U, "black and white span the range");
  for (unsigned a = 0U; a < 16U; ++a) {
    for (unsigned b = a + 1U; b < 16U; ++b) {
      require(memcmp(seen[a], seen[b], 3U) != 0, "palette entries are distinct");
    }
  }
  /* The machine copies the generated values for rendering. */
  {
    a64_machine *machine = NULL;
    if (a64_machine_create(NULL, &machine) == A64_OK) {
      for (unsigned color = 0U; color < 16U; ++color) {
        require(memcmp(machine->palette[color], seen[color], 3U) == 0,
                "machine renders the generated palette");
      }
      a64_machine_destroy(&machine);
    } else {
      require(0, "machine creates");
    }
  }
}

static void test_sid_steps(void) {
  for (unsigned rate = 0U; rate < 16U; ++rate) {
    const unsigned attack = 2048U >> rate;
    const unsigned decay = 1024U >> rate;
    require(a64_sid_attack_step(rate) == (attack > 1U ? attack : 1U),
            "attack step halves per rate down to one");
    require(a64_sid_decay_step(rate) == (decay > 1U ? decay : 1U),
            "decay step halves per rate down to one");
  }
  require(a64_sid_attack_step(0U) == 2048U && a64_sid_attack_step(15U) == 1U,
          "attack endpoints");
  require(a64_sid_decay_step(0U) == 1024U && a64_sid_decay_step(15U) == 1U,
          "decay endpoints");
}

int main(void) {
  test_palette();
  test_sid_steps();
  return failures == 0 ? 0 : 1;
}
