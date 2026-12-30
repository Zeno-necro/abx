// The watch over the recording thread (dm/gfx/vk_android/vka_guard.h; DM_VK_REPLAY_GUARD), on a small model of a phone: the thread records 8 ms and rests 4 ms; its own core
// can be taken away for a time, it can sleep or wait for storage. The watch looks when vkg_nap_ns says so
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_guard.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define MS 1000000ull
#define US 1000ull

typedef struct { uint64_t from, to; char s; } gap;   // 'R': its own core is gone (the other ones are not), 'S' / 'D': it sleeps or waits for storage wherever it is
typedef struct {
    vka_guard g; uint64_t now, look, idle, cpu, rec, left; int away, moves, backs; uint64_t moved_at, back_at, worst, still; int back_in_rec; uint64_t gaps_seen;
} sim;
static void sim_init(sim *s) { memset(s, 0, sizeof *s); s->now = 1000 * MS; s->look = s->now; s->left = 4 * MS; }
static char at(const sim *s, const gap *g, int n) {
    for (int i = 0; i < n; i++) if (s->now >= g[i].from && s->now < g[i].to && !(g[i].s == 'R' && s->away)) return g[i].s;
    return 0;
}
// To `end`, 100 us a step
static void run(sim *s, const gap *g, int n, uint64_t end) {
    for (; s->now < end; s->now += 100 * US) {
        char st = s->rec & 1 ? at(s, g, n) : 0;
        if (st) { s->still += 100 * US; if (s->still > s->worst) s->worst = s->still; }
        else {
            s->still = 0; if (s->rec & 1) s->cpu += 100 * US;
            s->left -= 100 * US; if (!s->left) { s->rec++; s->left = s->rec & 1 ? 8 * MS : 4 * MS; }
        }
        if (s->now < s->look) continue;
        if (s->rec & 1) s->idle = s->now;
        int a = vkg_step(&s->g, s->now, s->rec, s->cpu);
        if (a == VKG_LOOK) a = vkg_state(&s->g, s->now, st ? st : s->rec & 1 ? 'R' : 'S');
        if (a == VKG_MOVE) { CHECK(!s->away, "moved while away"); s->away = 1; s->moves++; s->moved_at = s->now; vkg_moved(&s->g, s->now); }
        else if (a == VKG_BACK) { CHECK(s->away, "back while there"); s->away = 0; s->backs++; s->back_at = s->now; s->back_in_rec += (int)(s->rec & 1); vkg_back(&s->g); }
        s->look = s->now + vkg_nap_ns(&s->g, s->now - s->idle);
    }
}
static uint32_t stalls(const sim *s) { return s->g.n[0] + s->g.n[1] + s->g.n[2]; }

int main(void) {
    sim s; const uint64_t T = 1000 * MS;
    // Nothing in its way for a minute: nothing seen, nothing moved
    sim_init(&s); run(&s, NULL, 0, T + 60000 * MS);
    CHECK(!s.moves && !stalls(&s), "a quiet minute: %d moves, %u stalls", s.moves, stalls(&s));
    // Its core is gone for 331 ms: it stands for a few ms, then records on the other cores; back half a second later, between two recordings
    { gap g = {T + 501 * MS, T + 832 * MS, 'R'}; sim_init(&s); run(&s, &g, 1, T + 5000 * MS);
      CHECK(s.moves == 1 && s.worst <= 7 * MS, "331 ms without its core: %d moves, stood %llu us", s.moves, (unsigned long long)(s.worst / US));
      CHECK(s.backs == 1 && s.back_at - s.moved_at >= VKG_STAY_NS && s.back_at - s.moved_at < VKG_STAY_NS + 40 * MS && !s.back_in_rec, "and back after %llu ms", (unsigned long long)((s.back_at - s.moved_at) / MS));
      CHECK(s.g.n[VKG_READY] == 1 && stalls(&s) == 1 && s.g.longest[VKG_READY] <= 9 * MS, "counted: %u, %llu us", s.g.n[VKG_READY], (unsigned long long)(s.g.longest[VKG_READY] / US)); }
    // The same time asleep, or waiting for storage: it stays, and the stall is counted with its length and kind
    for (int k = 0; k < 2; k++) {
        gap g = {T + 501 * MS, T + 581 * MS, k ? 'D' : 'S'}; int kind = k ? VKG_DISK : VKG_ASLEEP; sim_init(&s); run(&s, &g, 1, T + 3000 * MS);
        CHECK(!s.moves && s.g.n[kind] == 1 && stalls(&s) == 1, "80 ms %c: %d moves, %u of %u stalls", g.s, s.moves, s.g.n[kind], stalls(&s));
        CHECK(s.g.longest[kind] >= 76 * MS && s.g.longest[kind] <= 84 * MS, "its length: %llu us", (unsigned long long)(s.g.longest[kind] / US));
    }
    // Asleep first, then ready without a core: moved once it is ready
    { gap g[2] = {{T + 501 * MS, T + 541 * MS, 'S'}, {T + 541 * MS, T + 900 * MS, 'R'}}; sim_init(&s); run(&s, g, 2, T + 3000 * MS);
      CHECK(s.moves == 1 && s.moved_at >= T + 541 * MS && s.moved_at <= T + 546 * MS, "asleep, then ready: %d moves, at %lld us", s.moves, (long long)(s.moved_at - T - 541 * MS) / 1000); }
    // Short waits (2 ms) are left alone
    { gap g[40]; for (int i = 0; i < 40; i++) g[i] = (gap){T + (uint64_t)(500 + 50 * i) * MS, T + (uint64_t)(502 + 50 * i) * MS, 'R'};
      sim_init(&s); run(&s, g, 40, T + 4000 * MS); CHECK(!s.moves, "2 ms waits: %d moves", s.moves); }
    // Its core is gone for good: two short stays, then a second each; it stands a few ms at each return. Then the core is there again: it is back on it within the second
    { gap g = {T + 500 * MS, T + 400000 * MS, 'R'}; sim_init(&s); run(&s, &g, 1, T + 60000 * MS);
      CHECK(s.moves >= 55 && s.moves <= 62 && s.worst <= 7 * MS, "a minute without its core: %d moves, stood %llu us at most", s.moves, (unsigned long long)(s.worst / US));
      CHECK(s.g.stay == VKG_LONG_NS, "the longer stay: %llu ms", (unsigned long long)(s.g.stay / MS));
      int m = s.moves; run(&s, &g, 1, T + 360000 * MS); CHECK(s.moves - m <= 305 && s.g.stay == VKG_LONG_NS, "five more minutes: %d moves, stay %llu ms", s.moves - m, (unsigned long long)(s.g.stay / MS));
      run(&s, &g, 1, T + 402000 * MS); CHECK(!s.away && s.backs == s.moves && s.back_at <= T + 401100 * MS, "the core is there again: back %lld ms later", (long long)(s.back_at / MS) - (long long)((T + 400000 * MS) / MS)); }
    // Rare ones, each a minute and more apart: the short stay every time
    { gap g[5]; for (int i = 0; i < 5; i++) g[i] = (gap){T + (uint64_t)(500 + 70000 * i) * MS, T + (uint64_t)(900 + 70000 * i) * MS, 'R'};
      sim_init(&s); run(&s, g, 5, T + 360000 * MS); CHECK(s.moves == 5 && s.g.stay == VKG_STAY_NS, "rare ones: %d moves, stay %llu ms", s.moves, (unsigned long long)(s.g.stay / MS)); }
    // A move that was refused is not asked again in the same stall; one that could not go back tries again
    { vka_guard g; memset(&g, 0, sizeof g); uint64_t t = T; int asked = 0; vkg_step(&g, t, 1, 5 * MS);
      for (int i = 0; i < 100; i++) { t += MS; int a = vkg_step(&g, t, 1, 5 * MS); if (a == VKG_LOOK) a = vkg_state(&g, t, 'R'); asked += a == VKG_MOVE; }
      CHECK(asked == 1, "refused: asked %d times", asked);
      vkg_moved(&g, t); CHECK(vkg_step(&g, t + VKG_STAY_NS, 2, 6 * MS) == VKG_BACK, "time to go back"); vkg_later(&g, t + VKG_STAY_NS);
      CHECK(vkg_step(&g, t + VKG_STAY_NS + 10 * MS, 2, 6 * MS) == VKG_OK && vkg_step(&g, t + 2 * VKG_STAY_NS, 2, 6 * MS) == VKG_BACK, "and again later"); }
    // One recording that never ends to the watch's eye: back in the middle of it
    { vka_guard g; memset(&g, 0, sizeof g); vkg_step(&g, T, 1, 0); vkg_moved(&g, T); uint64_t c = 0, t = T; int a = VKG_OK;
      while (a != VKG_BACK && t < T + 3000 * MS) { t += 2 * MS; c += 2 * MS; a = vkg_step(&g, t, 1, c); }
      CHECK(a == VKG_BACK && t - T >= 2 * VKG_STAY_NS && t - T < 2 * VKG_STAY_NS + 10 * MS, "back within a recording after %llu ms", (unsigned long long)((t - T) / MS)); }
    // A state that cannot be read: nothing is moved
    { vka_guard g; memset(&g, 0, sizeof g); vkg_step(&g, T, 1, 0); int m = 0; for (int i = 1; i < 50; i++) { int a = vkg_step(&g, T + (uint64_t)i * MS, 1, 0); if (a == VKG_LOOK) a = vkg_state(&g, T + (uint64_t)i * MS, 0); m += a == VKG_MOVE; } CHECK(!m, "no state: %d moves", m); }
    // Where it goes: off the one fast core (cpu 7 of 3-7) to the middle ones; never from the middle ones to the fast core, which the game's main thread has then
    { static const struct { uint64_t own, perf, fast, to; } w[] = {
          {0x80, 0xf8, 0x80, 0x78}, {0x78, 0xf8, 0x80, 0}, {0xf8, 0xf8, 0x80, 0}, {0xff, 0xf8, 0x80, 0}, {0x18, 0xf8, 0x80, 0x60}, {0x90, 0xf8, 0x80, 0x68}, {0x07, 0xf8, 0x80, 0x78},
          {0xc0, 0xff, 0xc0, 0x3f}, {0x3f, 0xff, 0xc0, 0}, {0x10, 0xf0, 0xf0, 0xe0}, {0xf0, 0xf0, 0xf0, 0} };   // (two fast cores beside six; four alike)
      for (size_t i = 0; i < sizeof w / sizeof *w; i++) CHECK(vkg_to(w[i].own, w[i].perf, w[i].fast) == w[i].to, "from %#llx: to %#llx", (unsigned long long)w[i].own, (unsigned long long)vkg_to(w[i].own, w[i].perf, w[i].fast)); }
    // The naps: short beside a recording, long when nothing was recorded for a while
    { vka_guard g; memset(&g, 0, sizeof g); g.rec = 1; CHECK(vkg_nap_ns(&g, 0) == 2 * MS, "nap"); g.stall = 1; CHECK(vkg_nap_ns(&g, 0) == MS, "nap in a stall"); g.rec = 2; CHECK(vkg_nap_ns(&g, 0) == 4 * MS && vkg_nap_ns(&g, 6000 * MS) == 250 * MS, "naps when idle"); }
    printf(fails ? "t_android_guard: %d FAILED\n" : "t_android_guard: ok\n", fails);
    return fails != 0;
}
