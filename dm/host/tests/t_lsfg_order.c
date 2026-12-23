// SPDX-License-Identifier: GPL-3.0-or-later
// The order of a generated frame's compute passes (dm/gfx/vk_android/lsfg/lsfg_order.h, DM_LSFG_PAR) against the images each pass reads and writes (lsfg_chain.c's descriptor
// sets, by role): every pass once, no image written in a step that another pass of the step touches, and each read sees the write it sees in Eden's order
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/lsfg/lsfg_order.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// The chain's written images: gamma level l: t1[3], t2[2], out; delta level d: t1[3], t2[2], out1, out2 (alpha's and beta's outputs and the frames are only read here)
enum { T1 = 0, T2 = 3, OUT = 5, OUT2 = 6, PER = 7, NIMG = (LSFG_GAMMA_LEVELS + LSFG_DELTA_LEVELS) * PER };
static uint64_t G[2], W[2];   // read and write sets as bit masks (two words)
static void rd(int im) { G[im / 64] |= 1ull << (im % 64); }
static void wr(int im) { W[im / 64] |= 1ull << (im % 64); }
static int gi(int l, int r) { return l * PER + r; }
static int di(int d, int r) { return (LSFG_GAMMA_LEVELS + d) * PER + r; }
static void sets_of(const lsfg_op *o) {
    memset(G, 0, sizeof G); memset(W, 0, sizeof W);
    int l = o->level, k = o->pass;
    if (o->what == LSFG_OP_GENERATE) { rd(gi(6, OUT)); rd(di(2, OUT)); rd(di(2, OUT2)); return; }
    int delta = o->what == LSFG_OP_DELTA, b = delta ? di(l, 0) : gi(l, 0);   // the pass's own images
    int prev = l == 0 ? -1 : gi(delta ? 4 + l - 1 : l - 1, OUT);             // the gamma output of the level before (none at the first)
    switch (k) {
    case 0: if (prev >= 0) rd(prev);
            wr(b + T1); wr(b + T1 + 1); wr(b + T1 + 2); break;
    case 1: rd(b + T1); rd(b + T1 + 1); rd(b + T1 + 2); wr(b + T2); wr(b + T2 + 1); break;
    case 2: rd(b + T2); rd(b + T2 + 1); wr(b + T1); wr(b + T1 + 1); break;
    case 3: rd(b + T1); rd(b + T1 + 1); wr(b + T2); wr(b + T2 + 1); break;
    case 4: rd(b + T2); rd(b + T2 + 1); if (prev >= 0) rd(prev);
            wr(b + OUT); break;
    case 5: if (prev >= 0) { rd(prev); rd(di(l - 1, OUT)); }
            wr(b + T2); break;
    case 6: case 8: rd(b + T2); wr(b + T1); break;
    case 7: rd(b + T1); wr(b + T2); break;
    case 9: rd(b + T1); if (l) rd(di(l - 1, OUT2));
            wr(b + OUT2); break;
    default: CHECK(0, "pass %d", k);
    }
}
static int id_of(const lsfg_op *o) { return o->what == LSFG_OP_GENERATE ? LSFG_NOPS - 1 : o->what == LSFG_OP_GAMMA ? o->level * 5 + o->pass : 35 + o->level * 10 + o->pass; }

static int16_t seen[2][LSFG_NOPS][NIMG];   // for each order, pass and image read: the pass that wrote it last (-1: not read)
static void check(int par, int want_steps) {
    lsfg_op ops[LSFG_NOPS]; int steps = lsfg_order(par, ops), count[LSFG_NOPS] = {0}, last[NIMG];
    CHECK(steps == want_steps, "order %d: %d steps, not %d", par, steps, want_steps);
    CHECK(ops[0].step == 0 && ops[LSFG_NOPS - 1].step == steps - 1 && ops[LSFG_NOPS - 1].what == LSFG_OP_GENERATE, "order %d: from step 0 to generate", par);
    memset(seen[par], -1, sizeof seen[par]);
    for (int i = 0; i < NIMG; i++) last[i] = -1;
    for (int i = 0; i < LSFG_NOPS;) {
        int e = i; while (e < LSFG_NOPS && ops[e].step == ops[i].step) e++;
        CHECK(e == LSFG_NOPS || ops[e].step == ops[i].step + 1, "order %d: step %d follows %d", par, ops[e == LSFG_NOPS ? i : e].step, ops[i].step);
        for (int a = i; a < e; a++) {   // the step's reads see the steps before; no pass touches what another of the step writes
            sets_of(&ops[a]); uint64_t ar[2] = {G[0], G[1]}, aw[2] = {W[0], W[1]};
            count[id_of(&ops[a])]++;
            for (int m = 0; m < NIMG; m++) if (ar[m / 64] >> (m % 64) & 1) { CHECK(last[m] >= 0, "order %d step %d: image %d read before it is written", par, ops[a].step, m); seen[par][id_of(&ops[a])][m] = (int16_t)last[m]; }
            for (int b = i; b < e; b++) if (b != a) { sets_of(&ops[b]); CHECK(!((aw[0] & (G[0] | W[0])) | (aw[1] & (G[1] | W[1]))), "order %d step %d: passes %d and %d share a written image", par, ops[a].step, id_of(&ops[a]), id_of(&ops[b])); }
        }
        for (int a = i; a < e; a++) { sets_of(&ops[a]); for (int m = 0; m < NIMG; m++) if (W[m / 64] >> (m % 64) & 1) last[m] = id_of(&ops[a]); }
        i = e;
    }
    for (int i = 0; i < LSFG_NOPS; i++) CHECK(count[i] == 1, "order %d: pass %d runs %d times", par, i, count[i]);
}

int main(void) {
    CHECK(LSFG_NOPS == 66, "%d passes", LSFG_NOPS);
    check(0, 66); check(1, 41);
    CHECK(!memcmp(seen[0], seen[1], sizeof seen[0]), "a pass reads another pass's result than in Eden's order");
    // Eden's order itself: level by level, gamma then delta
    lsfg_op o[LSFG_NOPS]; lsfg_order(0, o);
    CHECK(o[20].what == LSFG_OP_GAMMA && o[20].level == 4 && o[25].what == LSFG_OP_DELTA && o[25].level == 0 && o[34].pass == 9 && o[35].what == LSFG_OP_GAMMA && o[35].level == 5, "Eden's order");
    if (fails) { printf("t_lsfg_order: %d failed\n", fails); return 1; }
    printf("t_lsfg_order: ok\n");
    return 0;
}
