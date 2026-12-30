/* lab.c: the engine, preloaded into every ARM program in the container.
 *  - runs the script (/lab/script, compiled by the miyoo-lab command): buttons, waits, pictures
 *  - gives programs a /dev/fb0 of the device's size and a /dev/input/event0 that carries the buttons
 *  - counts pictures and sound, for the report (/lab/stats)
 * The script's clock starts at the program's first picture. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "lab.h"

#define NBTN 16
/* UP DOWN LEFT RIGHT A B X Y L1 R1 L2 R2 SELECT START MENU POWER, as the Mini's input device numbers them */
static const int codes[NBTN] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_SPACE, KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT,
    KEY_E, KEY_T, KEY_TAB, KEY_BACKSPACE, KEY_RIGHTCTRL, KEY_ENTER, KEY_ESC, KEY_POWER };

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned char *pic;                 /* the last picture, as the program made it */
static size_t pic_room;
static int pw, ph, ppitch, pbpp;
static uint32_t mr, mg, mb;
static unsigned long frames, changed, sound_bytes, sound_peak;
static int sound_rate, sound_ch;
static uint32_t last_sum;
static int queue[256], qr, qw;             /* button * 2 + down */
static int started, evfd = -1;
static unsigned char *fbmem;
static int fbw = 640, fbh = 480, fbfd[8] = { -1, -1, -1, -1, -1, -1, -1, -1 }, evfds[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static unsigned fbyoff;
static volatile unsigned long turns;       /* pictures shown by turning /dev/fb0's page */
#define SHOWN (*(volatile unsigned long *)&frames + turns)
static FILE *soundf;

/* only with --count: LAB_COUNT is set then, and the plugin listens */
static void tell2(int op, unsigned a, unsigned b)
{
    static int on = -1;
    if (on < 0) on = getenv("LAB_COUNT") != NULL;
    if (on) { const int e = errno; syscall(LAB_CALL, op, a, b); errno = e; }
}
static void tell(int op, int a) { tell2(op, (unsigned)a, 0); }
/* ---- the clock. The program runs many times slower here than on a Miyoo, mostly so with --speed. What goes by the clock (music, the steps
 * of a game, a time limit) would be done many times over for each picture. So with LAB_SLOW=N all of its clocks go N times slower. */
static const struct pace *pace; /* LAB_SLOW=auto: count.c finds the pace */
static double fixed; /* or it is this */
#define NS 1000000000ll
static long long raw_ns(int clock) { struct timespec t = { 0, 0 }; syscall(SYS_clock_gettime, clock, &t); return (long long)t.tv_sec * NS + t.tv_nsec; }
static long long start_at, apart; /* the computer's clock when the port began, and how far the time of day is from it */
static void clock_setup(void)
{
    static int first, done;
    if (__atomic_load_n(&done, __ATOMIC_ACQUIRE)) return;
    if (__sync_lock_test_and_set(&first, 1)) { while (!__atomic_load_n(&done, __ATOMIC_ACQUIRE)) syscall(SYS_sched_yield); return; }
    const char *e = getenv("LAB_SLOW");
    start_at = raw_ns(CLOCK_MONOTONIC); apart = raw_ns(CLOCK_REALTIME) - start_at;
    fixed = e && atof(e) >= 1 ? atof(e) : 1;
    if (e && strcmp(e, "auto") == 0) {
        const int f = (int)syscall(SYS_openat, AT_FDCWD, "/lab/pace", O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        struct pace now = { 0, 0, start_at, start_at, 8 }, old;
        if (f >= 0) {
            if (syscall(SYS_pread64, f, &old, sizeof(old), 0, 0, 0) != (long)sizeof(old)) { if (syscall(SYS_write, f, &now, sizeof(now)) != (long)sizeof(now)) fixed = 8; } /* a second program goes by the first one's */
            void *p = (void *)syscall(SYS_mmap2, NULL, 4096, PROT_READ, MAP_SHARED, f, 0);
            if (p != MAP_FAILED) pace = p;
            syscall(SYS_close, f);
        }
    }
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
}
static struct pace pace_now(void)
{
    struct pace p = { 0, 0, start_at, start_at, fixed };
    clock_setup();
    if (!pace) { p.raw = p.port = start_at; p.slow = fixed; return p; }
    for (;;) {
        const unsigned n = atomic_load(&pace->seq);
        p.raw = pace->raw; p.port = pace->port; p.slow = pace->slow;
        atomic_thread_fence(memory_order_seq_cst);
        if (!(n & 1) && atomic_load(&pace->seq) == n) return p;
        syscall(SYS_sched_yield);
    }
}
static double slow(void) { return pace_now().slow; }
static int slowed(void) { clock_setup(); return pace || fixed > 1; }
static long long port_ns(long long raw) { const struct pace p = pace_now(); return p.port + (long long)((double)(raw - p.raw) / p.slow); }
static long long raw_of(long long port) { const struct pace p = pace_now(); return p.raw + (long long)((double)(port - p.port) * p.slow); }
static int is_real(int clock) { return clock == CLOCK_REALTIME || clock == CLOCK_REALTIME_COARSE; }
static struct timespec to_time(long long ns) { struct timespec t = { (time_t)(ns / NS), (long)(ns % NS) }; return t; }
int clock_gettime(clockid_t clock, struct timespec *t)
{
    const long r = syscall(SYS_clock_gettime, clock, t);
    if (r == 0 && slowed() && (is_real(clock) || clock == CLOCK_MONOTONIC || clock == CLOCK_MONOTONIC_RAW || clock == CLOCK_MONOTONIC_COARSE || clock == CLOCK_BOOTTIME))
        *t = to_time(port_ns(raw_ns(CLOCK_MONOTONIC)) + (is_real(clock) ? apart : 0));
    return (int)r;
}
int gettimeofday(struct timeval *v, __timezone_ptr_t zone)
{
    struct timespec t;
    (void)zone;
    if (clock_gettime(CLOCK_REALTIME, &t)) return -1;
    v->tv_sec = t.tv_sec; v->tv_usec = t.tv_nsec / 1000;
    return 0;
}
int nanosleep(const struct timespec *want, struct timespec *left)
{
    struct timespec t = *want, l = { 0, 0 };
    if (t.tv_sec < 0 || t.tv_nsec < 0 || t.tv_nsec >= NS) { errno = EINVAL; return -1; }
    if (slowed()) t = to_time((long long)((double)((long long)t.tv_sec * NS + t.tv_nsec) * slow()));
    const long r = syscall(SYS_nanosleep, &t, &l);
    if (r && left) *left = to_time((long long)((double)((long long)l.tv_sec * NS + l.tv_nsec) / slow()));
    return (int)r;
}
int usleep(useconds_t us) { const struct timespec t = { us / 1000000, (long)(us % 1000000) * 1000 }; return nanosleep(&t, NULL); }
unsigned sleep(unsigned s) { const struct timespec t = { (time_t)s, 0 }; struct timespec l = { 0, 0 }; return nanosleep(&t, &l) ? (unsigned)l.tv_sec : 0; }
static struct timespec to_raw(const struct timespec *t) /* a time to wait until; which clock it is of shows in its size */
{
    if (!slowed()) return *t;
    const long long v = (long long)t->tv_sec * NS + t->tv_nsec, a = t->tv_sec > 1000000000 ? apart : 0, w = raw_of(v - a) + a;
    return w > 0 ? to_time(w) : *t;
}
int clock_nanosleep(clockid_t clock, int flags, const struct timespec *want, struct timespec *left)
{
    if (!(flags & TIMER_ABSTIME)) return nanosleep(want, left) ? errno : 0;
    const struct timespec t = to_raw(want);
    return syscall(SYS_clock_nanosleep, clock, flags, &t, NULL) ? errno : 0;
}
int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until)
{
    static int (*real)(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
    if (!real) real = dlsym(RTLD_NEXT, "pthread_cond_timedwait");
    const struct timespec t = to_raw(until);
    return real(c, m, &t);
}
int sem_timedwait(sem_t *s, const struct timespec *until)
{
    static int (*real)(sem_t *, const struct timespec *);
    if (!real) real = dlsym(RTLD_NEXT, "sem_timedwait");
    const struct timespec t = to_raw(until);
    return real(s, &t);
}
int poll(struct pollfd *f, nfds_t n, int ms) { return (int)syscall(SYS_poll, f, n, ms > 0 ? (int)(ms * slow()) : ms); }
int select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *t)
{
    struct timeval v;
    if (t && slowed()) { const double us = (t->tv_sec * 1e6 + t->tv_usec) * slow(); v.tv_sec = (time_t)(us / 1e6); v.tv_usec = (suseconds_t)(us - v.tv_sec * 1e6); t = &v; }
    return (int)syscall(SYS__newselect, n, r, w, e, t);
}
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
/* A program may draw to /dev/fb0 and never turn its page. Then a few dots are watched (by the script's thread, which naps often):
 * a picture is when they start to change after a rest. */
static void look(void)
{
    enum { DOTS = 61 };
    static uint32_t dot[DOTS];
    static double moved, checked;
    static int turned;
    const double t = now_ms();
    int other = 0;
    if (turned || frames || !fbmem || t - checked < 4) return;
    if (turns && !moved) { turned = 1; return; } /* this one turns pages */
    checked = t;
    for (int i = 0; i < DOTS; i++) {
        const uint32_t v = *(volatile uint32_t *)(fbmem + (((size_t)fbyoff + fbh) * fbw * 4 - (size_t)fbh * fbw * 4 + ((size_t)fbh * fbw * 4 * (2 * i + 1) / (2 * DOTS) & ~(size_t)3)));
        other |= v != dot[i]; dot[i] = v;
    }
    if (!other) return;
    if (t - moved > (slowed() ? 8 : 50)) { pthread_mutex_lock(&mu); tell(LAB_PICTURE, 0); turns++; pthread_mutex_unlock(&mu); }
    moved = t;
}
static void nap(int ms) { struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, NULL); look(); }

/* when each section began by the port's clock, in ms: with the pictures counted in it that is how many it showed a second */
static void when(int n)
{
    FILE *f = fopen("/lab/when", "a");
    if (!f) return;
    fprintf(f, "%d %lld\n", n, (port_ns(raw_ns(CLOCK_MONOTONIC)) - start_at) / 1000000);
    fclose(f);
}
static void button(int b, int down)
{
    pthread_mutex_lock(&mu);
    queue[qw++ & 255] = b * 2 + down;
    pthread_mutex_unlock(&mu);
    if (evfd >= 0) {
        struct input_event e[2];
        memset(e, 0, sizeof(e));
        gettimeofday(&e[0].time, NULL); e[1].time = e[0].time;
        e[0].type = EV_KEY; e[0].code = (unsigned short)codes[b]; e[0].value = down;
        if (write(evfd, e, sizeof(e)) < 0) { /* nobody reads it */ }
    }
}
int lab_key(int *b, int *down)
{
    int got = 0;
    pthread_mutex_lock(&mu);
    if (qr != qw) { const int v = queue[qr++ & 255]; *b = v / 2; *down = v & 1; got = 1; }
    pthread_mutex_unlock(&mu);
    return got;
}

/* the picture as the player sees it: the panel is mounted upside down, and the Mini's own SDL leaves turning the picture to
 * the program (LAB_ROTATE=0: a system whose SDL turns it, as MinUI's) */
static void shot(const char *name)
{
    char path[300], tmp[310];
    const char *e = getenv("LAB_ROTATE");
    const int turn = !(e && e[0] == '0');
    pthread_mutex_lock(&mu);
    const unsigned char *src = pic;
    int w = pw, h = ph, pitch = ppitch, bpp = pbpp;
    uint32_t r = mr, g = mg, b = mb;
    if (!frames && fbmem) { src = fbmem + fbyoff * (size_t)fbw * 4; w = fbw; h = fbh; pitch = fbw * 4; bpp = 32; r = 0xFF0000; g = 0xFF00; b = 0xFF; }
    if (src) {
        snprintf(path, sizeof(path), "/lab/out/%s.ppm", name); snprintf(tmp, sizeof(tmp), "%s.new", path);
        FILE *f = fopen(tmp, "wb");
        if (f) {
            unsigned char *row = malloc((size_t)w * 3);
            fprintf(f, "P6\n%d %d\n255\n", w, h);
            for (int y = 0; row && y < h; y++) {
                const unsigned char *s = src + (size_t)pitch * (turn ? h - 1 - y : y);
                for (int x = 0; x < w; x++) {
                    const int sx = turn ? w - 1 - x : x;
                    uint32_t v = 0;
                    memcpy(&v, s + sx * (bpp / 8), bpp / 8);
                    const uint32_t m[3] = { r, g, b };
                    for (int c = 0; c < 3; c++) {
                        const int sh = m[c] ? __builtin_ctz(m[c]) : 0;
                        const uint32_t max = m[c] >> sh;
                        row[x * 3 + c] = max ? (unsigned char)(((v & m[c]) >> sh) * 255 / max) : 0;
                    }
                }
                fwrite(row, 3, w, f);
            }
            free(row);
            fclose(f);
            rename(tmp, path);
        }
    } else fprintf(stderr, "[lab] no picture yet for %s\n", name);
    pthread_mutex_unlock(&mu);
}

static void maps(void) /* which file is where, for the plugin's list of places */
{
    char b[4096];
    size_t n;
    FILE *f = fopen("/proc/self/maps", "r"), *g = f ? fopen("/lab/maps", "w") : NULL;
    while (g && (n = fread(b, 1, sizeof(b), f)) > 0) fwrite(b, 1, n, g);
    if (f) fclose(f);
    if (g) fclose(g);
}
static void stats(double t0)
{
    FILE *f = fopen("/lab/stats.new", "w");
    if (!f) return;
    fprintf(f, "{\"ms\": %.0f, \"frames\": %lu, \"changed\": %lu, \"fb0\": %d, \"width\": %d, \"height\": %d, \"bpp\": %d, "
               "\"sound_bytes\": %lu, \"sound_peak\": %lu, \"sound_rate\": %d, \"sound_channels\": %d}\n",
            now_ms() - t0, frames, changed, !frames && fbmem != NULL, frames ? pw : fbw, frames ? ph : fbh, frames ? pbpp : 32,
            sound_bytes, sound_peak, sound_rate, sound_ch);
    fclose(f);
    rename("/lab/stats.new", "/lab/stats");
}

/* waits ms, and for n more pictures (at most 3 s for those) */
static void wait_for(int ms, unsigned long n, double t0)
{
    const double end = now_ms() + ms;
    const unsigned long f = SHOWN;
    static double said;
    for (;;) {
        const double t = now_ms();
        if (t >= end && (SHOWN - f >= n || t >= end + 3000 || !SHOWN)) return;
        if (t - said > 500) { said = t; stats(t0); }
        nap(5);
    }
}

static void *engine(void *arg)
{
    tell(LAB_OFF, 0);
    const double t0 = now_ms();
    char line[256], a[200];
    int n;
    FILE *f = fopen("/lab/script", "r");
    while (f && fgets(line, sizeof(line), f)) {
        if (sscanf(line, "wait %d", &n) == 1) wait_for(n, 0, t0);
        else if (sscanf(line, "frames %d", &n) == 1) { const unsigned long to = SHOWN + n; while (SHOWN < to) nap(5); } /* the run's time ends it */
        else if (sscanf(line, "hold %d", &n) == 1) wait_for(n, 3, t0); /* a slow program must see the button down */
        else if (sscanf(line, "section %d", &n) == 1) { tell(LAB_SECTION, n); when(n); }
        else if (sscanf(line, "down %d", &n) == 1) button(n, 1);
        else if (sscanf(line, "up %d", &n) == 1) button(n, 0);
        else if (sscanf(line, "shot %199s", a) == 1) shot(a);
        else if (strncmp(line, "poweroff", 8) == 0) { stats(t0); fprintf(stderr, "[lab] SIGTERM, as at a power off\n"); kill(getpid(), SIGTERM); }
        else if (strncmp(line, "end", 3) == 0) { when(-1); stats(t0); if (getenv("LAB_PLACES")) maps(); tell(LAB_END, 0); FILE *d = fopen("/lab/done", "w"); if (d) fclose(d); fflush(NULL); kill(getpid(), SIGKILL); }
    }
    if (f) fclose(f);
    for (;;) wait_for(500, 0, t0), stats(t0);
    return NULL;
}
static void start(void)
{
    pthread_t t;
    pthread_attr_t at;
    if (__sync_lock_test_and_set(&started, 1)) return;
    if (access("/lab/script", R_OK) != 0) return;
    evfd = open("/lab/event0", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 256 * 1024);
    pthread_create(&t, &at, engine, NULL);
}

void lab_present(const void *px, int w, int h, int pitch, int bpp, uint32_t r, uint32_t g, uint32_t b)
{
    const size_t size = (size_t)pitch * h;
    uint32_t sum = 0;
    tell(LAB_OFF, 0);
    pthread_mutex_lock(&mu);
    tell(LAB_PICTURE, 0);
    if (size > pic_room) { unsigned char *p = realloc(pic, size); if (!p) { pthread_mutex_unlock(&mu); tell(LAB_ON, 0); return; } pic = p; pic_room = size; }
    memcpy(pic, px, size);
    pw = w; ph = h; ppitch = pitch; pbpp = bpp; mr = r; mg = g; mb = b;
    for (size_t i = 0; i + 4 <= size; i += 236) { uint32_t v; memcpy(&v, pic + i, 4); sum = sum * 31 + v; }
    if (!frames || sum != last_sum) changed++;
    last_sum = sum;
    frames++;
    pthread_mutex_unlock(&mu);
    start();
    tell(LAB_ON, 0);
}

void lab_sound(const void *data, int bytes, int freq, int channels, int bits)
{
    const short *s = data;
    tell(LAB_OFF, 0);
    if (bits == 16) for (int i = 0; i < bytes / 2; i++) { const unsigned long v = (unsigned long)abs(s[i]); if (v > sound_peak) sound_peak = v; }
    sound_rate = freq; sound_ch = channels;
    if (!soundf && sound_bytes == 0) soundf = fopen("/lab/sound.raw", "wb");
    if (soundf && sound_bytes < 64u << 20) fwrite(data, 1, bytes, soundf);
    sound_bytes += bytes;
    tell(LAB_ON, 0);
}

/* ---- /dev/fb0 and /dev/input/event0 ---- */
static int note(int *t, int fd) { if (fd >= 0) for (int i = 0; i < 8; i++) if (t[i] < 0) { t[i] = fd; break; } return fd; }
static int has(const int *t, int fd) { for (int i = 0; i < 8; i++) if (fd >= 0 && t[i] == fd) return 1; return 0; }
static int open_fb(void)
{
    const char *e = getenv("LAB_FB");
    if (e) sscanf(e, "%dx%d", &fbw, &fbh);
    return note(fbfd, open("/lab/fb0", O_RDWR | O_CLOEXEC));
}
static int device(const char *path, int flags, int *fd)
{
    if (strcmp(path, "/dev/fb0") == 0) { *fd = open_fb(); return 1; }
    if (strcmp(path, "/dev/input/event0") == 0) { *fd = note(evfds, open("/lab/event0", O_RDWR | (flags & (O_NONBLOCK | O_CLOEXEC)))); return 1; }
    return 0;
}
#define OPEN(name) \
int name(const char *path, int flags, ...) \
{ \
    static int (*real)(const char *, int, ...); \
    int fd, mode = 0; \
    if (!real) real = dlsym(RTLD_NEXT, #name); \
    if (strncmp(path, "/dev/", 5) == 0 && device(path, flags, &fd)) return fd; \
    if (flags & (O_CREAT | __O_TMPFILE)) { va_list v; va_start(v, flags); mode = va_arg(v, int); va_end(v); } \
    return real(path, flags, mode); \
}
OPEN(open)
#undef open64
OPEN(open64)

int close(int fd)
{
    static int (*real)(int);
    if (!real) real = dlsym(RTLD_NEXT, "close");
    for (int i = 0; i < 8; i++) { if (fd >= 0 && fbfd[i] == fd) fbfd[i] = -1; if (fd >= 0 && evfds[i] == fd) evfds[i] = -1; }
    return real(fd);
}

int ioctl(int fd, unsigned long req, ...)
{
    static int (*real)(int, unsigned long, ...);
    va_list v;
    va_start(v, req);
    void *arg = va_arg(v, void *);
    va_end(v);
    if (!real) real = dlsym(RTLD_NEXT, "ioctl");
    if (has(evfds, fd)) return 0; /* EVIOCGRAB and the like */
    if (!has(fbfd, fd)) return real(fd, req, arg);
    if (req == FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo *s = arg;
        memset(s, 0, sizeof(*s));
        s->xres = s->xres_virtual = fbw; s->yres = fbh; s->yres_virtual = fbh * 3; s->yoffset = fbyoff; s->bits_per_pixel = 32;
        s->red.offset = 16; s->green.offset = 8; s->transp.offset = 24;
        s->red.length = s->green.length = s->blue.length = s->transp.length = 8;
    } else if (req == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo *s = arg;
        memset(s, 0, sizeof(*s));
        strcpy(s->id, "lab"); s->smem_len = fbw * fbh * 4 * 3; s->line_length = fbw * 4; s->visual = FB_VISUAL_TRUECOLOR;
    } else if (req == FBIOPAN_DISPLAY || req == FBIOPUT_VSCREENINFO) {
        const unsigned y = ((struct fb_var_screeninfo *)arg)->yoffset;
        if (y <= (unsigned)fbh * 2) fbyoff = y;
        if (req == FBIOPAN_DISPLAY) { pthread_mutex_lock(&mu); tell(LAB_PICTURE, 0); turns++; pthread_mutex_unlock(&mu); }
        if (req == FBIOPAN_DISPLAY && slowed()) { /* as on the Miyoo, this waits for the screen's next refresh */
            const long long each = 16758000, left = each - (port_ns(raw_ns(CLOCK_MONOTONIC)) - start_at) % each;
            const struct timespec t = to_time(left);
            nanosleep(&t, NULL);
        }
    }
    return 0;
}
static void *map(void *p, size_t len, int fd)
{
    if (p != MAP_FAILED && has(fbfd, fd)) { fbmem = p; tell2(LAB_SCREEN, (unsigned)(uintptr_t)p, (unsigned)len); start(); }
    return p;
}
void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    static void *(*real)(void *, size_t, int, int, int, off_t);
    if (!real) real = dlsym(RTLD_NEXT, "mmap");
    return map(real(addr, len, prot, flags, fd, off), len, fd);
}
void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off64_t off)
{
    static void *(*real)(void *, size_t, int, int, int, off64_t);
    if (!real) real = dlsym(RTLD_NEXT, "mmap64");
    return map(real(addr, len, prot, flags, fd, off), len, fd);
}
