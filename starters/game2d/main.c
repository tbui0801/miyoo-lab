/* Fox Run: a small platform game, to take apart. Shows a tile map, a sprite sheet, sounds, a tune and a save.
 * D-pad runs, A jumps, START pauses, hold MENU to leave. */
#include "draw2d.h"
#include "miyoo.h"
#include <stdio.h>
#include <string.h>

#define W 320
#define H 240
#define SIZE 16
#define COLS 60
#define ROWS 15
/* G grass, D earth, o coin, ^ spikes, # brick, F the flag, @ where the fox starts */
static const char *const level[ROWS] = {
    "............................................................",
    "............................................................",
    "............................................................",
    "............................................................",
    "............................................................",
    "..........................................o.................",
    ".............................oo..........###................",
    ".........o........................o..............oo.........",
    "........###.....o.o........####..###................o.......",
    "...............................................###..........",
    "...@.........#######...oo............ooo...............o..F.",
    ".......oo..............GGG..............................GGG.",
    "GGGGGGGGGGGG..^^^...GGGDDDGGGGGG..GGGGGGGGG^^GGGGG..GGGGDDDG",
    "DDDDDDDDDDDDGGGGGGGGDDDDDDDDDDDD..DDDDDDDDDGGDDDDD..DDDDDDDD",
    "DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD..DDDDDDDDDDDDDDDD..DDDDDDDD" };
enum { NOTHING, GRASS, EARTH, COIN, SPIKES, BRICK, FLAG };
static uint8_t map[ROWS * COLS];
static float x, y, vx, vy;
static int on_ground, faces_left, coins, all_coins, won;
static struct { int version, most_coins; } save = { 1, 0 };

static int tile(int px, int py) { return px < 0 || px >= COLS * SIZE ? BRICK : py < 0 || py >= ROWS * SIZE ? NOTHING : map[py / SIZE * COLS + px / SIZE]; }
static int solid(int px, int py) { const int t = tile(px, py); return t == GRASS || t == EARTH || t == BRICK; }
/* the fox is 10 dots wide and 15 high, inside its 16x16 picture */
static int stuck(float fx, float fy) { for (int j = 1; j <= 15; j += 7) for (int i = 3; i <= 12; i += 9) if (solid((int)fx + i, (int)fy + j)) return 1; return 0; }

static void restart(void)
{
    coins = all_coins = won = 0; vx = vy = 0;
    for (int r = 0; r < ROWS; r++) for (int c = 0; c < COLS; c++) {
        const char *const kinds = ".GDo^#F", *k = strchr(kinds, level[r][c]);
        map[r * COLS + c] = k ? (uint8_t)(k - kinds) : NOTHING;
        if (level[r][c] == '@') { x = c * SIZE; y = r * SIZE; }
        if (level[r][c] == 'o') all_coins++;
    }
}

int main(void)
{
    if (!mi_start(W, H)) return 1;
    d2_target(mi_pixels(), W, H);
    const d2_image fox = d2_load("assets/fox.tga"), tiles = d2_load("assets/tiles.tga");
    const mi_sound jump = mi_wav("assets/jump.wav"), coin = mi_wav("assets/coin.wav"), hurt = mi_wav("assets/hurt.wav"), tune = mi_wav("assets/tune.wav");
    int paused = 0, before[2];
    if (mi_load("save", before, sizeof before) == sizeof before && before[0] == save.version) save.most_coins = before[1];
    restart();
    mi_play(&tune, 0.5f, 1);

    for (unsigned t = 0; mi_frame(60); t++) {
        if (mi_pressed & MI_START) paused = !paused;
        if (won && mi_pressed & MI_A) restart();
        else if (!paused && !won) {
            const float want = mi_held & MI_RIGHT ? 2 : mi_held & MI_LEFT ? -2 : 0;
            vx += (want - vx) * 0.2f;
            if (want != 0) faces_left = want < 0;
            if (mi_pressed & MI_A && on_ground) { vy = -5.4f; mi_play(&jump, 0.5f, 0); }
            if (mi_released & MI_A && vy < -2) vy = -2; /* a short press is a small jump */
            vy += 0.27f; if (vy > 6) vy = 6;
            /* one way at a time, a dot at a time, so that nothing is ever inside a wall */
            for (float left = vx; left != 0;) { const float s = left > 1 ? 1 : left < -1 ? -1 : left; if (stuck(x + s, y)) { vx = 0; break; } x += s; left -= s; }
            on_ground = 0;
            for (float left = vy; left != 0;) { const float s = left > 1 ? 1 : left < -1 ? -1 : left; if (stuck(x, y + s)) { on_ground = vy > 0; vy = 0; break; } y += s; left -= s; }
            const int mx = (int)x + 8, my = (int)y + 9, here = tile(mx, my);
            if (here == COIN) { map[my / SIZE * COLS + mx / SIZE] = NOTHING; coins++; mi_play(&coin, 0.5f, 0); }
            if (tile(mx, (int)y + 14) == SPIKES || y > ROWS * SIZE) { mi_play(&hurt, 0.5f, 0); restart(); }
            if (here == FLAG) {
                won = 1;
                if (coins > save.most_coins) { save.most_coins = coins; mi_save("save", &save, sizeof save); }
            }
        }

        int cam = (int)x + 8 - W / 2;
        if (cam < 0) cam = 0;
        if (cam > COLS * SIZE - W) cam = COLS * SIZE - W;
        for (int j = 0; j < H; j++) d2_rect(0, j, W, 1, 0x70B8E8 + (uint32_t)(j / 4) * 0x010100);
        for (int i = 0; i < 9; i++) { /* hills, which pass more slowly than what is near */
            const int hx = i * 90 - cam / 3 % 90 - 40;
            for (int r = 0; r < 50; r++) d2_rect(hx + 50 - r, 142 + r, r * 2, 1, 0x7CC09A);
        }
        d2_rect(0, 192, W, 48, 0x7CC09A);
        d2_tiles(&tiles, SIZE, map, COLS, ROWS, cam, 0);
        const int step = !on_ground ? 1 : vx > 0.4f || vx < -0.4f ? 1 + (int)(t / 6 % 2) : 0;
        d2_part(&fox, step * 16, 0, 16, 16, (int)x - cam, (int)y, faces_left ? D2_FLIP_X : 0);

        char s[48];
        snprintf(s, sizeof s, "COINS %d/%d  BEST %d", coins, all_coins, save.most_coins);
        /* the words go on a finer picture over the game's: small letters are hard to read at 320x240 */
        d2_layer(mi_sharp(0, 36), W * 2, H * 2);
        d2_rect(0, 0, W * 2, 36, 0x80102030);
        d2_text(s, 16, 8, 3, 0xFFFFFF);
        const char *big = won ? "YOU MADE IT!" : paused ? "PAUSED" : NULL;
        if (big) {
            mi_sharp(180, 292);
            d2_rect(80, 180, 480, 112, 0xC0102030);
            d2_text(big, W - d2_text_width(big, 5) / 2, 198, 5, 0xFFD23F);
            if (won) d2_text("A: AGAIN", W - d2_text_width("A: AGAIN", 3) / 2, 252, 3, 0xFFFFFF);
        }
        d2_target(mi_pixels(), W, H);
    }
    mi_stop();
}
