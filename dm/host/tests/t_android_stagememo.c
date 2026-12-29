// The stage memo (dm/gfx/vk_android/vka_stagememo.h; vka_draw.c walk_all, stage_facts, stage_put, push_same; DM_VK_STAGE_MEMO). A model of the replay's draws is driven at
// random: shaders with every kind of binding, slots and handles bound between draws, IDs registered again (another image, another number class), images swapped, passes,
// frames, submissions, segments placed, deferred uniform updates, other writers of the writes array, draws that stop half way, the switch turned off and on. After each draw
// the records must be what a fresh walk gives, the facts what asking each texture gives, every place written what building it gives, the pushed set those places and the
// partial push exactly the changed ones. Then the same with each condition left out in turn, which must be noticed: the model reaches every one of them
#include <stdio.h>
#include "../../gfx/vk_android/vka_stagememo.h"

static uint64_t rng;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static int pick(int n) { return (int)((rnd() >> 11) % (uint64_t)n); }

enum { NST = 3, NSH = 9, NBI = 10, NID = 20, NSID = 6, NIM = 9, NSEG = 4, NSLOT = 5, NMEM = 32, LO = 64 };
// The conditions left out in turn
enum { D_NONE, D_SHADER, D_STEX, D_ENV, D_BUFS, D_REWALK, D_FACTS, D_VER, D_TGEN, D_INP, D_GIVE, D_K0, D_CHG, D_REDO, D_DROP, D_DROP_OWN, D_OVERLAP, D_BUILT,
       D_T_FRAME, D_T_FENCE, D_T_REG, D_T_TGEN, D_T_PASS, D_T_MGEN, D_N };
static const char *const dname[D_N] = {"none", "shader", "handles' stamp", "switches", "buffer slots", "walk at every draw", "facts at another texture", "registration", "memo generation (facts)",
    "pass (facts)", "shapes given back", "place", "changed records", "made at every draw", "ended by another writer", "ended by another stage", "deferred update", "places built",
    "frame", "fence", "registrations (block)", "memo generation (block)", "pass (block)", "segments (block)"};
static int drop;

typedef struct { dmsh_vk_entry e; dmsh_vk_bind b[NBI]; uint32_t align; int alpha; } shader;
static shader SH[NSH];                                           // shader i belongs to stage i % NST
static vka_bstate B; static uint64_t ST[NST], stamps;
static uint64_t mem[NMEM];                                       // guest memory: handles (ID | sampler << 20)
static struct { int im, cls, made; } T[NID]; static _Atomic uint32_t TV[NID];
static uint32_t S[NSID];                                         // each sampler ID's sampler
static uint32_t IH[NIM]; static uint64_t IS[NIM];                // each image's handle, and the frame and fence it was last bound in
static uint32_t G[NSEG], hnds, reg, tgen, pass, env; static int fb[2];   // fb: the open pass's colour and depth target (-1 none)
static uint64_t frame, fence, mgen, drv, sbq, aref, upd_lo, upd_hi, upd_seq;

static vksg_memo M[NST]; static vka_res R[NST][VKSG_MAX], tmp[VKSG_MAX], F[NST][VKSG_MAX];
static uint64_t W[VKSG_MAX][4], last[VKSG_MAX * 4], prev[VKSG_MAX * 4]; static uint32_t wn, last_n, last_lay; static vksg_bits built;
static uint64_t tokx[6], tokn, n_same, n_facts, n_kept, n_made, n_delta;

static int rd(void *ctx, uint64_t a, void *out, size_t n) { (void)ctx; memcpy(out, &mem[(a >> 3) % NMEM], n); return 1; }
static int overlaps(uint64_t a, uint64_t n) { return upd_hi > upd_lo && a < upd_hi && a + n > upd_lo; }
static uint64_t handle(void) { return pick(5) ? (uint64_t)pick(NID) | (uint64_t)pick(NSID) << 20 : 0; }
static vka_range range(void) { return pick(6) ? (vka_range){0x100000 + ((uint64_t)pick(NSEG) << 16) + ((uint64_t)pick(6) << 8) + (pick(8) ? 0 : 0x38), pick(5) ? 0x100u << pick(2) : 0} : (vka_range){0, 0}; }

// A binding of shader i's stage. cat 0: slots and handles; 1: also what guest memory holds; 2: also storage images and texel buffers; 3: storage buffers at their exact address
static dmsh_vk_bind make_bind(int st, int k, int cat) {
    dmsh_vk_bind b; memset(&b, 0, sizeof b);
    b.binding = (uint16_t)(st * LO + k); b.count = 1; b.dim = 1; b.reg = (int16_t)pick(NSLOT); b.soff = 0xFFFF;
    int c = pick(cat ? 16 : 12);
    if (cat == 3 && c >= 12) c = 4;
    if (c < 4) { b.kind = DMSH_VK_KIND_CBUF; b.desc = 6; if (!pick(8)) { b.reg = -1; b.flags = DMSH_VK_BF_NOSLOT; } }
    else if (c == 4) { b.kind = pick(3) ? DMSH_VK_KIND_SBUF : DMSH_VK_KIND_UBO_PTR; b.desc = 7; if (!pick(4)) b.flags = DMSH_VK_BF_RW; }
    else if (c == 5) { b.kind = pick(2) ? DMSH_VK_KIND_C1 : DMSH_VK_KIND_SUPPORT; b.desc = 6; }
    else if (c == 6) { b.kind = DMSH_VK_KIND_DRVCB; b.desc = 6; b.reg = pick(2) ? 0 : 2; }
    else if (c < 10) {
        b.kind = DMSH_VK_KIND_TEX; b.desc = 1; b.dim = (uint8_t)(1 + pick(2)); b.sreg = (int16_t)pick(NSLOT);
        int s = pick(4); b.skind = s == 0 ? DMSH_VK_KIND_SAMP : s == 1 ? DMSH_VK_KIND_SAMP_ID : DMSH_VK_KIND_SAMP_TEX;
    } else if (c == 10) { b.kind = DMSH_VK_KIND_SAMP; b.desc = 0; }
    else if (c == 11) { b.kind = DMSH_VK_KIND_TEX_C2A; b.desc = 2; b.count = 3; b.off = (uint16_t)(DMSH_C2_TEX + DMSH_C2_ROW * pick(3)); }
    else if (cat == 1 && c < 14) { b.kind = DMSH_VK_KIND_TEX_UBO; b.desc = 1; b.count = (uint16_t)(1 + pick(2)); b.off = (uint16_t)(8 * pick(3)); b.skind = pick(2) ? DMSH_VK_KIND_SAMP_UBO : DMSH_VK_KIND_SAMP_TEX; b.sreg = b.reg; b.soff = b.off; }
    else if (cat == 1) { b.kind = DMSH_VK_KIND_SBUF_UBO; b.desc = 7; b.off = (uint16_t)(8 * pick(3)); }
    else if (c < 14) { b.kind = DMSH_VK_KIND_IMG; b.desc = 3; }
    else { b.kind = DMSH_VK_KIND_TBUF; b.desc = 4; }
    return b;
}
// The integer views of a stage (vka_draw.c stage_masks): which of its textures are read as uint / sint. dim0: the shapes as walked (NULL: the records' own)
static void masks(int st, const vka_res *r, const uint8_t *dim0, int n, uint64_t *um, uint64_t *sm) {
    uint64_t u = 0, s = 0, f = 0; *um = *sm = 0;
    if (env & 1) return;
    for (int i = 0; i < n; i++) {
        if ((r[i].what != VKA_R_TEX && r[i].what != VKA_R_IMG) || !r[i].tid || ((dim0 ? dim0[i] : r[i].dim) & (DMSH_VK_DIM_SINT | DMSH_VK_DIM_UINT)) || r[i].desc == 0) continue;
        uint64_t bit = 1ull << (r[i].binding - st * LO); int c = T[r[i].tid].cls;
        if (r[i].elem) f |= bit;
        if (c == 1) u |= bit; else if (c == 2) s |= bit; else f |= bit;
    }
    uint64_t mixed = (u & s) | ((u | s) & f); u &= ~mixed; s &= ~mixed;
    if (((u | s) * 0x9e3779b97f4a7c15ull) >> 62 == 0) return;   // (the rewrite refuses one stage in four: every texture stays as walked)
    *um = u; *sm = s;
}
static void retype(int st, vka_res *r, int n, uint64_t um, uint64_t sm) {   // tex_masks' part, on records as walked
    for (int i = 0; i < n; i++) if ((r[i].what == VKA_R_TEX || r[i].what == VKA_R_IMG) && ((um | sm) >> (r[i].binding - st * LO) & 1))
        r[i].dim |= um >> (r[i].binding - st * LO) & 1 ? DMSH_VK_DIM_UINT : DMSH_VK_DIM_SINT;
}
static int target(int im) { return im == fb[0] ? VKSG_COLOR : im == fb[1] ? VKSG_DEPTH : 0; }
// What the draw path makes of a record now. *stays: the same at a later draw while the token stands (vka_draw.c write_stays)
static void build(const vka_res *r, int sh, int stamp, uint64_t w[4], int *stays) {
    int st = 1; w[0] = (uint64_t)r->binding | (uint64_t)r->elem << 16 | (uint64_t)r->desc << 32 | 1ull << 48; w[1] = w[2] = w[3] = 0;
    switch (r->what) {
    case VKA_R_BUF: {
        uint32_t g = G[(r->addr >> 16) % NSEG];
        if (r->desc == 7) { w[1] = g; w[2] = r->addr; w[3] = r->size ^ sbq << 20; st = 0; }                             // (a storage buffer: made at every draw)
        else if (overlaps(r->addr, r->size)) { w[1] = 1; w[2] = upd_seq; w[3] = r->size; st = 0; }                      // (a copy with the update in it)
        else if (r->addr & 0xff) { w[1] = 2; w[2] = frame << 32 | fence; w[3] = r->size; st = 0; }                      // (not aligned: a copy of its bytes)
        else { w[1] = g; w[2] = r->addr; w[3] = r->size; }
        break; }
    case VKA_R_C1: w[1] = 3; w[2] = (uint64_t)sh; break;
    case VKA_R_SUPPORT: w[1] = 4; if (SH[sh].alpha) { w[2] = aref; st = 0; } break;
    case VKA_R_DRV: w[1] = 5; w[2] = drv; st = 0; break;
    case VKA_R_TEX: case VKA_R_IMG: case VKA_R_TBUF:
        w[1] = S[r->sid]; w[3] = 1;
        if (r->tid) { int im = T[r->tid].im, t = target(im); w[2] = (uint64_t)IH[im] << 16 | (uint64_t)T[r->tid].cls << 12 | (uint64_t)r->dim << 2 | (uint64_t)t; if (stamp) IS[im] = frame << 32 | fence; if (t) st = 0; }
        break;
    default: break;
    }
    if (stays) *stays = st;
}
static void one(int st, int sh, int i, uint32_t k, vksg_memo *m) {
    int stays; build(&R[st][i], sh, 1, W[k], &stays); n_made++;
    if (drop != D_BUILT) vksg_set(&built, k);
    if (m) { if (stays) vksg_unset(&m->redo, (uint32_t)i); else vksg_set(&m->redo, (uint32_t)i); }
}
static uint64_t token(void) {
    uint64_t x[6] = {frame, fence, reg, tgen, pass, mgen};
    if (drop >= D_T_FRAME) x[drop - D_T_FRAME] = 0;
    if (!tokn || memcmp(x, tokx, sizeof x)) { memcpy(tokx, x, sizeof x); tokn++; }
    return tokn;
}
static int facts(int st) {   // vka_draw.c stage_facts
    vksg_memo *m = &M[st]; vka_res *r = R[st]; uint32_t rg = reg, tg = tgen;
    if (m->other) return 0;
    if (drop == D_VER) m->reg = rg;
    if (drop == D_TGEN) m->tgen = tg;
    if (vksg_facts_ok(m, rg, tg, TV)) { n_facts++; return 1; }
    m->nt = 0;
    for (int i = 0; i < m->n; i++) {
        if ((r[i].what != VKA_R_TEX && r[i].what != VKA_R_IMG) || !r[i].tid) continue;
        if (r[i].what != VKA_R_TEX || m->nt == VKSG_NTEX || !T[r[i].tid].made) return 0;
        m->t[m->nt++] = (vksg_tex){r[i].tid, atomic_load(&TV[r[i].tid]), &IH[T[r[i].tid].im]};
    }
    uint64_t um, sm; masks(st, r, m->dim0, m->n, &um, &sm);
    vksg_retype(m, r, (uint64_t)st * LO, um, sm);
    m->facts = 1; m->reg = rg; m->tgen = tg; m->inp = VKSG_ASK;
    return 1;
}
static int in_pass(int st) {   // vka_draw.c stage_reads_pass
    vksg_memo *m = &M[st];
    if (drop == D_INP && !(m->inp & VKSG_ASK)) m->pass = pass;
    if ((m->inp & VKSG_ASK) || m->pass != pass) { m->inp = 0; m->pass = pass; for (int i = 0; i < m->nt; i++) m->inp |= (uint8_t)target((int)((const uint32_t *)m->t[i].im - IH)); }
    return m->inp;
}
static int put(int st, int sh, uint64_t tok, int fail) {   // vka_draw.c stage_put
    vksg_memo *m = &M[st]; const vka_res *r = R[st]; uint32_t k0 = wn; vksg_bits todo;
    if (drop != D_DROP_OWN) vksg_drop(M, NST, st, k0, k0 + (uint32_t)m->n);
    if (drop == D_K0) m->k0 = k0;
    if (drop == D_CHG) memset(&m->chg, 0, sizeof m->chg);
    if (drop == D_REDO) memset(&m->redo, 0, sizeof m->redo);
    if (vksg_block(m, k0, tok, &todo)) {
        n_kept++;
        if (drop != D_OVERLAP) for (int i = 0; i < m->n; i++) if (r[i].what == VKA_R_BUF && r[i].desc == 6 && overlaps(r[i].addr, W[k0 + (uint32_t)i][3])) vksg_set(&todo, (uint32_t)i);
    }
    for (int i = 0; i < m->n; i++) if (vksg_has(&todo, (uint32_t)i)) { if (i == fail) return 0; one(st, sh, i, k0 + (uint32_t)i, m); }
    vksg_made(m, k0, tok); wn += (uint32_t)m->n;
    return 1;
}
static void other(uint32_t k) { if (drop != D_DROP) vksg_drop(M, NST, -1, k, k + 1); if (drop != D_BUILT) vksg_set(&built, k); W[k][0] = 1ull << 48 | k; W[k][1] = rnd(); W[k][2] = W[k][3] = 7; }   // (another writer of place k)
static void words(const void *ctx, uint32_t k, uint64_t w[4]) { (void)ctx; memcpy(w, W[k], 32); }
static void new_pass(void) { pass++; fb[0] = pick(3) ? pick(NIM) : -1; fb[1] = pick(3) ? pick(NIM) : -1; if (fb[1] == fb[0]) fb[1] = -1; }

static int draw(const int sh[NST], int on, int fail) {   // 0, or where it went wrong
    int n[NST], q[NST]; char why[120];
    for (int st = 0; st < NST; st++) {
        n[st] = q[st] = 0; if (sh[st] < 0) continue;
        const shader *s = &SH[sh[st]]; vksg_memo *m = &M[st]; int pool = 0, fpool = 0;
        if (on) {
            const void *psh = s; uint64_t stx = ST[st]; uint32_t en = env; int f0 = m->facts && m->sh == s;
            if (m->sh) {
                if (drop == D_SHADER) psh = m->sh;
                if (drop == D_STEX) stx = m->s_tex;
                if (drop == D_ENV) en = m->env;
                if (drop == D_BUFS) m->nb = 0;
                if (drop == D_REWALK) m->rewalk = 0;
            }
            if (m->sh == s && m->s_tex == stx && m->env == en && !m->rewalk) n_same++;
            n[st] = vksg_walk(m, psh, stx, en, &B, st, &s->e, s->b, s->align, 16, rd, NULL, R[st], tmp, &pool, why, sizeof why);
            if (drop == D_FACTS && f0 && m->sh) m->facts = 1;
            if (n[st] >= 0) { q[st] = facts(st); if (!q[st]) { if (drop == D_GIVE) vksg_forget(m); else vksg_give(m, R[st]); } }
        } else { vksg_forget(m); n[st] = vka_walk(&B, st, &s->e, s->b, s->align, 16, rd, NULL, R[st], VKSG_MAX, &pool, why, sizeof why); }
        int fn = vka_walk(&B, st, &s->e, s->b, s->align, 16, rd, NULL, F[st], VKSG_MAX, &fpool, why, sizeof why);
        if (fn != n[st] || (fn >= 0 && fpool != pool)) return 1;
        for (int i = 0; i < fn; i++) {
            const vka_res *a = &R[st][i], *b = &F[st][i];
            if (a->what != b->what || a->desc != b->desc || a->flags != b->flags || a->binding != b->binding || a->elem != b->elem || a->bank != b->bank || a->tid != b->tid || a->sid != b->sid
                || a->addr != b->addr || a->size != b->size || (!q[st] && a->dim != b->dim)) return 2;
        }
    }
    for (int st = 0; st < NST; st++) for (int i = 0; i < n[st]; i++) {   // images first used are made (vka_draw.c make_images)
        const vka_res *x = &F[st][i]; if (!x->tid || T[x->tid].made) continue;
        if (q[st]) return 3;
        T[x->tid].made = 1; if (!pick(3)) { IH[pick(NIM)] = ++hnds; tgen++; }
    }
    if (!pick(8)) new_pass();
    for (int st = 0; st < NST; st++) if (n[st] > 0) {   // the integer views, and the open pass's targets it reads
        uint64_t um, sm; int in = 0;
        masks(st, F[st], NULL, n[st], &um, &sm); retype(st, F[st], n[st], um, sm);
        if (q[st]) {
            if (M[st].um != um || M[st].sm != sm) return 4;
            for (int i = 0; i < n[st]; i++) if (F[st][i].tid) in |= target(T[F[st][i].tid].im);
            if (M[st].tgen == tgen && in_pass(st) != in) return 5;
            int wr = 0; for (int i = 0; i < n[st]; i++) wr |= F[st][i].flags & DMSH_VK_BF_RW;
            if (!wr != !M[st].wr) return 6;
        } else { masks(st, R[st], NULL, n[st], &um, &sm); retype(st, R[st], n[st], um, sm); }
        for (int i = 0; i < n[st]; i++) if (R[st][i].dim != F[st][i].dim) return 7;
    }
    wn = 0; uint64_t tok = token();
    for (int st = 0; st < NST; st++) {
        if (sh[st] < 0) continue;
        if (n[st] < 0) return 0;   // (refused: the draw is skipped)
        if (q[st]) { if (!put(st, sh[st], tok, fail)) return 0; continue; }
        if (drop != D_DROP) vksg_drop(M, NST, -1, wn, wn + (uint32_t)n[st]);
        for (int i = 0; i < n[st]; i++) { if (i == fail) return 0; one(st, sh[st], i, wn++, NULL); }
    }
    uint32_t k = 0;
    for (int st = 0; st < NST; st++) for (int i = 0; i < n[st]; i++, k++) {
        uint64_t w[4]; build(&F[st][i], sh[st], 0, w, NULL);
        if (memcmp(w, W[k], sizeof w)) return 8;
        if (F[st][i].tid && IS[T[F[st][i].tid].im] != (frame << 32 | fence)) return 9;
    }
    if (!pick(10)) other(wn++);   // the claim words, a mesh draw's arena: after the shaders' own
    uint32_t lay = (uint32_t)(sh[0] + 1) | (uint32_t)(sh[1] + 1) << 8 | (uint32_t)(sh[2] + 1) << 16;
    if (last_n == wn && last_lay == lay && wn) {   // the push (vka_draw.c push_same)
        uint16_t out[VKSG_MAX]; int moved = 0, mv = 0; memcpy(prev, last, sizeof prev);
        uint32_t c = vksg_push(last, &built, wn, words, NULL, out, &moved), j = 0;
        for (uint32_t i = 0; i < wn; i++) if (memcmp(prev + 4 * (size_t)i, W[i], 32)) { if (j >= c || out[j] != i) return 10; j++; mv |= prev[4 * (size_t)i] != W[i][0]; }
        if (j != c || mv != moved) return 11;
        n_delta++;
    } else { memcpy(last, W, 32 * (size_t)wn); vksg_clear(&built, wn); }
    if (memcmp(last, W, 32 * (size_t)wn)) return 12;
    last_n = wn; last_lay = lay;
    if (!pick(15) && wn) other((uint32_t)pick((int)wn));   // an instanced start's window, written into the set after its push
    return 0;
}
static int run(int d, int steps, int *where) {   // the first step that went wrong, -1 none
    static const uint8_t cat[NSH] = {0, 0, 0, 1, 0, 2, 3, 1, 0};
    rng = 88172645463325252ull; drop = d; memset(M, 0, sizeof M); memset(W, 0, sizeof W); memset(last, 0, sizeof last); memset(&built, 0, sizeof built); memset(&B, 0, sizeof B);
    last_n = last_lay = 0; tokn = 0; hnds = 100; reg = tgen = pass = 1; env = 2; fb[0] = fb[1] = -1; frame = fence = mgen = 1; drv = sbq = aref = 0; upd_lo = upd_hi = upd_seq = 0;
    stamps = 0; n_same = n_facts = n_kept = n_made = n_delta = 0; vka_texu_elem = 1;
    for (int i = 0; i < NSH; i++) {
        shader *s = &SH[i]; memset(s, 0, sizeof *s); s->align = cat[i] == 3 ? 0 : 64; s->alpha = !pick(2); s->e.bind_count = (uint16_t)(NBI - pick(4));
        for (int k = 0; k < s->e.bind_count; k++) s->b[k] = make_bind(i % NST, k, cat[i]);
        if (!pick(3)) { dmsh_vk_bind *p = &s->b[pick(s->e.bind_count)]; p->set = DMSH_VK_SET_POOL; p->kind = DMSH_VK_KIND_TEX_POOL; }
    }
    for (int i = 0; i < NMEM; i++) mem[i] = handle();
    for (int i = 0; i < NID; i++) { T[i].im = pick(NIM); T[i].cls = pick(3) ? 0 : pick(3); T[i].made = 1; atomic_store(&TV[i], 1); }
    for (int i = 0; i < NSID; i++) S[i] = (uint32_t)i + 50;
    for (int i = 0; i < NIM; i++) { IH[i] = ++hnds; IS[i] = 0; }
    for (int i = 0; i < NSEG; i++) G[i] = ++hnds;
    for (int st = 0; st < NST; st++) { ST[st] = ++stamps; for (int i = 0; i < NSLOT; i++) { B.ubo[st][i] = range(); B.ssbo[st][i] = range(); B.tex[st][i] = handle(); B.samp[st][i] = handle(); B.img[st][i] = handle(); } }
    int sh[NST] = {0, 1, 2};
    for (int step = 0; step < steps; step++) {
        for (int ev = pick(3); ev > 0; ev--) switch (pick(30)) {   // what happens between two draws
        case 0: case 1: case 2: case 3: case 4: B.ubo[pick(NST)][pick(NSLOT)] = range(); break;
        case 5: B.ssbo[pick(NST)][pick(NSLOT)] = range(); break;
        case 6: case 7: case 8: { int st = pick(NST); B.tex[st][pick(NSLOT)] = handle(); ST[st] = ++stamps; break; }
        case 9: { int st = pick(NST); B.samp[st][pick(NSLOT)] = handle(); ST[st] = ++stamps; break; }
        case 10: { int st = pick(NST); B.img[st][pick(NSLOT)] = handle(); ST[st] = ++stamps; break; }
        case 11: case 12: { int i = 1 + pick(NID - 1); T[i].im = pick(NIM); T[i].cls = pick(3) ? 0 : pick(3); T[i].made = pick(4) != 0; atomic_fetch_add(&TV[i], 1); reg++; break; }   // registered again
        case 13: S[1 + pick(NSID - 1)] = (uint32_t)pick(40) + 60; reg++; break;
        case 14: { int im = pick(NIM); IH[im] = ++hnds; tgen++; if (!pick(3)) for (int i = 1; i < NID; i++) if (T[i].im == im) T[i].made = 0; break; }   // swapped in place, or gone: made again when next used
        case 15: case 16: new_pass(); break;
        case 17: frame++; break;
        case 18: fence++; break;
        case 19: G[pick(NSEG)] = ++hnds; mgen++; break;
        case 20: upd_lo = 0x100000 + ((uint64_t)pick(NSEG) << 16) + ((uint64_t)pick(6) << 8); upd_hi = upd_lo + 0x80; upd_seq++; break;   // an inline update deferred
        case 21: case 22: upd_lo = upd_hi = 0; break;                                    // made
        case 23: mem[pick(NMEM)] = handle(); break;
        case 24: drv++; break;
        case 25: sbq++; aref++; break;
        case 26: env += 1 + (uint32_t)pick(2); vka_texu_elem = !(env >> 1 & 1); break;
        case 27: last_n = 0; break;                                                      // a new command buffer: nothing is pushed in it
        case 28: { uint32_t n = (uint32_t)(1 + pick(12)); for (uint32_t k = 0; k < n; k++) other(k); break; }   // a dispatch's set in the same places
        default: break;
        }
        if (!pick(3)) { int st = pick(NST); sh[st] = st + NST * pick(3); if (st && !pick(6)) sh[st] = -1; }
        int e = draw(sh, pick(60) != 0, pick(30) ? -1 : pick(NBI));
        if (e) { *where = e; return step; }
    }
    return -1;
}

int main(void) {
    int fails = 0, where = 0, at = run(D_NONE, 200000, &where);
    { uint32_t since = 0; int n = 0; for (int i = 0; i < 10 * VKSG_CHECK; i++) n += vksg_turn(&since);   // the draws compared while the memo is on
      if (n != 10 || since) { fails++; printf("FAIL: %d of %d draws compared\n", n, 10 * VKSG_CHECK); } }
    if (at >= 0) { fails++; printf("FAIL: step %d: check %d\n", at, where); }
    printf("t_android_stagememo: lists kept %llu, facts kept %llu, blocks kept %llu, descriptors built %llu, partial pushes %llu\n", (unsigned long long)n_same, (unsigned long long)n_facts,
           (unsigned long long)n_kept, (unsigned long long)n_made, (unsigned long long)n_delta);
    if (at < 0 && (n_same < 50000 || n_facts < 50000 || n_kept < 50000 || n_delta < 20000)) { fails++; printf("FAIL: hardly anything was kept\n"); }
    for (int d = D_NONE + 1; d < D_N; d++) if (run(d, 200000, &where) < 0) { fails++; printf("FAIL: without '%s' nothing went wrong: the model does not reach it\n", dname[d]); }
    printf("t_android_stagememo: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
