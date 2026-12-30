/* miyoo.c: see miyoo.h. What the numbers in here rest on was measured on a real Mini Plus (docs/PORTING.md). */
#define _GNU_SOURCE
#include "miyoo.h"
#include "miyoo_clock.h"
#include <arm_neon.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PERIOD 16.758 /* ms between two pictures of the screen */

uint32_t mi_held, mi_pressed, mi_released;
float mi_busy;
static int pw, ph;               /* the game's picture */
static uint32_t *pixels, *sharp; /* sharp: pw * 2 x ph * 2 dots over it */
static uint8_t *sharp_rows;       /* which of its rows are to be shown */
static int boosted;
static int fb = -1, pad = -1, page, turned = 1, ox, oy, sw, sh; /* sw x sh dots of the screen at ox, oy */
static uint8_t *screen;
static struct fb_var_screeninfo vi;
static struct fb_fix_screeninfo fi;
static uint16_t *from_x, *from_y; /* for each dot of the screen: which of the picture's */
static volatile sig_atomic_t asked_to_quit;
static double shown, menu_since;

double mi_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
void mi_log(const char *format, ...) { va_list v; va_start(v, format); vfprintf(stderr, format, v); va_end(v); fputc('\n', stderr); }

/* ---- both cores ---- */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t begin = PTHREAD_COND_INITIALIZER, finished = PTHREAD_COND_INITIALIZER;
static void (*job_now)(int, void *);
static void *job_data;
static int parts_now, helper_ready, helper_busy;
static unsigned round_now;
static int next_part;
static void take_parts(void) { int n; while ((n = __sync_fetch_and_add(&next_part, 1)) < parts_now) job_now(n, job_data); }
static void *helper(void *unused)
{
    unsigned seen = 0;
    pthread_mutex_lock(&lock);
    for (;;) {
        while (round_now == seen) pthread_cond_wait(&begin, &lock);
        seen = round_now;
        pthread_mutex_unlock(&lock);
        take_parts();
        pthread_mutex_lock(&lock);
        helper_busy = 0;
        pthread_cond_signal(&finished);
    }
    return unused;
}
void mi_both_cores(void (*job)(int, void *), int parts, void *data)
{
    if (!helper_ready) {
        pthread_t t;
        helper_ready = pthread_create(&t, NULL, helper, NULL) == 0 ? 1 : -1;
    }
    job_now = job; job_data = data; parts_now = parts; next_part = 0;
    if (helper_ready > 0) {
        pthread_mutex_lock(&lock);
        round_now++; helper_busy = 1;
        pthread_cond_signal(&begin);
        pthread_mutex_unlock(&lock);
    }
    take_parts();
    if (helper_ready > 0) {
        pthread_mutex_lock(&lock);
        while (helper_busy) pthread_cond_wait(&finished, &lock);
        pthread_mutex_unlock(&lock);
    }
}

/* ---- the screen ---- */
#define SLICES 8
/* The panel is mounted upside down, so the picture goes on it backwards. Never read the screen's memory: that is 18 times
 * slower than writing it. So a row is made in ordinary memory first and copied over once, in order. */
static void lay_over(uint32_t *row, const uint32_t *over) /* one row of the sharp picture onto one that is ready for the screen */
{
    for (int x = 0; x < sw; x++) {
        const uint32_t c = over[sw == pw * 2 ? x : x * pw * 2 / sw], a = (c >> 24) + (c >> 31);
        uint32_t *to = row + (turned ? sw - 1 - x : x);
        if (a == 256) *to = c;
        else if (a) {
            const uint32_t rb = ((c & 0xFF00FF) * a + (*to & 0xFF00FF) * (256 - a)) >> 8, g = ((c & 0xFF00) * a + (*to & 0xFF00) * (256 - a)) >> 8;
            *to = 0xFF000000u | (rb & 0xFF00FF) | (g & 0xFF00);
        }
    }
}
static void show_slice(int n, void *unused)
{
    uint32_t row[1024], both[1024];
    int made = -1;
    (void)unused;
    for (int y = sh * n / SLICES; y < sh * (n + 1) / SLICES; y++) {
        const int line = turned ? (int)vi.yres - 1 - oy - y : oy + y, left = turned ? (int)vi.xres - ox - sw : ox;
        if (from_y[y] != made) {
            const uint32_t *in = pixels + from_y[y] * pw;
            made = from_y[y];
            if (turned && sw == pw * 2) {
                uint32_t *out = row + sw;
                int x = 0;
                for (; x + 4 <= pw; x += 4) {
                    uint32x4_t v = vorrq_u32(vld1q_u32(in + x), vdupq_n_u32(0xFF000000u));
                    v = vrev64q_u32(v); v = vextq_u32(v, v, 2);
                    out -= 8;
                    vst2q_u32(out, ((uint32x4x2_t){{v, v}}));
                }
                for (; x < pw; x++) { *--out = in[x] | 0xFF000000u; *--out = in[x] | 0xFF000000u; }
            } else if (turned) for (int x = 0; x < sw; x++) row[sw - 1 - x] = in[from_x[x]] | 0xFF000000u;
            else for (int x = 0; x < sw; x++) row[x] = in[from_x[x]] | 0xFF000000u;
        }
        const uint32_t *ready = row;
        const int fine = y * ph * 2 / sh;
        if (sharp && sharp_rows[fine]) {
            memcpy(both, row, (size_t)sw * 4);
            lay_over(both, sharp + (size_t)fine * pw * 2);
            ready = both;
        }
        memcpy(screen + (size_t)(page * (int)vi.yres + line) * fi.line_length + left * 4, ready, (size_t)sw * 4);
    }
}
static void wait_until(double t)
{
    /* any sleep on this kernel takes 10 ms or more, even one of 1 ms: sleep only when there is that much to spare */
    for (double left; (left = t - mi_ms()) > 0;) {
        if (left > 12) { const struct timespec s = { 0, 1000000 }; nanosleep(&s, NULL); }
        else sched_yield();
    }
}

/* ---- the buttons ---- */
static const struct { uint16_t key; uint16_t button; } keys[] = {
    { KEY_UP, MI_UP }, { KEY_DOWN, MI_DOWN }, { KEY_LEFT, MI_LEFT }, { KEY_RIGHT, MI_RIGHT }, { KEY_SPACE, MI_A }, { KEY_LEFTCTRL, MI_B },
    { KEY_LEFTSHIFT, MI_X }, { KEY_LEFTALT, MI_Y }, { KEY_E, MI_L1 }, { KEY_T, MI_R1 }, { KEY_TAB, MI_L2 }, { KEY_BACKSPACE, MI_R2 },
    { KEY_RIGHTCTRL, MI_SELECT }, { KEY_ENTER, MI_START }, { KEY_ESC, MI_MENU }, { KEY_POWER, MI_POWER } };
static void read_buttons(void)
{
    struct input_event e;
    mi_pressed = mi_released = 0;
    while (pad >= 0 && read(pad, &e, sizeof e) == (ssize_t)sizeof e) {
        if (e.type != EV_KEY || e.value > 1) continue;
        for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) if (keys[i].key == e.code) {
            const uint32_t b = keys[i].button;
            if (e.value) { mi_held |= b; mi_pressed |= b; } else { mi_held &= ~b; mi_released |= b; }
        }
    }
    if (!(mi_held & MI_MENU)) menu_since = 0;
    else if (menu_since == 0) menu_since = mi_ms();
}

/* ---- start, a picture, stop ---- */
static void on_term(int s) { (void)s; asked_to_quit = 1; }
static void on_crash(int s, siginfo_t *info, void *context)
{
    extern char __executable_start;
    const mcontext_t *m = &((ucontext_t *)context)->uc_mcontext;
    fprintf(stderr, "CRASH: signal %d at address %p. For addr2line: %lx, called from %lx\n", s, info->si_addr,
            m->arm_pc - (unsigned long)&__executable_start, m->arm_lr - (unsigned long)&__executable_start);
    fflush(NULL);
    signal(SIGALRM, SIG_DFL); alarm(1); /* should putting the clock back hang */
    miyoo_clock_restore();
    _exit(128 + s);
}
int mi_start(int w, int h)
{
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_handler = on_term;
    sigaction(SIGTERM, &a, NULL); sigaction(SIGINT, &a, NULL); /* SIGTERM: Onion is switching off; there is about a second */
    a.sa_handler = NULL; a.sa_sigaction = on_crash; a.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &a, NULL); sigaction(SIGBUS, &a, NULL); sigaction(SIGILL, &a, NULL); sigaction(SIGFPE, &a, NULL); sigaction(SIGABRT, &a, NULL);
    setvbuf(stderr, NULL, _IOLBF, 0);
    if (w < 1 || h < 1 || w > 640 || h > 480) { mi_log("a picture of %dx%d does not fit", w, h); return 0; }
    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &vi) || ioctl(fb, FBIOGET_FSCREENINFO, &fi)) { mi_log("no screen: %s", strerror(errno)); return 0; }
    if (vi.bits_per_pixel != 32 || vi.xres > 1024 || vi.yres_virtual < vi.yres * 2) { mi_log("a screen this kit does not know: %ux%u, %u bits", vi.xres, vi.yres, vi.bits_per_pixel); return 0; }
    screen = mmap(NULL, fi.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (screen == MAP_FAILED) { mi_log("no screen memory: %s", strerror(errno)); screen = NULL; return 0; }
    memset(screen, 0, (size_t)fi.line_length * vi.yres * 2);
    if (getenv("MIYOO_ROTATE") && !strcmp(getenv("MIYOO_ROTATE"), "0")) turned = 0;
    pw = w; ph = h;
    if ((int)vi.xres * h <= (int)vi.yres * w) { sw = vi.xres; sh = h * (int)vi.xres / w; } else { sh = vi.yres; sw = w * (int)vi.yres / h; }
    ox = ((int)vi.xres - sw) / 2; oy = ((int)vi.yres - sh) / 2;
    pixels = aligned_alloc(64, ((size_t)w * h * 4 + 63) & ~(size_t)63);
    from_x = malloc(sw * sizeof *from_x); from_y = malloc(sh * sizeof *from_y);
    if (!pixels || !from_x || !from_y) { mi_log("no memory for the picture"); return 0; }
    memset(pixels, 0, (size_t)w * h * 4);
    for (int i = 0; i < sw; i++) from_x[i] = i * w / sw;
    for (int i = 0; i < sh; i++) from_y[i] = i * h / sh;
    pad = open("/dev/input/event0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (pad < 0) mi_log("no buttons: %s", strerror(errno));
    page = vi.yoffset < vi.yres; /* the one not on show */
    shown = mi_ms();
    mi_log("screen %ux%u, picture %dx%d shown at %dx%d", vi.xres, vi.yres, w, h, sw, sh);
    return 1;
}
uint32_t *mi_pixels(void) { return pixels; }
uint32_t *mi_sharp(int from, int to)
{
    if (pw > 320 || ph > 240) return NULL;
    if (!sharp) {
        sharp = malloc((size_t)pw * ph * 16);
        sharp_rows = calloc((size_t)ph * 2, 1);
        if (!sharp || !sharp_rows) { mi_log("no memory for the sharp picture"); fflush(NULL); abort(); }
    }
    for (int y = from < 0 ? 0 : from; y < to && y < ph * 2; y++) if (!sharp_rows[y]) {
        memset(sharp + (size_t)y * pw * 2, 0, (size_t)pw * 8);
        sharp_rows[y] = 1;
    }
    return sharp;
}
int mi_boost(int mhz) { const int now = miyoo_clock_boost_to(mhz > 0 ? mhz : -1); boosted = now > 0; return now; }
int mi_frame(int fps)
{
    static double busy, worst, since;
    static int count;
    const double period = PERIOD * (fps >= 45 ? 1 : fps >= 25 ? 2 : fps >= 18 ? 3 : 4);
    double t;
    mi_both_cores(show_slice, SLICES, NULL);
    if (sharp) memset(sharp_rows, 0, (size_t)ph * 2);
    t = mi_ms();
    mi_busy = (float)(t - shown);
    busy += mi_busy; if (mi_busy > worst) worst = mi_busy;
    wait_until(shown + period - PERIOD / 2);
    vi.yoffset = page * vi.yres;
    ioctl(fb, FBIOPAN_DISPLAY, &vi); /* on the Miyoo this waits for the screen's next picture */
    page ^= 1;
    wait_until(shown + period - 1);  /* where it does not */
    t = mi_ms();
    if (t - shown > 1000) { /* it slept, and Onion may have left the processor slow (after mi_boost miyoo_clock.c sees to that) */
        FILE *g = boosted ? NULL : fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", "w");
        if (g) { fputs("performance", g); fclose(g); }
        menu_since = 0;
    }
    shown = t;
    count++;
    if (since == 0) { since = t; count = 0; busy = worst = 0; }
    else if (t - since > 5000) {
        mi_log("speed: %.1f pictures a second, %.1f ms each to make, the slowest %.1f", count * 1000 / (t - since), busy / count, worst);
        since = t; count = 0; busy = worst = 0;
    }
    read_buttons();
    return !asked_to_quit && !(menu_since > 0 && t - menu_since > 1000);
}
void mi_stop(void)
{
    mi_silence(-1);
    if (screen) { /* leave it black and on its first page, as the next program expects */
        memset(screen, 0, (size_t)fi.line_length * vi.yres * 2);
        vi.yoffset = 0;
        ioctl(fb, FBIOPAN_DISPLAY, &vi);
    }
    miyoo_clock_restore();
    mi_log("quit");
    fflush(NULL);
    _exit(0); /* without the C library's clean-up, which can wait forever for the sound thread */
}

/* ---- saves ---- */
static int name_ok(const char *n) { return *n && *n != '.' && !strchr(n, '/') && strlen(n) < 100; }
int mi_save(const char *name, const void *data, int bytes)
{
    char path[128], beside[136];
    int f, ok;
    if (!name_ok(name)) return 0;
    mkdir("saves", 0755);
    snprintf(path, sizeof path, "saves/%s", name);
    snprintf(beside, sizeof beside, "%s.new", path);
    f = open(beside, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (f < 0) { mi_log("cannot save %s: %s", name, strerror(errno)); return 0; }
    ok = write(f, data, (size_t)bytes) == bytes && fsync(f) == 0;
    ok = close(f) == 0 && ok && rename(beside, path) == 0;
    if (ok && (f = open("saves", O_RDONLY | O_CLOEXEC)) >= 0) { fsync(f); close(f); }
    if (!ok) mi_log("cannot save %s: %s", name, strerror(errno));
    return ok;
}
int mi_load(const char *name, void *data, int most)
{
    char path[128];
    int f, n;
    if (!name_ok(name)) return -1;
    snprintf(path, sizeof path, "saves/%s", name);
    f = open(path, O_RDONLY | O_CLOEXEC);
    if (f < 0) return -1;
    n = (int)read(f, data, (size_t)most);
    close(f);
    return n;
}

/* ---- sound: SDL 1.2's, which is on every Miyoo; opened while running, so that a game without sound does not need it ---- */
#define RATE 48000 /* what the Miyoo's sound server runs at */
#define VOICES 16
typedef struct { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, padding; uint32_t size; void (*callback)(void *, uint8_t *, int); void *user; } sdl_spec;
static struct { const int16_t *data; uint32_t count, step; uint64_t at; int volume, loop; } voices[VOICES];
static pthread_mutex_t sound_lock = PTHREAD_MUTEX_INITIALIZER;
static int sound_state; /* 0 not opened, 1 on, -1 none */
static void mix(void *unused, uint8_t *to, int bytes)
{
    static int32_t sum[4096];
    int16_t *out = (int16_t *)to;
    int n = bytes / 4;
    (void)unused;
    if (n > 4096) n = 4096;
    memset(to, 0, (size_t)bytes);
    memset(sum, 0, (size_t)n * sizeof *sum);
    pthread_mutex_lock(&sound_lock);
    for (int v = 0; v < VOICES; v++) {
        const int16_t *d = voices[v].data;
        uint64_t at = voices[v].at;
        const uint64_t end = (uint64_t)voices[v].count << 16;
        if (!d) continue;
        for (int i = 0; i < n; i++) {
            uint32_t k = (uint32_t)(at >> 16);
            const int a = d[k], b = k + 1 < voices[v].count ? d[k + 1] : voices[v].loop ? d[0] : 0;
            sum[i] += (a + ((b - a) * (int)(at >> 1 & 0x7FFF) >> 15)) * voices[v].volume >> 8;
            at += voices[v].step;
            if (at >= end) { if (!voices[v].loop) { voices[v].data = NULL; break; } at %= end; }
        }
        voices[v].at = at;
    }
    pthread_mutex_unlock(&sound_lock);
    for (int i = 0; i < n; i++) { const int s = sum[i] > 32767 ? 32767 : sum[i] < -32768 ? -32768 : sum[i]; out[i * 2] = out[i * 2 + 1] = (int16_t)s; }
}
static void sound_open(void)
{
    static sdl_spec want = { .freq = RATE, .format = 0x8010, .channels = 2, .samples = 1024, .callback = mix };
    void *lib = dlopen("libSDL-1.2.so.0", RTLD_NOW | RTLD_GLOBAL);
    int (*init)(uint32_t) = lib ? (int (*)(uint32_t))dlsym(lib, "SDL_InitSubSystem") : NULL;
    int (*open_audio)(sdl_spec *, sdl_spec *) = lib ? (int (*)(sdl_spec *, sdl_spec *))dlsym(lib, "SDL_OpenAudio") : NULL;
    void (*pause)(int) = lib ? (void (*)(int))dlsym(lib, "SDL_PauseAudio") : NULL;
    sound_state = -1;
    if (!init || !open_audio || !pause) { mi_log("no sound: %s", dlerror()); return; }
    if (init(0x10) || open_audio(&want, NULL)) { mi_log("no sound: SDL could not open it"); return; }
    pause(0);
    sound_state = 1;
}
int mi_play(const mi_sound *s, float volume, int loop)
{
    int v;
    if (!s || !s->data || s->count < 1 || s->rate < 1) return -1;
    if (!sound_state) sound_open();
    if (sound_state < 0) return -1;
    pthread_mutex_lock(&sound_lock);
    for (v = 0; v < VOICES && voices[v].data; v++) { }
    if (v < VOICES) {
        voices[v].count = s->count; voices[v].step = (uint32_t)(((uint64_t)s->rate << 16) / RATE); voices[v].at = 0;
        voices[v].volume = (int)(volume * 256); voices[v].loop = loop; voices[v].data = s->data;
    }
    pthread_mutex_unlock(&sound_lock);
    return v < VOICES ? v : -1;
}
void mi_silence(int voice)
{
    pthread_mutex_lock(&sound_lock);
    for (int v = 0; v < VOICES; v++) if (voice < 0 || v == voice) voices[v].data = NULL;
    pthread_mutex_unlock(&sound_lock);
}
mi_sound mi_wav(const char *path)
{
    mi_sound s = { NULL, 0, 0 };
    FILE *f = fopen(path, "rb");
    uint8_t h[12], c[8], fmt[16] = { 0 };
    int16_t *d = NULL;
    uint32_t n = 0;
    if (f && fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4))
        while (fread(c, 1, 8, f) == 8) {
            memcpy(&n, c + 4, 4);
            if (!memcmp(c, "data", 4)) { if (n < 64u << 20 && (d = malloc(n + 2))) n = (uint32_t)fread(d, 1, n, f); break; }
            if (!memcmp(c, "fmt ", 4) && n >= 16) { if (fread(fmt, 1, 16, f) != 16) break; n -= 16; }
            fseek(f, (long)(n + (n & 1)), SEEK_CUR);
        }
    if (f) fclose(f);
    const int channels = fmt[2];
    if (!d || fmt[0] != 1 || fmt[14] != 16 || channels < 1 || channels > 2) { mi_log("%s: not a 16-bit .wav", path); free(d); return s; }
    s.count = (int)(n / 2 / channels);
    if (channels == 2) for (int i = 0; i < s.count; i++) d[i] = (int16_t)((d[i * 2] + d[i * 2 + 1]) / 2);
    s.data = d; s.rate = fmt[4] | fmt[5] << 8 | fmt[6] << 16;
    return s;
}
