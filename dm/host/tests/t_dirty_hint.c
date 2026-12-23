// The dirty-page tracker's kept range for a series of page runs (dm/gfx/nvn/nvn_dirty.c nvn_dirty_since_hint; hle_nvn.c run_written): asked about runs in pools that share end
// pages, with pools retired and registered again, writes and protections in between, it must answer exactly what nvn_dirty_since answers, with fewer searches through the
// slots. Then a pool registered inside another one: every run is searched for from there on. The Makefile gives nvn_dirty.c here without host/dm.h (which only builds for Apple
// and Android), and this file stands in for the few things it takes from it, so the test runs on Linux too
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define LOG(...) do { fprintf(stderr, "[dm] " __VA_ARGS__); fputc('\n', stderr); } while (0)
#define die(...) do { LOG("FATAL " __VA_ARGS__); abort(); } while (0)
typedef struct { uint32_t numer, denom; } plat_timebase_t;
static uint64_t plat_abs_time(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static void plat_timebase(plat_timebase_t *tb) { tb->numer = tb->denom = 1; }
static int (*g_hook)(void *, int, void *); static void (*g_prep)(void *, size_t);
static void dm_fault_hook_register(int (*fn)(void *addr, int is_write, void *uc)) { g_hook = fn; }
static void dm_fault_explain_register(void (*fn)(void *addr)) { (void)fn; }
static void dm_guest_write_prep_register(void (*fn)(void *addr, size_t len)) { g_prep = fn; }
#include "nvn_dirty_nodm.c"

const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "detect_leaks=0:allow_user_segv_handler=1"; }   // (the tracker keeps a retired range's old tables on purpose: a signal handler may read them)
static void on_segv(int sig, siginfo_t *si, void *uc) {
    if (g_hook && g_hook(si->si_addr, 1, uc)) return;
    signal(sig, SIG_DFL);   // not the tracker's: the write faults again and ends the test
}
static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

// Pools laid end to end over one mapping, each starting half a page in, where the one before ends, so neighbours share a page whatever the host's page size
enum { NP = 12, PAGES = 24 };
static uint8_t *g_mem; static size_t g_page, g_total; static int g_on[NP];
static uint8_t *pool_at(int i) { return g_mem + (size_t)i * (PAGES - 1) * g_page + (i ? g_page / 2 : 0); }
static size_t pool_len(int i) { return (size_t)(g_mem + (size_t)(i + 1) * (PAGES - 1) * g_page + g_page / 2 - pool_at(i)); }
static int g_yes, g_no;
static void same(const void **span, const uint8_t *p, size_t n, uint64_t stamp, const char *what) {
    int want = nvn_dirty_since(p, n, stamp), got = nvn_dirty_since_hint(span, p, n, stamp);
    if (want) g_yes++; else g_no++;
    CHECK(want == got, "%s: run +%#zx len %#zx: the search says %d, the kept range %d", what, (size_t)(p - g_mem), n, want, got);
}

int main(void) {
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = on_segv; sa.sa_flags = SA_SIGINFO; sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    g_page = (size_t)getpagesize(); g_total = (NP * (PAGES - 1) + 2) * g_page;
    g_mem = mmap(NULL, g_total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (g_mem == MAP_FAILED) { perror("mmap"); return 2; }
    for (int i = 0; i < NP; i++) { int k = (i * 5) % NP; nvn_dirty_add_range(pool_at(k), pool_len(k)); g_on[k] = 1; }   // (not in address order: the lower slot is sometimes the pool after)
    CHECK(!atomic_load(&g_nested), "pools that share only end pages count as nested");

    const void *span = NULL; uint64_t stamp[4] = {0}; int asked = 0; uint64_t finds = 0;
    for (int it = 0; it < 60000; it++) {
        int op = (int)(rnd() % 100), i = (int)(rnd() % NP);
        size_t off = (size_t)(rnd() % (NP * (PAGES - 1) * g_page)), len = 1 + (size_t)(rnd() % (3 * g_page));
        if (op < 2) { if (g_on[i]) { nvn_dirty_remove_range(pool_at(i)); g_on[i] = 0; } }
        else if (op < 8) { if (!g_on[i]) { nvn_dirty_add_range(pool_at(i), pool_len(i)); g_on[i] = 1; } }   // (its slot was maybe another pool's)
        else if (op < 20) { stamp[rnd() % 4] = nvn_dirty_now(); nvn_dirty_protect(g_mem + off, len); }
        else if (op < 40) ((volatile uint8_t *)g_mem)[off] = (uint8_t)it;   // faults when protected
        else if (op < 45) g_prep(g_mem + off, len);   // a host write on the GPU's behalf
        // a texture's walk: a few runs near one another, one of them at a pool's end
        size_t at = (size_t)(rnd() % (NP * (PAGES - 1))) * g_page; uint64_t st = stamp[rnd() % 4], f0 = nvn_dirty_hint_finds();
        for (int k = 0; k < 6; k++) { size_t o = at + (size_t)(rnd() % 8) * g_page, n = (1 + (size_t)(rnd() % 3)) * g_page; if (o + n > g_total) continue; same(&span, g_mem + o, n, st, "random"); asked++; }
        finds += nvn_dirty_hint_finds() - f0;
        if (it % 64 == 0) { int e = (int)(rnd() % NP); same(&span, pool_at(e), g_page / 4, st, "first page"); same(&span, pool_at(e) + pool_len(e) - 16, 16, st, "last page"); }
    }
    CHECK(g_yes > 1000 && g_no > 1000, "answers: %d written, %d clean", g_yes, g_no);
    CHECK(finds < (uint64_t)asked * 3 / 4, "%llu searches for %d runs", (unsigned long long)finds, asked);
    printf("%d runs asked, %llu searches; %d written, %d clean\n", asked, (unsigned long long)finds, g_yes, g_no);

    // One pool, runs inside it: one search for all of them; at its first and last page a search each
    for (int i = 0; i < NP; i++) if (g_on[i]) { nvn_dirty_remove_range(pool_at(i)); g_on[i] = 0; }
    uint8_t *p = g_mem; size_t n = 20 * g_page; nvn_dirty_add_range(p, n); nvn_dirty_protect(p, n); uint64_t st = nvn_dirty_now(), f0 = nvn_dirty_hint_finds(); span = NULL;
    for (int k = 1; k < 18; k++) same(&span, p + (size_t)k * g_page, g_page, st, "inside");
    CHECK(nvn_dirty_hint_finds() - f0 == 1, "17 runs inside one pool: %llu searches", (unsigned long long)(nvn_dirty_hint_finds() - f0));
    same(&span, p, g_page, st, "the first page"); same(&span, p + 19 * g_page, g_page, st, "the last page");
    CHECK(nvn_dirty_hint_finds() - f0 == 3, "the end pages are searched for: %llu", (unsigned long long)(nvn_dirty_hint_finds() - f0));
    CHECK(nvn_dirty_span_holds(span, p, n) && !nvn_dirty_span_holds(span, p, n + 1) && !nvn_dirty_span_holds(NULL, p, 1), "whether a handle holds a span");
    nvn_dirty_remove_range(p); CHECK(!nvn_dirty_span_holds(span, p, n), "a retired range holds nothing");
    CHECK(nvn_dirty_since_hint(&span, p + g_page, g_page, st) == 1, "no range at all: written");

    // A pool inside another, in the lower slot: a kept outer range would miss a write to a page only the inner one protected, so the runs are searched for
    uint8_t *in = p + 8 * g_page; size_t inl = 4 * g_page;
    nvn_dirty_add_range(in, inl); CHECK(!atomic_load(&g_nested), "alone it is not nested"); nvn_dirty_add_range(p, n); CHECK(atomic_load(&g_nested), "a pool inside another is noticed");
    span = NULL; same(&span, p + 2 * g_page, g_page, 0, "the outer pool");   // (the outer range is kept)
    uint64_t s1 = nvn_dirty_now(); nvn_dirty_protect(in + g_page, g_page); same(&span, in + g_page, g_page, s1, "inner page, clean");
    ((volatile uint8_t *)in)[g_page] = 1; same(&span, p + 2 * g_page, g_page, s1, "the outer pool again"); same(&span, in + g_page, g_page, s1, "inner page, written");
    CHECK(nvn_dirty_since_hint(&span, in + g_page, g_page, s1) == 1, "the write into the inner pool is seen");
    if (fails) printf("%d failures\n", fails); else puts("dirty hint: ok");
    return fails != 0;
}
