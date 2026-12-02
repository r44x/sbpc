/* Minimal PNG writer (uncompressed deflate) and reader, no dependencies. Pixels are 0xAARRGGBB. */
#ifndef SBPC_PNG_H
#define SBPC_PNG_H

#include <stdbool.h>
#include <stdint.h>

bool png_write(const char *path, const uint32_t *argb, int w, int h);         /* RGB: alpha dropped */
bool png_write_alpha(const char *path, const uint32_t *argb, int w, int h);   /* RGBA */
/* Any 8-bit (or palette / grey with fewer bits) non-interlaced PNG; *argb is malloc'd (free it). */
bool png_read(const char *path, uint32_t **argb, int *w, int *h);

#endif
