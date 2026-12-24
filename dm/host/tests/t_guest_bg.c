// The game's background threads (dm/host/guest_bg.h; DM_GUEST_BG): which threads are picked, and the check that takes the move back and compares
#include <stdio.h>
#include "../guest_bg.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Windows of 50 frames until a check ends: the waits a window with the threads moved and with them back (us), 100 ms of work. Returns the result, the windows in *n
static uint32_t g_mf = 50;   // frames of a window with the threads moved
static int until_check(gbg_state *s, uint64_t moved_wait, uint64_t back_wait, int *n) {
    for (int i = 1; i < 1000; i++) {
        int m = s->moved, r = gbg_step(s, m ? 4 : 0, 100000, m ? moved_wait : back_wait, m ? g_mf : 50, 2000000);
        if (r) { *n = i; return r; }
    }
    *n = 0; return GBG_NOTHING;
}

int main(void) {
    // The pick: a loader below the main thread (44) that nothing waits for
    CHECK(gbg_pick(50, 44, 0, 0, 50, 100, 0), "a loader");
    CHECK(!gbg_pick(44, 44, 0, 0, 50, 100, 0), "the main thread's own priority");
    CHECK(!gbg_pick(20, 44, 0, 0, 50, 100, 0), "above it (sound)");
    CHECK(!gbg_pick(50, 44, 1, 0, 50, 100, 0), "the main thread waited for it once");
    CHECK(!gbg_pick(50, 44, 0, 7, 50, 100, 0), "the workers wait for it every seventh frame");
    CHECK(gbg_pick(50, 44, 0, 6, 50, 100, 0), "it gives the workers something now and then");
    CHECK(!gbg_pick(50, 44, 0, 0, 50, 9, 0), "idle");
    CHECK(!gbg_pick(50, 44, 0, 0, 50, 100, GBG_UNDO_MAX), "needed three times");
    CHECK(gbg_on_frame(7, 50) && !gbg_on_frame(6, 50) && !gbg_on_frame(0, 0), "a thread of the frame");
    // It helps: the checks get rarer, the move stays
    gbg_state s; gbg_init(&s); int n;
    int r = until_check(&s, 5000, 10000, &n);
    CHECK(r == GBG_HELPED && n == GBG_LEN + 1 + GBG_OFF && s.moved && !s.dead && s.len == 2 * GBG_LEN, "helped: %d after %d windows, next in %d", r, n, s.len);
    CHECK(s.us[1] == 100 && s.us[0] == 200 && s.pm[1] == 47 && s.pm[0] == 90, "the numbers: %u %u us, %d %d", s.us[1], s.us[0], s.pm[1], s.pm[0]);
    for (int i = 0; i < 6; i++) until_check(&s, 5000, 10000, &n);
    CHECK(s.len == GBG_LEN_MAX && !s.dead, "rarer, up to a limit: %d", s.len);
    // One that does not help brings the next check closer; three in a row end it, one that helps between them does not
    r = until_check(&s, 10000, 10000, &n); CHECK(r == GBG_MISSED && s.len == GBG_LEN && s.miss == 1 && !s.dead, "missed: %d", r);
    until_check(&s, 12000, 10000, &n); r = until_check(&s, 5000, 10000, &n); CHECK(r == GBG_HELPED && !s.miss, "helped again");
    for (int i = 0; i < 3; i++) r = until_check(&s, 12000, 10000, &n);
    CHECK(r == GBG_MISSED && s.dead && !s.moved, "off after three"); CHECK(gbg_step(&s, 0, 1, 1, 1, 1) == GBG_NOTHING, "and stays off");
    gbg_break(&s); CHECK(!s.moved, "a break does not bring it back");
    // Nothing waits: says nothing, ends nothing
    gbg_init(&s); for (int i = 0; i < 5; i++) { r = until_check(&s, 500, 100, &n); CHECK(r == GBG_IDLE && !s.dead, "idle: %d", r); }
    // Nothing moved: no check; a break starts the count again
    gbg_init(&s); for (int i = 0; i < 100; i++) CHECK(!gbg_step(&s, 0, 100000, 9000, 50, 2000000) && s.moved, "nothing moved");
    for (int i = 0; i < GBG_LEN - 1; i++) gbg_step(&s, 2, 100000, 5000, 50, 2000000);
    gbg_break(&s); r = until_check(&s, 5000, 10000, &n); CHECK(r == GBG_HELPED && n == GBG_LEN + 1 + GBG_OFF, "after a break: %d windows", n);
    // Fewer waits for a core at a lower frame rate: the frame waits for the moved threads' work instead, so no help; a little lower is chance
    gbg_init(&s); g_mf = 40; r = until_check(&s, 5000, 10000, &n); CHECK(r == GBG_MISSED && s.mfps[1] == 20000 && s.mfps[0] == 25000, "slower: %d, %u %u", r, s.mfps[1], s.mfps[0]);
    r = until_check(&s, 100, 100, &n); CHECK(r == GBG_MISSED, "slower with nothing waiting: %d", r);
    g_mf = 48; r = until_check(&s, 5000, 10000, &n); CHECK(r == GBG_HELPED, "a little slower: %d", r); g_mf = 50;
    printf("t_guest_bg: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
