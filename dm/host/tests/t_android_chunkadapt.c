// GPU-aware part cutting (dm/gfx/vk_android/vka_chunkadapt.h, vka_exec.c chunk_check with DM_VK_CHUNK_ADAPT): when the GPU counts as idle, the cut between passes at
// DM_VK_CHUNK_MIN draws, the split inside a pass only on an idle GPU, the 16M-pixel guard, and the look at the GPU once in VKCA_EVERY draws (a stubbed query pool)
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
    CHECK(!vkca_starved(0, 0, 1, 1), "previous submission running: busy");
    CHECK(vkca_starved(1, 0, 0, 0), "nothing of this submission handed, previous done: idle");
    CHECK(!vkca_starved(1, 2, 1, 0), "last part not finished: busy");
    CHECK(vkca_starved(1, 2, 1, 1), "last part finished: idle");
    CHECK(!vkca_starved(1, 2, 0, 1), "no timestamps: busy");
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
    if (!fails) printf("t_android_chunkadapt: ok\n");
    return fails != 0;
}
