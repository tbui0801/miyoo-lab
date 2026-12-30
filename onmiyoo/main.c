/* The Miyoo Lab app: runs on a real Miyoo and does there what src/lab.c does in the container. Built by miyoo-lab real setup.
 *   game wait [stay]                a waiting screen, until the computer sends a job (/tmp/miyoo-lab/job) or B is pressed;
 *                                   without "stay" it leaves after half an hour too
 *   game run <app> <job> <out> <s>  starts <app>/launch.sh, presses <job>/script's buttons, takes its pictures, writes <out>/stats
 *   game shot                       the screen as it is, a PPM on the standard output
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include "draw2d.h"
#include "miyoo.h"

#define TMP "/tmp/miyoo-lab"
/* the order of miyoo-lab's BUTTONS */
static const int codes[16] = { KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_SPACE, KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT,
    KEY_E, KEY_T, KEY_TAB, KEY_BACKSPACE, KEY_RIGHTCTRL, KEY_ENTER, KEY_ESC, KEY_POWER };

/* ---- the waiting screen ---- */
static int wait_for_job(int stay)
{
    double since;
    if (!mi_start(320, 240)) return 1;
    /* it may wait for weeks: no line about the speed on the card every 5 s */
    if (!freopen("/dev/null", "w", stderr)) return 1;
    d2_target(mi_pixels(), 320, 240);
    since = mi_ms();
    for (int t = 0; mi_frame(15) && !(mi_pressed & MI_B) && (stay || mi_ms() - since < 30 * 60e3); t++) {
        static const char *const dots[] = { "", ".", "..", "..." };
        if (access(TMP "/job", F_OK) == 0) break;
        d2_clear(0x101820);
        d2_text("MIYOO LAB", 160 - d2_text_width("MIYOO LAB", 4) / 2, 60, 4, 0xFFFFFF);
        d2_text("WAITING FOR YOUR COMPUTER", 160 - d2_text_width("WAITING FOR YOUR COMPUTER", 2) / 2, 120, 2, 0x80C0FF);
        d2_text(dots[t / 8 % 4], 150, 138, 2, 0x80C0FF);
        d2_text("B: LEAVE", 160 - d2_text_width("B: LEAVE", 2) / 2, 200, 2, 0x708090);
    }
    mi_stop();
    return 0;
}

/* ---- the screen ---- */
static int shot(FILE *f)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo x;
    int fb = open("/dev/fb0", O_RDONLY | O_CLOEXEC), ok = 0;
    const char *e = getenv("LAB_ROTATE");
    const int turn = !(e && *e == '0'); /* the panel is mounted upside down */
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &v) || ioctl(fb, FBIOGET_FSCREENINFO, &x)) { if (fb >= 0) close(fb); return 0; }
    const int w = (int)v.xres, h = (int)v.yres, b = (int)v.bits_per_pixel / 8;
    const size_t size = (size_t)x.line_length * v.yres;
    unsigned char *px = malloc(size), *row = malloc((size_t)w * 3);
    if (px && row && (b == 2 || b == 4) && pread(fb, px, size, (off_t)v.yoffset * x.line_length) == (ssize_t)size) {
        const struct fb_bitfield m[3] = { v.red, v.green, v.blue };
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int i = 0; i < h; i++) {
            const unsigned char *s = px + (size_t)x.line_length * (size_t)(turn ? h - 1 - i : i);
            for (int j = 0; j < w; j++) {
                uint32_t p = 0;
                memcpy(&p, s + (turn ? w - 1 - j : j) * b, (size_t)b);
                for (int c = 0; c < 3; c++) {
                    const uint32_t most = (1u << m[c].length) - 1;
                    row[j * 3 + c] = most ? (unsigned char)((p >> m[c].offset & most) * 255 / most) : 0;
                }
            }
            fwrite(row, 3, (size_t)w, f);
        }
        ok = fflush(f) == 0 && !ferror(f);
    }
    free(px); free(row); close(fb);
    return ok;
}

/* ---- the pictures the game shows: each one moves the screen's start (yoffset) to another page */
static volatile int watching = 1, now;  /* now: the script's section */
static volatile unsigned long pictures;
#define SECTIONS 64
static struct { unsigned long n; double ms, longest, slow_from; unsigned slow_n; float slowest; } sec[SECTIONS]; /* slowest: pictures in the poorest second */
static void *watch(void *unused)
{
    struct fb_var_screeninfo v;
    int fb = open("/dev/fb0", O_RDONLY | O_CLOEXEC), in = -1;
    unsigned last = 0;
    double shown = 0, tick = 0;
    (void)unused;
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &v)) return NULL;
    last = v.yoffset;
    for (; watching; usleep(2000)) {
        const double t = mi_ms();
        const int k = now;
        if (ioctl(fb, FBIOGET_VSCREENINFO, &v)) continue;
        if (k != in) { in = k; shown = tick = t; sec[k].slow_from = t; sec[k].slow_n = 0; }
        sec[k].ms += t - tick; tick = t;
        if (v.yoffset != last) { last = v.yoffset; sec[k].n++; sec[k].slow_n++; pictures++; shown = t; }
        if (t - shown > sec[k].longest) sec[k].longest = t - shown;
        if (t - sec[k].slow_from >= 1000) {
            const float f = (float)(sec[k].slow_n * 1000 / (t - sec[k].slow_from));
            if (sec[k].slowest == 0 || f < sec[k].slowest - 1) sec[k].slowest = f + 1; /* + 1: so that 0 means none yet */
            sec[k].slow_from = t; sec[k].slow_n = 0;
        }
    }
    close(fb);
    return NULL;
}
static long free_kb(void)
{
    char l[128];
    long kb = -1;
    FILE *f = fopen("/proc/meminfo", "r");
    while (f && fgets(l, sizeof l, f)) if (sscanf(l, "MemAvailable: %ld", &kb) == 1) break;
    if (f) fclose(f);
    return kb;
}

/* ---- a run ---- */
static int pad = -1, status, gone;
static pid_t game;
static volatile sig_atomic_t stopped;
static double deadline;
static long least = -1;
static void on_stop(int s) { (void)s; stopped = 1; }
/* The buttons' driver looks at the real ones a hundred times a second and lets go of any that no finger holds. So it stops
 * looking while the script holds one; in between, and always after a run (launch.sh sees to it too), the real ones work. */
#define POLL "/sys/class/input/input0/poll"
static void real_buttons(int on)
{
    static char was[16];
    int f = open(POLL, O_RDWR | O_CLOEXEC);
    if (f < 0) return;
    if (!was[0]) { const ssize_t n = read(f, was, sizeof was - 1); was[n > 0 ? n : 0] = 0; if (atoi(was) <= 0) strcpy(was, "10"); }
    if (write(f, on ? was : "0", on ? strlen(was) : 1) < 0) fprintf(stderr, "[lab] " POLL ": %s\n", strerror(errno));
    close(f);
}
static void press(int b, int down)
{
    static unsigned held;
    struct input_event e[2];
    if (down) { if (!held) real_buttons(0); held |= 1u << (b & 15); }
    memset(e, 0, sizeof e);
    e[0].type = EV_KEY; e[0].code = (uint16_t)codes[b & 15]; e[0].value = down; /* e[1]: EV_SYN */
    if (write(pad, e, sizeof e) != (ssize_t)sizeof e) fprintf(stderr, "[lab] cannot press a button: %s\n", strerror(errno));
    if (!down) { held &= ~(1u << (b & 15)); if (!held) real_buttons(1); }
}
static int alive(void)
{
    static double next;
    if (!gone && waitpid(game, &status, WNOHANG) == game) gone = 1;
    if (mi_ms() >= next) {
        const long kb = free_kb();
        if (kb >= 0 && (least < 0 || kb < least)) least = kb;
        if (access(TMP "/stop", F_OK) == 0) stopped = 1;
        next = mi_ms() + 250;
    }
    return !gone && !stopped && mi_ms() < deadline;
}
static int pause_ms(double ms)
{
    const double until = mi_ms() + ms;
    while (alive()) {
        const double left = until - mi_ms();
        if (left <= 0) return 1;
        usleep((useconds_t)((left < 10 ? left : 10) * 1000));
    }
    return 0;
}
static int ended_in(double ms) /* the whole group: launch.sh may have started the game beside itself */
{
    for (const double t = mi_ms(); mi_ms() - t < ms; usleep(20000)) {
        if (!gone && waitpid(game, &status, WNOHANG) == game) gone = 1;
        if (gone && kill(-game, 0)) return 1;
    }
    return 0;
}
static int run(const char *app, const char *job, const char *out, int seconds)
{
    char path[512], line[256];
    const char *how = "script";
    double t0, start;
    long before;
    int off = 0, down[16] = { 0 }, first = 1;
    pthread_t th;
    FILE *f, *s;
    signal(SIGTERM, on_stop); signal(SIGINT, on_stop); signal(SIGHUP, SIG_IGN);
    snprintf(path, sizeof path, "%s/script", job);
    if (!(s = fopen(path, "r"))) return 1;
    if ((pad = open("/dev/input/event0", O_WRONLY | O_CLOEXEC)) < 0) return 1;
    before = free_kb();
    t0 = mi_ms(); deadline = t0 + seconds * 1e3;
    game = fork();
    if (game == 0) {
        int log;
        setpgid(0, 0); /* its own group, to end it whole. No setsid: SDL's console code then takes a terminal, and leaving it hangs the game up */
        snprintf(path, sizeof path, "%s/log.txt", out);
        log = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        dup2(open("/dev/null", O_RDONLY), 0); dup2(log, 1); dup2(log, 2);
        signal(SIGHUP, SIG_DFL);
        if (access("/mnt/SDCARD/miyoo/lib/libpadsp.so", F_OK) == 0) setenv("LD_PRELOAD", "/mnt/SDCARD/miyoo/lib/libpadsp.so", 1); /* as Onion does */
        snprintf(path, sizeof path, "%s/env", job);
        if ((f = fopen(path, "r"))) {
            while (fgets(line, sizeof line, f)) { line[strcspn(line, "\n")] = 0; if (strchr(line, '=')) putenv(strdup(line)); }
            fclose(f);
        }
        if (chdir(app) == 0) execl("/bin/sh", "/bin/sh", "./launch.sh", (char *)NULL);
        _exit(127);
    }
    setpgid(game, game);
    pthread_create(&th, NULL, watch, NULL);
    while (alive() && pictures == 0 && mi_ms() - t0 < 15000) usleep(5000); /* the clock starts at the first picture */
    first = pictures > 0;
    start = mi_ms();
    while (alive() && fgets(line, sizeof line, s)) {
        char w[16], a[200] = "";
        const int n = sscanf(line, "%15s %199s", w, a) == 2 ? atoi(a) : 0;
        if (!strcmp(w, "wait") || !strcmp(w, "hold")) pause_ms(n);
        else if (!strcmp(w, "frames")) { const unsigned long to = pictures + (unsigned)n; while (alive() && pictures < to) usleep(2000); }
        else if (!strcmp(w, "down")) { press(n, 1); down[n & 15] = 1; }
        else if (!strcmp(w, "up")) { press(n, 0); down[n & 15] = 0; }
        else if (!strcmp(w, "section")) now = n < SECTIONS ? n : SECTIONS - 1;
        else if (!strcmp(w, "shot")) {
            snprintf(path, sizeof path, "%s/%s.ppm", out, a);
            if ((f = fopen(path, "wb"))) { if (!shot(f)) fprintf(stderr, "[lab] no picture for %s\n", a); fclose(f); }
        } else if (!strcmp(w, "poweroff")) { off = 1; break; }
        else if (!strcmp(w, "end")) break;
    }
    watching = 0;
    pthread_join(th, NULL);
    for (int i = 0; i < 16; i++) if (down[i]) press(i, 0);
    if (gone) how = "quit"; else if (stopped) how = "stopped"; else if (mi_ms() >= deadline) how = "time";
    kill(-game, SIGTERM);
    if (!ended_in(5000)) {
        kill(-game, SIGKILL); ended_in(2000);
        if (off) how = "deaf";
    } else if (off) how = "poweroff";
    snprintf(path, sizeof path, "%s/stats", out);
    if (!(f = fopen(path, "w"))) return 1;
    fprintf(f, "{\"how\": \"%s\", \"status\": %d, \"signal\": %d, \"ms\": %.0f, \"starting_ms\": %.0f, \"saw_pictures\": %d, \"free_kb\": %ld, \"least_free_kb\": %ld, \"sections\": [",
            how, gone && WIFEXITED(status) ? WEXITSTATUS(status) : -1, gone && WIFSIGNALED(status) ? WTERMSIG(status) : 0, mi_ms() - t0, start - t0, first, before, least);
    for (int i = 0, any = 0; i < SECTIONS; i++) if (sec[i].ms > 0)
        fprintf(f, "%s{\"n\": %d, \"pictures\": %lu, \"ms\": %.0f, \"longest_ms\": %.0f, \"slowest_second\": %.1f}", any++ ? ", " : "", i, sec[i].n, sec[i].ms,
                sec[i].longest, sec[i].slowest > 0 ? sec[i].slowest - 1 : -1);
    fprintf(f, "]}\n");
    fclose(f); fclose(s); close(pad);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "wait")) return wait_for_job(0);
    if (argc == 3 && !strcmp(argv[1], "wait") && !strcmp(argv[2], "stay")) return wait_for_job(1);
    if (argc == 2 && !strcmp(argv[1], "shot")) return !shot(stdout);
    if (argc == 6 && !strcmp(argv[1], "run")) return run(argv[2], argv[3], argv[4], atoi(argv[5]));
    fprintf(stderr, "game wait | game shot | game run <app> <job> <out> <seconds>\n");
    return 2;
}
