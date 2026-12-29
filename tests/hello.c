/* hello.c: the lab's own test program. A red top left corner (upside down on the panel, as the Mini needs), a square that
 * moves with the D-pad, a tone. A held: green, and exactly 2 million instructions more a picture. "crash" / "fb" as arguments: a crash at B; the frame buffer instead of SDL. */
#include <SDL.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static volatile sig_atomic_t term;
static void on_term(int s) { term = 1; }
static void tone(void *u, Uint8 *b, int n) { static int t; Sint16 *s = (Sint16 *)b; for (int i = 0; i < n / 4; i++, t++) s[i * 2] = s[i * 2 + 1] = (t / 50) & 1 ? 8000 : -8000; }
static void draw(Uint32 *p, int w, int h, int x, int y, Uint32 c)
{
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        Uint32 v = i < 40 && j < 40 ? 0xFF0000 : i >= x && i < x + 60 && j >= y && j < y + 60 ? c : 0x202040;
        p[(h - 1 - j) * w + (w - 1 - i)] = v;
    }
}
int main(int argc, char **argv)
{
    int x = 200, y = 200, w = 640, h = 480;
    Uint32 c = 0xFFFFFF;
    const char *how = argc > 1 ? argv[1] : "";
    const int fd = open("/dev/fb0", O_RDWR);
    struct fb_var_screeninfo v;
    if (fd >= 0 && ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0) { w = v.xres; h = v.yres; }
    printf("hello: panel %dx%d\n", w, h);
    fflush(stdout);
    signal(SIGTERM, on_term);
    if (strcmp(how, "fb") == 0) {
        Uint32 *m = mmap(NULL, w * h * 4 * 3, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m == MAP_FAILED) return 3;
        for (;;) { draw(m, w, h, x, y, c); usleep(30000); }
    }
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    SDL_Surface *s = SDL_SetVideoMode(w, h, 32, SDL_HWSURFACE | SDL_DOUBLEBUF);
    SDL_AudioSpec a = { .freq = 48000, .format = AUDIO_S16LSB, .channels = 2, .samples = 1024, .callback = tone };
    if (s == NULL || SDL_OpenAudio(&a, NULL) != 0) { printf("hello: %s\n", SDL_GetError()); return 2; }
    SDL_PauseAudio(0);
    while (!term) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type != SDL_KEYDOWN && e.type != SDL_KEYUP) continue;
            if (e.key.keysym.sym == SDLK_SPACE) c = e.type == SDL_KEYDOWN ? 0x00FF00 : 0xFFFFFF;
            if (e.key.keysym.sym == SDLK_LCTRL && strcmp(how, "crash") == 0) *(volatile int *)0 = 1;
        }
        const Uint8 *k = SDL_GetKeyState(NULL);
        x += (k[SDLK_RIGHT] - k[SDLK_LEFT]) * 4; y += (k[SDLK_DOWN] - k[SDLK_UP]) * 4;
        if (k[SDLK_SPACE]) { int n = 1000000; __asm__ volatile("1: subs %0, %0, #1\n bne 1b" : "+r"(n) : : "cc"); }
        draw(s->pixels, w, h, x, y, c);
        SDL_Flip(s);
        SDL_Delay(16);
    }
    printf("hello: saved and quit\n");
    SDL_Quit();
    return 0;
}
