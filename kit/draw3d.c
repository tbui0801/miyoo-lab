/* draw3d.c: see draw3d.h.
 *
 * d3_draw turns, lights and clips triangles and only notes them down. d3_end sorts them near to far, so that what is hidden is
 * found out before its texture is read, and draws the picture in bands of 24 rows. A band and its depths fit in the processor's
 * 256 KB cache; main memory is ten times slower. Each core takes the next free band. */
#include "draw3d.h"
#include "miyoo.h"
#include <arm_neon.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BAND 24
#define NEAR 0.1f
typedef struct { float x, y, z, u, v; float32x4_t c; } eye;                    /* seen from the camera; c: r g b fog, 0 to 1 */
typedef struct { float x, y; float32x4_t t, c; } corner;                       /* on the screen; t: 1/z, u/z, v/z */
typedef struct { const corner *p[3]; const d3_texture *texture; int holes; float nearest; int top, bottom; } triangle;

int d3_drawn;
static int W, H, stride;
static float *depth;                     /* 1/z: larger is nearer; 0 is the sky */
static d3_vec cam, right_, up_, ahead, light = { 0.4f, 0.8f, 0.45f };
static float zoom = 200, shade = 0.4f, fog_from = 1e8f, fog_to = 1e9f;
static uint32_t sky;
#define MOST 32768                       /* triangles in a picture */
static corner *corners;
static triangle *tris;
static int corner_count, tri_count, bands, *band_start, *band_list, band_room;
static uint32_t *picture;
static eye *seen;
static int seen_room;

static inline float dot(d3_vec a, d3_vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
int d3_start(int w, int h)
{
    W = w; H = h; stride = w + 8; bands = (h + BAND - 1) / BAND;
    depth = aligned_alloc(64, ((size_t)stride * h * 4 + 63) & ~(size_t)63);
    corners = aligned_alloc(16, MOST * 4 * sizeof *corners);
    tris = aligned_alloc(16, MOST * sizeof *tris);
    band_start = malloc((bands + 1) * sizeof *band_start);
    d3_camera((d3_vec){ 0, 0, 0 }, 0, 0, 60);
    return depth && corners && tris && band_start;
}
d3_texture d3_make_texture(const d2_image *im)
{
    d3_texture t;
    memset(&t, 0, sizeof t);
    if (!im->px || im->w > 256 || im->h > 256 || (im->w & (im->w - 1)) || (im->h & (im->h - 1))) { mi_log("a texture's sides must be 1, 2, 4 ... 256, not %dx%d", im->w, im->h); return t; }
    while (1 << t.bits_w < im->w) t.bits_w++;
    while (1 << t.bits_h < im->h) t.bits_h++;
    for (int l = 0, w = im->w, h = im->h; l < D3_LEVELS; l++) {
        uint32_t *to = malloc((size_t)w * h * 4);
        if (!to) break;
        if (!l) memcpy(to, im->px, (size_t)w * h * 4);
        else for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { /* the average of four; of the solid ones for its color */
            const uint32_t *f = t.level[l - 1];
            uint32_t s[4] = { 0, 0, 0, 0 }, n = 0;
            for (int k = 0; k < 4; k++) {
                const uint32_t c = f[(y * 2 + (k >> 1)) * w * 2 + x * 2 + (k & 1)], solid = c >> 31;
                s[3] += c >> 24; n += solid;
                if (solid) { s[0] += c & 255; s[1] += c >> 8 & 255; s[2] += c >> 16 & 255; }
            }
            if (!n) n = 1;
            to[y * w + x] = (s[3] / 4) << 24 | (s[2] / n) << 16 | (s[1] / n) << 8 | s[0] / n;
        }
        t.level[l] = to; t.levels = l + 1;
        if (w < 2 || h < 2) break;
        w /= 2; h /= 2;
    }
    return t;
}
void d3_camera(d3_vec at, float yaw, float pitch, float view)
{
    const float sy = sinf(yaw), cy = cosf(yaw), sp = sinf(pitch), cp = cosf(pitch);
    cam = at;
    ahead = (d3_vec){ -sy * cp, sp, -cy * cp };
    right_ = (d3_vec){ cy, 0, -sy };
    up_ = (d3_vec){ sy * sp, cp, cy * sp };
    zoom = H * 0.5f / tanf(view * (3.14159265f / 360));
}
void d3_light(d3_vec to, float s) { const float n = 1 / sqrtf(dot(to, to) + 1e-12f); light = (d3_vec){ to.x * n, to.y * n, to.z * n }; shade = s; }
void d3_sky(uint32_t color, float from, float to) { sky = color & 0xFFFFFF; fog_from = from; fog_to = to; }
void d3_begin(void) { corner_count = tri_count = 0; }

/* ---- from the world to the screen ---- */
static inline float fog_at(float z) { const float f = (z - fog_from) / (fog_to - fog_from); return f < 0 ? 0 : f > 1 ? 1 : f; }
static inline void color_of(eye *e, uint32_t c, float lit)
{
    const float f = fog_at(e->z), k = lit * (1 - f) * (1 / 255.0f);
    e->c = (float32x4_t){ (c >> 16 & 255) * k, (c >> 8 & 255) * k, (c & 255) * k, f };
}
static inline void project(corner *to, const eye *e)
{
    const float i = 1 / e->z;
    to->x = W * 0.5f + e->x * i * zoom;
    to->y = H * 0.5f - e->y * i * zoom;
    to->t = (float32x4_t){ i, e->u * i, e->v * i, 0 };
    to->c = e->c;
}
static inline float least(float a, float b) { return a < b ? a : b; }
static inline float most(float a, float b) { return a > b ? a : b; }
/* the first dot whose middle is at or after v */
static inline int dot_from(float v, int end) { int n; v -= 0.5f; if (!(v > 0)) return 0; if (v >= (float)end) return end; n = (int)v; return n + ((float)n < v); }

static void note(const corner *a, const corner *b, const corner *c, const d3_texture *t, int holes, int two_sided)
{
    const float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    const int top = dot_from(least(a->y, least(b->y, c->y)), H), bottom = dot_from(most(a->y, most(b->y, c->y)), H);
    triangle *to = &tris[tri_count];
    if (top >= bottom || !(two_sided ? area != 0 : area < 0) || tri_count >= MOST) return;
    if (most(a->x, most(b->x, c->x)) <= 0 || least(a->x, least(b->x, c->x)) >= W) return;
    to->p[0] = a; to->p[1] = b; to->p[2] = c; to->texture = t; to->holes = holes; to->top = top; to->bottom = bottom;
    to->nearest = most(vgetq_lane_f32(a->t, 0), most(vgetq_lane_f32(b->t, 0), vgetq_lane_f32(c->t, 0)));
    tri_count++;
}
static void clipped(const eye *a, const eye *b, const eye *c, const d3_texture *t, int holes, int two_sided)
{
    const eye *in[3] = { a, b, c };
    corner *out = corners + corner_count;
    int n = 0;
    if (corner_count + 4 > MOST * 4) return;
    for (int i = 0; i < 3; i++) {
        const eye *p = in[i], *q = in[(i + 1) % 3];
        if (p->z >= NEAR) project(&out[n++], p);
        if ((p->z >= NEAR) != (q->z >= NEAR)) {
            const float k = (NEAR - p->z) / (q->z - p->z);
            eye m = { p->x + (q->x - p->x) * k, p->y + (q->y - p->y) * k, NEAR, p->u + (q->u - p->u) * k, p->v + (q->v - p->v) * k, p->c };
            m.c = vmlaq_n_f32(p->c, vsubq_f32(q->c, p->c), k);
            project(&out[n++], &m);
        }
    }
    if (n < 3) return;
    corner_count += n;
    for (int i = 2; i < n; i++) note(&out[0], &out[i - 1], &out[i], t, holes, two_sided);
}
void d3_draw_matrix(const d3_mesh *m, const float k[12])
{
    const corner *first;
    if (m->vertex_count < 1 || corner_count + m->vertex_count > MOST * 4) return;
    if (m->vertex_count > seen_room) {
        eye *more = aligned_alloc(16, (size_t)m->vertex_count * sizeof *more);
        if (!more) return;
        free(seen); seen = more; seen_room = m->vertex_count;
    }
    /* the camera's turn and the model's, in one */
    const d3_vec col[4] = { { k[0], k[4], k[8] }, { k[1], k[5], k[9] }, { k[2], k[6], k[10] }, { k[3] - cam.x, k[7] - cam.y, k[11] - cam.z } };
    float r[3][4], l[3];
    const float size2 = dot(col[0], col[0]), n1 = size2 > 0 ? 1 / sqrtf(size2) : 0;
    for (int i = 0; i < 4; i++) { r[0][i] = dot(right_, col[i]); r[1][i] = dot(up_, col[i]); r[2][i] = dot(ahead, col[i]); }
    for (int i = 0; i < 3; i++) l[i] = dot(light, col[i]) * n1;
    first = corners + corner_count;
    for (int i = 0; i < m->vertex_count; i++) {
        const d3_vertex *v = &m->vertices[i];
        const d3_vec p = v->at;
        eye *e = &seen[i];
        const float lit = l[0] * v->normal.x + l[1] * v->normal.y + l[2] * v->normal.z;
        e->x = r[0][0] * p.x + r[0][1] * p.y + r[0][2] * p.z + r[0][3];
        e->y = r[1][0] * p.x + r[1][1] * p.y + r[1][2] * p.z + r[1][3];
        e->z = r[2][0] * p.x + r[2][1] * p.y + r[2][2] * p.z + r[2][3];
        e->u = v->u; e->v = v->v;
        color_of(e, v->color, shade + (1 - shade) * (lit > 0 ? lit : 0));
        if (e->z >= NEAR) project(&corners[corner_count + i], e);
    }
    corner_count += m->vertex_count;
    for (int i = 0; i < m->triangle_count; i++) {
        const int a = m->corners[i * 3], b = m->corners[i * 3 + 1], c = m->corners[i * 3 + 2];
        const int behind = (seen[a].z < NEAR) + (seen[b].z < NEAR) + (seen[c].z < NEAR);
        if (behind == 3 || (seen[a].z > fog_to && seen[b].z > fog_to && seen[c].z > fog_to)) continue;
        if (behind) clipped(&seen[a], &seen[b], &seen[c], m->texture, m->holes, m->two_sided);
        else note(first + a, first + b, first + c, m->texture, m->holes, m->two_sided);
    }
}
void d3_draw(const d3_mesh *m, d3_vec at, float yaw, float size)
{
    const float s = sinf(yaw) * size, c = cosf(yaw) * size, k[12] = { c, 0, s, at.x, 0, size, 0, at.y, -s, 0, c, at.z };
    d3_draw_matrix(m, k);
}
void d3_billboard(const d3_texture *t, d3_vec foot, float w, float h)
{
    const d3_vec p = { foot.x - cam.x, foot.y - cam.y, foot.z - cam.z };
    const float x = dot(p, right_), y = dot(p, up_), z = dot(p, ahead);
    corner *to = corners + corner_count;
    if (z < NEAR || z > fog_to || corner_count + 4 > MOST * 4) return;
    for (int i = 0; i < 4; i++) {
        const int right = i == 1 || i == 2, top = i > 1;
        eye e = { x + (right ? w : -w) * 0.5f, y + (top ? h : 0), z, right ? 0.9999f : 0, top ? 0 : 0.9999f, vdupq_n_f32(0) };
        color_of(&e, 0xFFFFFF, 1);
        project(&to[i], &e);
    }
    corner_count += 4;
    note(&to[0], &to[1], &to[2], t, 1, 1);
    note(&to[0], &to[2], &to[3], t, 1, 1);
}

/* ---- dots, eight at a time ---- */
static const int32_t covers[9][8] = { { 0 }, { -1 }, { -1, -1 }, { -1, -1, -1 }, { -1, -1, -1, -1 }, { -1, -1, -1, -1, -1 }, { -1, -1, -1, -1, -1, -1 },
    { -1, -1, -1, -1, -1, -1, -1 }, { -1, -1, -1, -1, -1, -1, -1, -1 } };
static const float parts[9] = { 0, 1, 1 / 2.0f, 1 / 3.0f, 1 / 4.0f, 1 / 5.0f, 1 / 6.0f, 1 / 7.0f, 1 / 8.0f };
static const float steps[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
static const int16_t whole[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };

/* textured and holes are fixed in each caller, so each kind gets a loop of its own */
static inline __attribute__((always_inline)) void fill(const triangle *t, int from, int to, const int textured, const int holes)
{
    const corner *p = t->p[0], *q = t->p[1], *r = t->p[2], *s;
    if (q->y < p->y) { s = p; p = q; q = s; }
    if (r->y < p->y) { s = p; p = r; r = s; }
    if (r->y < q->y) { s = q; q = r; r = s; }
    const float bx = q->x - p->x, by = q->y - p->y, cx = r->x - p->x, cy = r->y - p->y, one = 1 / (bx * cy - cx * by);
    const float32x4_t tb = vsubq_f32(q->t, p->t), tc = vsubq_f32(r->t, p->t), cb = vsubq_f32(q->c, p->c), cc = vsubq_f32(r->c, p->c);
    const float32x4_t tx = vmulq_n_f32(vmlsq_n_f32(vmulq_n_f32(tb, cy), tc, by), one), ty = vmulq_n_f32(vmlsq_n_f32(vmulq_n_f32(tc, bx), tb, cx), one);
    const float32x4_t kx = vmulq_n_f32(vmlsq_n_f32(vmulq_n_f32(cb, cy), cc, by), one * 32767), ky = vmulq_n_f32(vmlsq_n_f32(vmulq_n_f32(cc, bx), cb, cx), one * 32767);
    const float32x4_t k0 = vmulq_n_f32(p->c, 32767);
    const float ix = vgetq_lane_f32(tx, 0), ux = vgetq_lane_f32(tx, 1), vx = vgetq_lane_f32(tx, 2);
    const float iy = vgetq_lane_f32(ty, 0), uy = vgetq_lane_f32(ty, 1), vy = vgetq_lane_f32(ty, 2);
    const float32x4_t ramp0 = vmulq_n_f32(vld1q_f32(steps), ix), ramp1 = vmulq_n_f32(vld1q_f32(steps + 4), ix);
    const int16x4_t kstep = vqmovn_s32(vcvtq_s32_f32(kx));
    const int16x8_t w8 = vld1q_s16(whole);
    const int16x8_t dr = vmulq_lane_s16(w8, kstep, 0), dg = vmulq_lane_s16(w8, kstep, 1), db = vmulq_lane_s16(w8, kstep, 2), df = vmulq_lane_s16(w8, kstep, 3);
    const int16x8_t sr = vdupq_n_s16((sky >> 16 & 255) << 7), sg = vdupq_n_s16((sky >> 8 & 255) << 7), sb = vdupq_n_s16((sky & 255) << 7);
    const float long_ = cx / cy, first = by > 0 ? bx / by : 0, second = r->y > q->y ? (r->x - q->x) / (r->y - q->y) : 0;
    const d3_texture *const tex = t->texture;
    const float tw = textured ? (float)(1 << tex->bits_w) : 1, th = textured ? (float)(1 << tex->bits_h) : 1;

    for (int y = from; y < to; y++) {
        const float yc = y + 0.5f, dy = yc - p->y;
        const float xa = p->x + dy * long_, xb = yc < q->y ? p->x + dy * first : q->x + (yc - q->y) * second;
        int x = dot_from(least(xa, xb), W);
        const int end = dot_from(most(xa, xb), W);
        if (x >= end) continue;
        const float dx = x + 0.5f - p->x;
        const float32x4_t here = vmlaq_n_f32(vmlaq_n_f32(p->t, tx, dx), ty, dy);
        float32x4_t k = vmlaq_n_f32(vmlaq_n_f32(k0, kx, dx), ky, dy);
        float i = vgetq_lane_f32(here, 0), uz = vgetq_lane_f32(here, 1), vz = vgetq_lane_f32(here, 2), z = 1 / i;
        uint32_t *out = picture + y * W + x;
        float *d = depth + y * stride + x;
        for (; x < end; x += 8, out += 8, d += 8) {
            const int n = end - x < 8 ? end - x : 8;
            const float i1 = i + ix * n, z1 = i1 > 1e-9f ? 1 / i1 : z;
            const float32x4_t near0 = vaddq_f32(vdupq_n_f32(i), ramp0), near1 = vaddq_f32(vdupq_n_f32(i), ramp1);
            const float32x4_t old0 = vld1q_f32(d), old1 = vld1q_f32(d + 4);
            /* depths are positive, and such numbers compare as whole ones do, which this processor does faster */
            uint32x4_t m0 = vandq_u32(vcgtq_s32(vreinterpretq_s32_f32(near0), vreinterpretq_s32_f32(old0)), vreinterpretq_u32_s32(vld1q_s32(covers[n])));
            uint32x4_t m1 = vandq_u32(vcgtq_s32(vreinterpretq_s32_f32(near1), vreinterpretq_s32_f32(old1)), vreinterpretq_u32_s32(vld1q_s32(covers[n] + 4)));
            const uint32x2_t any = vorr_u32(vorr_u32(vget_low_u32(m0), vget_high_u32(m0)), vorr_u32(vget_low_u32(m1), vget_high_u32(m1)));
            if (vget_lane_u32(vpmax_u32(any, any), 0)) {
                const int16x4_t kk = vqmovn_s32(vcvtq_s32_f32(k));
                const int16x8_t zero = vdupq_n_s16(0);
                const int16x8_t lr = vmaxq_s16(vaddq_s16(vdupq_lane_s16(kk, 0), dr), zero), lg = vmaxq_s16(vaddq_s16(vdupq_lane_s16(kk, 1), dg), zero);
                const int16x8_t lb = vmaxq_s16(vaddq_s16(vdupq_lane_s16(kk, 2), db), zero), lf = vmaxq_s16(vaddq_s16(vdupq_lane_s16(kk, 3), df), zero);
                int16x8_t tr, tg, tb_;
                if (textured) {
                    const float u = uz * z, v = vz * z, u1 = (uz + ux * n) * z1, v1 = (vz + vx * n) * z1;
                    /* how many of the texture's dots go by from one dot to the next, across or down: which smaller copy to use */
                    const float a = fabsf(z * (ux - u * ix)) * tw, b = fabsf(z * (uy - u * iy)) * tw, c = fabsf(z * (vx - v * ix)) * th, e = fabsf(z * (vy - v * iy)) * th;
                    union { float f; int32_t i; } size;
                    size.f = most(most(a, b), most(c, e)) * 1.4f;
                    int l = (size.i >> 23) - 127;
                    if (l < 0) l = 0;
                    if (l >= tex->levels) l = tex->levels - 1;
                    const uint32_t *at = tex->level[l];
                    const int shift = tex->bits_w - l;
                    const uint32_t mu = (1u << shift) - 1, mv = (1u << (tex->bits_h - l)) - 1;
                    const float su = 65536.0f * (1u << shift), sv = 65536.0f * (1u << (tex->bits_h - l));
                    /* only the part after the point matters, as textures repeat; without the rest the numbers stay small */
                    const float fu = u - floorf(u), fv = v - floorf(v);
                    uint32_t iu = (uint32_t)(int32_t)(fu * su), iv = (uint32_t)(int32_t)(fv * sv);
                    const uint32_t du = (uint32_t)(int32_t)((u1 - u) * su * parts[n]), dv = (uint32_t)(int32_t)((v1 - v) * sv * parts[n]);
                    uint32_t texel[8] __attribute__((aligned(16)));
                    for (int j = 0; j < 8; j++, iu += du, iv += dv) texel[j] = at[(iv >> 16 & mv) << shift | (iu >> 16 & mu)];
                    if (holes) {
                        m0 = vandq_u32(m0, vreinterpretq_u32_s32(vshrq_n_s32(vld1q_s32((int32_t *)texel), 31)));
                        m1 = vandq_u32(m1, vreinterpretq_u32_s32(vshrq_n_s32(vld1q_s32((int32_t *)texel + 4), 31)));
                    }
                    const uint8x8x4_t c4 = vld4_u8((uint8_t *)texel);
                    tb_ = vreinterpretq_s16_u16(vshll_n_u8(c4.val[0], 7)); tg = vreinterpretq_s16_u16(vshll_n_u8(c4.val[1], 7)); tr = vreinterpretq_s16_u16(vshll_n_u8(c4.val[2], 7));
                } else tr = tg = tb_ = vdupq_n_s16(255 << 7);
                uint8x8x4_t c;
                c.val[0] = vqrshrun_n_s16(vqaddq_s16(vqdmulhq_s16(tb_, lb), vqdmulhq_s16(sb, lf)), 7);
                c.val[1] = vqrshrun_n_s16(vqaddq_s16(vqdmulhq_s16(tg, lg), vqdmulhq_s16(sg, lf)), 7);
                c.val[2] = vqrshrun_n_s16(vqaddq_s16(vqdmulhq_s16(tr, lr), vqdmulhq_s16(sr, lf)), 7);
                c.val[3] = vdup_n_u8(0);
                uint32_t made[8] __attribute__((aligned(16)));
                vst4_u8((uint8_t *)made, c);
                vst1q_f32(d, vbslq_f32(m0, near0, old0)); vst1q_f32(d + 4, vbslq_f32(m1, near1, old1));
                if (n == 8) {
                    vst1q_u32(out, vbslq_u32(m0, vld1q_u32(made), vld1q_u32(out)));
                    vst1q_u32(out + 4, vbslq_u32(m1, vld1q_u32(made + 4), vld1q_u32(out + 4)));
                } else { /* never touch what is past the row's end: it may be the other core's */
                    uint32_t mask[8] __attribute__((aligned(16)));
                    vst1q_u32(mask, m0); vst1q_u32(mask + 4, m1);
                    for (int j = 0; j < n; j++) if (mask[j]) out[j] = made[j];
                }
            }
            i = i1; z = z1; uz += ux * 8; vz += vx * 8; k = vmlaq_n_f32(k, kx, 8);
        }
    }
}
static __attribute__((noinline)) void fill_colors(const triangle *t, int a, int b) { fill(t, a, b, 0, 0); }
static __attribute__((noinline)) void fill_texture(const triangle *t, int a, int b) { fill(t, a, b, 1, 0); }
static __attribute__((noinline)) void fill_holes(const triangle *t, int a, int b) { fill(t, a, b, 1, 1); }

static void draw_band(int n, void *unused)
{
    const int top = n * BAND, bottom = top + BAND < H ? top + BAND : H;
    (void)unused;
    memset(depth + top * stride, 0, (size_t)(bottom - top) * stride * 4);
    for (uint32_t *p = picture + top * W, *e = picture + bottom * W; p < e; p++) *p = sky;
    for (int i = band_start[n]; i < band_start[n + 1]; i++) {
        const triangle *t = &tris[band_list[i]];
        const int a = t->top > top ? t->top : top, b = t->bottom < bottom ? t->bottom : bottom;
        if (!t->texture || !t->texture->levels) fill_colors(t, a, b);
        else if (t->holes) fill_holes(t, a, b);
        else fill_texture(t, a, b);
    }
}
void d3_end(uint32_t *to)
{
    static int order[MOST], count[2050];
    int total = 0;
    picture = to; d3_drawn = tri_count;
    /* near to far, in steps of an eighth of a doubling: close enough, and quick */
    memset(count, 0, sizeof count);
#define STEP(i) (2047 - ({ union { float f; uint32_t u; } n = { .f = tris[i].nearest }; (int)(n.u >> 20 & 2047); }))
    for (int i = 0; i < tri_count; i++) { count[STEP(i) + 1]++; total += (tris[i].bottom - 1) / BAND - tris[i].top / BAND + 1; }
    for (int i = 0; i < 2048; i++) count[i + 1] += count[i];
    for (int i = 0; i < tri_count; i++) order[count[STEP(i)]++] = i;
    if (total > band_room) {
        free(band_list); band_room = total + 4096; band_list = malloc((size_t)band_room * sizeof *band_list);
        if (!band_list) { band_room = 0; return; }
    }
    /* each band's triangles, in that order */
    int at[64] = { 0 };
    for (int i = 0; i < tri_count; i++) for (int b = tris[i].top / BAND; b <= (tris[i].bottom - 1) / BAND; b++) at[b]++;
    band_start[0] = 0;
    for (int b = 0; b < bands; b++) { band_start[b + 1] = band_start[b] + at[b]; at[b] = band_start[b]; }
    for (int i = 0; i < tri_count; i++) for (int k = order[i], b = tris[k].top / BAND; b <= (tris[k].bottom - 1) / BAND; b++) band_list[at[b]++] = k;
    mi_both_cores(draw_band, bands, NULL);
}

/* ---- models ---- */
d3_mesh d3_load_obj(const char *path)
{
    d3_mesh m;
    FILE *f = fopen(path, "r");
    char line[512];
    int n[3] = { 0, 0, 0 }, room[3] = { 0, 0, 0 }, vroom = 0, troom = 0, bad = 0, no_normals = 0;
    float *list[3] = { NULL, NULL, NULL }; /* v, vt, vn: three numbers each */
    int (*keys)[4] = calloc(1 << 17, sizeof *keys);
    memset(&m, 0, sizeof m);
    if (!f || !keys) { mi_log("no model %s", path); if (f) fclose(f); free(keys); return m; }
    while (!bad && fgets(line, sizeof line, f)) {
        const int k = line[0] != 'v' ? -1 : line[1] == ' ' ? 0 : line[1] == 't' ? 1 : line[1] == 'n' ? 2 : -1;
        if (k >= 0) {
            if (n[k] == room[k]) { float *more = realloc(list[k], (size_t)(room[k] = room[k] * 2 + 256) * 12); if (!more) { bad = 1; break; } list[k] = more; }
            float *to = list[k] + n[k]++ * 3;
            to[0] = to[1] = to[2] = 0;
            if (sscanf(line + 2, "%f %f %f", &to[0], &to[1], &to[2]) < 2) bad = 1;
        } else if (line[0] == 'f' && line[1] == ' ') {
            int ring[32], c = 0;
            for (char *p = strtok(line + 2, " \t\r\n"); p && c < 32; p = strtok(NULL, " \t\r\n")) {
                int id[3] = { 0, 0, 0 };
                if (sscanf(p, "%d/%d/%d", &id[0], &id[1], &id[2]) < 2) sscanf(p, "%d//%d", &id[0], &id[2]);
                for (int j = 0; j < 3; j++) { if (id[j] < 0) id[j] += n[j] + 1; if (id[j] < 0 || id[j] > n[j]) bad = 1; }
                if (bad || !id[0]) { bad = 1; break; }
                if (!id[2]) no_normals = 1;
                unsigned h = (id[0] * 73856093u ^ id[1] * 19349663u ^ id[2] * 83492791u) & 0x1FFFF;
                while (keys[h][3] && (keys[h][0] != id[0] || keys[h][1] != id[1] || keys[h][2] != id[2])) h = (h + 1) & 0x1FFFF;
                if (!keys[h][3]) {
                    if (m.vertex_count == 65535) { mi_log("%s: more than 65535 corners, cut it into parts", path); bad = 1; break; }
                    if (m.vertex_count == vroom) { d3_vertex *more = realloc(m.vertices, (size_t)(vroom = vroom * 2 + 256) * sizeof *more); if (!more) { bad = 1; break; } m.vertices = more; }
                    d3_vertex *v = &m.vertices[m.vertex_count++];
                    memcpy(&v->at, list[0] + (id[0] - 1) * 3, 12);
                    v->u = id[1] ? list[1][(id[1] - 1) * 3] : 0; v->v = id[1] ? 1 - list[1][(id[1] - 1) * 3 + 1] : 0;
                    if (id[2]) memcpy(&v->normal, list[2] + (id[2] - 1) * 3, 12); else memset(&v->normal, 0, 12);
                    v->color = 0xFFFFFF;
                    memcpy(keys[h], id, sizeof id); keys[h][3] = m.vertex_count;
                }
                ring[c++] = keys[h][3] - 1;
            }
            for (int i = 2; i < c && !bad; i++) {
                if (m.triangle_count == troom) { uint16_t *more = realloc(m.corners, (size_t)(troom = troom * 2 + 256) * 6); if (!more) { bad = 1; break; } m.corners = more; }
                uint16_t *t = m.corners + m.triangle_count++ * 3;
                t[0] = ring[0]; t[1] = ring[i - 1]; t[2] = ring[i];
            }
        }
    }
    fclose(f);
    free(keys);
    for (int i = 0; i < 3; i++) free(list[i]);
    if (bad || !m.triangle_count) { mi_log("%s: not a model this can read", path); free(m.vertices); free(m.corners); memset(&m, 0, sizeof m); return m; }
    if (no_normals) { /* from the triangles around each corner */
        for (int i = 0; i < m.triangle_count; i++) {
            d3_vertex *a = &m.vertices[m.corners[i * 3]], *b = &m.vertices[m.corners[i * 3 + 1]], *c = &m.vertices[m.corners[i * 3 + 2]];
            const d3_vec p = { b->at.x - a->at.x, b->at.y - a->at.y, b->at.z - a->at.z }, q = { c->at.x - a->at.x, c->at.y - a->at.y, c->at.z - a->at.z };
            const d3_vec o = { p.y * q.z - p.z * q.y, p.z * q.x - p.x * q.z, p.x * q.y - p.y * q.x };
            d3_vertex *const all[3] = { a, b, c };
            for (int j = 0; j < 3; j++) { all[j]->normal.x += o.x; all[j]->normal.y += o.y; all[j]->normal.z += o.z; }
        }
        for (int i = 0; i < m.vertex_count; i++) { d3_vec *o = &m.vertices[i].normal; const float l = 1 / sqrtf(dot(*o, *o) + 1e-20f); o->x *= l; o->y *= l; o->z *= l; }
    }
    return m;
}
