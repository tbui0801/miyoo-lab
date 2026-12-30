/* speedtest.c: times small, fixed pieces of work on a real Miyoo, for a speed profile. The work is the same on every run and
 * every machine, so that miyoo-lab can count the instructions of the same program and learn what each kind costs.
 * Writes results.json next to itself. It notes the model, the clock, memory and temperature; no serial number, no names. */
#define _GNU_SOURCE
#include <arm_neon.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/perf_event.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#define RUNS 5
#define BIG (16u << 20)
#define NOINLINE __attribute__((noinline))
#define R4(x) x x x x
#define R16(x) R4(x) R4(x) R4(x) R4(x)

static volatile uint32_t sink;
static uint8_t *buf, *buf2;
static uint8_t *fb;
static struct fb_var_screeninfo vi;
static struct fb_fix_screeninfo fi;
static int fbfd = -1, page;
static uint32_t seed = 1;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

/* ---- the processor: loops in assembly, so that no compiler changes them; n: how many of the operation */
#define LOOP(name, setup, body, ...) \
static NOINLINE void name(uint32_t n) \
{ \
    uint32_t i = n / 16, a = 3, b = 5, c = 7, d = 9; \
    __asm__ volatile(setup "\n .p2align 4\n1:\n" body " subs %0, %0, #1\n bne 1b\n" \
        : "+r"(i), "+r"(a), "+r"(b), "+r"(c), "+r"(d) : : "cc", ##__VA_ARGS__); \
    sink = a + b + c + d; \
}
LOOP(add_chain, "", R16("add %1, %1, #1\n"))
LOOP(add_free, "", R4("add %1, %1, #1\n add %2, %2, #1\n add %3, %3, #1\n add %4, %4, #1\n"))
LOOP(mul_chain, "", R16("mul %1, %1, %2\n"))
LOOP(div_chain, "mvn %3, #0\n", R16("udiv %1, %3, %2\n"))
LOOP(fadd, "vmov.f32 s0, #1.0\n vmov.f32 s1, #0.5\n", R16("vadd.f32 s0, s0, s1\n"), "s0", "s1")
LOOP(fmul, "vmov.f32 s0, #1.0\n vmov.f32 s1, #1.0\n", R16("vmul.f32 s0, s0, s1\n"), "s0", "s1")
LOOP(fdiv, "vmov.f32 s0, #3.0\n vmov.f32 s1, #1.5\n", R16("vdiv.f32 s2, s0, s1\n"), "s0", "s1", "s2")
LOOP(dmul, "vmov.f64 d0, #1.0\n vmov.f64 d1, #1.0\n", R16("vmul.f64 d0, d0, d1\n"), "d0", "d1")
LOOP(neon_float, "vmov.f32 q0, #1.0\n vmov.f32 q1, #0.5\n vmov.f32 q2, #0.5\n vmov.f32 q3, #1.0\n",
     R4("vmla.f32 q0, q1, q2\n vmla.f32 q3, q1, q2\n vmla.f32 q8, q1, q2\n vmla.f32 q9, q1, q2\n"), "q0", "q1", "q2", "q3", "q8", "q9")
LOOP(neon_int, "vmov.i16 q0, #1\n vmov.i16 q1, #2\n vmov.i16 q2, #3\n vmov.i16 q3, #4\n",
     R4("vadd.i16 q0, q0, q1\n vadd.i16 q2, q2, q1\n vadd.i16 q3, q3, q1\n vadd.i16 q8, q8, q1\n"), "q0", "q1", "q2", "q3", "q8")

/* a branch for each byte: all the same way, or as random bytes say */
static NOINLINE void branches(const uint8_t *p, uint32_t n)
{
    uint32_t a = 0, v;
    __asm__ volatile("1: ldrb %3, [%0], #1\n tst %3, #1\n beq 2f\n add %2, %2, #3\n2: subs %1, %1, #1\n bne 1b\n"
        : "+r"(p), "+r"(n), "+r"(a), "=&r"(v) : : "cc", "memory");
    sink = a;
}
static void branch_same(uint32_t n) { memset(buf, 0, 1 << 14); for (; n >= 1 << 14; n -= 1 << 14) branches(buf, 1 << 14); }
static void branch_random(uint32_t n)
{
    seed = 77;
    for (int i = 0; i < 1 << 14; i++) buf[i] = rnd() >> 9;
    for (; n >= 1 << 14; n -= 1 << 14) branches(buf, 1 << 14);
}
static NOINLINE uint32_t f0(uint32_t x) { __asm__ volatile(""); return x + 1; }
static NOINLINE uint32_t f1(uint32_t x) { __asm__ volatile(""); return x ^ 5; }
static uint32_t (*volatile const calls_to[2])(uint32_t) = { f0, f1 };
static void calls(uint32_t n) { uint32_t x = 1; for (uint32_t i = 0; i < n; i++) x = calls_to[i & 1](x); sink = x; }

/* ---- memory. Reads that wait for each other, at random over kb kilobytes: how long one takes */
static uint32_t area; /* bytes, set for each check */
static void chase_setup(void)
{
    const uint32_t lines = area / 64;
    uint32_t *order = (uint32_t *)buf2;
    seed = 99;
    for (uint32_t i = 0; i < lines; i++) order[i] = i;
    for (uint32_t i = lines - 1; i > 0; i--) { const uint32_t j = rnd() % (i + 1), t = order[i]; order[i] = order[j]; order[j] = t; }
    for (uint32_t i = 0; i < lines; i++) *(void **)(buf + order[i] * 64) = buf + order[(i + 1) % lines] * 64;
}
static NOINLINE void chase(uint32_t n)
{
    void *p = buf;
    n /= 16;
    __asm__ volatile("1:\n" R16("ldr %0, [%0]\n") " subs %1, %1, #1\n bne 1b\n" : "+r"(p), "+r"(n) : : "cc", "memory");
    sink = (uint32_t)(uintptr_t)p;
}
/* n: bytes */
static NOINLINE void read_area(const uint8_t *from, uint32_t n)
{
    uint32_t left = n / 64;
    __asm__ volatile("1: vld1.32 {d0-d3}, [%0]!\n vld1.32 {d4-d7}, [%0]!\n subs %1, %1, #1\n bne 1b\n"
        : "+r"(from), "+r"(left) : : "cc", "memory", "q0", "q1", "q2", "q3");
}
static void mem_read(uint32_t n) { for (uint32_t d = 0; d < n; d += area) read_area(buf, area); }
static void mem_write(uint32_t n) { for (uint32_t d = 0; d < n; d += area) { memset(buf, d, area); __asm__ volatile("" : : : "memory"); } }
static void mem_copy(uint32_t n) { for (uint32_t d = 0; d < n; d += area) { memcpy(buf2, buf, area); __asm__ volatile("" : : : "memory"); } }

/* ---- several places at once, as a game does: clearing two pictures together, making a picture twice as large. n: lines of 64 bytes.
 * Each place is an 8 MB part of its own; piece: how much of a line goes at a time; the places take turns. */
#define PART (BIG / 4)
#define ST(r) "vst1.32 {d0-d1}, [%" #r "]!\n"
#define LD(r) "vld1.32 {d0-d1}, [%" #r "]!\n"
#define ROUNDS(count, body, ...) do { uint32_t left = (count); __asm__ volatile("1:\n" body " subs %0, %0, #1\n bne 1b\n" : "+r"(left), __VA_ARGS__ : : "cc", "memory", "q0"); } while (0)
#define PLACES uint8_t *a = buf, *b = buf + PART + 1088, *c = buf + PART * 2 + 2176, *d = buf + PART * 3 + 3264
#define LINES (PART / 64 - 64)
#define AS_MUCH(places) const uint32_t lines = n / (places) < LINES ? n / (places) : LINES; for (n = lines ? n / (places) / lines : 0; n; n--) /* in rounds of at most a part */
static NOINLINE void fill_1(uint32_t n) { AS_MUCH(1) { uint8_t *a = buf; ROUNDS(lines, ST(1) ST(1) ST(1) ST(1), "+r"(a)); } }
static NOINLINE void fill_2(uint32_t n) { AS_MUCH(2) { PLACES; (void)c; (void)d; ROUNDS(lines * 4, ST(1) ST(2), "+r"(a), "+r"(b)); } }
static NOINLINE void fill_4(uint32_t n) { AS_MUCH(4) { PLACES; ROUNDS(lines * 4, ST(1) ST(2) ST(3) ST(4), "+r"(a), "+r"(b), "+r"(c), "+r"(d)); } }
static NOINLINE void fill_2_lines(uint32_t n) { AS_MUCH(2) { PLACES; (void)c; (void)d; ROUNDS(lines, ST(1) ST(1) ST(1) ST(1) ST(2) ST(2) ST(2) ST(2), "+r"(a), "+r"(b)); } }
static NOINLINE void read_1(uint32_t n) { AS_MUCH(1) { uint8_t *a = buf; ROUNDS(lines, LD(1) LD(1) LD(1) LD(1), "+r"(a)); } }
static NOINLINE void read_2(uint32_t n) { AS_MUCH(2) { PLACES; (void)c; (void)d; ROUNDS(lines * 4, LD(1) LD(2), "+r"(a), "+r"(b)); } }
static NOINLINE void read_4(uint32_t n) { AS_MUCH(4) { PLACES; ROUNDS(lines * 4, LD(1) LD(2) LD(3) LD(4), "+r"(a), "+r"(b), "+r"(c), "+r"(d)); } }
/* runs of a few lines, then somewhere else: a small picture put into a large one. area: bytes in a run, the next one starts 2560 further */
static NOINLINE void runs(uint32_t n, int store)
{
    const uint32_t each = area / 64;
    uint8_t *p = buf;
    for (uint32_t done = 0; done < n; done += each, p += 2560) {
        if (p + 2560 > buf + BIG) p = buf;
        uint8_t *a = p;
        if (store) ROUNDS(each, ST(1) ST(1) ST(1) ST(1), "+r"(a)); else ROUNDS(each, LD(1) LD(1) LD(1) LD(1), "+r"(a));
    }
}
static void fill_runs(uint32_t n) { runs(n, 1); }
static void read_runs(uint32_t n) { runs(n, 0); }
static NOINLINE void change(uint32_t n) /* a word of every line, read and written back */
{
    for (uint32_t i = 0; i < n * 64; i += 64) (*(volatile uint32_t *)(buf + (i & (BIG - 1))))++;
}
/* ---- results that wait for others in ways a game's drawing does */
#define SPIN(n, body) do { uint32_t left = (n) / 8; uint32_t t[8] __attribute__((aligned(16))) = { 1, 2, 3 }; __asm__ volatile("1:\n" body body body body body body body body " subs %0, %0, #1\n bne 1b\n" \
    : "+r"(left) : "r"(t) : "cc", "memory", "r2", "r3", "q0", "q1", "q2", "q3", "q8", "q9"); sink = t[0]; } while (0)
static NOINLINE void store_load(uint32_t n) { SPIN(n, "str r2, [%1]\n ldr r2, [%1]\n"); }
static NOINLINE void neon_store_load(uint32_t n) { SPIN(n, "vstr d0, [%1]\n vldr d0, [%1]\n"); }
static NOINLINE void neon_load_use(uint32_t n) { SPIN(n, "vld1.32 {d0-d1}, [%1]\n vadd.i32 q1, q0, q0\n"); }
static NOINLINE void neon_load_half(uint32_t n) { SPIN(n, "vld1.8 {d0}, [%1]\n vand d1, d0, d0\n"); }
static NOINLINE void neon_mask(uint32_t n) { SPIN(n, "vadd.f32 q0, q1, q2\n vcge.s32 q8, q0, q2\n vmovn.i32 d16, q8\n vmovn.i16 d16, q8\n vand d6, d6, d16\n"); }
static NOINLINE void neon_free(uint32_t n) { SPIN(n, "vadd.f32 q0, q2, q2\n vadd.f32 q1, q2, q2\n"); }
static NOINLINE void neon_to_core(uint32_t n) { SPIN(n, "vmov r2, s0\n add r3, r2, #1\n vmov s0, r3\n"); }
static NOINLINE void float_test(uint32_t n) { SPIN(n, "vcmpe.f32 s0, s4\n vmrs APSR_nzcv, fpscr\n it gt\n addgt r3, r3, #1\n"); }
static NOINLINE void float_multiply_add(uint32_t n) { SPIN(n, "vmla.f32 s0, s4, s5\n"); }

/* ---- both cores at once: each does the whole work, so on two free cores it takes as long as one */
static void (*pair_work)(uint32_t);
static uint32_t pair_n;
static void *pair_thread(void *a) { pair_work(pair_n); return NULL; }
static void pair(void (*f)(uint32_t), uint32_t n)
{
    pthread_t t;
    pair_work = f; pair_n = n;
    if (pthread_create(&t, NULL, pair_thread, NULL)) return;
    f(n);
    pthread_join(t, NULL);
}
static void pair_add(uint32_t n) { pair(add_chain, n); }
static void pair_read(uint32_t n) { pair(mem_read, n); }

static void pair_wait(uint32_t n) { pair(chase, n); }
static void pair_fill(uint32_t n) { pair(fill_2, n); }
static void pair_change(uint32_t n) { pair(change, n); }

/* ---- what a program that acts out another processor does: tables of jumps, flags, bits. In ARM code, as most ports are */
#define ARM __attribute__((target("arm"))) NOINLINE
#define SPIN_ARM(n, body) do { uint32_t left = (n) / 8; uint32_t t[8] __attribute__((aligned(16))) = { 1, 2, 3 }; __asm__ volatile("mov r2, #1\n mov r3, #2\n mov r4, #3\n mov r5, #4\n 1:\n" body body body body body body body body " subs %0, %0, #1\n bne 1b\n" \
    : "+r"(left) : "r"(t) : "cc", "memory", "r2", "r3", "r4", "r5", "r6", "r8", "q0", "q1", "q2", "q3", "q8", "q9"); sink = t[0]; } while (0)
static ARM void load_use(uint32_t n) { SPIN_ARM(n, "ldr r2, [%1]\n add r3, r2, #1\n"); }
static ARM void load_address(uint32_t n) { SPIN_ARM(n, "ldr r2, [%1]\n and r2, r2, #0\n ldr r3, [%1, r2]\n"); }
static ARM void load_test(uint32_t n) { SPIN_ARM(n, "ldr r2, [%1]\n cmp r2, #99\n beq 3f\n 3:\n"); }
static ARM void jumps(uint32_t n) { SPIN_ARM(n, "b 3f\n nop\n nop\n nop\n 3: add r2, r2, #1\n"); }
static ARM void test_jump(uint32_t n) { SPIN_ARM(n, "cmp r5, #4\n beq 3f\n nop\n nop\n 3: add r2, r2, #1\n"); }
static ARM void ifs(uint32_t n) { SPIN_ARM(n, "cmp r2, #1\n moveq r3, #5\n addne r3, r3, #1\n orreq r4, r4, #2\n"); }
static ARM void shifts(uint32_t n) { SPIN_ARM(n, "add r3, r4, r5, lsl #3\n and r6, r3, r5, lsr #2\n"); }
static ARM void shifts_apart(uint32_t n) { SPIN_ARM(n, "add r3, r4, r5, lsl #3\n and r6, r4, r5, lsr #2\n"); }
static ARM void bits(uint32_t n) { SPIN_ARM(n, "ubfx r3, r4, #3, #5\n lsr r6, r3, #2\n bic r3, r6, #1\n"); }
static ARM void add_registers(uint32_t n) { SPIN_ARM(n, "add r3, r4, r5\n eor r6, r4, r2\n"); }
static ARM void long_multiply(uint32_t n) { SPIN_ARM(n, "umull r3, r6, r4, r5\n adds r3, r3, r2\n adc r6, r6, #0\n"); }
static ARM void store_byte_load(uint32_t n) { SPIN_ARM(n, "strb r2, [%1]\n ldr r3, [%1]\n"); }
static ARM void several(uint32_t n) { SPIN_ARM(n, "stm %1, {r2-r5}\n ldm %1, {r2-r5}\n"); }
static ARM void neon_pair_float(uint32_t n) { SPIN_ARM(n, "vadd.f32 d0, d4, d5\n vmul.f32 d1, d4, d5\n"); }
static ARM void neon_after(uint32_t n) { SPIN_ARM(n, "vadd.f32 q0, q1, q2\n vadd.f32 q1, q0, q2\n"); }
static ARM void neon_int_after(uint32_t n) { SPIN_ARM(n, "vadd.i32 q0, q1, q2\n vadd.i32 q1, q0, q2\n"); }
static ARM void neon_convert(uint32_t n) { SPIN_ARM(n, "vcvt.s32.f32 q0, q1\n vshr.s32 q8, q0, #2\n vzip.32 q8, q9\n"); }
static ARM void neon_spill(uint32_t n) { SPIN_ARM(n, "vst1.32 {d0-d1}, [%1]\n vld1.32 {d2-d3}, [%1]\n"); }
static ARM void neon_dup(uint32_t n) { SPIN_ARM(n, "vmla.f32 s0, s4, s5\n vdup.32 q8, d0[0]\n vadd.f32 q9, q8, q2\n"); }
static ARM uint32_t act(const uint8_t *code, uint32_t n)
{
    uint32_t a = 1, b = 2;
    for (uint32_t i = 0; i < n; i++) switch (code[i]) {
        case 0: a += b; break; case 1: b ^= a; break; case 2: a -= 7; break; case 3: b += a << 3; break;
        case 4: a &= ~b; break; case 5: b |= 9; break; case 6: a = b >> 2; break; case 7: b = a * 5; break;
    }
    return a + b;
}
static void table_same(uint32_t n) { memset(buf, 3, 4096); for (; n >= 4096; n -= 4096) sink = act(buf, 4096); }
static void table_loop(uint32_t n) { for (int i = 0; i < 4096; i++) buf[i] = "\0\1\5\3\2\7"[i % 6]; for (; n >= 4096; n -= 4096) sink = act(buf, 4096); }
static void table_random(uint32_t n) { seed = 7; for (int i = 0; i < 4096; i++) buf[i] = rnd() >> 11 & 7; for (; n >= 4096; n -= 4096) sink = act(buf, 4096); }

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int turn;
static void *ping(void *a)
{
    for (uint32_t i = 0; i < pair_n; i++) {
        pthread_mutex_lock(&mu);
        while (turn != 1) pthread_cond_wait(&cv, &mu);
        turn = 0;
        pthread_cond_signal(&cv);
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}
static void handoff(uint32_t n) /* one thread wakes the other, and back */
{
    pthread_t t;
    pair_n = n; turn = 0;
    if (pthread_create(&t, NULL, ping, NULL)) return;
    for (uint32_t i = 0; i < n; i++) {
        pthread_mutex_lock(&mu);
        turn = 1;
        pthread_cond_signal(&cv);
        while (turn != 0) pthread_cond_wait(&cv, &mu);
        pthread_mutex_unlock(&mu);
    }
    pthread_join(t, NULL);
}
static void system_calls(uint32_t n) { while (n--) syscall(SYS_getppid); }
static void sleeps(uint32_t n) { const struct timespec t = { 0, 1000000 }; while (n--) nanosleep(&t, NULL); }

/* ---- work like a game's, to check a profile with: it must guess these from the ones above */
static int by_value(const void *a, const void *b) { const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return (x > y) - (x < y); }
static void game_sort(uint32_t n) { uint32_t *v = (uint32_t *)buf; seed = 5; for (uint32_t i = 0; i < n; i++) v[i] = rnd(); qsort(v, n, 4, by_value); sink = v[n / 2]; }
static NOINLINE void game_blend(uint32_t n) /* half see-through 32-bit pictures over each other; n: dots */
{
    for (uint32_t d = 0; d < n; d += 640 * 480) {
        uint32_t *to = (uint32_t *)buf;
        const uint32_t *from = (const uint32_t *)buf2;
        for (int i = 0; i < 640 * 480; i++) {
            const uint32_t s = from[i], t = to[i], a = (s >> 24) + 1;
            const uint32_t rb = ((s & 0xFF00FF) * a + (t & 0xFF00FF) * (256 - a)) >> 8, g = ((s & 0xFF00) * a + (t & 0xFF00) * (256 - a)) >> 8;
            to[i] = (rb & 0xFF00FF) | (g & 0xFF00);
        }
        __asm__ volatile("" : : : "memory");
    }
}
static NOINLINE void game_script(uint32_t n) /* a small interpreter, as an emulator or Lua has; n: its instructions */
{
    static uint8_t code[4096];
    uint32_t r[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, *mem = (uint32_t *)buf, pc = 0;
    seed = 31;
    for (int i = 0; i < 4096; i++) code[i] = rnd() >> 7;
    memset(buf, 1, 1 << 18);
    while (n--) {
        const uint32_t c = code[pc++ & 4095], a = c >> 3 & 3, b = 4 + (c >> 5 & 3);
        switch (c & 7) {
        case 0: r[a] += r[b]; break;
        case 1: r[a] ^= r[b] << 3; break;
        case 2: r[b] = r[a] * 13 + 1; break;
        case 3: r[a] = mem[r[b] & 0xFFFF]; break;
        case 4: mem[r[a] & 0xFFFF] = r[b]; break;
        case 5: if (r[a] & 1) pc += 3; break;
        case 6: r[b] = r[a] >> 2 | r[b] << 30; break;
        case 7: r[a] -= r[b] & 255; break;
        }
    }
    sink = r[0] + r[4];
}
static NOINLINE void game_3d(uint32_t n) /* points turned and put on the screen; n: points */
{
    float *v = (float *)buf, s = 0;
    for (int i = 0; i < 3000; i++) v[i] = (float)(i % 97) * 0.1f + 1;
    for (uint32_t i = 0; i < n; i++) {
        const float *p = v + i % 1000 * 3;
        const float x = p[0] * 0.8f + p[1] * 0.1f + p[2] * 0.6f, y = p[0] * 0.2f + p[1] * 0.9f - p[2] * 0.3f, z = p[0] * 0.5f + p[1] * 0.4f + p[2] * 0.7f + 4;
        s += (x + y) * (320 / z);
    }
    sink = (uint32_t)s;
}

/* ---- the screen; n: pictures */
static size_t picture_size(void) { return (size_t)fi.line_length * vi.yres; }
static void screen_write(uint32_t n) { while (n--) memcpy(fb + picture_size() * (page ^ 1), buf, picture_size()); }
static void screen_read(uint32_t n) { while (n--) memcpy(buf, fb + picture_size() * (page ^ 1), picture_size()); }
static void show(int p) { vi.yoffset = p * vi.yres; ioctl(fbfd, FBIOPAN_DISPLAY, &vi); page = p; }
static void screen_flip(uint32_t n) { while (n--) show(page ^ 1); }

static const struct { char c; const char *dots; } font[] = {
    { 'A', "01110100011000111111100011000110001" }, { 'C', "01110100011000010000100001000101110" }, { 'D', "11110100011000110001100011000111110" },
    { 'E', "11111100001000011110100001000011111" }, { 'G', "01110100011000010111100011000101111" }, { 'H', "10001100011000111111100011000110001" },
    { 'I', "01110001000010000100001000010001110" }, { 'K', "10001100101010011000101001001010001" }, { 'L', "10000100001000010000100001000011111" },
    { 'M', "10001110111010110001100011000110001" }, { 'N', "10001110011010110011100011000110001" }, { 'O', "01110100011000110001100011000101110" },
    { 'P', "11110100011000111110100001000010000" }, { 'R', "11110100011000111110101001001010001" }, { 'S', "01111100001000001110000010000111110" },
    { 'T', "11111001000010000100001000010000100" }, { 'U', "10001100011000110001100011000101110" }, { 'V', "10001100011000110001100010101000100" },
    { 'W', "10001100011000110001101011101110001" }, { 'Y', "10001100010101000100001000010000100" } };
static void block(uint8_t *m, int x, int y, int w, int h, uint32_t c) /* the panel is upside down */
{
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++)
        if (i >= 0 && j >= 0 && i < (int)vi.xres && j < (int)vi.yres) ((uint32_t *)(m + (vi.yres - 1 - j) * fi.line_length))[vi.xres - 1 - i] = c;
}
static void text(uint8_t *m, const char *s, int y, int size, uint32_t c)
{
    int x = ((int)vi.xres - (int)strlen(s) * 6 * size) / 2;
    for (; *s; s++, x += 6 * size)
        for (size_t f = 0; f < sizeof(font) / sizeof(*font); f++)
            if (font[f].c == *s) for (int i = 0; i < 35; i++) if (font[f].dots[i] == '1') block(m, x + i % 5 * size, y + i / 5 * size, size, size, c);
}
static void progress(int done, int all)
{
    if (!fb) return;
    uint8_t *m = fb + picture_size() * (page ^ 1);
    const int w = vi.xres - 120;
    memset(m, 0, picture_size());
    text(m, "MIYOO SPEED TEST", 120, 5, 0xFFFFFFFF);
    text(m, done < all ? "PLEASE WAIT" : "ALL DONE", 200, 4, done < all ? 0xFF9AA0B0 : 0xFF60E080);
    block(m, 60, 270, w, 24, 0xFF303440);
    block(m, 60, 270, w * done / all, 24, 0xFFFFD640);
    if (done == all) text(m, "PRESS A TO LEAVE", 340, 4, 0xFFFFFFFF);
    show(page ^ 1);
}

/* ---- what the processor counts itself, for this program and its threads, without the system's part */
static const struct { const char *name; int type, config; } counts[] = { { "cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES },
    { "instructions", PERF_TYPE_RAW, 0x08 }, { "l1_misses", PERF_TYPE_RAW, 0x03 }, { "l2_misses", PERF_TYPE_RAW, 0x17 }, { "wrong_branches", PERF_TYPE_RAW, 0x10 } };
#define COUNTS ((int)(sizeof(counts) / sizeof(*counts)))
static int counter[COUNTS];
static void count_setup(void)
{
    for (int i = 0; i < COUNTS; i++) {
        struct perf_event_attr a;
        memset(&a, 0, sizeof(a));
        a.size = sizeof(a); a.type = counts[i].type; a.config = counts[i].config;
        a.exclude_kernel = a.exclude_hv = a.inherit = 1;
        a.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        counter[i] = (int)syscall(__NR_perf_event_open, &a, 0, -1, -1, 0UL);
    }
}
typedef uint64_t count_t[COUNTS][3]; /* the count, how long it was wanted, how long it really counted (the counters may be shared) */
static void count_now(count_t v) { for (int i = 0; i < COUNTS; i++) if (counter[i] < 0 || read(counter[i], v[i], sizeof(v[i])) != (ssize_t)sizeof(v[i])) memset(v[i], 0, sizeof(v[i])); }
static double count_since(const count_t a, const count_t b, int i)
{
    const double ran = (double)(b[i][2] - a[i][2]);
    return ran > 0 ? (double)(b[i][0] - a[i][0]) * (double)(b[i][1] - a[i][1]) / ran : 0;
}

/* ---- the list */
static const struct check { const char *name, *unit; void (*run)(uint32_t); uint32_t n, area; int screen; } checks[] = {
    { "add_chain", "op", add_chain, 96000000 }, { "add_free", "op", add_free, 128000000 }, { "mul_chain", "op", mul_chain, 48000000 },
    { "div_chain", "op", div_chain, 16000000 }, { "float_add", "op", fadd, 32000000 }, { "float_mul", "op", fmul, 32000000 },
    { "float_div", "op", fdiv, 8000000 }, { "double_mul", "op", dmul, 16000000 }, { "neon_float", "op", neon_float, 32000000 },
    { "neon_int", "op", neon_int, 64000000 }, { "branch_same", "op", branch_same, 1 << 24 }, { "branch_random", "op", branch_random, 1 << 23 },
    { "calls", "op", calls, 10000000 },
    { "wait_16k", "read", chase, 32000000, 16 << 10 }, { "wait_32k", "read", chase, 32000000, 32 << 10 }, { "wait_64k", "read", chase, 8000000, 64 << 10 },
    { "wait_128k", "read", chase, 8000000, 128 << 10 }, { "wait_256k", "read", chase, 4000000, 256 << 10 }, { "wait_512k", "read", chase, 1600000, 512 << 10 },
    { "wait_1m", "read", chase, 1600000, 1 << 20 }, { "wait_4m", "read", chase, 1600000, 4 << 20 }, { "wait_16m", "read", chase, 800000, BIG },
    { "read_16k", "byte", mem_read, 256 << 20, 16 << 10 }, { "read_128k", "byte", mem_read, 128 << 20, 128 << 10 }, { "read_8m", "byte", mem_read, 64 << 20, 8 << 20 },
    { "write_16k", "byte", mem_write, 256 << 20, 16 << 10 }, { "write_128k", "byte", mem_write, 128 << 20, 128 << 10 }, { "write_8m", "byte", mem_write, 64 << 20, 8 << 20 },
    { "copy_16k", "byte", mem_copy, 128 << 20, 16 << 10 }, { "copy_128k", "byte", mem_copy, 64 << 20, 128 << 10 }, { "copy_8m", "byte", mem_copy, 32 << 20, 8 << 20 },
    { "fill_1", "line", fill_1, LINES * 4 }, { "fill_2", "line", fill_2, LINES * 4 }, { "fill_4", "line", fill_4, LINES * 4 }, { "fill_2_lines", "line", fill_2_lines, LINES * 4 },
    { "read_1", "line", read_1, LINES * 4 }, { "read_2", "line", read_2, LINES * 4 }, { "read_4", "line", read_4, LINES * 4 },
    { "fill_runs_64", "line", fill_runs, 100000, 64 }, { "fill_runs_128", "line", fill_runs, 200000, 128 }, { "fill_runs_256", "line", fill_runs, 200000, 256 }, { "fill_runs_1k", "line", fill_runs, 200000, 1024 },
    { "read_runs_64", "line", read_runs, 100000, 64 }, { "read_runs_128", "line", read_runs, 200000, 128 }, { "read_runs_256", "line", read_runs, 200000, 256 }, { "read_runs_1k", "line", read_runs, 200000, 1024 },
    { "change_lines", "line", change, BIG / 64 },
    { "store_load", "op", store_load, 20000000 }, { "neon_store_load", "op", neon_store_load, 10000000 }, { "neon_load_use", "op", neon_load_use, 20000000 }, { "neon_load_half", "op", neon_load_half, 20000000 },
    { "neon_mask", "op", neon_mask, 8000000 }, { "neon_free", "op", neon_free, 20000000 }, { "neon_to_core", "op", neon_to_core, 10000000 }, { "float_test", "op", float_test, 10000000 }, { "float_mla", "op", float_multiply_add, 10000000 },
    { "both_cores_add", "op", pair_add, 96000000 }, { "both_cores_read_8m", "byte", pair_read, 64 << 20, 8 << 20 },
    { "both_cores_wait_4m", "read", pair_wait, 1600000, 4 << 20 }, { "both_cores_fill_2", "line", pair_fill, LINES * 4 }, { "both_cores_change", "line", pair_change, BIG / 64 },
    { "load_use", "op", load_use, 10000000 }, { "load_address", "op", load_address, 10000000 }, { "load_test", "op", load_test, 10000000 }, { "jumps", "op", jumps, 10000000 },
    { "test_jump", "op", test_jump, 10000000 }, { "ifs", "op", ifs, 10000000 }, { "shifts", "op", shifts, 10000000 }, { "shifts_apart", "op", shifts_apart, 10000000 },
    { "bits", "op", bits, 10000000 }, { "add_registers", "op", add_registers, 10000000 }, { "long_multiply", "op", long_multiply, 10000000 }, { "store_byte_load", "op", store_byte_load, 10000000 },
    { "several", "op", several, 10000000 }, { "neon_pair_float", "op", neon_pair_float, 10000000 }, { "neon_after", "op", neon_after, 10000000 }, { "neon_int_after", "op", neon_int_after, 10000000 },
    { "neon_convert", "op", neon_convert, 10000000 }, { "neon_spill", "op", neon_spill, 10000000 }, { "neon_dup", "op", neon_dup, 10000000 },
    { "table_same", "op", table_same, 4096 * 1000 }, { "table_loop", "op", table_loop, 4096 * 1000 }, { "table_random", "op", table_random, 4096 * 1000 },
    { "handoff", "round", handoff, 3000 }, { "system_call", "call", system_calls, 200000 }, { "sleep_1ms", "sleep", sleeps, 100 },
    { "game_sort", "number", game_sort, 100000 }, { "game_blend", "dot", game_blend, 640 * 480 * 8 }, { "game_script", "op", game_script, 6000000 },
    { "game_3d", "point", game_3d, 2000000 },
    { "screen_write", "picture", screen_write, 20, 0, 1 }, { "screen_read", "picture", screen_read, 4, 0, 1 }, { "screen_flip", "picture", screen_flip, 60, 0, 1 },
};
#define CHECKS ((int)(sizeof(checks) / sizeof(*checks)))

static int by_time(const void *a, const void *b) { const double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void fact(FILE *f, const char *name, const char *path) /* the first line of a file, if it is there */
{
    char s[120] = "";
    FILE *g = fopen(path, "r");
    if (g) { if (!fgets(s, sizeof(s), g)) s[0] = 0; fclose(g); }
    for (char *c = s; *c; c++) if (*c < ' ' || *c == '"' || *c == '\\' || *c > '~') *c = ' ';
    for (size_t n = strlen(s); n && s[n - 1] == ' ';) s[--n] = 0;
    fprintf(f, "  \"%s\": \"%s\",\n", name, s);
}
#define CPU "/sys/devices/system/cpu/cpu0/cpufreq/"
#define HEAT "/sys/devices/virtual/mstar/msys/TEMP_R"

static void wait_for_button(void)
{
    struct input_event e;
    const double end = now() + 120000;
    const int fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (getenv("LAB_COUNT")) return;
    if (fd < 0) { sleep(5); return; }
    while (read(fd, &e, sizeof(e)) == sizeof(e)) { /* pressed during the test */ }
    while (now() < end) {
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, 500) > 0) while (read(fd, &e, sizeof(e)) == sizeof(e)) if (e.type == EV_KEY && e.value == 1) { close(fd); return; }
    }
    close(fd);
}

int main(void)
{
    struct utsname u;
    const double t0 = now();
    if (posix_memalign((void **)&buf, 4096, BIG) || posix_memalign((void **)&buf2, 4096, BIG)) { puts("not enough memory"); return 1; }
    memset(buf, 1, BIG); memset(buf2, 2, BIG);
    fbfd = open("/dev/fb0", O_RDWR);
    if (fbfd >= 0 && !ioctl(fbfd, FBIOGET_VSCREENINFO, &vi) && !ioctl(fbfd, FBIOGET_FSCREENINFO, &fi) && vi.bits_per_pixel == 32
        && vi.yres_virtual >= vi.yres * 2 && fi.smem_len >= picture_size() * 2 && picture_size() <= BIG) {
        fb = mmap(NULL, fi.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
        if (fb == MAP_FAILED) fb = NULL;
        page = vi.yoffset >= vi.yres;
    }
    FILE *f = fopen("results.new", "w");
    if (!f) { perror("results.new"); return 1; }
    uname(&u);
    fprintf(f, "{\n  \"version\": 1,\n  \"kernel\": \"%s\",\n  \"cores\": %ld,\n  \"screen\": [%u, %u],\n", u.release, sysconf(_SC_NPROCESSORS_ONLN), vi.xres, vi.yres);
    fact(f, "model", "/tmp/deviceModel");
    fact(f, "onion", "/mnt/SDCARD/.tmp_update/onionVersion/version.txt");
    fprintf(f, "  \"usual_governor\": \"%s\",\n", getenv("USUAL_GOVERNOR") ? getenv("USUAL_GOVERNOR") : "");
    fact(f, "governor", CPU "scaling_governor");
    fact(f, "khz_max", CPU "scaling_max_freq");
    fact(f, "khz_before", CPU "scaling_cur_freq");
    fact(f, "heat_before", HEAT);
    fact(f, "memory", "/proc/meminfo");
    fprintf(f, "  \"checks\": {");
    count_setup();
    for (int i = 0, first = 1; i < CHECKS; i++) {
        const struct check *c = &checks[i];
        double t[RUNS];
        count_t before, after;
        progress(i, CHECKS);
        if (c->screen && !fb) continue;
        area = c->area;
        if (c->run == chase || c->run == pair_wait) chase_setup();
        if (c->run == game_blend) memset(buf2, 0x7F, 640 * 480 * 4);
        if (getenv("LAB_COUNT")) { /* in miyoo-lab --speed: once to fill the caches, once that is counted; and less of it, as it is slow there */
            const uint32_t n = c->area >= 1u << 20 || c->run == game_sort || c->screen ? c->n : c->run == game_blend ? c->n / 8 : c->n / 16;
            c->run(n);
            syscall(9999, 1, 0, 0);
            c->run(n);
            syscall(9999, 1, 0, 0);
            fprintf(f, "%s\n    \"%s\": %u", first ? "" : ",", c->name, n);
            first = 0;
            continue;
        }
        for (int r = 0; r < RUNS; r++) { if (r == 1) count_now(before); const double a = now(); c->run(c->n); t[r] = now() - a; }
        count_now(after);
        fprintf(f, "%s\n    \"%s\": {\"unit\": \"%s\", \"n\": %u, \"ms\": [", first ? "" : ",", c->name, c->unit, c->n);
        for (int r = 0; r < RUNS; r++) fprintf(f, "%s%.3f", r ? ", " : "", t[r]);
        qsort(t, RUNS, sizeof(*t), by_time);
        fprintf(f, "], \"ns_each\": %.4f", t[RUNS / 2] * 1e6 / c->n);
        for (int k = 0; k < COUNTS; k++) if (counter[k] >= 0) fprintf(f, ", \"%s\": %.5f", counts[k].name, count_since(before, after, k) / (RUNS - 1) / c->n);
        fprintf(f, "}");
        printf("%-20s %10.3f ms  %12.4f ns a %s\n", c->name, t[RUNS / 2], t[RUNS / 2] * 1e6 / c->n, c->unit);
        fflush(stdout);
        first = 0;
    }
    fprintf(f, "\n  },\n");
    fact(f, "khz_after", CPU "scaling_cur_freq");
    fact(f, "heat_after", HEAT);
    fprintf(f, "  \"seconds\": %.1f\n}\n", (now() - t0) / 1e3);
    const int bad = ferror(f) | fflush(f) | fsync(fileno(f)) | fclose(f);
    if (bad || rename("results.new", "results.json")) { perror("results.json"); return 1; }
    sync();
    printf("done in %.1f s\n", (now() - t0) / 1e3);
    fflush(stdout);
    if (fb) {
        progress(CHECKS, CHECKS);
        wait_for_button();
        memset(fb, 0, fi.smem_len);
        show(0);
    }
    return 0;
}
