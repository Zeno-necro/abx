// The dirty-page tracker's generation summaries (nvn_dirty.c range_t, DM_DIRTY_SUMMARY): a check that skips 64-page chunks (and whole ranges) by their summaries must give
// exactly the page loop's answers. Random protections (some failing, leaving GEN_UNPROT pages), game writes that fault, host pre-writes, stamps old and new, spans with
// partial head and tail chunks, two pools sharing a page: nvn_dirty_since_span and nvn_dirty_bounds_since are asked with the summaries off and on and must agree bit for bit.
// Then a second thread protects and writes while the main thread checks in DM_DIRTY_SUMMARY=2's order (pages first, then summaries): never "pages written, summaries clean".
#include <stdatomic.h>
#define mprotect t_mprotect
#include "../nvn/nvn_dirty.c"
#undef mprotect
int mprotect(void *, size_t, int);
#include <stdio.h>

module_t *g_mod;
int g_nmod;
module_t *module_of(const void *p) { (void)p; return NULL; }
void crash_install(void);

static int g_fail;
#define EXPECT(name, want, got) do { \
    long long want_ = (long long)(want), got_ = (long long)(got); \
    printf("%-64s expected %-6lld -> got %-6lld %s\n", name, want_, got_, want_ == got_ ? "ok" : "FAIL"); \
    if (want_ != got_) g_fail++; \
} while (0)

static _Atomic int g_failprot;   // 1: a call asking for read-only fails with no effect (vm.max_map_count reached on the phone)
int t_mprotect(void *a, size_t n, int prot) {
    if (atomic_load(&g_failprot) && prot == PROT_READ) { errno = ENOMEM; return -1; }
    return mprotect(a, n, prot);
}
static uint64_t g_rng = 88172645463325252ull;
static uint64_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }

static uint8_t *g_pool; static size_t g_plen;
static void pick(size_t *off, size_t *len) {   // a random span of the pool, from one byte to all of it
    size_t o = (size_t)(rnd() % g_plen), maxl = g_plen - o, l = rnd() & 1 ? 1 + (size_t)(rnd() % (maxl < 0x40000 ? maxl : 0x40000)) : 1 + (size_t)(rnd() % maxl);
    *off = o; *len = l;
}
static int g_dirty_seen, g_clean_seen;
// One question both ways: 1 = the same answers
static int same(const void *span, const uint8_t *a, size_t len, uint64_t stamp) {
    int sv = g_sum; size_t lo0, hi0, lo1, hi1;
    g_sum = 0; int d0 = nvn_dirty_since_span(span, a, len, stamp), b0 = nvn_dirty_bounds_since(span, a, len, stamp, &lo0, &hi0);
    g_sum = 1; int d1 = nvn_dirty_since_span(span, a, len, stamp), b1 = nvn_dirty_bounds_since(span, a, len, stamp, &lo1, &hi1);
    g_sum = sv;
    if (d0) g_dirty_seen++; else g_clean_seen++;
    int ok = d0 == d1 && b0 == b1 && lo0 == lo1 && hi0 == hi1 && d0 == b0;
    if (!ok) printf("  mismatch at +%#zx len %#zx stamp %llu: page loop %d [%#zx, %#zx), summaries %d [%#zx, %#zx)\n", (size_t)(a - g_pool), len, (unsigned long long)stamp, b0, lo0, hi0, b1, lo1, hi1);
    return ok;
}

static _Atomic int g_stop;
static void *writer(void *arg) {   // protects and writes random spans of the pool until told to stop
    (void)arg; uint64_t s = 0x9e3779b97f4a7c15ull;
    while (!atomic_load(&g_stop)) {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        size_t o = (size_t)(s % g_plen), l = 1 + (size_t)((s >> 20) % (g_plen - o));
        nvn_dirty_protect(g_pool + o, l);
        ((volatile uint8_t *)g_pool)[(s >> 7) % g_plen] = (uint8_t)s;
    }
    return NULL;
}

int main(void) {
    crash_install();
    size_t pg = (size_t)getpagesize(), np = 300;   // 300 pages: four whole 64-page chunks and a partial one
    uint8_t *mem = mmap(NULL, np * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap"); return 2; }
    // Two pools sharing the first page (pools are 4 KiB aligned, host pages may be 16 KiB); the second, the one under test, starts and ends inside a page
    nvn_dirty_add_range(mem, 0x1000);
    g_pool = mem + 0x1000; g_plen = np * pg - 0x3000;
    nvn_dirty_add_range(g_pool, g_plen);
    const void *span = nvn_dirty_span(g_pool, g_plen);
    EXPECT("the pool is tracked", 1, span != NULL);
    nvn_dirty_protect(g_pool, g_plen);
    uint64_t s0 = nvn_dirty_now();
    EXPECT("whole pool, nothing written since: clean with the summaries", 0, nvn_dirty_since_span(span, g_pool, g_plen, s0));

    uint64_t stamps[64] = {0}; int ns = 0, bad = 0, checks = 0, failed_protects = 0;
    stamps[ns++] = s0;
    for (int it = 0; it < 20000; it++) {
        size_t o, l; int op = (int)(rnd() % 8);
        switch (op) {
        case 0: case 1:   // an upload protecting a texture's span; one in eight of them fails
            pick(&o, &l);
            if (rnd() % 8 == 0) { atomic_store(&g_failprot, 1); failed_protects++; }
            nvn_dirty_protect(g_pool + o, l);
            atomic_store(&g_failprot, 0);
            break;
        case 2:   // the game writes a byte (faults when its page is protected)
            ((volatile uint8_t *)g_pool)[rnd() % g_plen] = (uint8_t)it;
            break;
        case 3:   // the host writes a span on the game's behalf
            pick(&o, &l); prep_write(g_pool + o, l);
            break;
        case 4:   // the game writes into the pool before it (the shared page)
            ((volatile uint8_t *)mem)[rnd() % 0x1000] = (uint8_t)it;
            break;
        case 5:
            stamps[ns++ % 64] = nvn_dirty_now();
            break;
        default: {   // checks: an old stamp, a fresh one, or any value up to the clock
            uint64_t now = nvn_dirty_now(), st = rnd() % 3 == 0 ? rnd() % (now + 2) : stamps[rnd() % (ns < 64 ? ns : 64)];
            for (int c = 0; c < 4; c++) { pick(&o, &l); checks++; bad += !same(rnd() & 1 ? span : NULL, g_pool + o, l, st); }
            checks++; bad += !same(span, g_pool, g_plen, st);
            checks++; bad += !same(span, mem, pg, st);   // the shared page through the pool before it
        } }
    }
    printf("%d checks (%d written, %d clean), %d failed protections\n", checks, g_dirty_seen, g_clean_seen, failed_protects);
    EXPECT("summaries off and on give the same answers", 0, bad);
    EXPECT("some checks found writes", 1, g_dirty_seen > 0);
    EXPECT("some checks found none", 1, g_clean_seen > 0);
    EXPECT("some protections failed (GEN_UNPROT pages)", 1, failed_protects > 0);

    // Concurrent: a page loop's "written" must be seen by the summaries read after it (they are raised before the page generation)
    pthread_t t; atomic_store(&g_stop, 0); pthread_create(&t, NULL, writer, NULL);
    range_t *r = find_span((uintptr_t)g_pool, g_plen); int missed = 0; long racing = 0;
    for (int it = 0; it < 200000 && r; it++) {
        size_t o, l; pick(&o, &l);
        uintptr_t a = (uintptr_t)(g_pool + o), p = (a - r->base) >> g_shift, q = (a + l - 1 - r->base) >> g_shift, f0, l0, f1, l1;
        uint64_t st = nvn_dirty_now() - (rnd() % 64);
        pages_since(r, p, q, st, 0, 1, &f0, &l0);
        pages_since(r, p, q, st, 1, 1, &f1, &l1);
        racing++; missed += f0 != UINTPTR_MAX && f1 == UINTPTR_MAX;
    }
    atomic_store(&g_stop, 1); pthread_join(t, NULL);
    printf("%ld concurrent checks\n", racing);
    EXPECT("concurrent: pages written but summaries clean", 0, missed);

    nvn_dirty_remove_range(g_pool); nvn_dirty_remove_range(mem);
    munmap(mem, np * pg);
    printf("t_dirty_summary: %s\n", g_fail ? "FAILED" : "all passed");
    return g_fail != 0;
}
