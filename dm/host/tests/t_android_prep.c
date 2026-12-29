// The boot hold's rules (dm/gfx/vk_android/vka_prep.h; vka_pso.c "The boot hold"): the compiles at once by memory, memory maps and cores, which compile may start, when the hold
// gives up, the time left and the launcher's text; and a hold of an AYN Thor's list played through them
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_prep.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define S 1000000000ull

static void slots(void) {
    // an 8 GB AYN Thor at the start of Mario Kart World: 2,589 MiB available, 9,318 of 65,530 maps
    CHECK(vkprep_slots(2589, 9318, 65530, 5) == 5, "the Thor's five performance cores: %d", vkprep_slots(2589, 9318, 65530, 5));
    CHECK(vkprep_slots(919, 4621, 65530, 4) == 2, "a Galaxy S10 with 919 MiB: %d", vkprep_slots(919, 4621, 65530, 4));
    CHECK(vkprep_slots(500, 4621, 65530, 4) == 1 && vkprep_slots(799, 4621, 65530, 4) == 1 && vkprep_slots(1, 0, 65530, 4) == 1, "one compile always");
    CHECK(vkprep_slots(2000, 100, 65530, 8) == 5 && vkprep_slots(1999, 100, 65530, 8) == 4, "one more for each 400 MiB");
    CHECK(vkprep_slots(0, -1, 0, 5) == 5, "nothing known: the cap");
    CHECK(vkprep_slots(8000, 100, 65530, 99) == VKPREP_CAP_MAX && vkprep_slots(8000, 100, 65530, 0) == 1, "the cap's own bounds");
    // the maps: at half of the limit, where speculative compiles stop starting (vkpg_spec_ok), those still allowed at once must fit under it
    int n = vkprep_slots(8000, 32765, 65530, 8);
    CHECK(n >= 1 && 32765l + n * (long)VKPREP_MAPS_PER < 65530, "%d compiles from half of the maps", n);
    CHECK(vkprep_slots(8000, 60000, 65530, 8) == 1, "one over the maps' budget");
    CHECK(vkprep_long_slots(2589, 9318, 65530) == 3 && vkprep_long_slots(919, 4621, 65530) == 1, "long ones: %d, %d", vkprep_long_slots(2589, 9318, 65530), vkprep_long_slots(919, 4621, 65530));
    CHECK(vkprep_long_slots(8000, 50000, 65530) == 1 && vkprep_long_slots(0, -1, 0) == VKPREP_CAP_MAX, "long ones by the maps");
    CHECK(9318l + vkprep_long_slots(0, 9318, 65530) * (long)VKPREP_LONG_MAPS < 65530, "the long ones allowed at once fit in the maps");
}

static void enter(void) {
    vkpg_state s = {0};
    CHECK(vkprep_may_enter(&s, 5, 0, 0, 2) && vkprep_may_enter(&s, 5, 0, 1, 2), "an empty gate");
    s.busy = 4; s.heavy_busy = 1;
    CHECK(vkprep_may_enter(&s, 5, 0, 0, 2), "a short one beside a long one (vkpg_may_enter would hold it)");
    CHECK(!vkpg_may_enter(&s, 5, 0, 0), "(in play it is held)");
    CHECK(vkprep_may_enter(&s, 5, 0, 1, 2) && !vkprep_may_enter(&s, 5, 0, 1, 1), "a second long one by its own bound");
    s.busy = 5;
    CHECK(!vkprep_may_enter(&s, 5, 0, 0, 2) && !vkprep_may_enter(&s, 5, 1, 0, 2), "the slots are full");
    s.busy = 1; s.heavy_busy = 0; s.frame_wait = 1;
    CHECK(!vkprep_may_enter(&s, 5, 0, 0, 2) && vkprep_may_enter(&s, 5, 1, 0, 2), "a draw's pipeline first");
    s.busy = 0; s.frame_wait = 0;
    CHECK(vkprep_may_enter(&s, 0, 0, 0, 0), "never fewer than one");
}

static void cores(void) {
    uint64_t m;
    long thor[8] = {2016000, 2016000, 2016000, 2803200, 2803200, 2803200, 2803200, 3187200};
    CHECK(vkprep_cores(thor, 8, &m) == 5 && m == 0xf8, "the Thor: %#llx", (unsigned long long)m);
    long s10[8] = {1785600, 1785600, 1785600, 1785600, 2419200, 2419200, 2419200, 2841600};
    CHECK(vkprep_cores(s10, 8, &m) == 4 && m == 0xf0, "a Snapdragon 855: %#llx", (unsigned long long)m);
    long flat[4] = {2000000, 2000000, 2000000, 2000000};
    CHECK(vkprep_cores(flat, 4, &m) == 4 && m == 0xf, "one cluster");
    long none[8] = {0};
    CHECK(vkprep_cores(none, 8, &m) == 4 && m == 0xff, "no clocks to read: every core, half of them counted");
    CHECK(vkprep_cores(none, 0, &m) == 1 && m == 0, "no core known");
    // beside the game: the replay thread on cpu7 alone, or let onto the middle cluster too while it waited for a core
    CHECK(vkprep_beside(thor, 8, 0x80) == 0x7f && vkprep_beside(thor, 8, 0xf8) == 0x7f, "the Thor's fastest core left to the replay: %#llx", (unsigned long long)vkprep_beside(thor, 8, 0x80));
    CHECK(vkprep_beside(thor, 8, 0xff) == 0xff && vkprep_beside(thor, 8, 0) == 0xff, "no placement: every core");
    CHECK(vkprep_beside(thor, 8, 0x78) == 0xff, "the replay on the middle cluster: every core");
    CHECK(vkprep_beside(flat, 4, 1) == 0xf && vkprep_beside(none, 8, 1) == 0xff, "one cluster, or no clocks: every core");
    long old[8] = {1900800, 1900800, 1900800, 1900800, 2457600, 2457600, 2457600, 2457600};
    CHECK(vkprep_beside(old, 8, 0xf0) == 0x0f, "clusters of 1.9 and 2.46 GHz (a Snapdragon 835): the slower one, as the launcher's own placement: %#llx", (unsigned long long)vkprep_beside(old, 8, 0xf0));
    long two[8] = {1800000, 1800000, 1800000, 1800000, 2800000, 2800000, 2800000, 2800000};
    CHECK(vkprep_beside(two, 8, 0xf0) == 0xff, "only small cores beside the fast ones: every core");
}

static void over(void) {
    CHECK(vkprep_over(10 * S, 600, 5 * S, 180) == VKPREP_GO_ON, "goes on");
    CHECK(vkprep_over(600 * S, 600, 0, 180) == VKPREP_LIMIT && vkprep_over(6000 * S, 0, 0, 0) == VKPREP_GO_ON, "the limit, or none");
    CHECK(vkprep_over(200 * S, 600, 180 * S, 180) == VKPREP_STALL && vkprep_over(200 * S, 600, 180 * S, 0) == VKPREP_GO_ON, "a compile that does not finish");
}

static void eta(void) {
    vkprep_eta e; memset(&e, 0, sizeof e);
    CHECK(vkprep_eta_left(&e, 5 * S, 0, 100) == -1 && vkprep_eta_left(&e, 5 * S, 100, 100) == 0, "no sample; nothing left");
    // the cached records first, 700 a second, then compiles at 60 a second: within the ring's length the estimate is the compiles'
    uint32_t done = 0, total = 3429; uint64_t t = 100 * S; int left = -1;
    for (int i = 0; i < 2; i++, t += S) { vkprep_eta_add(&e, t, done); done += 700; }
    CHECK(vkprep_eta_left(&e, t, done, total) == -1, "under 3 s: not known");
    for (int i = 0; i < 14; i++, t += S) { vkprep_eta_add(&e, t, done); done += 60; left = vkprep_eta_left(&e, t + S, done, total); }
    int want = (int)((total - done) / 60);
    CHECK(left >= want - 2 && left <= want + 2, "%d s left, %d expected", left, want);
    vkprep_eta b = e; vkprep_eta_away(&b, 500 * S);
    CHECK(vkprep_eta_left(&b, t + 500 * S, done, total) == vkprep_eta_left(&e, t, done, total), "the time away does not count");
    memset(&e, 0, sizeof e); vkprep_eta_add(&e, S, 5);
    CHECK(vkprep_eta_left(&e, 20 * S, 5, 100) == -1, "none done in the window");
    CHECK(vkprep_eta_left(&e, 100 * S, 6, 1000000) == 3600, "at most an hour");
    vkprep_eta_add(&e, S + S / 2, 9);
    CHECK(e.n == 1, "samples closer than a second are left out");
}

static void text(void) {
    char b[64];
    vkprep_status(b, sizeof b, 999000000ull, 1000, 5, 100, 7); CHECK(!b[0], "nothing under a second: %s", b);
    vkprep_status(b, sizeof b, S, 1000, 812, 3429, -1); CHECK(!strcmp(b, "812 3429 -1"), "%s", b);
    vkprep_status(b, sizeof b, S, 1000, 4000, 3429, 0); CHECK(!strcmp(b, "3429 3429 0"), "never past the total: %s", b);
    vkprep_status(b, sizeof b, S, 0, 1, 0, 0); CHECK(!b[0], "no list");
    vkprep_status(b, 4, S, 0, 812, 3429, 9); CHECK(!strcmp(b, "812"), "a short buffer: %s", b);
}

int main(void) {
    slots(); enter(); cores(); over(); eta(); text();
    printf("boot hold: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
