// GPU-aware part cutting (dm/gfx/vk_android/vka_chunkadapt.h, vka_exec.c chunk_check with DM_VK_CHUNK_ADAPT): when the GPU counts as idle, the cut between passes at
// DM_VK_CHUNK_MIN draws, the split inside a pass only on an idle GPU, the 16M-pixel guard, and the look at the GPU once in VKCA_EVERY draws (a stubbed query pool); and the
// cuts by the recording's time (vkca_by_time), with a race frame of Mario Kart World's shape played through them
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_chunkadapt.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// The stubbed GPU: the previous submission's fence, the parts handed, and the last part's bottom query (got: read VK_SUCCESS; v: its value; old: when handed)
typedef struct { int prev_done; uint32_t handed; int ts_ok, got, old_ok; uint64_t v, old; int calls; } gpu;
static int probe(void *ctx) {
    gpu *g = ctx; g->calls++;
    return vkca_starved(g->prev_done, g->handed, g->ts_ok, vkca_bottom_new(g->got, g->v, g->old_ok, g->old));
}

int main(void) {
    // starved: the decision table
    CHECK(!vkca_starved(0, 0, 1, 0), "previous submission running: busy");
    CHECK(vkca_starved(0, 0, 1, 1), "previous submission's end written, its fence not published yet: idle");
    CHECK(vkca_starved(0, 2, 1, 1), "the last part's end written: everything before it ran too, whatever the fence says");
    CHECK(vkca_starved(1, 0, 0, 0), "nothing of this submission handed, previous done: idle");
    CHECK(!vkca_starved(1, 2, 1, 0), "last part not finished: busy");
    CHECK(vkca_starved(1, 2, 1, 1), "last part finished: idle");
    CHECK(!vkca_starved(1, 2, 0, 1), "no timestamps: busy");
    CHECK(vkca_starved(1, 0, 0, 1) && !vkca_starved(0, 0, 0, 1), "no timestamps, nothing handed: the fence alone");
    // the bottom read: not ready, the previous use's value, a new value, or any value once the handed read was not ready (the reset had run)
    CHECK(!vkca_bottom_new(0, 0, 1, 5), "not ready");
    CHECK(!vkca_bottom_new(1, 5, 1, 5), "stale value from the slot's previous use");
    CHECK(vkca_bottom_new(1, 9, 1, 5), "new value");
    CHECK(vkca_bottom_new(1, 5, 0, 0), "reset had run when handed: any value is new");

    gpu g; vkca_rate r;
    // between passes: at chunk draws always (as without the switch), early at minp only when idle, never without split_ok or with chunk 0
    memset(&g, 0, sizeof g); memset(&r, 0, sizeof r); g.prev_done = 1;
    CHECK(vkca_between(600, 600, 128, 1, &r, 1000, probe, &g) == VKCA_CUT, "at chunk");
    CHECK(g.calls == 0, "no look at the GPU for a cut by count (%d)", g.calls);
    CHECK(vkca_between(127, 600, 128, 1, &r, 1000, probe, &g) == VKCA_KEEP && g.calls == 0, "below minp: no look");
    CHECK(vkca_between(128, 600, 128, 1, &r, 1000, probe, &g) == VKCA_CUT_STARVED && g.calls == 1, "idle at minp: cut early");
    CHECK(vkca_between(5000, 600, 128, 0, &r, 1000, probe, &g) == VKCA_KEEP, "no split_ok: keep");
    CHECK(vkca_between(5000, 0, 128, 1, &r, 1000, probe, &g) == VKCA_KEEP, "chunk 0: one part");
    memset(&r, 0, sizeof r); g.prev_done = 0; g.calls = 0;
    CHECK(vkca_between(300, 600, 128, 1, &r, 2000, probe, &g) == VKCA_KEEP && g.calls == 1, "busy: keep");
    memset(&r, 0, sizeof r); g.prev_done = 1; g.calls = 0;
    CHECK(vkca_between(1, 600, 0, 1, &r, 2000, probe, &g) == VKCA_CUT_STARVED, "minp 0 counts as 1");
    CHECK(vkca_between(0, 600, 0, 1, &r, 2000, probe, &g) == VKCA_KEEP, "no draw in the part: keep");

    // the rate limit: the answer is kept for VKCA_EVERY draws, then looked at again
    memset(&r, 0, sizeof r); memset(&g, 0, sizeof g); g.prev_done = 0;
    CHECK(vkca_in_pass(700, 600, 1, 0, &r, 3000, probe, &g) == VKCA_SKIP_BUSY && g.calls == 1, "busy: skip");
    g.prev_done = 1;
    CHECK(vkca_in_pass(701, 600, 1, 0, &r, 3000 + VKCA_EVERY - 1, probe, &g) == VKCA_SKIP_BUSY && g.calls == 1, "kept within VKCA_EVERY draws");
    CHECK(vkca_in_pass(702, 600, 1, 0, &r, 3000 + VKCA_EVERY, probe, &g) == VKCA_SPLIT && g.calls == 2, "looked at again: idle, split");
    r.valid = 0;   // (a new part)
    CHECK(vkca_in_pass(702, 600, 1, 0, &r, 3000 + VKCA_EVERY, probe, &g) == VKCA_SPLIT && g.calls == 3, "invalidated: looked at again");

    // inside a pass: not before cp, not without an open pass, never the 16M-pixel pass, cp 0 off
    memset(&r, 0, sizeof r); memset(&g, 0, sizeof g); g.prev_done = 1;
    CHECK(vkca_in_pass(599, 600, 1, 0, &r, 4000, probe, &g) == VKCA_NOSPLIT, "below cp");
    CHECK(vkca_in_pass(900, 600, 0, 0, &r, 4000, probe, &g) == VKCA_NOSPLIT, "no open pass");
    CHECK(vkca_in_pass(900, 600, 1, 1, &r, 4000, probe, &g) == VKCA_NOSPLIT, "big pass");
    CHECK(vkca_in_pass(900, 0, 1, 0, &r, 4000, probe, &g) == VKCA_NOSPLIT, "cp 0");
    CHECK(g.calls == 0, "no look at the GPU when no split can come (%d)", g.calls);
    // the handed part's stale bottom (the slot's previous use) counts as busy; its new value as idle
    g.handed = 3; g.ts_ok = 1; g.got = 1; g.old_ok = 1; g.old = 77; g.v = 77;
    CHECK(vkca_in_pass(900, 600, 1, 0, &r, 4000, probe, &g) == VKCA_SKIP_BUSY, "stale bottom: busy");
    r.valid = 0; g.v = 78;
    CHECK(vkca_in_pass(900, 600, 1, 0, &r, 4000, probe, &g) == VKCA_SPLIT, "new bottom: idle");

    // by time: the growth, the empty part, the reserve of parts, each switch off, and the look at the GPU at most every VKCA_LOOK_NS
    CHECK(vkca_need_ns(150, 120, 0) == 150000 && vkca_need_ns(150, 100, 9) == 150000 && vkca_need_ns(150, 0, 9) == 150000, "the first part's time, and no growth at 100 or below");
    CHECK(vkca_need_ns(150, 120, 1) >= 180000 && vkca_need_ns(150, 120, 1) < 181000 && vkca_need_ns(150, 120, 31) == 600000 && vkca_need_ns(150, 1000000, 31) == 600000, "grown, up to 4 times");
    for (uint32_t i = 1; i < 32; i++) CHECK(vkca_need_ns(150, 120, i) >= vkca_need_ns(150, 120, i - 1), "never less than the part before (%u)", i);
    const vkca_times c = {150, 500, 1000, 120, 24};
    memset(&r, 0, sizeof r); memset(&g, 0, sizeof g); g.prev_done = 1;
    CHECK(vkca_by_time(&c, 1, 0, 5000000, 0, 0, 1, &r, probe, &g) == VKCA_KEEP && g.calls == 0, "an empty part is not handed over");
    CHECK(vkca_by_time(&c, 1, 0, 5000000, 24, 9, 1, &r, probe, &g) == VKCA_KEEP && g.calls == 0, "the last parts are kept for the cuts by draws");
    CHECK(vkca_by_time(&c, 1, 0, 149999, 0, 1, 1, &r, probe, &g) == VKCA_KEEP && g.calls == 0, "too early: no look at the GPU");
    CHECK(vkca_by_time(&c, 1, 0, 150000, 0, 1, 1000000, &r, probe, &g) == VKCA_CUT_STARVED && g.calls == 1, "idle: cut");
    CHECK(vkca_by_time(&c, 0, 0, 499999, 0, 1, 2000000, &r, probe, &g) == VKCA_KEEP && g.calls == 1, "inside a pass: later");
    CHECK(vkca_by_time(&c, 0, 0, 500000, 0, 1, 2000000, &r, probe, &g) == VKCA_CUT_STARVED && g.calls == 2, "inside a pass on an idle GPU");
    g.prev_done = 0;
    CHECK(vkca_by_time(&c, 1, 0, 400000, 0, 1, 2000000 + VKCA_LOOK_NS - 1, &r, probe, &g) == VKCA_CUT_STARVED && g.calls == 2, "the last look's answer within VKCA_LOOK_NS");
    CHECK(vkca_by_time(&c, 1, 0, 400000, 0, 1, 2000000 + VKCA_LOOK_NS, &r, probe, &g) == VKCA_KEEP && g.calls == 3, "looked at again: busy");
    CHECK(vkca_by_time(&c, 1, 0, 1000000, 0, 1, 9000000, &r, probe, &g) == VKCA_CUT_AHEAD && g.calls == 3, "ahead of a busy GPU, without a look");
    CHECK(vkca_by_time(&c, 0, 0, 9000000, 0, 1, 9000000, &r, probe, &g) == VKCA_KEEP && g.calls == 4, "inside a pass never ahead of a busy GPU");
    g.calls = 0;   // new textures still being unpacked by the helper threads: what is due is put off, without a look at the GPU
    CHECK(vkca_by_time(&c, 1, 1, 1000000, 0, 1, 9100000, &r, probe, &g) == VKCA_HELD && vkca_by_time(&c, 1, 1, 150000, 0, 1, 9100000, &r, probe, &g) == VKCA_HELD, "between passes: put off");
    CHECK(vkca_by_time(&c, 0, 1, 500000, 0, 1, 9100000, &r, probe, &g) == VKCA_HELD && g.calls == 0, "inside a pass too");
    CHECK(vkca_by_time(&c, 1, 1, 149999, 0, 1, 9100000, &r, probe, &g) == VKCA_KEEP && vkca_by_time(&c, 1, 1, 9000000, 24, 1, 9100000, &r, probe, &g) == VKCA_KEEP, "nothing was due: nothing put off");
    { const vkca_times o = {0, 0, 0, 120, 24}; g.prev_done = 1; memset(&r, 0, sizeof r); g.calls = 0;
      CHECK(vkca_by_time(&o, 1, 0, 1u << 30, 0, 9, 1, &r, probe, &g) == VKCA_KEEP && vkca_by_time(&o, 0, 0, 1u << 30, 0, 9, 1, &r, probe, &g) == VKCA_KEEP && g.calls == 0, "all off"); }

    // A race frame's shape: 100 steps of 0-1 draws that record in 12 us and run 20 us each, a pass of 700 draws, 30 short passes, a pass of 650 draws. With the rule by draws
    // alone the first part leaves only inside the first big pass; by time it leaves after 0.15 ms, and no part count comes near the reserve
    for (int bytime = 0; bytime < 2; bytime++) {
        uint64_t now = 0, t0 = 0, gpu_free = 0, pend = 0, draws = 0, d0 = 0, work = 0, w0 = 0, first = 0; uint32_t parts = 0; vkca_rate rd, rt; memset(&rd, 0, sizeof rd); memset(&rt, 0, sizeof rt);
        for (int s = 0; s < 132; s++) {
            int big = s == 100 || s == 131, nd = big ? 700 : s & 1, brk = 0;
            for (int d = 0; d < (nd ? nd : 1); d++) {
                memset(&g, 0, sizeof g); g.handed = parts; g.prev_done = 1; g.ts_ok = 1; g.got = 1; g.v = now >= gpu_free; g.old_ok = 1;   // (v != old: the bottom was written)
                int cut = 0, between = d == 0;
                if (bytime && (between || !(d & 15))) cut = vkca_by_time(&c, between, 0, now - t0, parts, work - w0, now, &rt, probe, &g);
                if (!cut && nd) cut = between ? vkca_between(draws - d0, 600, 128, 1, &rd, draws, probe, &g) : vkca_in_pass(draws - d0, 600, 1, 0, &rd, draws, probe, &g) == VKCA_SPLIT;
                if (cut) { if (!parts) first = now; gpu_free = (gpu_free > now + 100000 ? gpu_free : now + 100000) + pend; pend = 0; parts++; t0 = now; d0 = draws; w0 = work; rd.valid = rt.valid = 0; brk++; }
                now += big ? 4000 : 12000; pend += big ? 3500 : 20000; draws += nd > 0; work++;
            }
            (void)brk;
        }
        if (!bytime) CHECK(first > 1200000 && parts <= 4, "by draws: the first part after %.2f ms, %u parts", first / 1e6, parts);
        else CHECK(first >= 150000 && first < 200000 && parts >= 6 && parts < 24, "by time: the first part after %.2f ms, %u parts", first / 1e6, parts);
    }
    if (!fails) printf("t_android_chunkadapt: ok\n");
    return fails != 0;
}
