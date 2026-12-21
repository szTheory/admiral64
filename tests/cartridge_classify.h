#ifndef ADMIRAL64_CARTRIDGE_CLASSIFY_H
#define ADMIRAL64_CARTRIDGE_CLASSIFY_H

#include <stddef.h>
#include <stdint.h>

/* Tag a raw CRT image from its header and CHIP shape, independent of the
 * decoder. Never returns NULL and reads no byte past a checked bound: a NULL
 * pointer, a file shorter than the 64-byte header, a foreign signature or a
 * header size other than 64 all return "refused-header". The tag names the
 * layout the decoder would accept, "bank-switched" for a refused non-zero
 * hardware type, or a "refused-*" category. */
const char *a64_classify_crt_bytes(const uint8_t *bytes, size_t size);

#endif
