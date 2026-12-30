/* draw2d.c: see draw2d.h */
#include "draw2d.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint32_t *to;
static int tw, th, layer;
void d2_target(uint32_t *px, int w, int h) { to = px; tw = w; th = h; layer = 0; }
void d2_layer(uint32_t *px, int w, int h) { d2_target(px, w, h); layer = 1; }

d2_image d2_load(const char *path)
{
    d2_image im = { 0, 0, NULL };
    uint8_t h[18];
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "no picture %s\n", path); return im; }
    if (fread(h, 1, 18, f) == 18 && h[2] == 2 && h[1] == 0 && (h[16] == 32 || h[16] == 24)) {
        const int w = h[12] | h[13] << 8, n = h[14] | h[15] << 8, b = h[16] / 8;
        uint8_t *row = malloc((size_t)w * b + 1);
        uint32_t *px = w && n && w <= 4096 && n <= 4096 ? malloc((size_t)w * n * 4) : NULL;
        int y = 0;
        fseek(f, h[0], SEEK_CUR);
        for (; px && row && y < n && fread(row, b, w, f) == (size_t)w; y++) {
            uint32_t *out = px + (h[17] & 32 ? y : n - 1 - y) * w;
            for (int x = 0; x < w; x++) out[x] = (b == 4 ? (uint32_t)row[x * 4 + 3] << 24 : 0xFF000000u) | row[x * b + 2] << 16 | row[x * b + 1] << 8 | row[x * b];
        }
        free(row);
        if (px && y == n) { im.w = w; im.h = n; im.px = px; } else free(px);
    }
    fclose(f);
    if (!im.px) fprintf(stderr, "%s: not a picture this can read (tools/png2tga.py makes them)\n", path);
    return im;
}
static inline uint32_t mix(uint32_t under, uint32_t c, uint32_t a) /* a: 0 to 256 */
{
    const uint32_t rb = ((c & 0xFF00FF) * a + (under & 0xFF00FF) * (256 - a)) >> 8, g = ((c & 0xFF00) * a + (under & 0xFF00) * (256 - a)) >> 8;
    return (rb & 0xFF00FF) | (g & 0xFF00);
}
static inline uint32_t put(uint32_t under, uint32_t c, uint32_t a) /* mix, and on a layer how solid the dot is afterwards */
{
    if (!layer) return mix(under, c, a);
    const uint32_t had = under >> 24, now = a + had * (256 - a) / 256;
    return (now > 255 ? 255 : now) << 24 | (had ? mix(under, c, a * 256 / now) : c & 0xFFFFFF);
}
void d2_clear(uint32_t c) { for (int i = 0; i < tw * th; i++) to[i] = c; }
void d2_rect(int x, int y, int w, int h, uint32_t c)
{
    const uint32_t a = c >> 24;
    if (layer && a == 0) c |= 0xFF000000u;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > tw) w = tw - x;
    if (y + h > th) h = th - y;
    for (int j = 0; j < h; j++) {
        uint32_t *p = to + (y + j) * tw + x;
        if (a == 0 || a == 255) for (int i = 0; i < w; i++) p[i] = c;
        else for (int i = 0; i < w; i++) p[i] = put(p[i], c, a + 1);
    }
}
void d2_part(const d2_image *im, int sx, int sy, int w, int h, int x, int y, int flags)
{
    int x0 = 0, y0 = 0, x1 = w, y1 = h;
    if (!im->px || sx < 0 || sy < 0 || sx + w > im->w || sy + h > im->h) return;
    if (x < 0) x0 = -x;
    if (y < 0) y0 = -y;
    if (x + x1 > tw) x1 = tw - x;
    if (y + y1 > th) y1 = th - y;
    for (int j = y0; j < y1; j++) {
        const uint32_t *in = im->px + (sy + (flags & D2_FLIP_Y ? h - 1 - j : j)) * im->w + sx + (flags & D2_FLIP_X ? w - 1 - x0 : x0);
        uint32_t *p = to + (y + j) * tw + x + x0;
        const int step = flags & D2_FLIP_X ? -1 : 1;
        for (int i = x0; i < x1; i++, in += step, p++) {
            const uint32_t c = *in, a = c >> 24;
            if (a == 255) *p = c; else if (a) *p = put(*p, c, a + 1);
        }
    }
}
void d2_draw(const d2_image *im, int x, int y, int flags) { d2_part(im, 0, 0, im->w, im->h, x, y, flags); }
void d2_tiles(const d2_image *sheet, int size, const uint8_t *map, int mw, int mh, int cx, int cy)
{
    const int across = sheet->w / size, x0 = cx < 0 ? 0 : cx / size, y0 = cy < 0 ? 0 : cy / size;
    if (!across) return;
    for (int y = y0; y < mh && y * size - cy < th; y++)
        for (int x = x0; x < mw && x * size - cx < tw; x++) {
            const int t = map[y * mw + x] - 1;
            if (t >= 0) d2_part(sheet, t % across * size, t / across * size, size, size, x * size - cx, y * size - cy, 0);
        }
}
/* space to Z: five columns each, the lowest bit at the top */
static const uint8_t font[59][5] = {
    {0,0,0,0,0},{0,0,95,0,0},{0,7,0,7,0},{20,127,20,127,20},{36,42,127,42,18},{35,19,8,100,98},{54,73,86,32,80},{0,0,7,0,0},{0,28,34,65,0},{0,65,34,28,0},
    {42,28,127,28,42},{8,8,62,8,8},{0,80,48,0,0},{8,8,8,8,8},{0,96,96,0,0},{32,16,8,4,2},{62,81,73,69,62},{0,66,127,64,0},{114,73,73,73,70},{33,65,73,77,51},
    {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,49},{65,33,17,9,7},{54,73,73,73,54},{70,73,73,41,30},{0,0,20,0,0},{0,64,52,0,0},{0,8,20,34,65},{20,20,20,20,20},
    {65,34,20,8,0},{2,1,89,9,6},{62,65,93,89,78},{124,18,17,18,124},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,65,62},{127,73,73,73,65},{127,9,9,9,1},{62,65,65,81,115},
    {127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},{127,2,28,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},
    {127,9,25,41,70},{38,73,73,73,50},{3,1,127,1,3},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},{3,4,120,4,3},{97,89,73,77,67} };
int d2_text_width(const char *s, int size) { const int n = (int)strlen(s); return n ? (n * 6 - 1) * size : 0; }
int d2_text(const char *s, int x, int y, int size, uint32_t color)
{
    const int w = d2_text_width(s, size);
    for (; *s; s++, x += 6 * size) {
        const int c = *s >= 'a' && *s <= 'z' ? *s - 32 : *s;
        if (c < ' ' || c > 'Z') continue;
        for (int i = 0; i < 5; i++) for (int j = 0; j < 7; j++) if (font[c - ' '][i] >> j & 1) d2_rect(x + i * size, y + j * size, size, size, color);
    }
    return w;
}
