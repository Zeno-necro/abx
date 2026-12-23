// Descriptors kept from an earlier draw (dm/gfx/vk_android/vka_keepdesc.h; vka_draw.c stage_writes, DM_VK_KEEP_DESC). A model of the replay's bindings (registrations, images
// swapped, samplers, the open pass's targets, frames, submissions, placed segments, deferred uniform updates) is driven at random through draws whose positions are filled as
// stage_writes fills them, with the other writers of those positions between them (claim words, an instanced start's windows), draws that fail half way and the switch turned
// off and on. After each draw every position and the bound images' stamps must be what building all of them gives. Then the same with each condition left out in turn, which
// must be noticed: the model reaches every one of them
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_keepdesc.h"

static uint64_t rng;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static int pick(int n) { return (int)(rnd() % (uint64_t)n); }

enum { NID = 12, NSID = 6, NIM = 8, NSEG = 4, NSH = 3, NPOS = 12, W_TEX = 1, W_BUF, W_OTHER, B_COPY = 1000, B_OTHER = 2000 };
// The conditions left out in turn
enum { D_NONE, D_TVER, D_SVER, D_TGEN, D_PASS, D_FRAME, D_FENCE, D_MGEN, D_OVERLAP, D_INPLACE, D_END_CLAIM, D_END_WINDOW, D_END_BUILD, D_RECORD, D_N };
static const char *const dname[D_N] = {"none", "tver", "sver", "tgen", "pass", "frame", "fence", "mgen", "overlap", "in place", "claim ended", "window ended", "entry ended at a build", "record"};

typedef struct { uint64_t a, b, c; } desc;   // a view, a sampler and a layout, or a buffer, an offset and a range
static struct { int im; uint32_t ver, fmt; } T[NID];
static struct { uint32_t ver, s; } S[NSID];
static struct { uint32_t hnd; uint64_t frame, fence; } I[NIM];
static uint32_t G[NSEG], tgen, pass, hnds; static int fb;   // G: each segment's buffer; fb: the open pass's target (-1 none)
static uint64_t frame, fence, mgen, upd_lo, upd_hi, upd_seq;
static desc W[NPOS]; static vkkd_ent K[NPOS];
static vkkd_rec P[NSH][NPOS]; static int PN[NSH];
static int drop; static uint64_t kept_n[3];

static int overlaps(uint64_t a, uint64_t n) { return upd_hi > upd_lo && a < upd_hi && a + n > upd_lo; }
static desc build(const vkkd_rec *r, int stamp, int *inplace) {   // what the draw path makes of the record now
    *inplace = 0;
    if (r->what == W_TEX) {
        int im = T[r->tid].im;
        if (stamp) { I[im].frame = frame; I[im].fence = fence; }
        return (desc){(uint64_t)I[im].hnd << 16 | (uint64_t)T[r->tid].fmt << 8 | (uint64_t)r->dim << 1 | (uint64_t)(im == fb), S[r->sid].s, 1};   // (a view of the pass's own target is another one)
    }
    if (r->what == W_BUF) {
        if (overlaps(r->addr, r->size)) return (desc){B_COPY, upd_seq, r->size};
        if (r->addr & 0xff) return (desc){B_COPY + 1, frame << 20 | fence, r->size};   // (not aligned: a copy of its bytes, new at each submission)
        *inplace = 1; return (desc){G[r->addr >> 16], r->addr & 0xffff, r->size};
    }
    return (desc){B_OTHER, frame ^ fence << 8 ^ upd_seq << 16, r->size};   // a driver segment, a storage buffer: never kept
}
static vkkd_now now_of(const vkkd_rec *r) {
    vkkd_now n = {0};
    if (r->what == W_TEX) { n.tgen = tgen; n.tver = T[r->tid].ver; n.sver = r->sid ? S[r->sid].ver : 0; n.pass = pass; n.frame = frame; n.fence = fence; } else n.mgen = mgen;
    return n;
}
static int draw(int sh, int on, int fail_at) {   // stage_writes' part; the count written
    int n = PN[sh];
    for (int k = 0; k < n; k++) {
        const vkkd_rec *r = &P[sh][k]; vkkd_ent *e = &K[k]; int in;
        int kind = !on ? VKKD_NONE : r->what == W_TEX ? VKKD_IMG : r->what == W_BUF ? VKKD_UBUF : VKKD_NONE;
        vkkd_now w = now_of(r);
        if (kind) {
            vkkd_now t = w; vkkd_ent o = *e;
            if (drop == D_TVER) t.tver = o.at.tver;
            if (drop == D_SVER) t.sver = o.at.sver;
            if (drop == D_TGEN) t.tgen = o.at.tgen;
            if (drop == D_PASS) t.pass = o.at.pass;
            if (drop == D_FRAME) t.frame = o.at.frame;
            if (drop == D_FENCE) t.fence = o.at.fence;
            if (drop == D_MGEN) t.mgen = o.at.mgen;
            if (drop == D_RECORD && o.kind == kind) { o.r = *r; o.key = (uint64_t)sh; }
            if (vkkd_same(&o, kind, r, (uint64_t)sh) && vkkd_fresh(kind, &o.at, &t) && !(kind == VKKD_UBUF && drop != D_OVERLAP && overlaps(r->addr, W[k].c))) { kept_n[kind]++; continue; }
        }
        if (drop != D_END_BUILD) e->kind = VKKD_NONE;
        if (k == fail_at) return k;
        W[k] = build(r, 1, &in);
        int ok = kind == VKKD_UBUF ? in || drop == D_INPLACE : kind == VKKD_IMG && T[r->tid].im != fb;
        if (kind && ok) *e = (vkkd_ent){(uint8_t)kind, *r, (uint64_t)sh, w};
    }
    return n;
}
static int check(int sh, int n) {   // 1: a position or a stamp is not what a full build gives
    for (int k = 0; k < n; k++) {
        int in; const vkkd_rec *r = &P[sh][k]; desc d = build(r, 0, &in);
        if (d.a != W[k].a || d.b != W[k].b || d.c != W[k].c) return 1;
        if (r->what == W_TEX && (I[T[r->tid].im].frame != frame || I[T[r->tid].im].fence != fence)) return 1;
    }
    return 0;
}
static void record(vkkd_rec *r, int k) {
    memset(r, 0, sizeof *r); r->binding = (uint16_t)k; r->dim = 1;
    int c = pick(8);
    if (c < 4) { r->what = W_TEX; r->tid = pick(NID); r->sid = pick(NSID); r->dim = (uint8_t)(1 + pick(2)); }
    else if (c < 7) { r->what = W_BUF; r->addr = (uint64_t)pick(NSEG) << 16 | (uint64_t)pick(8) << 8 | (pick(8) ? 0 : 0x40); r->size = 0x100u << pick(2); }
    else { r->what = W_OTHER; r->size = 64; }
}
static int run(int d, int steps) {   // the first step that went wrong, -1 none
    rng = 88172645463325252ull; drop = d; memset(K, 0, sizeof K); memset(W, 0, sizeof W); memset(kept_n, 0, sizeof kept_n);
    hnds = 1; tgen = pass = 1; fb = -1; frame = fence = mgen = 1; upd_lo = upd_hi = upd_seq = 0;
    for (int i = 0; i < NIM; i++) { I[i].hnd = hnds++; I[i].frame = I[i].fence = 0; }
    for (int i = 0; i < NID; i++) { T[i].im = pick(NIM); T[i].ver = 1; T[i].fmt = 0; }
    for (int i = 0; i < NSID; i++) { S[i].ver = 1; S[i].s = (uint32_t)i + 1; }
    for (int i = 0; i < NSEG; i++) G[i] = hnds++;
    for (int s = 0; s < NSH; s++) { PN[s] = NPOS - 1 - 3 * s; for (int k = 0; k < PN[s]; k++) record(&P[s][k], k); }
    for (int step = 0; step < steps; step++) {
        switch (pick(24)) {   // what happens between two draws (most often nothing)
        case 0: { int i = pick(NID); T[i].im = pick(NIM); T[i].fmt = (uint32_t)pick(4); T[i].ver++; break; }   // registered again
        case 1: { int i = 1 + pick(NSID - 1); S[i].s = (uint32_t)pick(40) + 1; S[i].ver++; break; }
        case 2: I[pick(NIM)].hnd = hnds++; tgen++; break;                                                      // swapped in place, or gone
        case 3: fb = pick(4) ? pick(NIM) : -1; pass++; break;                                                  // another pass
        case 4: frame++; break;
        case 5: fence++; break;
        case 6: G[pick(NSEG)] = hnds++; mgen++; break;
        case 7: upd_lo = (uint64_t)pick(NSEG) << 16 | (uint64_t)pick(8) << 8; upd_hi = upd_lo + 0x80; upd_seq++; break;   // an update deferred
        case 8: case 9: upd_lo = upd_hi = 0; break;                                                            // made
        case 10: case 11: case 12: { int s = pick(NSH), k = pick(PN[s]); record(&P[s][k], k); break; }         // the game binds something else
        default: break;
        }
        int sh = pick(4) ? 0 : pick(NSH), on = pick(40) != 0, bad = pick(30) ? -1 : pick(PN[sh]);
        int n = draw(sh, on, bad);
        if (check(sh, n)) return step;
        if (n < PN[sh]) continue;   // (it failed: skipped)
        if (!pick(12)) { W[n] = (desc){B_OTHER, rnd(), 4}; if (drop != D_END_CLAIM) K[n].kind = VKKD_NONE; }   // the claim words after the shader's own
        if (!pick(12)) for (int k = 0; k < n; k++) if (P[sh][k].what == W_BUF) { W[k].c = 0x10000; if (drop != D_END_WINDOW) K[k].kind = VKKD_NONE; break; }   // an instanced start's window
    }
    return -1;
}

int main(void) {
    int fails = 0, at = run(D_NONE, 400000);
    if (at >= 0) { fails++; printf("FAIL: step %d: a kept descriptor is not what building it gives\n", at); }
    if (kept_n[VKKD_IMG] < 10000 || kept_n[VKKD_UBUF] < 10000) { fails++; printf("FAIL: hardly anything was kept (images %llu, uniform buffers %llu)\n", (unsigned long long)kept_n[VKKD_IMG], (unsigned long long)kept_n[VKKD_UBUF]); }
    for (int d = D_NONE + 1; d < D_N; d++) if (run(d, 400000) < 0) { fails++; printf("FAIL: without '%s' nothing went wrong: the model does not reach it\n", dname[d]); }
    printf("t_android_keepdesc: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
