/* draw2d.h: sprites, tiles and text, drawn into any 0x00RRGGBB picture (mi_pixels() for the screen). Nothing outside the
 * picture is written, so things may hang over its edges. */
#ifndef DRAW2D_H
#define DRAW2D_H
#include <stdint.h>
typedef struct { int w, h; uint32_t *px; } d2_image; /* 0xAARRGGBB; alpha 0 is see-through, 255 solid */
enum { D2_FLIP_X = 1, D2_FLIP_Y = 2 };

/* Where the drawing goes. Call it once after mi_start: d2_target(mi_pixels(), 320, 240) */
void d2_target(uint32_t *px, int w, int h);
/* The same for a picture that lies over another and keeps its see-through dots, as mi_sharp() gives. */
void d2_layer(uint32_t *px, int w, int h);
/* A .tga picture (tools/png2tga.py makes them from .png). px is NULL if it cannot be read. */
d2_image d2_load(const char *path);
void d2_clear(uint32_t color);
void d2_rect(int x, int y, int w, int h, uint32_t color);          /* color's top byte: 0 or 255 solid, between: see-through */
void d2_draw(const d2_image *im, int x, int y, int flags);          /* all of it */
void d2_part(const d2_image *im, int sx, int sy, int w, int h, int x, int y, int flags); /* a part, as from a sheet */
/* A map of square tiles, numbered along the sheet's rows from 1; 0 draws nothing. cx, cy: the map's dot at the top left. */
void d2_tiles(const d2_image *sheet, int size, const uint8_t *map, int mw, int mh, int cx, int cy);
/* Text in a built-in 5x7 font; lower case comes out as capitals. Gives its width. size 1 is small, 2 is easy to read. */
int d2_text(const char *s, int x, int y, int size, uint32_t color);
int d2_text_width(const char *s, int size);
#endif
