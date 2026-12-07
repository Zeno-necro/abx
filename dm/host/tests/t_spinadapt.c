// Adaptive spin-poll windows (hle_thread.c dm_spin_wait, DM_SPIN_ADAPT), on one guest thread with the clock driven by the test (as t_pollwait):
// a site whose waits are short handoffs yields after twice its learned p90, a site with long waits keeps DM_SPIN_POLL (2 ms), and a site still learning keeps it too.
// No argument: DM_SPIN_ADAPT=1. --master: only DM_PERF_EXP=1 (the switch defaults to the master toggle). --off: DM_PERF_EXP=1 and DM_SPIN_ADAPT=0: every site polls 2 ms, as before
#include "../dm.h"
#include <assert.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static _Atomic uint64_t spin_clock = 1000000000ull;
static uint64_t test_now_ns(void) { return atomic_load(&spin_clock); }
#define now_ns test_now_ns
#include "../hle_thread.c"
#undef now_ns

// One wait at (gate, site): guest work first (a gap over SPIN_GAP_NS starts a new wait), then a pass every step_us for len_us. → the passes that yielded
static uint64_t spin(uint64_t gate, uint64_t site, uint64_t len_us, uint64_t step_us) {
    thr_t *me = pthread_getspecific(g_keythr); assert(me);
    atomic_fetch_add(&spin_clock, 30000);
    uint64_t y0 = me->nyield;
    for (uint64_t t = 0; t <= len_us; t += step_us) {
        dm_spin_wait(gate, site);
        if (t + step_us <= len_us) atomic_fetch_add(&spin_clock, step_us * 1000);
    }
    return me->nyield - y0;
}
int main(int argc, char **argv) {
    alarm(30);
    int off = argc > 1 && !strcmp(argv[1], "--off"), master = argc > 1 && !strcmp(argv[1], "--master");
    unsetenv("DM_SPIN"); unsetenv("DM_SPIN_POLL"); unsetenv("DM_YIELD_BACKOFF");
    if (off) { setenv("DM_PERF_EXP", "1", 1); setenv("DM_SPIN_ADAPT", "0", 1); }
    else if (master) { setenv("DM_PERF_EXP", "1", 1); unsetenv("DM_SPIN_ADAPT"); }
    else { unsetenv("DM_PERF_EXP"); setenv("DM_SPIN_ADAPT", "1", 1); }
    svc_thread_main_init();
    const uint64_t gate = 0x7100001000ull;

    // A new site polls the full 2 ms: passes at 0..1000 µs never yield
    assert(spin(gate, 0x300, 1000, 10) == 0);
    puts("PASS: a site with no history polls for DM_SPIN_POLL");

    // Short handoffs: 50 µs waits never reach any window
    for (int i = 0; i < 20; i++) assert(spin(gate, 0x100, 50, 10) == 0);
    // then a 1 ms wait there: with the learned window (2 × 50 µs) the passes from 100 µs on yield (91 of 101); without it none does before 2 ms
    uint64_t y = spin(gate, 0x100, 1000, 10);
    if (off) assert(y == 0); else assert(y == 91);
    puts(off ? "PASS: DM_SPIN_ADAPT=0: a short-handoff site still polls 2 ms" : "PASS: a short-handoff site yields after twice its learned p90");

    // Long waits (3 ms): the window stays DM_SPIN_POLL, so a 1 ms wait there never yields, and a 3 ms one yields from 2 ms on only (passes at 2000..3000 µs: 51 of 151).
    // The passes are 20 µs apart, no more than SPIN_GAP_NS: a wider step starts a new wait at every pass (no pass would yield, and each would note a wait of 0)
    for (int i = 0; i < 10; i++) assert(spin(gate, 0x200, 3000, 20) == 51);
    assert(spin(gate, 0x200, 1000, 10) == 0);
    puts("PASS: a long-wait site keeps the 2 ms window");

    // The short site's window is its own: the long site did not change it (the 1 ms wait above raised its p90 to about 0.17 ms, so the window is about 0.34 ms now)
    y = spin(gate, 0x100, 1000, 10);
    if (off) assert(y == 0); else assert(y > 50 && y < 91);
    puts("PASS: sites learn apart");
    return 0;
}
