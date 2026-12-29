/* count.c: a qemu plugin (miyoo-lab run --count). Counts the ARM instructions each thread runs from one picture to the next,
 * and writes one line a picture to /lab/counts: section, then thread:instructions for every thread.
 * lab.c tells it where a picture ends with a system call Linux does not have (LAB_CALL); the lab's own work is left out. */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include "qemu-plugin.h"
#include "lab.h"

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
#define THREADS 256
static struct { _Alignas(64) _Atomic uint64_t n; _Atomic int off; uint64_t last; } th[THREADS]; /* n: written by its thread only */
static _Atomic int section;
static int now_section;
static FILE *out;

static void block(unsigned int cpu, void *n)
{
    if (cpu >= THREADS || atomic_load_explicit(&th[cpu].off, memory_order_relaxed)) return;
    atomic_store_explicit(&th[cpu].n, atomic_load_explicit(&th[cpu].n, memory_order_relaxed) + (uintptr_t)n, memory_order_relaxed);
}
static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    qemu_plugin_register_vcpu_tb_exec_cb(tb, block, QEMU_PLUGIN_CB_NO_REGS, (void *)(uintptr_t)qemu_plugin_tb_n_insns(tb));
}
/* called with lab.c's lock held, so one at a time */
static void picture(void)
{
    if (!out && !(out = fopen("/lab/counts", "w"))) return;
    fprintf(out, "%d", now_section);
    for (int t = 0; t < THREADS; t++) {
        const uint64_t n = atomic_load_explicit(&th[t].n, memory_order_relaxed);
        if (n != th[t].last) fprintf(out, " %d:%llu", t, (unsigned long long)(n - th[t].last));
        th[t].last = n;
    }
    fputc('\n', out);
    fflush(out); /* the script ends the program with SIGKILL */
    now_section = atomic_load(&section);
}
static void call(qemu_plugin_id_t id, unsigned int cpu, int64_t num, uint64_t op, uint64_t a, uint64_t a3, uint64_t a4,
                 uint64_t a5, uint64_t a6, uint64_t a7, uint64_t a8)
{
    if (num != LAB_CALL || cpu >= THREADS) return;
    if (op == LAB_PICTURE) picture();
    else if (op == LAB_OFF) atomic_store(&th[cpu].off, 1);
    else if (op == LAB_ON) atomic_store(&th[cpu].off, 0);
    else if (op == LAB_SECTION) atomic_store(&section, (int)a);
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info, int argc, char **argv)
{
    qemu_plugin_register_vcpu_tb_trans_cb(id, translate);
    qemu_plugin_register_vcpu_syscall_cb(id, call);
    return 0;
}
