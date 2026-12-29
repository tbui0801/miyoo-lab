/* speed.h: what the instructions would cost on a Mini Plus (part of count.c; miyoo-lab run --speed).
 * A model of its processor, a Cortex-A7: two instructions at a time where it can, results that come late, two levels of cache,
 * reading ahead, guessed branches. The numbers come from speedtest/, run on a real Mini Plus; tests/speed.py checks them.
 * Times are in picoseconds; a cycle at 1200 MHz is 833 of them. */
#define CYCLE 833
#define REGS 80                 /* r0-r15, then s0-s63 (d and q registers are two and four of those) */
#define L2_HIT 7800             /* more than a first-level hit, for one read on its own ... */
#define L2_AHEAD 4000           /* ... and when the one before it was read last */
#define MEMORY 95000
#define MEMORY_AHEAD 30000
#define TLB_MISS 30000
#define STORE_L2 1500
#define STORE_MEMORY 45000
#define STORE_AHEAD 1500        /* filling: the processor sees that nothing needs to be read ... */
#define STORE_MIXED 30000       /* ... but not when it reads in between, as in a copy */
#define WRITE_BACK 28000        /* a line that was read from memory is changed, and must go back there one day */
#define FROM_MEMORY 0x80000000u
#define WRONG_GUESS 8           /* cycles */
#define WRONG_TARGET 17         /* a jump through a register to somewhere new */
#define SYSTEM_CALL 330000
#define FUTEX 3000000
#define SCREEN_READ_BYTE 15000  /* the screen's memory is not cached */
#define SCREEN_WRITE_BYTE 130

enum { ALU, MUL, LOAD, STORE, BRANCH, FLOAT, OTHER };
/* pairs: two instructions start together if neither is ALONE and at least one is EASY (a constant as its second input, or a branch) */
enum { ALONE, FIRST, EASY };
typedef struct { int kind, issue, late, pairs, writeback; uint64_t in[2], out[2]; uint32_t address; } op_t; /* issue, late: in cycles; address: registers that say where */
typedef struct block { uint32_t at, next; uint32_t once, again; int n; uint8_t conditional, indirect; uint32_t target; } block_t;

static int starts(const char *s, const char *with) { return strncmp(s, with, strlen(with)) == 0; }
static void reg_bit(uint64_t *m, int r) { if (r >= 0 && r < REGS) m[r / 64] |= 1ull << r % 64; }
static int reg_of(const char *s, int *size) /* the first of its numbers */
{
    char *e;
    const char *two[] = { "sb", "sl", "fp", "ip", "sp", "lr", "pc" };
    *size = 1;
    for (int i = 0; i < 7; i++) if (starts(s, two[i])) return 9 + i;
    if (!strchr("rsdq", *s) || !*s || s[1] < '0' || s[1] > '9') return -1;
    const int n = (int)strtol(s + 1, &e, 10);
    if (*s == 'r') return n < 16 ? n : -1;
    *size = *s == 's' ? 1 : *s == 'd' ? 2 : 4;
    return 16 + n * *size;
}
static op_t decode(const char *text)
{
    op_t o = { ALU, 1, 1, FIRST, 0, { 0, 0 }, { 0, 0 }, 0 };
    char m[32] = "", part[16][24];
    int bracket = 0, brace = 0, count = 0, len = 0, before[16], mem_part = -1, listed = 0, in_list[16], quads = 0, bytes = 0;
    const char *p = text;
    while (*p == ' ') p++;
    for (int i = 0; *p && *p != ' ' && *p != '\t' && i < 31; p++) { m[i++] = *p; m[i] = 0; }
    int shifted = strstr(p, "lsl") || strstr(p, "lsr") || strstr(p, "asr") || strstr(p, "ror");
    for (;; p++) { /* the operands' registers, and whether each is in [ ] or { } */
        if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '#') { if (len < 23 && count < 16) { part[count][len++] = *p; part[count][len] = 0; } continue; }
        if (len) { before[count] = bracket; in_list[count] = brace; count += count < 15; len = 0; }
        if (*p == '[') { bracket = 1; if (mem_part < 0) mem_part = count; }
        if (*p == ']') { bracket = 2; if (p[1] == '!' || p[1] == ',') o.writeback = 1; }
        if (*p == '!') o.writeback = 1;
        if (*p == '{') { brace = 1; }
        if (*p == '}') brace = 0;
        if (*p == '-' && brace && count) { /* {d0-d3} */
            int s, a = reg_of(part[count - 1], &s), b;
            char *q = (char *)p + 1; while (*q == ' ') q++;
            b = reg_of(q, &(int){ 0 });
            for (int r = a + s; a >= 0 && r < b && count < 15; r += s) { snprintf(part[count], 24, "%c%d", part[count - 1][0], (r - (r >= 16 ? 16 : 0)) / s); before[count] = bracket; in_list[count++] = 1; }
        }
        if (!*p) break;
    }
    const int vector = m[0] == 'v', store = (starts(m, "st") || starts(m, "push") || starts(m, "vst") || starts(m, "vpush"));
    const int load = starts(m, "ld") || starts(m, "pop") || starts(m, "vld") || starts(m, "vpop") || starts(m, "pld");
    const int test = starts(m, "cmp") || starts(m, "cmn") || starts(m, "tst") || starts(m, "teq") || starts(m, "vcmp");
    const int wide = strstr(m, ".f64") != NULL, single = strstr(m, ".f32") != NULL;
    int outs = store || test || starts(m, "pld") ? 0 : 1;
    if (starts(m, "umull") || starts(m, "smull") || starts(m, "umlal") || starts(m, "smlal") || starts(m, "ldrd") ) outs = 2;
    if (starts(m, "vmov") && !strchr(m, '.') && count == 3 && part[0][0] == 'r') outs = 2;
    const int also_read = strstr(m, "mla") || strstr(m, "mls") || strstr(m, "mlal") || starts(m, "vbsl") || starts(m, "vbit") || starts(m, "vbif") || starts(m, "movt") || starts(m, "bfi") || starts(m, "vsli") || starts(m, "vsri")
        || (count == 2 && !starts(m, "mov") && !starts(m, "mvn") && !vector && !load && !starts(m, "uxt") && !starts(m, "sxt") && !starts(m, "clz") && !starts(m, "rev") && !starts(m, "adr"));
    for (int i = 0; i < count; i++) {
        int size, r = reg_of(part[i], &size);
        if (r < 0) continue;
        if (r >= 16) quads |= size == 4;
        const int list = in_list[i], base = before[i] == 1 || ((starts(m, "ldm") || starts(m, "stm") || starts(m, "vldm") || starts(m, "vstm")) && !list);
        const int is_out = base ? 0 : load && (list || i < outs) ? 1 : !load && i < outs;
        for (int k = 0; k < size; k++) reg_bit(is_out ? o.out : o.in, r + k);
        if (base && r < 16) o.address |= 1u << r;
        if (is_out && also_read) for (int k = 0; k < size; k++) reg_bit(o.in, r + k);
        if ((load || store) && !base && before[i] != 2) { listed++; bytes += size * 4; }
        if (r == 15 && (is_out || starts(m, "bx"))) o.kind = BRANCH;
    }
    if (o.kind == BRANCH && load) { o.issue = 1 + (listed + 1) / 2; o.late = 1; o.pairs = 0; return o; }
    if (load) { o.kind = LOAD; o.late = 2; /* and one more for an address, as for every result */ o.pairs = listed <= 1 && !vector; o.issue = vector ? (bytes <= 8 ? 1 : 1 + bytes / 8) : listed > 1 ? (listed + 1) / 2 + 1 : 1; if (vector) o.late = 2 + o.issue; }
    else if (store) { o.kind = STORE; o.late = 1; o.pairs = listed <= 1 && !vector; o.issue = vector ? (bytes <= 4 ? 1 : 1 + bytes / 8) : listed > 1 ? listed : 1; }
    else if (o.kind == BRANCH || (m[0] == 'b' && !starts(m, "bic") && !starts(m, "bf")) || starts(m, "cb") || starts(m, "tb")) { o.kind = BRANCH; o.out[0] = o.out[1] = 0; o.pairs = EASY; if (starts(m, "tb")) o.issue = 4; }
    else if (starts(m, "udiv") || starts(m, "sdiv")) { o.kind = MUL; o.issue = 18; o.late = 18; o.pairs = 0; }
    else if (!vector && (strstr(m, "mul") || strstr(m, "mla") || strstr(m, "mls") || strstr(m, "mlal"))) { o.kind = MUL; o.late = outs == 2 ? 4 : 3; o.issue = outs == 2 ? 2 : 1; o.pairs = 0; }
    else if (vector) {
        const int core = strstr(text, "r") && part[0][0] == 'r';
        o.kind = FLOAT; o.pairs = 0; o.late = 4;
        const int lanes = part[0][0] != 's' && (single || !wide);
        if (starts(m, "vdiv") || starts(m, "vsqrt")) { o.issue = wide ? 29 : 16; o.late = wide ? 32 : 18; }
        else if (starts(m, "vmrs")) o.late = o.issue = 3;
        else if (starts(m, "vmov") || starts(m, "vdup")) { o.late = core ? 3 : 2; o.issue = quads ? 2 : 1; }
        else if (wide) { o.issue = starts(m, "vmul") || starts(m, "vml") || starts(m, "vnm") ? 4 : 1; o.late = starts(m, "vml") || starts(m, "vnm") ? 11 : starts(m, "vmul") ? 7 : 4; }
        else if (!lanes) { o.issue = 1; o.late = starts(m, "vml") || starts(m, "vfm") || starts(m, "vnm") ? 8 : 4; }
        else { const int mla = starts(m, "vmla") || starts(m, "vmls") || starts(m, "vfm"); o.issue = quads ? (mla && single ? 4 : 2) : mla && single ? 2 : 1; o.late = mla ? 8 : single ? 5 : starts(m, "vmul") || starts(m, "vmull") || starts(m, "vq") ? 4 : 3; }
    }
    else if (starts(m, "dmb") || starts(m, "dsb") || starts(m, "svc")) { o.kind = OTHER; o.issue = 8; o.pairs = 0; }
    else if (shifted && !starts(m, "ls") && !starts(m, "as") && !starts(m, "ror")) o.late = 2;
    else if (strchr(text, '#') && !starts(m, "ls") && !starts(m, "as") && !starts(m, "ror") && !strstr(m, "bf")) o.pairs = EASY;
    if (starts(m, "strex")) o.issue = 4;
    return o;
}
/* a piece of code, run once and run over and over: the cycles when all its data is at hand */
static void measure(block_t *b, const op_t *ops, int n)
{
    int ready[REGS] = { 0 }, now = 0, ends[4] = { 0 };
    for (int round = 0; round < 4; round++) {
        int half = 0; /* what started last, while another may still start with it */
        for (int i = 0; i < n; i++) {
            const op_t *o = &ops[i];
            int inputs = 0;
            for (int r = 0; r < REGS; r++) if (o->in[r / 64] >> r % 64 & 1 && ready[r] + (int)(r < 16 && ready[r] && o->address >> r & 1) > inputs) inputs = ready[r] + (int)(r < 16 && ready[r] && o->address >> r & 1);
            int at = inputs > now ? inputs : now;
            if (half && o->pairs && (half == EASY || o->pairs == EASY) && inputs <= now - 1) { at = now - 1; half = 0; } /* together with the one before */
            else { now = at + o->issue; half = o->pairs; }
            for (int r = 0; r < REGS; r++) if (o->out[r / 64] >> r % 64 & 1) ready[r] = at + o->late;
            if (o->writeback) for (int r = 0; r < 16; r++) if (o->in[0] >> r & 1 && ready[r] < at + 1) ready[r] = at + 1;
        }
        ends[round] = now;
    }
    b->once = (uint32_t)ends[0] * CYCLE;
    b->again = (uint32_t)(ends[3] - ends[1]) * CYCLE / 2;
}

/* ---- caches: lines of 64 bytes. Each thread is taken to have a core's first level to itself; the second level is shared */
#define L2_SETS 512
static _Atomic uint32_t level2[L2_SETS][8];
typedef struct {
    uint32_t l1[128][4], code[256][2], ahead[8], pages[128][2], last_line, last_page, code_line, *last; int next_ahead;
    uint8_t guess[4096]; uint32_t history; const block_t *before; int stored; uint64_t ps, last_ps;
} core_t;
static core_t *cores[THREADS];
static uint32_t screen_at, screen_end;

static int in_level2(uint32_t line)
{
    _Atomic uint32_t *s = level2[line % L2_SETS];
    int i = 0;
    while (i < 7 && atomic_load_explicit(&s[i], memory_order_relaxed) != line) i++;
    const int hit = atomic_load_explicit(&s[i], memory_order_relaxed) == line;
    for (; i > 0; i--) atomic_store_explicit(&s[i], atomic_load_explicit(&s[i - 1], memory_order_relaxed), memory_order_relaxed);
    atomic_store_explicit(&s[0], line, memory_order_relaxed);
    return hit;
}
static uint32_t data_cost(core_t *c, uint32_t at, int bytes, int store)
{
    const uint32_t line = (at >> 6) + 1, page = (at >> 12) + 1;
    uint32_t cost = 0;
    if (at >= screen_at && at < screen_end) return (uint32_t)bytes * (store ? SCREEN_WRITE_BYTE : SCREEN_READ_BYTE);
    if (line == c->last_line) {
        if (!store || !(*c->last & FROM_MEMORY)) return 0;
        *c->last = line;
        return WRITE_BACK;
    }
    c->last_line = line;
    if (page != c->last_page) {
        uint32_t *t = c->pages[page % 128];
        c->last_page = page;
        if (t[0] != page) { if (t[1] != page) cost += TLB_MISS; t[1] = t[0]; t[0] = page; }
    }
    uint32_t *s = c->l1[line % 128];
    int i = 0;
    while (i < 3 && (s[i] & ~FROM_MEMORY) != line) i++;
    const uint32_t was = s[i];
    for (; i > 0; i--) s[i] = s[i - 1];
    s[0] = line; c->last = s;
    if ((was & ~FROM_MEMORY) == line) {
        if (!(was & FROM_MEMORY)) return cost;
        if (store) return cost + WRITE_BACK;
        s[0] = was;
        return cost;
    }
    int ahead = 0;
    for (int k = 0; k < 8 && !ahead; k++) if (c->ahead[k] == line) { c->ahead[k] = line + 1; ahead = 1; }
    if (!ahead) c->ahead[c->next_ahead++ & 7] = line + 1;
    if (ahead) cost = 0; /* the next page of a long read was looked up in time */
    const int filling = c->stored;
    c->stored = store;
    if (in_level2(line)) return cost + (store ? STORE_L2 : ahead ? L2_AHEAD : L2_HIT);
    if (!store) s[0] |= FROM_MEMORY;
    return cost + (store ? ahead ? filling ? STORE_AHEAD : STORE_MIXED : STORE_MEMORY : ahead ? MEMORY_AHEAD : MEMORY);
}
static uint32_t code_cost(core_t *c, uint32_t at, uint32_t end)
{
    uint32_t cost = 0;
    for (uint32_t l = at >> 5; l <= (end - 1) >> 5; l++) { /* lines of 32 bytes here */
        uint32_t *s = c->code[l & 255];
        const uint32_t line = l + 1;
        if (line == c->code_line || s[0] == line) continue;
        if (s[1] != line) cost += in_level2((l >> 1) + 1) ? L2_HIT : MEMORY;
        s[1] = s[0]; s[0] = line;
    }
    c->code_line = ((end - 1) >> 5) + 1;
    return cost;
}
static core_t *core_of(unsigned cpu)
{
    if (!cores[cpu]) cores[cpu] = calloc(1, sizeof(core_t)); /* only ever by the thread itself */
    return cores[cpu];
}
static void speed_block(unsigned int cpu, void *arg)
{
    const block_t *b = arg;
    if (cpu >= THREADS || atomic_load_explicit(&th[cpu].off, memory_order_relaxed)) return;
    core_t *c = core_of(cpu);
    if (!c) return;
    const block_t *was = c->before;
    uint64_t cost = was == b ? b->again : b->once;
    if (was && was->conditional) {
        const int went = b->at != was->next;
        uint8_t *g = &c->guess[(was->next >> 1 ^ c->history << 4) & 4095];
        if ((*g >= 2) != went) cost += WRONG_GUESS * CYCLE;
        *g = (uint8_t)(went ? *g + (*g < 3) : *g - (*g > 0));
        c->history = (c->history << 1 | (uint32_t)went) & 255;
    } else if (was && was->indirect && was->target != b->at) { cost += WRONG_TARGET * CYCLE; ((block_t *)(uintptr_t)was)->target = b->at; }
    if (b->next > b->at) cost += code_cost(c, b->at, b->next);
    c->before = b;
    c->ps += cost;
    atomic_store_explicit(&th[cpu].n, atomic_load_explicit(&th[cpu].n, memory_order_relaxed) + (unsigned)b->n, memory_order_relaxed);
}
static void speed_data(unsigned int cpu, qemu_plugin_meminfo_t info, uint64_t at, void *unused)
{
    if (cpu >= THREADS || !cores[cpu] || atomic_load_explicit(&th[cpu].off, memory_order_relaxed)) return;
    cores[cpu]->ps += data_cost(cores[cpu], (uint32_t)at, 1 << qemu_plugin_mem_size_shift(info), qemu_plugin_mem_is_store(info));
}
static void speed_translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    const int n = (int)qemu_plugin_tb_n_insns(tb);
    op_t *ops = calloc((size_t)n, sizeof *ops);
    block_t *b = calloc(1, sizeof *b); /* kept: the code may run for as long as the program */
    if (!ops || !b) exit(9);
    b->at = (uint32_t)qemu_plugin_tb_vaddr(tb); b->n = n;
    for (int i = 0; i < n; i++) {
        struct qemu_plugin_insn *in = qemu_plugin_tb_get_insn(tb, (size_t)i);
        char *text = qemu_plugin_insn_disas(in);
        ops[i] = decode(text);
        if (getenv("LAB_SPEED_TEXT")) fprintf(stderr, "[%x] %-40s kind %d issue %d late %d\n", (unsigned)qemu_plugin_insn_vaddr(in), text, ops[i].kind, ops[i].issue, ops[i].late);
        if (i == n - 1) {
            b->next = (uint32_t)(qemu_plugin_insn_vaddr(in) + qemu_plugin_insn_size(in));
            const char *t = text; while (*t == ' ') t++;
            const int back = starts(t, "bx lr") || starts(t, "bx\tlr") || starts(t, "pop"); /* a return: the processor keeps a list of those */
            if (ops[i].kind == BRANCH && !back) {
                const int direct = strchr(t, '#') && !strchr(t, '[');
                b->indirect = !direct;
                b->conditional = direct && !(starts(t, "b ") || starts(t, "bl ") || starts(t, "blx ") || starts(t, "b.w") || starts(t, "bl\t") || starts(t, "b\t"));
            }
        }
        if (ops[i].kind == LOAD || ops[i].kind == STORE || ops[i].kind == BRANCH) qemu_plugin_register_vcpu_mem_cb(in, speed_data, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, NULL);
        free(text);
    }
    measure(b, ops, n);
    free(ops);
    qemu_plugin_register_vcpu_tb_exec_cb(tb, speed_block, QEMU_PLUGIN_CB_NO_REGS, b);
}
