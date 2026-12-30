/* speed.h: what the instructions would cost on a Mini Plus (part of count.c; miyoo-lab run --speed).
 * A model of its processor, a Cortex-A7: two instructions at a time where it can, results that come late, two levels of cache,
 * reading ahead, guessed branches. The numbers come from speedtest/, run on a real Mini Plus; tests/speed.py checks them.
 * Times are in picoseconds; a cycle at 1200 MHz is 833 of them. */
static uint32_t cycle_ps = 833; /* another clock (--mhz): the processor and its caches go by it, the memory does not */
#define CYCLE cycle_ps
#define AT_CLOCK(ps) ((uint32_t)((uint64_t)(ps) * cycle_ps / 833))
#define REGS 81                 /* r0-r15, then s0-s63 (d and q registers are two and four of those), then the flags */
#define FLAGS 80
#define L2_HIT AT_CLOCK(7800)             /* more than a first-level hit, for one read on its own ... */
#define L2_AHEAD AT_CLOCK(6000)           /* ... and when the one before it was read last */
#define MEMORY 119000
#define MEMORY_AHEAD 30000      /* the next line, asked for in advance and on its way ... */
#define MEMORY_THERE 8000       /* ... or there already */
#define AHEAD_AFTER 4           /* lines in a row, before the processor starts to read ahead */
#define TLB_MISS 12000
#define STORE_L2 AT_CLOCK(1500)
#define STORE_FETCH 98000       /* a line that is not written whole, in one go, is read first; the program only waits if the one before is still on its way */
#define STORE_LINE 20500        /* a whole line goes out by itself: again a wait only if the one before is still on its way */
#define STORE_MIXED 30000       /* with reading in between, as in a copy, it is in the way of the reading ... */
#define STORE_APART 14000       /* ... less so if it is not the line after the last one */
#define WRITE_BACK 28000        /* a line that was read from memory is changed, and must go back there one day */
#define FROM_MEMORY 0x80000000u
/* Which way a branch goes is guessed from a table of 256, by its address and how the last eight went; where a jump through a register
 * goes, from the last eight of those. Fitted to the wrong guesses a Mini Plus counted in a large game: a small program does not fill it. */
#define WRONG_GUESS 8           /* cycles */
#define JUMP AT_CLOCK(2200)               /* ps: a taken branch that is not one of the last two */
#define WRONG_TARGET 17         /* a jump through a register to somewhere new */
#define SYSTEM_CALL 330000
#define FUTEX 3000000
#define SCREEN_READ_BYTE 15000  /* the screen's memory is not cached */
#define SCREEN_WRITE_BYTE 130

enum { ALU, MUL, LOAD, STORE, BRANCH, FLOAT, OTHER };
/* pairs: two instructions start together if the first is not ALONE and the second is EASY (a constant as its second input, or a branch) */
enum { ALONE, FIRST, EASY };
typedef struct { int kind, issue, late, pairs, writeback, sum, real; uint64_t in[2], out[2]; uint32_t address; } op_t; /* issue, late: in cycles; address: registers that say where */
typedef struct block { uint32_t at, next; uint32_t once, again; int n; uint8_t conditional, indirect, table, direct;
    struct block *older; _Atomic uint64_t *sum; } block_t;
/* with LAB_PLACES=N in the environment: what each piece of code cost after section N, written to /lab/places at the end */
enum { TIMES, ITSELF, DATA, CODE, GUESS, NEAR, FAR, WRONG, SUMS };
static int places_on;
static _Atomic(block_t *) newest;
static _Atomic int in_section;
static void add_to(const block_t *b, int what, uint64_t v) { if (b && b->sum && atomic_load_explicit(&in_section, memory_order_relaxed) >= places_on) atomic_fetch_add_explicit(&b->sum[what], v, memory_order_relaxed); }
static void write_places(void)
{
    FILE *f = places_on ? fopen("/lab/places", "w") : NULL;
    if (!f) return;
    for (const block_t *b = atomic_load(&newest); b; b = b->older) {
        if (!b->sum[TIMES]) continue;
        fprintf(f, "%x %x %d", b->at, b->next, b->n);
        for (int i = 0; i < SUMS; i++) fprintf(f, " %llu", (unsigned long long)b->sum[i]);
        fputc('\n', f);
    }
    fclose(f);
}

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
    op_t o = { ALU, 1, 1, FIRST, 0, 0, 0, { 0, 0 }, { 0, 0 }, 0 };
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
    if (load) { o.kind = LOAD; o.late = 2; /* and one more for an address, as for every result */ o.pairs = listed <= 1 && !vector; o.issue = vector ? (bytes <= 16 ? (bytes + 7) / 8 : 1 + bytes / 8) : listed > 1 ? (listed + 1) / 2 : 1; if (vector) o.late = o.issue > 2 ? o.issue : 2; }
    else if (store) { o.kind = STORE; o.late = 1; o.pairs = listed <= 1 && !vector; o.issue = vector ? (bytes <= 4 ? 1 : bytes <= 16 ? 2 : 1 + bytes / 8) : listed > 1 ? (listed + 1) / 2 : 1; }
    else if (o.kind == BRANCH || (m[0] == 'b' && !starts(m, "bic") && !starts(m, "bf")) || starts(m, "cb") || starts(m, "tb")) { o.kind = BRANCH; o.out[0] = o.out[1] = 0; o.pairs = EASY; if (starts(m, "tb")) o.issue = 4; }
    else if (starts(m, "udiv") || starts(m, "sdiv")) { o.kind = MUL; o.issue = 18; o.late = 18; o.pairs = 0; }
    else if (!vector && (strstr(m, "mul") || strstr(m, "mla") || strstr(m, "mls") || strstr(m, "mlal"))) { o.kind = MUL; o.late = outs == 2 ? 2 : 3; o.issue = outs == 2 ? 2 : 1; o.pairs = 0; }
    else if (vector) {
        const int core = strstr(text, "r") && part[0][0] == 'r';
        o.kind = FLOAT; o.pairs = 0; o.late = 4;
        const int lanes = part[0][0] != 's' && (single || !wide);
        if (starts(m, "vdiv") || starts(m, "vsqrt")) { o.issue = wide ? 29 : 16; o.late = wide ? 32 : 18; }
        else if (starts(m, "vmrs")) o.late = o.issue = 2;
        else if ((starts(m, "vmov") && !starts(m, "vmovn") && !starts(m, "vmovl")) || starts(m, "vdup")) { o.late = core ? 2 : count > 1 && part[count - 1][0] == 'r' ? 1 : starts(m, "vdup") ? 4 : 2; o.issue = quads ? 2 : 1; }
        else if (wide) { o.issue = starts(m, "vmul") || starts(m, "vml") || starts(m, "vnm") ? 4 : 1; o.late = starts(m, "vml") || starts(m, "vnm") ? 11 : starts(m, "vmul") ? 7 : 4; }
        else if (!lanes) { o.issue = 1; o.sum = starts(m, "vml") || starts(m, "vfm") || starts(m, "vnm"); o.late = o.sum ? 8 : 4; }
        else { const int mla = starts(m, "vmla") || starts(m, "vmls") || starts(m, "vfm"); o.sum = mla; o.issue = quads ? (single ? 4 : 2) : single ? 2 : 1; o.late = mla ? 8 : single ? 7 : starts(m, "vmul") || starts(m, "vmull") || starts(m, "vq") || starts(m, "vmovn") || quads ? 4 : 3; o.real = single; }
    }
    else if (starts(m, "dmb") || starts(m, "dsb") || starts(m, "svc")) { o.kind = OTHER; o.issue = 8; o.pairs = 0; }
    else if (shifted && !starts(m, "ls") && !starts(m, "as") && !starts(m, "ror")) o.late = 1;
    else if (strstr(m, "bfx") || starts(m, "bfi")) o.late = 2;
    else if (strchr(text, '#') && !starts(m, "ls") && !starts(m, "as") && !starts(m, "ror") && !strstr(m, "bf")) o.pairs = EASY;
    if (starts(m, "strex")) o.issue = 4;
    if (starts(m, "strd")) o.issue = 2;
    if (starts(m, "vzip") || starts(m, "vuzp") || starts(m, "vtrn") || starts(m, "vswp")) for (int i = 0; i < 2; i++) o.in[i] = o.out[i] = o.in[i] | o.out[i];
    if (!vector && !load && !store && o.kind != BRANCH) {
        static const char *cc[] = { "eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le" };
        const size_t l = strcspn(m, ".");
        int cond = 0;
        for (int i = 0; i < 16; i++) cond |= l >= 5 && strncmp(m + l - 2, cc[i], 2) == 0;
        if (l == 5 && (starts(m, "umull") || starts(m, "smull"))) cond = 0;
        if (cond || starts(m, "adc") || starts(m, "sbc")) reg_bit(o.in, FLAGS);
        if (test || (m[l - 1] == 's' && l == 4 && !starts(m, "mls"))) reg_bit(o.out, FLAGS);
    }
    if (starts(m, "vmrs")) reg_bit(o.out, FLAGS);
    return o;
}
/* a piece of code, run once and run over and over: the cycles when all its data is at hand */
static void measure(block_t *b, const op_t *ops, int n)
{
    int ready[REGS] = { 0 }, real[REGS] = { 0 }, now = 0, ends[4] = { 0 };
    for (int round = 0; round < 4; round++) {
        int half = 0; /* what started last, while another may still start with it */
        for (int i = 0; i < n; i++) {
            const op_t *o = &ops[i];
            int inputs = 0;
            for (int r = 0; r < REGS; r++) if (o->in[r / 64] >> r % 64 & 1) { /* an address is needed a cycle sooner; what a multiply-add adds to, three later, and so is a float in lanes by another of those */
                const int t = ready[r] + (r < 16 && ready[r] && o->address >> r & 1) - ((o->sum && o->out[r / 64] >> r % 64 & 1) || (o->real && real[r]) ? 3 : 0);
                if (t > inputs) inputs = t;
            }
            int at = inputs > now ? inputs : now;
            if (half && o->pairs && o->pairs == EASY && inputs <= now - 1) { at = now - 1; half = 0; } /* together with the one before */
            else { now = at + o->issue; half = o->pairs; }
            for (int r = 0; r < REGS; r++) if (o->out[r / 64] >> r % 64 & 1) { ready[r] = at + o->late; real[r] = o->real && !o->sum; }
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
    uint32_t l1[128][4], code[256][2], pages[128][2], near_pages[10], last_line, last_page, code_line, *last, dice;
    struct { uint32_t next; int run; } streams[8]; int next_stream; unsigned next_page; uint32_t coming, there; uint64_t coming_at; /* reading ahead: one line at a time */
    uint32_t fill; int filled; uint64_t fetched_at; /* the line that is being written, how much of it, and when the last fetch for one ends */
    uint8_t guess[256]; uint32_t history, jumps[8][2], taken[2]; unsigned next_taken; const block_t *before; int stored; uint32_t wrote; uint64_t ps, last_ps;
    uint32_t misses, wrong, calls, spun; /* since the last picture: the second-level cache's misses, wrongly guessed branches, system calls, instructions of waiting */
} core_t;
static core_t *cores[THREADS];
static uint32_t screen_at, screen_end;

/* The second level goes by the address in the memory chips, and the system puts a program's pages there in no order. So the three
 * bits of the set that are above a page (64 lines) are mixed: some sets get more than their share, as on a real one. */
static uint32_t set_of(uint32_t line)
{
    const uint32_t page = line >> 6;
    return (line & 63) | ((page * 2654435761u) >> 29) << 6;
}
/* Which line makes room for a new one is left to chance, on both levels: loops a bit larger than a cache still find some of their data there. */
static uint32_t dice(core_t *c) { uint32_t v = c->dice ? c->dice : 2463534242u; v ^= v << 13; v ^= v >> 17; v ^= v << 5; return c->dice = v; }
static int in_level2(core_t *c, uint32_t line)
{
    _Atomic uint32_t *s = level2[set_of(line)];
    for (int i = 0; i < 8; i++) if (atomic_load_explicit(&s[i], memory_order_relaxed) == line) return 1;
    atomic_store_explicit(&s[dice(c) >> 7 & 7], line, memory_order_relaxed);
    return 0;
}
static void far(core_t *c) { c->misses++; if (places_on) add_to(c->before, FAR, 1); }
/* the program goes on to another line: was the last one written whole? */
static uint32_t line_done(core_t *c)
{
    const int whole = c->filled >= 64;
    c->fill = 0;
    if (!whole) far(c);
    const uint64_t wait = c->fetched_at > c->ps ? c->fetched_at - c->ps : 0;
    c->fetched_at = c->ps + wait + (whole ? STORE_LINE : STORE_FETCH);
    return (uint32_t)wait;
}
static uint32_t read_cost(core_t *c, uint32_t line)
{
    int k = 0, near;
    while (k < 8 && c->streams[k].next != line) k++;
    if (k == 8) { k = c->next_stream++ & 7; c->streams[k].run = 0; }
    c->streams[k].next = line + 1;
    const int run = c->streams[k].run++;
    near = in_level2(c, line);
    if (near) { if (places_on) add_to(c->before, NEAR, 1); return run ? L2_AHEAD : L2_HIT; }
    far(c);
    if (c->coming && c->ps > c->coming_at + MEMORY) { c->there = c->coming; c->coming = 0; }
    const uint32_t cost = c->there == line ? MEMORY_THERE : c->coming == line ? MEMORY_AHEAD : MEMORY;
    if (run + 1 >= AHEAD_AFTER) { c->coming = line + 1; c->coming_at = c->ps + cost; }
    else if (cost == MEMORY) c->coming = 0; /* what was on its way gives up its place */
    return cost;
}
static uint32_t data_cost(core_t *c, uint32_t at, int bytes, int store)
{
    const uint32_t line = (at >> 6) + 1, page = (at >> 12) + 1;
    uint32_t cost = 0;
    if (at >= screen_at && at < screen_end) return (uint32_t)bytes * (store ? SCREEN_WRITE_BYTE : SCREEN_READ_BYTE);
    if (store && c->fill) { if (line == c->fill) c->filled += bytes; else cost = line_done(c); }
    if (line == c->last_line) {
        if (!store || !(*c->last & FROM_MEMORY)) return cost;
        *c->last = line;
        return cost + WRITE_BACK;
    }
    c->last_line = line;
    uint32_t tlb = 0;
    if (page != c->last_page) {
        uint32_t *t = c->pages[page % 128];
        c->last_page = page;
        int k = 0;
        while (k < 10 && c->near_pages[k] != page) k++;
        if (k == 10) {
            c->near_pages[c->next_page++ % 10u] = page;
            if (t[0] != page) { if (t[1] != page) tlb = TLB_MISS; t[1] = t[0]; t[0] = page; }
        }
    }
    uint32_t *s = c->l1[(line & 63) | (set_of(line) & 64)];
    for (int i = 0; i < 4; i++) if ((s[i] & ~FROM_MEMORY) == line) {
        c->last = &s[i];
        if (!(s[i] & FROM_MEMORY) || !store) return cost + tlb;
        s[i] = line;
        return cost + tlb + WRITE_BACK;
    }
    s = c->last = &s[dice(c) >> 9 & 3];
    *s = line;
    const int again = c->stored; /* no reading since the line before */
    c->stored = store;
    if (!store) {
        const uint32_t v = read_cost(c, line);
        if (v >= MEMORY_THERE) *s |= FROM_MEMORY;
        return cost + v + (v == MEMORY || v == L2_HIT ? tlb : 0); /* the next page of a long read was looked up in time */
    }
    if (in_level2(c, line)) { if (places_on) add_to(c->before, NEAR, 1); return cost + tlb + STORE_L2; }
    const int next = line == c->wrote + 1;
    c->wrote = c->fill = line; c->filled = bytes;
    return cost + (next ? 0 : tlb) + (again ? 0 : next ? STORE_MIXED : STORE_APART);
}
static uint32_t code_cost(core_t *c, uint32_t at, uint32_t end)
{
    uint32_t cost = 0;
    for (uint32_t l = at >> 5; l <= (end - 1) >> 5; l++) { /* lines of 32 bytes here */
        uint32_t *s = c->code[l & 255];
        const uint32_t line = l + 1;
        if (line == c->code_line || s[0] == line) continue;
        if (s[1] != line) { const int near = in_level2(c, (l >> 1) + 1); cost += near ? L2_HIT : MEMORY; c->misses += !near; }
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
    if (places_on) { add_to(b, TIMES, 1); add_to(b, ITSELF, cost); }
    const uint64_t before = cost;
    const uint32_t wrong = c->wrong;
    if (was && was->conditional) {
        const int went = b->at != was->next;
        uint8_t *g = &c->guess[(was->next >> 1 ^ c->history) & 255];
        if ((*g >= 2) != went) { cost += WRONG_GUESS * CYCLE; c->wrong++; }
        *g = (uint8_t)(went ? *g + (*g < 3) : *g - (*g > 0));
        c->history = (c->history << 1 | (uint32_t)went) & 255;
    } else if (was && was->table) { cost += WRONG_GUESS * CYCLE; c->wrong++; /* always */
    } else if (was && was->indirect) { /* the processor's own count of wrong guesses leaves these out, so wrong does too */
        uint32_t *j = c->jumps[was->next >> 2 & 7];
        if (j[0] != was->next || j[1] != b->at) cost += (was->indirect == 2 ? WRONG_GUESS : WRONG_TARGET) * CYCLE;
        j[0] = was->next; j[1] = b->at;
    }
    if (was && was->direct && b->at != was->next) {
        int k = 0;
        while (k < 2 && c->taken[k] != was->next) k++;
        if (k == 2) { cost += JUMP; c->taken[c->next_taken++ & 1] = was->next; }
    }
    if (places_on) { add_to(was, GUESS, cost - before); add_to(was, WRONG, c->wrong - wrong); }
    if (b->next > b->at) { const uint32_t v = code_cost(c, b->at, b->next); cost += v; if (places_on) add_to(b, CODE, v); }
    c->before = b;
    c->ps += cost;
    atomic_store_explicit(&th[cpu].n, atomic_load_explicit(&th[cpu].n, memory_order_relaxed) + (unsigned)b->n, memory_order_relaxed);
}
static void speed_data(unsigned int cpu, qemu_plugin_meminfo_t info, uint64_t at, void *unused)
{
    if (cpu >= THREADS || !cores[cpu] || atomic_load_explicit(&th[cpu].off, memory_order_relaxed)) return;
    const uint32_t v = data_cost(cores[cpu], (uint32_t)at, 1 << qemu_plugin_mem_size_shift(info), qemu_plugin_mem_is_store(info));
    cores[cpu]->ps += v;
    if (places_on && v) add_to(cores[cpu]->before, DATA, v);
}
static void yielded(unsigned cpu);
static void relaxed(unsigned int cpu, void *unused) { if (cpu < THREADS) yielded(cpu); } /* the processor's own yield: a loop that waits for another thread */
static void speed_translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb)
{
    const int n = (int)qemu_plugin_tb_n_insns(tb);
    op_t *ops = calloc((size_t)n, sizeof *ops);
    block_t *b = calloc(1, sizeof *b); /* kept: the code may run for as long as the program */
    if (!ops || !b) exit(9);
    b->at = (uint32_t)qemu_plugin_tb_vaddr(tb); b->n = n;
    if (places_on && (b->sum = calloc(SUMS, sizeof *b->sum))) { b->older = atomic_load(&newest); while (!atomic_compare_exchange_weak(&newest, &b->older, b)) { } }
    for (int i = 0; i < n; i++) {
        struct qemu_plugin_insn *in = qemu_plugin_tb_get_insn(tb, (size_t)i);
        char *text = qemu_plugin_insn_disas(in);
        ops[i] = decode(text);
        { const char *t = text; while (*t == ' ') t++; if (starts(t, "yield")) qemu_plugin_register_vcpu_insn_exec_cb(in, relaxed, QEMU_PLUGIN_CB_NO_REGS, NULL); }
        if (getenv("LAB_SPEED_TEXT")) fprintf(stderr, "[%x] %-40s kind %d issue %d late %d\n", (unsigned)qemu_plugin_insn_vaddr(in), text, ops[i].kind, ops[i].issue, ops[i].late);
        if (i == n - 1) {
            b->next = (uint32_t)(qemu_plugin_insn_vaddr(in) + qemu_plugin_insn_size(in));
            const char *t = text; while (*t == ' ') t++;
            const int back = starts(t, "bx lr") || starts(t, "bx\tlr") || starts(t, "pop"); /* a return: the processor keeps a list of those */
            if (ops[i].kind == BRANCH && !back) {
                const int direct = (*t == 'b' || *t == 'c') && strchr(t, '#'); /* not a table's add pc, pc, r2, lsl #2 */
                b->direct = (uint8_t)direct;
                b->table = !direct && (starts(t, "addls") || starts(t, "ldrls"));
                b->indirect = direct || b->table ? 0 : starts(t, "tb") ? 2 : 1;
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
