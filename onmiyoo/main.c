/* The Miyoo Lab app: runs on a real Miyoo and does there what src/lab.c does in the container. Built by miyoo-lab real setup.
 *   game wait [stay]                a waiting screen, until the computer sends a job (/tmp/miyoo-lab/job) or B is pressed;
 *                                   without "stay" it leaves after half an hour too
 *   game run <app> <job> <out> <s>  starts <app>/launch.sh, presses <job>/script's buttons, takes its pictures, writes <out>/stats
 *   game shot                       the screen as it is, a PPM on the standard output
 */
#define _GNU_SOURCE /* pipe2 */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/perf_event.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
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

/* ---- how much work the game does: what the processor itself counts for the game and everything it starts */
#define SECTIONS 64
enum { CYCLES, INSTRUCTIONS, CYCLES_OWN, L2_MISSES, WRONG_BRANCHES, COUNTS }; /* all but the first without the system's part */
static int counter[COUNTS] = { -1, -1, -1, -1, -1 };
static uint64_t counted[COUNTS];
static struct { uint64_t n[COUNTS]; double cpu, busiest; } work[SECTIONS]; /* cpu: ms, of all threads; busiest: of one */
static struct { int tid; uint64_t last; double here; } thread[128];
static int threads;
static pid_t game;
static void count_from(pid_t pid) /* it has not started its program yet, and the counters wait for that */
{
    static const int raw[COUNTS] = { 0, 0x08, 0x11, 0x17, 0x10 }; /* the Cortex-A7's own numbers */
    for (int i = 0; i < COUNTS; i++) {
        struct perf_event_attr a;
        memset(&a, 0, sizeof a);
        a.size = sizeof a;
        a.type = i ? PERF_TYPE_RAW : PERF_TYPE_HARDWARE;
        a.config = i ? (unsigned)raw[i] : PERF_COUNT_HW_CPU_CYCLES;
        a.disabled = a.enable_on_exec = a.inherit = a.exclude_hv = 1;
        a.exclude_kernel = i > 0;
        a.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        counter[i] = (int)syscall(__NR_perf_event_open, &a, pid, -1, -1, 0UL);
        if (counter[i] < 0) fprintf(stderr, "[lab] counter %d: %s\n", i, strerror(errno));
        else fcntl(counter[i], F_SETFD, FD_CLOEXEC);
    }
}
/* About a thousand times a second of processor time, on each core: where is the game? The place is the program's own, also while
 * the system works for it, so a call that waits (sched_yield) can be told from work. real.py makes sense of the list. */
#define PLACES 32768
static struct place { uint32_t pc, lr, tid, n; uint8_t section, system; } *place;
static struct { int fd; struct perf_event_mmap_page *m; } sampler[2] = { { -1, NULL }, { -1, NULL } };
static unsigned long lost;
static int most_pid, used;
static char *maps; /* where the game's code is, as last seen: it may have ended when the list is written */
#define RING (64 * 4096)
static void sample_from(pid_t pid)
{
    place = calloc(PLACES, sizeof *place);
    for (int c = 0; place && c < 2; c++) {
        struct perf_event_attr a;
        memset(&a, 0, sizeof a);
        a.size = sizeof a;
        a.type = PERF_TYPE_HARDWARE; a.config = PERF_COUNT_HW_CPU_CYCLES;
        a.sample_period = 1200000;
        a.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_TID | PERF_SAMPLE_REGS_USER;
        a.sample_regs_user = 1u << 14 | 1u << 15;
        a.disabled = a.enable_on_exec = a.inherit = a.exclude_hv = 1;
        sampler[c].fd = (int)syscall(__NR_perf_event_open, &a, pid, c, -1, 0UL);
        if (sampler[c].fd < 0) { fprintf(stderr, "[lab] sampler %d: %s\n", c, strerror(errno)); continue; }
        fcntl(sampler[c].fd, F_SETFD, FD_CLOEXEC);
        void *m = mmap(NULL, 4096 + RING, PROT_READ | PROT_WRITE, MAP_SHARED, sampler[c].fd, 0);
        if (m == MAP_FAILED) fprintf(stderr, "[lab] sampler %d: %s\n", c, strerror(errno));
        else sampler[c].m = m;
    }
}
static void ring_copy(const unsigned char *ring, uint64_t at, void *to, size_t n)
{
    for (size_t i = 0; i < n; i++) ((unsigned char *)to)[i] = ring[(at + i) & (RING - 1)];
}
static void samples(int k)
{
    for (int c = 0; c < 2; c++) {
        struct perf_event_mmap_page *m = sampler[c].m;
        if (!m) continue;
        const unsigned char *ring = (const unsigned char *)m + 4096;
        const uint64_t head = __atomic_load_n(&m->data_head, __ATOMIC_ACQUIRE);
        uint64_t at = m->data_tail;
        while (at < head) {
            struct perf_event_header h;
            struct { uint64_t ip; uint32_t pid, tid; uint64_t abi, lr, pc; } s;
            ring_copy(ring, at, &h, sizeof h);
            if (h.size < sizeof h) { at = head; break; }
            if (h.type == PERF_RECORD_LOST) lost++;
            if (h.type == PERF_RECORD_SAMPLE && h.size >= sizeof h + sizeof s) {
                ring_copy(ring, at + sizeof h, &s, sizeof s);
                uint32_t pc = (uint32_t)s.pc, lr = (uint32_t)s.lr;
                if (used > PLACES / 4) { pc &= ~63u; lr = 0; } /* a game that is all over the place: less exact, so that there is room for all */
                const uint8_t sys = (h.misc & PERF_RECORD_MISC_CPUMODE_MASK) == PERF_RECORD_MISC_KERNEL;
                uint32_t i = (pc * 2654435761u ^ lr * 40503u ^ s.tid * 977u ^ (uint32_t)k * 31u ^ sys) % PLACES, tries = 0;
                while (place[i].n && !(place[i].pc == pc && place[i].lr == lr && place[i].tid == s.tid && place[i].section == k && place[i].system == sys) && ++tries < 64) i = (i + 1) % PLACES;
                if (tries < 64) { used += !place[i].n; place[i].pc = pc; place[i].lr = lr; place[i].tid = s.tid; place[i].section = (uint8_t)k; place[i].system = sys; place[i].n++; most_pid = (int)s.pid; }
                else lost++;
            }
            at += h.size;
        }
        __atomic_store_n(&m->data_tail, head, __ATOMIC_RELEASE);
    }
}
static void look_at_maps(void) /* where the program and its libraries are */
{
    char p[64], l[400], *all = NULL;
    size_t n = 0;
    if (!most_pid) return;
    snprintf(p, sizeof p, "/proc/%d/maps", most_pid);
    FILE *m = fopen(p, "r"), *o = m ? open_memstream(&all, &n) : NULL;
    while (o && fgets(l, sizeof l, m)) if (strstr(l, "xp ")) fprintf(o, "map %s", l);
    if (o) fclose(o);
    if (m) fclose(m);
    if (all && n) { free(maps); maps = all; } else free(all);
}
static void write_places(const char *path)
{
    char l[400];
    FILE *f = fopen(path, "w"), *m;
    if (!f || !place) { if (f) fclose(f); return; }
    look_at_maps();
    if (maps) fputs(maps, f);
    if ((m = fopen("/proc/self/maps", "r"))) { /* the same C library is in this program: where its waiting call is */
        const uint32_t y = (uint32_t)(uintptr_t)dlsym(RTLD_DEFAULT, "sched_yield") & ~1u;
        unsigned a, b, off;
        char name[200];
        while (fgets(l, sizeof l, m)) if (sscanf(l, "%x-%x %*s %x %*s %*s %199s", &a, &b, &off, name) == 4 && y >= a && y < b) fprintf(f, "yield %x %s\n", y - a + off, name);
        fclose(m);
    }
    fprintf(f, "lost %lu\n", lost);
    for (int i = 0; i < PLACES; i++) if (place[i].n) fprintf(f, "at %d %d %u %x %x %u\n", place[i].section, place[i].system, place[i].tid, place[i].pc, place[i].lr, place[i].n);
    fclose(f);
}
static uint64_t time_of(int pid, int tid) /* a thread's processor time in ns; this system counts it in steps of 10 ms */
{
    char path[64], t[512], *p;
    unsigned long own = 0, system = 0;
    snprintf(path, sizeof path, "/proc/%d/task/%d/stat", pid, tid);
    const int f = open(path, O_RDONLY | O_CLOEXEC);
    const ssize_t n = f < 0 ? -1 : read(f, t, sizeof t - 1);
    if (f >= 0) close(f);
    if (n <= 0) return 0;
    t[n] = 0;
    if (!(p = strrchr(t, ')')) || sscanf(p + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &own, &system) != 2) return 0;
    return (uint64_t)(own + system) * 1000000000u / (unsigned long)sysconf(_SC_CLK_TCK);
}
static void tally(int k, int last) /* adds what was done since the last time to section k; last: that section is over */
{
    char path[300];
    struct dirent *p, *t;
    for (int i = 0; i < COUNTS; i++) {
        uint64_t v[3];
        if (counter[i] < 0 || read(counter[i], v, sizeof v) != (ssize_t)sizeof v || !v[2]) continue;
        if (v[2] < v[1]) v[0] = (uint64_t)((double)v[0] * (double)v[1] / (double)v[2]); /* it had to share the counter */
        if (v[0] > counted[i]) { work[k].n[i] += v[0] - counted[i]; counted[i] = v[0]; }
    }
    DIR *all = opendir("/proc");
    while (all && (p = readdir(all))) {
        const int pid = atoi(p->d_name);
        if (pid <= 0 || getpgid(pid) != game) continue;
        snprintf(path, sizeof path, "/proc/%d/task", pid);
        DIR *d = opendir(path);
        while (d && (t = readdir(d))) {
            const int tid = atoi(t->d_name);
            int i = 0;
            if (tid <= 0) continue;
            const uint64_t ns = time_of(pid, tid);
            while (i < threads && thread[i].tid != tid) i++;
            if (i == threads) { if (threads == 128) continue; threads++; thread[i].tid = tid; }
            if (ns > thread[i].last) { thread[i].here += (double)(ns - thread[i].last) / 1e6; thread[i].last = ns; }
        }
        if (d) closedir(d);
    }
    if (all) closedir(all);
    if (!last) return;
    for (int i = 0; i < threads; i++) {
        work[k].cpu += thread[i].here;
        if (thread[i].here > work[k].busiest) work[k].busiest = thread[i].here;
        thread[i].here = 0;
    }
}

/* ---- the pictures the game shows: each one moves the screen's start (yoffset) to another page. For a game that stays on one
 * page, a few dots are watched: a picture is when they start to change after a rest */
static volatile int watching = 1, now;  /* now: the script's section */
static volatile unsigned long pictures;
static struct { unsigned long n, changes; double ms, longest, slow_from; unsigned slow_n; float slowest; } sec[SECTIONS]; /* slowest: pictures in the poorest second */
static void *watch(void *unused)
{
    struct fb_var_screeninfo v;
    int fb = open("/dev/fb0", O_RDONLY | O_CLOEXEC), in = -1;
    unsigned last = 0;
    double shown = 0, tick = 0, tallied = 0, moved = 0, sampled = 0;
    enum { DOTS = 61 };
    uint32_t dot[DOTS] = { 0 };
    const volatile unsigned char *px = MAP_FAILED;
    size_t size = 0;
    (void)unused;
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &v)) return NULL;
    last = v.yoffset;
    struct fb_fix_screeninfo x;
    if (ioctl(fb, FBIOGET_FSCREENINFO, &x) == 0) { size = (size_t)x.line_length * v.yres; px = mmap(NULL, size * (v.yres_virtual / v.yres), PROT_READ, MAP_SHARED, fb, 0); }
    for (; watching; usleep(2000)) {
        const double t = mi_ms();
        const int k = now;
        if (ioctl(fb, FBIOGET_VSCREENINFO, &v)) continue;
        if (k != in || t - sampled > 50) { samples(in >= 0 ? in : k); sampled = t; }
        if (k != in) { if (in >= 0) tally(in, 1); tallied = t; in = k; shown = tick = t; sec[k].slow_from = t; sec[k].slow_n = 0; }
        sec[k].ms += t - tick; tick = t;
        if (t - tallied > 2000) { tally(k, 0); look_at_maps(); tallied = t; }
        if (px != MAP_FAILED && v.yoffset + v.yres <= v.yres_virtual) {
            int other = 0;
            for (int i = 0; i < DOTS; i++) {
                const uint32_t c = *(const volatile uint32_t *)(px + (size_t)v.yoffset * x.line_length + (size * (size_t)(2 * i + 1) / (2 * DOTS) & ~(size_t)3));
                other |= c != dot[i]; dot[i] = c;
            }
            if (other) { if (t - moved > 7) sec[k].changes++; moved = t; }
        }
        if (v.yoffset != last) { last = v.yoffset; sec[k].n++; sec[k].slow_n++; pictures++; shown = t; }
        if (t - shown > sec[k].longest) sec[k].longest = t - shown;
        if (t - sec[k].slow_from >= 1000) {
            const float f = (float)(sec[k].slow_n * 1000 / (t - sec[k].slow_from));
            if (sec[k].slowest == 0 || f < sec[k].slowest - 1) sec[k].slowest = f + 1; /* + 1: so that 0 means none yet */
            sec[k].slow_from = t; sec[k].slow_n = 0;
        }
    }
    if (in >= 0) tally(in, 1);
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
    int go[2];
    signal(SIGTERM, on_stop); signal(SIGINT, on_stop); signal(SIGHUP, SIG_IGN);
    snprintf(path, sizeof path, "%s/script", job);
    if (!(s = fopen(path, "r"))) return 1;
    if ((pad = open("/dev/input/event0", O_WRONLY | O_CLOEXEC)) < 0) return 1;
    before = free_kb();
    t0 = mi_ms(); deadline = t0 + seconds * 1e3;
    if (pipe2(go, O_CLOEXEC)) return 1;
    game = fork();
    if (game == 0) {
        int log;
        close(go[1]);
        if (read(go[0], line, 1) < 0) _exit(127); /* until it is counted */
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
    close(go[0]);
    count_from(game);
    sample_from(game);
    close(go[1]);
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
    snprintf(path, sizeof path, "%s/places", out);
    write_places(path);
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
        fprintf(f, "%s{\"n\": %d, \"pictures\": %lu, \"ms\": %.0f, \"longest_ms\": %.0f, \"slowest_second\": %.1f, \"changes\": %lu, "
                "\"cpu_ms\": %.1f, \"busiest_ms\": %.1f, \"cycles\": %llu, \"instructions\": %llu, \"cycles_own\": %llu, \"l2_misses\": %llu, \"wrong_branches\": %llu}", any++ ? ", " : "", i, sec[i].n, sec[i].ms,
                sec[i].longest, sec[i].slowest > 0 ? sec[i].slowest - 1 : -1, sec[i].changes, work[i].cpu, work[i].busiest, (unsigned long long)work[i].n[CYCLES],
                (unsigned long long)work[i].n[INSTRUCTIONS], (unsigned long long)work[i].n[CYCLES_OWN], (unsigned long long)work[i].n[L2_MISSES], (unsigned long long)work[i].n[WRONG_BRANCHES]);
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
