/* draw3d.h: a small 3D engine for a machine without a graphics chip. Textured, lit, fogged triangles with a depth buffer, drawn on
 * both cores. Y is up. With yaw 0 you look along -Z, with +X to your right; a larger yaw turns left. The front of a triangle is the
 * side from which its corners run anticlockwise, as in .obj files.
 *
 *     d3_start(320, 240);
 *     each picture:  d3_camera(...); d3_begin(); d3_draw(...); d3_draw(...); d3_end(mi_pixels());
 *
 * Measure with your own scene; a few thousand triangles at 320x240 is what to aim for. */
#ifndef DRAW3D_H
#define DRAW3D_H
#include "draw2d.h"
typedef struct { float x, y, z; } d3_vec;
/* color: 0x00RRGGBB, what the texture is multiplied by; 0xFFFFFF leaves it as it is */
typedef struct { d3_vec at, normal; float u, v; uint32_t color; } d3_vertex;
#define D3_LEVELS 9
typedef struct { int levels, bits_w, bits_h; uint32_t *level[D3_LEVELS]; } d3_texture;
typedef struct {
    d3_vertex *vertices; int vertex_count;
    uint16_t *corners; int triangle_count; /* three corners a triangle */
    const d3_texture *texture;             /* NULL: only colors */
    int holes, two_sided;                  /* holes: leave out the texture's see-through dots (leaves, fences) */
} d3_mesh;

int d3_start(int w, int h);
/* From a picture whose sides are 1, 2, 4 ... 256. Also makes the smaller copies that keep far things from shimmering. */
d3_texture d3_make_texture(const d2_image *im);
/* A .obj model (corners, texture places, normals). Give it a texture afterwards. triangle_count is 0 if it cannot be read. */
d3_mesh d3_load_obj(const char *path);

void d3_camera(d3_vec at, float yaw, float pitch, float view_degrees);     /* angles in radians; view: top to bottom, 60 is usual */
void d3_light(d3_vec towards_light, float shade);                          /* shade: how light the dark side is, 0 to 1 */
void d3_sky(uint32_t color, float fog_from, float fog_to);                 /* things fade into this color; also how far you see */
void d3_begin(void);
void d3_draw(const d3_mesh *m, d3_vec at, float yaw, float size);
void d3_draw_matrix(const d3_mesh *m, const float matrix[12]);             /* 3 rows of 4; for anything d3_draw cannot do */
void d3_billboard(const d3_texture *t, d3_vec foot, float w, float h);     /* a flat picture that always faces you: trees, coins */
void d3_end(uint32_t *to);                                                 /* draws it all. to: w x h dots */
extern int d3_drawn;                                                       /* triangles in the last picture */
#endif
