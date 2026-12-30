/* Coin Island: walk around in 3D, to take apart. Shows ground made in code, a model from a file, flat trees, fog and sounds.
 * Up and Down walk, Left and Right turn, L1 and R1 step sideways, A jumps, X shows the speed, hold MENU to leave. */
#include "draw3d.h"
#include "miyoo.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define W 320
#define H 240
#define PARTS 8          /* the ground is 8 x 8 parts, so that those behind you cost nothing */
#define CELLS 8          /* each of 8 x 8 squares */
#define STEP 2.0f        /* the side of a square */
#define HALF (PARTS * CELLS * STEP / 2)
#define TREES 90
#define COINS 12
#define SKY 0xA8D4F0

static float ground(float x, float z)
{
    const float r = sqrtf(x * x + z * z) / HALF, edge = r > 0.95f ? 0 : 1 - r * r * r * 1.17f;
    return (sinf(x * 0.11f) * cosf(z * 0.13f) * 3 + sinf(x * 0.05f + z * 0.07f) * 4 + 3.5f) * edge - 1.2f + edge;
}
static uint32_t ground_color(float y, float slope)
{
    return y < 0.25f ? 0xE8D8A0 : slope < 0.72f ? 0xA09488 : y > 6 ? 0x98B868 : 0x70B050;
}
static d3_mesh ground_part(int px, int pz, const d3_texture *t)
{
    d3_mesh m = { malloc((CELLS + 1) * (CELLS + 1) * sizeof(d3_vertex)), 0, malloc(CELLS * CELLS * 6 * sizeof(uint16_t)), 0, t, 0, 0 };
    for (int j = 0; j <= CELLS; j++) for (int i = 0; i <= CELLS; i++) {
        const float x = (px * CELLS + i) * STEP - HALF, z = (pz * CELLS + j) * STEP - HALF, y = ground(x, z);
        d3_vec n = { ground(x - 0.5f, z) - ground(x + 0.5f, z), 1, ground(x, z - 0.5f) - ground(x, z + 0.5f) };
        const float l = 1 / sqrtf(n.x * n.x + 1 + n.z * n.z);
        n = (d3_vec){ n.x * l, l, n.z * l };
        m.vertices[m.vertex_count++] = (d3_vertex){ { x, y, z }, n, i * 0.5f, j * 0.5f, ground_color(y, l) };
    }
    for (int j = 0; j < CELLS; j++) for (int i = 0; i < CELLS; i++) {
        const int a = j * (CELLS + 1) + i, c = a + CELLS + 1;
        const uint16_t k[6] = { a, c, a + 1, a + 1, c, c + 1 };
        for (int n = 0; n < 6; n++) m.corners[m.triangle_count * 3 + n] = k[n];
        m.triangle_count += 2;
    }
    return m;
}

int main(void)
{
    static d3_mesh land[PARTS][PARTS];
    static d3_vec trees[TREES], coins[COINS];
    static uint8_t taken[COINS];
    if (!mi_start(W, H) || !d3_start(W, H)) return 1;
    d2_image pictures[4] = { d2_load("assets/ground.tga"), d2_load("assets/tree.tga"), d2_load("assets/house.tga"), d2_load("assets/coin.tga") };
    d3_texture t[4];
    for (int i = 0; i < 4; i++) t[i] = d3_make_texture(&pictures[i]);
    for (int j = 0; j < PARTS; j++) for (int i = 0; i < PARTS; i++) land[j][i] = ground_part(i, j, &t[0]);
    d3_mesh house = d3_load_obj("assets/house.obj");
    house.texture = &t[2];
    /* the sea is a grid too, and follows you: fog is worked out at corners, so there must be some nearby */
    d3_vertex sea_corners[17 * 17];
    uint16_t sea_list[16 * 16 * 6];
    d3_mesh sea = { sea_corners, 17 * 17, sea_list, 0, NULL, 0, 0 };
    for (int j = 0; j < 17; j++) for (int i = 0; i < 17; i++) sea_corners[j * 17 + i] = (d3_vertex){ { (i - 8) * 11.0f, 0, (j - 8) * 11.0f }, { 0, 1, 0 }, 0, 0, 0x3C82BE };
    for (int j = 0; j < 16; j++) for (int i = 0; i < 16; i++) {
        const int a = j * 17 + i, k[6] = { a, a + 17, a + 1, a + 1, a + 17, a + 18 };
        for (int n = 0; n < 6; n++) sea_list[sea.triangle_count * 3 + n] = (uint16_t)k[n];
        sea.triangle_count += 2;
    }
    const d3_vec home = { 4, ground(4, -10) - 0.1f, -10 };
    const mi_sound jump = mi_wav("assets/jump.wav"), coin = mi_wav("assets/coin.wav");
    srand(7);
    for (int i = 0; i < TREES + COINS;) { /* on dry land, not in the house */
        const float x = (rand() % 1000 / 500.0f - 1) * HALF * 0.85f, z = (rand() % 1000 / 500.0f - 1) * HALF * 0.85f, y = ground(x, z);
        if (y < 0.8f || hypotf(x - home.x, z - home.z) < 6 || hypotf(x, z - 6) < 4) continue;
        if (i < TREES) trees[i] = (d3_vec){ x, y - 0.1f, z }; else coins[i - TREES] = (d3_vec){ x, y, z };
        i++;
    }
    coins[0] = (d3_vec){ 0.5f, ground(0.5f, -1), -1 }; /* one in sight at the start */

    float x = 0, z = 6, y = ground(0, 6), vy = 0, yaw = 0, speed = 0, bob = 0;
    int found = 0, show_speed = 0;
    for (unsigned n = 0; mi_frame(30); n++) {
        const float dt = 1 / 30.0f;
        yaw += ((mi_held & MI_LEFT ? 1 : 0) - (mi_held & MI_RIGHT ? 1 : 0)) * 2.2f * dt;
        speed += (((mi_held & MI_UP ? 7.0f : 0) - (mi_held & MI_DOWN ? 5.0f : 0)) - speed) * 0.25f;
        const float side = (mi_held & MI_R1 ? 5.0f : 0) - (mi_held & MI_L1 ? 5.0f : 0);
        const float nx = x + (-sinf(yaw) * speed + cosf(yaw) * side) * dt, nz = z + (-cosf(yaw) * speed - sinf(yaw) * side) * dt;
        if (ground(nx, nz) > -0.4f && hypotf(nx - home.x, nz - home.z) > 2) { x = nx; z = nz; } /* not into the sea, not into the house */
        const float floor = ground(x, z);
        if (mi_pressed & MI_A && y <= floor + 0.05f) { vy = 6; mi_play(&jump, 0.4f, 0); }
        vy -= 15 * dt; y += vy * dt;
        if (y < floor || (vy <= 0 && y < floor + 0.3f)) { y = floor; vy = 0; }
        bob += speed * dt * 1.6f;
        if (mi_pressed & MI_X) show_speed = !show_speed;

        d3_sky(SKY, 25, 75);
        d3_camera((d3_vec){ x, y + 1.7f + sinf(bob) * 0.06f, z }, yaw, -0.06f, 62);
        d3_begin();
        d3_draw(&sea, (d3_vec){ x, sinf(n * 0.04f) * 0.08f, z }, 0, 1);
        for (int j = 0; j < PARTS; j++) for (int i = 0; i < PARTS; i++) { /* leave out what is behind you or lost in the fog */
            const float part = CELLS * STEP, cx = (i + 0.5f) * part - HALF - x, cz = (j + 0.5f) * part - HALF - z;
            const float along = -sinf(yaw) * cx - cosf(yaw) * cz;
            if (along > -part && cx * cx + cz * cz < 87 * 87) d3_draw(&land[j][i], (d3_vec){ 0, 0, 0 }, 0, 1);
        }
        d3_draw(&house, home, 0.5f, 1.6f);
        for (int i = 0; i < TREES; i++) d3_billboard(&t[1], trees[i], 3.6f, 4.2f);
        for (int i = 0; i < COINS; i++) if (!taken[i]) {
            d3_vec c = coins[i];
            if (hypotf(c.x - x, c.z - z) < 1.4f) { taken[i] = 1; found++; mi_play(&coin, 0.5f, 0); }
            c.y += 0.5f + sinf(n * 0.1f + i) * 0.15f;
            d3_billboard(&t[3], c, 0.9f * fabsf(cosf(n * 0.08f + i)) + 0.08f, 0.9f);
        }
        d3_end(mi_pixels());

        char s[64];
        snprintf(s, sizeof s, found == COINS ? "ALL %d COINS!" : "COINS %d/%d", found, COINS);
        /* the words go on a finer picture over the game's: small letters are hard to read at 320x240 */
        d2_layer(mi_sharp(12, 42), W * 2, H * 2);
        d2_text(s, 18, 18, 3, 0x203040); d2_text(s, 16, 16, 3, found == COINS ? 0xFFD23F : 0xFFFFFF);
        if (show_speed) { snprintf(s, sizeof s, "%d TRIANGLES  %d.%d MS", d3_drawn, (int)mi_busy, (int)(mi_busy * 10) % 10); mi_sharp(H * 2 - 30, H * 2); d2_text(s, 16, H * 2 - 26, 2, 0xFFFFFF); }
    }
    mi_stop();
}
