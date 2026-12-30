/* count.c: a qemu plugin (miyoo-lab run --count). Counts the ARM instructions each thread runs from one picture to the next,
 * and writes one line a picture to /lab/counts: section, then thread:instructions for every thread.
 * lab.c tells it where a picture ends with a system call Linux does not have (LAB_CALL); the lab's own work is left out. With speed=on it also adds
 * up what they would cost on a Mini Plus (speed.h): thread:instructions:picoseconds:cache misses:wrong branches:system calls:waiting. */
#include <dirent.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "qemu-plugin.h"
#include "lab.h"

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
#define THREADS 256
static struct { _Alignas(64) _Atomic uint64_t n; _Atomic int off; uint64_t last; } th[THREADS]; /* n: written by its thread only */
static _Atomic int section;
static int now_section;
static FILE *out;
static int speed;
#include "speed.h"

static void block(unsigned int cpu, void *n)
{
    if (cpu >= THREADS || atomic_load_explicit(&th[cpu].off, memory_order_relaxed)) return;
    atomic_store_explicit(&th[cpu].n, atomic_load_explicit(&th[cpu].n, memory_order_relaxed) + (uintptr_t)n, memory_order_relaxed);
}
static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    qemu_plugin_register_vcpu_tb_exec_cb(tb, block, QEMU_PLUGIN_CB_NO_REGS, (void *)(uintptr_t)qemu_plugin_tb_n_insns(tb));
}
/* Sets the port's clock: what this program and its waiting for a core took here, over what the same would have cost there. */
static uint64_t worked[THREADS]; /* ps of all, with the waiting that is taken back below; written by its thread only */
static void set_pace(void)
{
    static struct pace *p;
    static uint64_t was_here, was_there, was_idle;
    static double at, here_sum, there_sum;
    struct timespec t;
    if (!p) {
        const int f = open("/lab/pace", O_RDWR);
        if (f < 0) return;
        p = mmap(NULL, sizeof *p, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
        close(f);
        if (p == MAP_FAILED) { p = NULL; return; }
    }
    clock_gettime(CLOCK_MONOTONIC, &t);
    const long long raw = t.tv_sec * 1000000000ll + t.tv_nsec;
    if (raw / 1e9 - at < .1) return;
    at = raw / 1e9;
    uint64_t here = 0, there = 0, idle = 0;
    DIR *d = opendir("/proc/self/task");
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[300];
        unsigned long long ran = 0, stood = 0;
        snprintf(path, sizeof path, "/proc/self/task/%s/schedstat", e->d_name);
        FILE *f = fopen(path, "r");
        if (f && fscanf(f, "%llu %llu", &ran, &stood) == 2) here += ran + stood;
        if (f) fclose(f);
    }
    if (d) closedir(d);
    for (int i = 0; i < THREADS; i++) if (cores[i]) { there += cores[i]->ps + worked[i]; idle += worked[i]; }
    /* only when it hardly waited: the many yields of a loop that waits take far longer here than any other work */
    if (was_here && here > was_here && there > was_there && idle - was_idle < (there - was_there) / 20) {
        here_sum = here_sum * .8 + (double)(here - was_here); there_sum = there_sum * .8 + (double)(there - was_there) / 1000;
        double slow = here_sum / there_sum;
        slow = slow < 1 ? 1 : slow > 100 ? 100 : slow;
        const long long port = p->port + (long long)((double)(raw - p->raw) / p->slow);
        atomic_fetch_add(&p->seq, 1);
        p->port = port; p->raw = raw; p->slow = slow;
        atomic_fetch_add(&p->seq, 1);
    }
    was_here = here; was_there = there; was_idle = idle;
}
static atomic_uint pictures; /* so far */
/* called with lab.c's lock held, so one at a time */
static void picture(void)
{
    atomic_fetch_add(&pictures, 1);
    if (speed) set_pace();
    if (!out && !(out = fopen("/lab/counts", "w"))) return;
    fprintf(out, "%d", now_section);
    for (int t = 0; t < THREADS; t++) {
        const uint64_t n = atomic_load_explicit(&th[t].n, memory_order_relaxed);
        core_t *c = cores[t];
        if (n != th[t].last) fprintf(out, " %d:%llu", t, (unsigned long long)(n - th[t].last));
        if (n != th[t].last && c) { const uint64_t ps = c->ps; fprintf(out, ":%llu:%u:%u:%u:%u", (unsigned long long)(ps - c->last_ps), c->misses, c->wrong, c->calls, c->spun); c->last_ps = ps; }
        if (c) c->misses = c->wrong = c->calls = c->spun = 0; /* the thread itself may add one meanwhile; it does not matter */
        th[t].last = n;
    }
    fputc('\n', out);
    fflush(out); /* the script ends the program with SIGKILL */
    now_section = atomic_load(&section);
}
/* A program that waits by yielding over and over, to the system or with the processor's instruction for it, is not working: a short
 * round between two yields is taken back. */
static struct { uint64_t n, ps; uint32_t misses, wrong, calls; unsigned picture; } yields[THREADS];
static void yielded(unsigned cpu)
{
    uint64_t n = atomic_load_explicit(&th[cpu].n, memory_order_relaxed);
    if (atomic_load(&th[cpu].off)) return;
    if (yields[cpu].n >= th[cpu].last && n - yields[cpu].n < 1000 && yields[cpu].n) {
        if (cores[cpu]) { cores[cpu]->spun += (uint32_t)(n - yields[cpu].n); worked[cpu] += cores[cpu]->ps - yields[cpu].ps; cores[cpu]->ps = yields[cpu].ps;
            /* picture() sets these to zero: then there is nothing to go back to */
            const int same = yields[cpu].picture == atomic_load(&pictures);
            cores[cpu]->misses = same ? yields[cpu].misses : 0; cores[cpu]->wrong = same ? yields[cpu].wrong : 0; cores[cpu]->calls = same ? yields[cpu].calls : 0; }
        atomic_store_explicit(&th[cpu].n, n = yields[cpu].n, memory_order_relaxed);
    }
    yields[cpu].n = n; yields[cpu].picture = atomic_load(&pictures);
    if (cores[cpu]) { yields[cpu].ps = cores[cpu]->ps; yields[cpu].misses = cores[cpu]->misses; yields[cpu].wrong = cores[cpu]->wrong; yields[cpu].calls = cores[cpu]->calls; }
}
static void call(qemu_plugin_id_t id, unsigned int cpu, int64_t num, uint64_t op, uint64_t a, uint64_t a3, uint64_t a4,
                 uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8)
{
    if (cpu >= THREADS) return;
    if (num == 158) yielded(cpu); /* sched_yield */
    if (num != LAB_CALL) { if (cores[cpu] && !atomic_load(&th[cpu].off)) { cores[cpu]->ps += num == 240 || num == 422 ? FUTEX : SYSTEM_CALL; cores[cpu]->calls++; } return; }
    if (op == LAB_PICTURE) picture();
    else if (op == LAB_OFF) atomic_store(&th[cpu].off, 1);
    else if (op == LAB_ON) atomic_store(&th[cpu].off, 0);
    else if (op == LAB_SCREEN) { screen_at = (uint32_t)a; screen_end = (uint32_t)(a + a3); }
    else if (op == LAB_SECTION) { atomic_store(&section, (int)a); atomic_store(&in_section, (int)a); }
    else if (op == LAB_END) write_places();
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    for (int i = 0; i < argc; i++) speed |= !strcmp(argv[i], "speed=on");
    if (getenv("LAB_MHZ") && atoi(getenv("LAB_MHZ")) >= 100) cycle_ps = (uint32_t)(1000000 / atoi(getenv("LAB_MHZ")));
    places_on = speed && getenv("LAB_PLACES") ? atoi(getenv("LAB_PLACES")) + 1 : 0;
    qemu_plugin_register_vcpu_tb_trans_cb(id, speed ? speed_translate : translate);
    qemu_plugin_register_vcpu_syscall_cb(id, call);
    return 0;
}
