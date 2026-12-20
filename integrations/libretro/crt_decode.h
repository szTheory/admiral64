#ifndef ADMIRAL64_CRT_DECODE_H
#define ADMIRAL64_CRT_DECODE_H

#include <admiral64/machine.h>

#include <stddef.h>
#include <stdint.h>

/* The decoder resolves the layout and the ROM spans the machine will borrow
 * for the boot call. The spans stay borrowed from the caller's bytes. */
typedef struct a64_crt_spans {
  const uint8_t *roml;
  const uint8_t *romh;
  a64_cartridge_layout layout;
  a64_rom_view banks[A64_CARTRIDGE_MAX_BANKS];
  size_t bank_count;
} a64_crt_spans;

/* Decode a CRT file image into the layout and spans the machine boots. Returns
 * NULL on success or a stable refusal string naming the cause. The parser is a
 * pure function of the bytes: every header and CHIP field is length-checked
 * before it is read. */
const char *a64_parse_crt(const uint8_t *data, size_t size, a64_crt_spans *out);

/* Fill *out with the production descriptor for a banked layout. This is the one
 * production source of the mapper constants; the adapter builds banked images
 * from it and the tests compare their independent descriptors against it.
 * Returns 1 for the four banked layouts and 0 for every other layout, leaving
 * *out untouched in that case. */
int a64_crt_descriptor_for_layout(a64_cartridge_layout layout,
                                  a64_cartridge_descriptor *out);

#endif
