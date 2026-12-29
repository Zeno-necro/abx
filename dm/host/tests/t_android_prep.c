// The boot hold's rules (dm/gfx/vk_android/vka_prep.h; vka_pso.c "The boot hold"): the compiles at once by memory, memory maps and cores, which compile may start, when the hold
// gives up, the time left and the launcher's text; and holds of an AYN Thor's list and of lists of long compiles played through them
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

static void shares(void) {
    CHECK(vkprep_share(0, 0, 0) == VKPREP_MAPS_PER && vkprep_share(0, 8 << 10, 0) == VKPREP_MAPS_PER && vkprep_share(0, 70 << 10, 999999999ull) == VKPREP_MAPS_PER, "a short one");
    CHECK(vkprep_share(0, 88 << 10, 0) == VKPREP_LONG_MAPS && vkprep_share(0, 130 << 10, 0) == VKPREP_LONG_MAPS, "a long one by its size (Ocarina of Time's market)");
    CHECK(vkprep_share(1, 8 << 10, 0) == VKPREP_LONG_MAPS && vkprep_share(0, 8 << 10, S) == VKPREP_LONG_MAPS, "a long one by the list, or by its age");
    CHECK(vkprep_share(0, 220 << 10, 0) == VKPREP_HUGE_MAPS && vkprep_share(1, 0, 6 * S) == VKPREP_HUGE_MAPS, "one of the longest, by its size or its age");
    // the Thor at the start of the game, 9,318 maps: beside running ones there is room for ...
    CHECK(vkprep_fits(9318, 65530, 4, 4l * VKPREP_MAPS_PER, VKPREP_MAPS_PER), "a fifth short one");
    CHECK(vkprep_fits(9318, 65530, 2, 2l * VKPREP_LONG_MAPS, VKPREP_LONG_MAPS) && !vkprep_fits(9318, 65530, 3, 3l * VKPREP_LONG_MAPS, VKPREP_LONG_MAPS), "a third long one, not a fourth");
    CHECK(vkprep_fits(9318, 65530, 3, 3l * VKPREP_MAPS_PER, VKPREP_HUGE_MAPS) && !vkprep_fits(9318, 65530, 1, VKPREP_HUGE_MAPS, VKPREP_HUGE_MAPS), "one of the longest beside short ones, not beside another");
    CHECK(vkprep_fits(60000, 65530, 0, 0, VKPREP_HUGE_MAPS) && vkprep_fits(-1, 65530, 3, 90000, 15000) && vkprep_fits(9318, 0, 3, 90000, 15000), "alone always, and with no count known");
    CHECK(vkprep_go(1, 1, 0, 1, 180) && !vkprep_go(2, 1, 179 * S, 1, 180) && vkprep_go(2, 1, 180 * S, 1, 180) && !vkprep_go(2, 1, 9999 * S, 1, 0), "Turnip: no submission beside two compiles");
    CHECK(!vkprep_go(6, 4, 19 * S, 0, 180) && vkprep_go(6, 4, 20 * S, 0, 180) && vkprep_go(4, 4, 0, 0, 180), "another driver: 20 s at most");
    CHECK(!vkprep_full_again(5 * S, 5 * S) && !vkprep_full_again(5 * S, 4 * S) && !vkprep_full_again(5 * S, 6 * S) && vkprep_full_again(5 * S, 7 * S), "over the maps' share at a later count, not at the same or an older one");
}

// A hold played through the gate as vka_pso.c gate_enter keeps it: threads that each take the next compile of the list, whose maps grow over the first half of its time and are given back at
// its end; the count of the maps is up to a second old. Returns the most maps held at once, *took: the time in ms
typedef struct { int maps, ms, heavy; uint32_t spv; } job;
static long play(const job *list, int n, int threads, long base, long max, uint64_t avail, int *took) {
    struct { const job *j; int run, t0; } th[VKPREP_CAP_MAX]; memset(th, 0, sizeof th);
    long most = base, count = base; int next = 0, ms = 0, slots = 1, lslots = 1, left = n;
    for (; left; ms += 10) {
        long now = base;
        for (int i = 0; i < threads; i++) if (th[i].run) {
            int age = ms - th[i].t0;
            if (age >= th[i].j->ms) { th[i].run = 0; th[i].j = NULL; left--; continue; }
            now += age * 2 >= th[i].j->ms ? th[i].j->maps : (long)((double)th[i].j->maps * age * 2 / th[i].j->ms);
        }
        if (now > most) most = now;
        if (ms % 1000 == 0) { count = now; slots = vkprep_slots(avail, count, max, threads); lslots = vkprep_long_slots(avail, count, max); }
        for (int i = 0; i < threads; i++) {
            if (!th[i].j && next < n) th[i].j = &list[next++];
            if (!th[i].j || th[i].run) continue;
            vkpg_state s = {0}; long run = 0; int share = vkprep_share(th[i].j->heavy, th[i].j->spv, 0);
            for (int k = 0; k < threads; k++) if (th[k].run) {
                int p = vkprep_share(th[k].j->heavy, th[k].j->spv, (uint64_t)(ms - th[k].t0) * 1000000ull);
                s.busy++; s.heavy_busy += p > VKPREP_MAPS_PER; run += p;
            }
            if (vkpg_spec_ok(count, max, VKPG_SPEC_PCT) && vkprep_may_enter(&s, slots, 0, share > VKPREP_MAPS_PER, lslots) && vkprep_fits(count, max, s.busy, run, share)) { th[i].run = 1; th[i].t0 = ms; }
        }
        if (ms > 36000000) { *took = ms; return -1; }   // (stuck)
    }
    *took = ms;
    return most;
}
static void maps(void) {
    static job l[3429]; int took; long most;
    // Ocarina of Time on a Galaxy S25, whose first run has no list: long shaders one after another, 14,000 maps each, or 28,000 in 18.6 s
    for (int i = 0; i < 40; i++) l[i] = (job){14000, 10000, 0, 100 << 10};
    most = play(l, 40, 6, 9318, 65530, 6000, &took); CHECK(most > 0 && most < 65530, "long ones by their size: %ld maps", most);
    for (int i = 0; i < 20; i++) l[i] = (job){28000, 18600, 0, 230 << 10};
    most = play(l, 20, 6, 9318, 65530, 6000, &took); CHECK(most > 0 && most < 65530, "the longest by their size: %ld maps", most);
    for (int i = 0; i < 600; i++) l[i] = i % 20 == 5 ? (job){28000, 18600, 0, 230 << 10} : i % 7 == 3 ? (job){14000, 3000, 0, 100 << 10} : i % 50 == 9 ? (job){14000, 4000, 0, 40 << 10} : (job){600, 80, 0, 8 << 10};
    most = play(l, 600, 6, 9318, 65530, 6000, &took); CHECK(most > 0 && most < 65530, "short and long ones, some of them small: %ld maps", most);
    for (int i = 0; i < 40; i++) l[i] = (job){14000, 10000, 0, 0};   // what the size is for: with it unknown they all start in the same second (66,160 maps, and the driver's crash)
    most = play(l, 40, 6, 9318, 65530, 6000, &took); CHECK(most > 65530, "the model shows the crash: %ld maps", most);
    // Mario Kart World on an AYN Thor: 3,429 compiles of about 80 ms on five cores, one of 2.3 s among them: nothing is held back
    for (int i = 0; i < 3429; i++) l[i] = (job){800, i == 1000 ? 2300 : 80, 0, 8 << 10};
    most = play(l, 3429, 5, 9318, 65530, 2589, &took); CHECK(most > 0 && took < 57000, "Mario Kart World's list: %d ms, %ld maps", took, most);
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
    slots(); enter(); shares(); maps(); cores(); over(); eta(); text();
    printf("boot hold: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
