// Who gets the prime core (dm/gfx/vk_android/vka_prime.h; DM_VK_PRIME_AUTO), on a small model of a phone: each thread has work a frame (ms on a middle core), runs `ratio`
// times faster on the prime core and waits a given part of its time there or on the middle cluster
#include <stdio.h>
#include "../../gfx/vk_android/vka_prime.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { double work[2], frame; double mid_wait, prime_wait; } load;   // ms a frame on a middle core, the frame's length, waiting ms a frame on each cluster
static int tick(vka_prime *p, const load *l) {
    int run[2], wait[2]; double cost = 0;
    for (int i = 0; i < 2; i++) {
        int own = p->owner == i; double r = own ? l->work[i] * 1000 / (p->wide ? (1000 + p->ratio) / 2 : p->ratio) : l->work[i], w = own && !p->wide ? l->prime_wait : l->mid_wait;
        run[i] = (int)(r * 1000 / l->frame); wait[i] = (int)(w * 1000 / l->frame);
        if (i == VKP_MAIN) cost = r + w;
    }
    return vka_prime_step(p, run, wait, (int)(cost * 1000));
}
static int ticks(vka_prime *p, const load *l, int n) { int c = 0; for (int i = 0; i < n; i++) c += tick(p, l); return c; }

int main(void) {
    vka_prime p;
    // An AYN Thor (1.68, 4 middle cores) in a heavy race: the replay has room, the main thread gets the core after the shortest stay and keeps it
    load thor = {{18, 25}, 38, 3, 0.5};
    vka_prime_init(&p, 1680, 4);
    CHECK(!ticks(&p, &thor, VKP_DWELL - 1) && p.owner == VKP_REPLAY, "too early");
    CHECK(tick(&p, &thor) && p.owner == VKP_MAIN, "the main thread's turn");
    CHECK(!ticks(&p, &thor, 1000) && p.owner == VKP_MAIN && !p.bad && !p.off, "and it stays (bad %d, off %d)", p.bad, p.off);
    // A main thread with little to do: the replay's, and back to it when the load changes
    load menu = {{18, 5}, 38, 3, 0.5};
    CHECK(ticks(&p, &menu, 20) == 1 && p.owner == VKP_REPLAY && !p.hold, "a light main thread");
    CHECK(!ticks(&p, &menu, 1000), "and nothing moves");
    // The replay fills the frame: it keeps the core
    load full = {{34, 25}, 38, 3, 0.5};
    vka_prime_init(&p, 1680, 4); CHECK(!ticks(&p, &full, 1000) && p.owner == VKP_REPLAY, "a replay without room");
    // It fills the frame only once it is on the middle cluster (waits there): back at once, and the tries get rarer
    vka_prime_init(&p, 1680, 4); ticks(&p, &thor, 10); CHECK(p.owner == VKP_MAIN, "a try");
    load worse = {{30, 25}, 38, 4, 0.5};
    ticks(&p, &worse, 8); CHECK(p.owner == VKP_REPLAY && p.hold > 0 && p.hold_next == 2 * VKP_HOLD0, "out of room: owner %d, hold %d, next %d", p.owner, p.hold, p.hold_next);
    // A Snapdragon 855 (1.17, 3 middle cores): the exchange must not load the middle cluster more than it saves
    load s10 = {{31, 20}, 60, 5, 1}, s10m = {{31, 36}, 60, 5, 1};
    vka_prime_init(&p, 1174, 3); CHECK(!ticks(&p, &s10, 1000) && p.owner == VKP_REPLAY, "S10, the replay has more to do");
    vka_prime_init(&p, 1174, 3); ticks(&p, &s10m, 1000); CHECK(p.owner == VKP_MAIN && !p.off, "S10, the main thread has more");
    // The core does not help the main thread (its time a frame does not fall): three tries, each later, then off
    vka_prime_init(&p, 1680, 4); int gave = 0;
    for (int i = 0; i < 2000 && !p.off; i++) { int run[2] = {p.owner == VKP_MAIN ? 450 : 268, p.owner == VKP_MAIN ? 387 : 650}, wait[2] = {50, 50}; if (vka_prime_step(&p, run, wait, 27000) && p.owner == VKP_MAIN) gave++; }
    CHECK(p.off && gave == VKP_BAD && p.owner == VKP_REPLAY, "off after %d tries", gave);
    CHECK(!ticks(&p, &thor, 100), "and stays off");
    // Widening: something else holds the prime core. Kept when the waits fall, taken back when they do not
    vka_prime_init(&p, 1680, 4); int run[2] = {200, 100}, held[2] = {150, 20}, better[2] = {40, 20};
    for (int i = 0; i < VKP_PERSIST; i++) vka_prime_step(&p, run, held, 5000);
    CHECK(p.wide, "widened");
    for (int i = 0; i < VKP_WIDE_TRY; i++) vka_prime_step(&p, run, held, 5000);
    CHECK(!p.wide && p.whold > 0, "no better there: the prime core alone");
    for (int i = 0; i < VKP_WIDE_HOLD - 1; i++) CHECK(!vka_prime_step(&p, run, held, 5000), "not again soon (%d)", i);
    for (int i = 0; i < VKP_PERSIST; i++) vka_prime_step(&p, run, held, 5000);
    CHECK(p.wide, "tried again");
    for (int i = 0; i < VKP_WIDE_LEN - 1; i++) vka_prime_step(&p, run, better, 5000);
    CHECK(p.wide, "kept, it helps"); vka_prime_step(&p, run, better, 5000); CHECK(!p.wide, "and looked at again");
    vka_prime_init(&p, 500, 0); CHECK(p.ratio == 1000 && p.nmid == 1, "odd numbers");
    CHECK(!ticks(&p, &thor, 100), "equal cores: nothing to gain");
    printf("t_android_prime: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
