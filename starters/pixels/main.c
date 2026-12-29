/* The smallest start: you get a picture and the buttons, and do all the drawing. For a port: let the old game draw into its own
 * picture, copy that into mi_pixels() here, and give it these buttons. */
#include "miyoo.h"

int main(void)
{
    if (!mi_start(320, 240)) return 1;
    int x = 160, y = 120;
    for (unsigned t = 0; mi_frame(60); t++) {
        uint32_t *px = mi_pixels();
        x += (mi_held & MI_RIGHT ? 2 : 0) - (mi_held & MI_LEFT ? 2 : 0);
        y += (mi_held & MI_DOWN ? 2 : 0) - (mi_held & MI_UP ? 2 : 0);
        for (int j = 0; j < 240; j++)
            for (int i = 0; i < 320; i++) {
                const int dx = i - x, dy = j - y;
                const unsigned ring = (unsigned)(dx * dx + dy * dy) / 64 - t;
                px[j * 320 + i] = mi_held & MI_A ? (ring & 63) * 0x040200 : (ring & 63) * 0x010204;
            }
    }
    mi_stop();
}
