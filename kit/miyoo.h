/* miyoo.h: everything about the Miyoo Mini that a game should not have to know. You draw into a picture; this puts it on the
 * screen, reads the buttons, keeps the time, plays sounds, saves safely and quits cleanly.
 *
 *     mi_start(320, 240);
 *     while (mi_frame(60)) { ...draw into mi_pixels()... }
 *     mi_stop();
 */
#ifndef MIYOO_H
#define MIYOO_H
#include <stdint.h>

enum {
    MI_UP = 1, MI_DOWN = 2, MI_LEFT = 4, MI_RIGHT = 8, MI_A = 16, MI_B = 32, MI_X = 64, MI_Y = 128, MI_L1 = 256, MI_R1 = 512,
    MI_L2 = 1024, MI_R2 = 2048, MI_SELECT = 4096, MI_START = 8192, MI_MENU = 16384, MI_POWER = 32768
};

/* Opens the screen for a picture of w x h dots (at most 640x480). 320x240 is the usual choice: a quarter of the work. The
 * picture is made as large as fits, in its own shape. 0: it did not work, and the log says why. */
int mi_start(int w, int h);
/* The picture: w x h dots, 0x00RRGGBB, row by row. It keeps what you drew. */
uint32_t *mi_pixels(void);
/* Text you can read: a second picture, twice as fine as the game's (640x480 for a game of 320x240), that lies over it. Gives its
 * first dot; it is 2w x 2h dots, 0xAARRGGBB: top byte 0 is see-through, 255 solid. The rows from .. to - 1 come cleared and are shown
 * with the next mi_frame, once: ask again for each picture. Only those rows cost anything, so keep to where text is. NULL if the
 * game's picture is larger than 320x240, which needs no such thing. With draw2d.h: d2_layer(mi_sharp(0, 40), 640, 480). */
uint32_t *mi_sharp(int from, int to);
/* Shows the picture, waits for its time, reads the buttons. fps: 60, 30, 20 or 15 (the screen shows 60 a second, so others
 * stutter). 0: time to quit: MENU was held for a second, or the Miyoo is switching off. Then save and call mi_stop. */
int mi_frame(int fps);
void mi_stop(void);

/* Buttons, as of the last mi_frame. MI_POWER in mi_pressed: the Miyoo is about to sleep and may never wake: save now. */
extern uint32_t mi_held, mi_pressed, mi_released;

/* A faster processor (it has 1200 MHz), for a game that needs it. mhz 0: what suits the model, 1800 on a Mini Plus and 1500 on the
 * others. Gives the MHz it has now, or 0 if it was left alone. It is set again after a sleep and put back by mi_stop. It costs
 * battery and warmth, and a few machines may not bear it: MIYOO_CPUCLOCK=1200 in launch.sh sets another, 0 leaves it alone. */
int mi_boost(int mhz);

double mi_ms(void);        /* a clock, in milliseconds */
extern float mi_busy;      /* how long the last picture took to make, in ms: keep it under 16 for 60 a second, 33 for 30 */
void mi_log(const char *format, ...); /* into log.txt, beside the game */

/* Runs job(0, data) ... job(parts - 1, data) on both cores and waits for them. They must not write to the same places.
 * Handing over costs about 0.02 ms, so use it for work of a millisecond or more. From the main thread only. */
void mi_both_cores(void (*job)(int part, void *data), int parts, void *data);

/* Saves, in the folder saves/. A power cut in the middle leaves the old one. mi_load gives the bytes read, or -1. */
int mi_save(const char *name, const void *data, int bytes);
int mi_load(const char *name, void *data, int most);

/* Sound. 16-bit samples, one channel, any rate. A sound must stay in memory while it plays. */
typedef struct { const int16_t *data; int count, rate; } mi_sound;
mi_sound mi_wav(const char *path);                              /* a 16-bit .wav file; count is 0 if it cannot be read */
int mi_play(const mi_sound *s, float volume, int loop);         /* gives a voice, or -1 */
void mi_silence(int voice);                                     /* -1: all of them */
#endif
