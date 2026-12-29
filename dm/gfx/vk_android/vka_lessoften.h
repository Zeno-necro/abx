// Parts of the game's picture drawn less often than every frame (Android; vka_lessoften.c), free of Vulkan: dm/host/tests/t_android_lessoften.c runs it over made-up frames.
// The replay notes what each frame binds to draw into (lo_rt), and at the frame's end two things are looked for in that order of work, by their structure alone:
//  - the second small view (lo_mini_find, DM_VK_MINIVIEW_EVERY): after the last heavy pass of the main view, a square or nearly square colour + depth pair, no square power of two
//    and well under the main view's height, that takes at least LO_HEAVY draws, and at its end a finished picture of about its size, drawn alone in a pass of a few draws. Mario
//    Kart World draws the whole scene again that way (292x292 beside 1280x720, finished into 294x294; 192x196 beside 848x480, finished into 195x196: each side takes its own
//    scale and is rounded down to a multiple of four) and pastes that picture on the frame;
//  - the environment probe (lo_probe_find, DM_VK_PROBE_CYCLE): before the main view, a square power-of-two colour + depth pass with its blur chain (passes into four or more
//    targets, at three or more sizes): one unbroken run of small square targets.
// Each is left out of a frame only as a whole, only into targets nothing outside it draws or copies into (a target shared with anything else keeps all its passes), and only
// after the same targets came for LO_ARM frames in a row; what it drew last stays in the images, each of which has memory of its own (vka_tex.c). When the search fails in one
// frame, the next one is drawn in full and the counting starts again.
#ifndef VKA_LESSOFTEN_H
#define VKA_LESSOFTEN_H
#include <stdint.h>
#include <string.h>

enum { LO_TG = 256, LO_EV = 640, LO_RT = 9, LO_SET = 96 };   // targets and events of a frame, targets of one event, targets of one part left out
enum { LO_HEAVY = 100, LO_ARM = 8, LO_OUT_DRAWS = 4 };       // draws that make a pass a whole scene; frames in a row before anything is left out; draws the finishing pass may have
enum { LO_B_QUERY = 1, LO_B_WRITES = 2 };                    // lo_ev.bad: an occlusion query counts some of its draws; its draws write memory
enum { LO_OK, LO_W_OVER, LO_W_NOMAIN, LO_W_NOVIEW, LO_W_NOOUT, LO_W_SHARED, LO_W_QUERY, LO_W_WRITES, LO_W_COMPUTE, LO_W_BIG, LO_W_N };
static inline const char *lo_why(int w) {
    static const char *const s[LO_W_N] = {"found", "the frame binds more targets than are followed", "no main view (a colour and depth pair with a hundred draws)", "not drawn in these frames",
        "no finished picture at its end", "its targets are also drawn or copied outside it", "occlusion queries count its draws", "its draws write memory",
        "compute works on its targets", "it has too many targets"};
    return w >= 0 && w < LO_W_N ? s[w] : "?";
}

// A texture drawn or copied into. grp: textures that may stand for one image (lo_alias) have one group number, and are taken as one everywhere below
typedef struct { uint64_t id, mem, size; uint32_t w, h; int32_t fmt; uint8_t r11, level, compute; uint16_t grp; } lo_tgt;   // w, h: level 0; level: the one bound (read by lo_rt alone); fmt: the texture's own; r11: bound as an R11G11B10 float; compute: a dispatch wrote it
typedef struct { uint16_t t[LO_RT]; uint8_t n, depth, copy, bad; int src; uint32_t draws, disp, w; uint64_t view; } lo_ev;   // w: the width of the level bound of t[0]; t: lo_frame.t, colours, then (depth) the depth buffer; copy: 1 a copy, 2 a clear command (the caller marks it), into t[0] (n 0: into a buffer) from src (-1: not a target); disp: dispatches of the frame before it
typedef struct { lo_tgt t[LO_TG]; lo_ev e[LO_EV]; int nt, ne, over, query; uint32_t disp; } lo_frame;   // query: the events there were at the last samples-passed report or reset (-2: none yet)
static inline void lo_frame_reset(lo_frame *f) { f->nt = f->ne = f->over = 0; f->query = -2; f->disp = 0; }

// A samples-passed counter is reported or reset. The counter runs on, so a game tests a draw with two of these around it: when all the work since the one before lies in one
// event, that event's draws are the test. More events than one between two of them are the way from one test to the next
static inline void lo_query(lo_frame *f, int report) {
    if (report && f->ne && f->query >= f->ne - 1) f->e[f->ne - 1].bad |= LO_B_QUERY;
    f->query = f->ne;
}

static inline uint32_t lo_level(uint32_t v, unsigned k) { v >>= k; return v ? v : 1; }
// Whether a and b may be one image in vka_tex.c: one texture, one storage and size (same_shape), or a mip level of the other's storage (level children)
static inline int lo_alias(const lo_tgt *a, const lo_tgt *b) {
    if (a->id == b->id) return 1;
    if (a->mem >= b->mem + b->size || b->mem >= a->mem + a->size) return 0;
    if (a->w == b->w && a->h == b->h) return 1;
    if (a->fmt != b->fmt) return 0;
    for (unsigned k = 1; k < 15; k++)
        if ((lo_level(a->w, k) == b->w && lo_level(a->h, k) == b->h) || (lo_level(b->w, k) == a->w && lo_level(b->h, k) == a->h)) return 1;
    return 0;
}
static inline int lo_known(const lo_frame *f, uint64_t id) { for (int i = 0; i < f->nt; i++) if (f->t[i].id == id) return i; return -1; }
static inline int lo_target(lo_frame *f, const lo_tgt *in) {   // its place in f->t; -1: no room left
    int i = lo_known(f, in->id);
    if (i >= 0) return i;
    if (f->nt == LO_TG) { f->over = 1; return -1; }
    i = f->nt++;
    f->t[i] = *in; f->t[i].compute = 0; f->t[i].grp = (uint16_t)i;
    for (int j = 0; j < i; j++) {
        uint16_t a = f->t[j].grp, b = f->t[i].grp;
        if (a == b || !lo_alias(&f->t[j], &f->t[i])) continue;
        uint16_t lo = a < b ? a : b, hi = a < b ? b : a;
        for (int k = 0; k <= i; k++) if (f->t[k].grp == hi) f->t[k].grp = lo;
    }
    return i;
}
static inline lo_ev *lo_new(lo_frame *f, const lo_ev *e) {
    if (f->ne == LO_EV) { f->over = 1; return NULL; }
    f->e[f->ne] = *e;
    return &f->e[f->ne++];
}
// Work into the bound targets in[0..n) (depth: the last one is the depth buffer; view: a hash of their levels and layers): the last event when it has the same ones, else a new
// one. NULL: no room left (the frame is not used)
static inline lo_ev *lo_rt(lo_frame *f, const lo_tgt *in, int n, int depth, uint64_t view) {
    lo_ev e; memset(&e, 0, sizeof e);
    if (n < 1 || n > LO_RT) return NULL;
    for (int i = 0; i < n; i++) { int k = lo_target(f, &in[i]); if (k < 0) return NULL; e.t[i] = (uint16_t)k; }
    e.n = (uint8_t)n; e.depth = depth != 0; e.src = -1; e.view = view; e.disp = f->disp; e.w = lo_level(in[0].w, in[0].level);
    if (f->ne) { lo_ev *l = &f->e[f->ne - 1]; if (!l->copy && l->n == e.n && l->depth == e.depth && l->view == view && !memcmp(l->t, e.t, sizeof e.t)) return l; }
    return lo_new(f, &e);
}
static inline lo_ev *lo_copy(lo_frame *f, const lo_tgt *dst, uint64_t src) {   // a copy into dst (NULL: a buffer) from texture src (0: a buffer)
    lo_ev e; memset(&e, 0, sizeof e);
    if (dst) { int k = lo_target(f, dst); if (k < 0) return NULL; e.t[0] = (uint16_t)k; e.n = 1; }
    e.copy = 1; e.src = src ? lo_known(f, src) : -1; e.disp = f->disp;
    return lo_new(f, &e);
}
static inline void lo_compute(lo_frame *f, uint64_t id, uint64_t mem) { for (int i = 0; i < f->nt; i++) if (f->t[i].id == id || (mem && f->t[i].mem == mem)) f->t[i].compute = 1; }   // a dispatch writes that image

// ---------- What a frame holds ----------
typedef struct {
    uint64_t id[LO_SET], mem[LO_SET]; int n;         // the targets only this part draws into: work into them alone may be left out
    uint64_t main, colour, zbuf, out, outmem;        // the main view's colour, this part's own pair, and the small view's finished picture
    uint32_t main_w, main_h, side, side_h, out_side, out_h, draws, events;   // side x side_h: the view; out_side x out_h: its finished picture
    uint64_t targets, order;                         // hashes: its targets in their order, and those with the levels and layers bound
} lo_plan;
static inline int lo_square(const lo_tgt *t) { return t->w && t->w == t->h; }
static inline int lo_pow2(uint32_t v) { return v && !(v & (v - 1)); }
static inline int lo_near(const lo_tgt *t, uint32_t part) {   // square, or its sides no further apart than the longer one / part
    uint32_t a = t->w > t->h ? t->w : t->h, b = t->w > t->h ? t->h : t->w;
    return b && (uint64_t)(a - b) * part <= a;
}
static inline uint64_t lo_mix(uint64_t h, uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); h *= 0xff51afd7ed558ccdull; return h ^ (h >> 33); }
static inline int lo_pair(const lo_frame *f, const lo_ev *e) { return !e->copy && e->depth && e->n >= 2 && e->draws && f->t[e->t[0]].r11; }   // draws into R11G11B10 colour with a depth buffer
// The main view: of the pairs that are not square and take LO_HEAVY draws in the frame, the one with the most pixels. Its colour's place in f->t; -1: none
static inline int lo_main(const lo_frame *f) {
    uint32_t sum[LO_TG]; int best = -1;
    memset(sum, 0, sizeof sum);
    for (int i = 0; i < f->ne; i++) if (lo_pair(f, &f->e[i])) sum[f->e[i].t[0]] += f->e[i].draws;
    for (int i = 0; i < f->nt; i++) {
        if (sum[i] < LO_HEAVY || lo_square(&f->t[i])) continue;
        if (best < 0 || (uint64_t)f->t[i].w * f->t[i].h > (uint64_t)f->t[best].w * f->t[best].h) best = i;
    }
    return best;
}
static inline uint32_t lo_drawn(const lo_frame *f, uint64_t id) {   // draws into colour target id with a depth buffer so far
    uint32_t n = 0;
    for (int i = 0; i < f->ne; i++) if (lo_pair(f, &f->e[i]) && f->t[f->e[i].t[0]].id == id) n += f->e[i].draws;
    return n;
}
// Events a to b left out into the targets of the groups in[]: the reasons against it, and the plan's list and sums. only: a group number + 1, the one target no dispatch may
// write (the small view's finished picture, all that is read outside it: a dispatch that repeats over its other targets changes nothing before the next drawn frame); 0: none may
static inline int lo_fill(const lo_frame *f, int a, int b, const uint8_t *in, int only, lo_plan *p) {
    int bad = 0;
    for (int i = a; i <= b; i++) {
        const lo_ev *e = &f->e[i]; int all = e->n > 0; uint64_t ids = 0;
        for (int k = 0; k < e->n; k++) { all &= in[f->t[e->t[k]].grp]; ids = lo_mix(ids, f->t[e->t[k]].id); }
        if (!all) continue;
        bad |= e->bad; p->draws += e->draws; p->events++;
        p->targets = lo_mix(p->targets, ids + e->n); p->order = lo_mix(p->order, ids ^ lo_mix(e->view, e->n));
    }
    if (bad & LO_B_WRITES) return LO_W_WRITES;
    if (bad & LO_B_QUERY) return LO_W_QUERY;
    for (int i = 0; i < f->nt; i++) {
        if (!in[f->t[i].grp]) continue;
        if (f->t[i].compute && (!only || f->t[i].grp == only - 1)) return LO_W_COMPUTE;
        if (p->n == LO_SET) return LO_W_BIG;
        p->mem[p->n] = f->t[i].mem; p->id[p->n++] = f->t[i].id;
    }
    return LO_OK;
}
static inline int lo_mini_find(const lo_frame *f, lo_plan *p) {
    memset(p, 0, sizeof *p);
    if (f->over) return LO_W_OVER;
    int m = lo_main(f), at = -1, s = -1, last = -1, o = -1;
    if (m < 0) return LO_W_NOMAIN;
    p->main = f->t[m].id; p->main_w = f->t[m].w; p->main_h = f->t[m].h;
    for (int i = 0; i < f->ne; i++) if (lo_pair(f, &f->e[i]) && f->e[i].t[0] == m && (at < 0 || f->e[i].draws >= LO_HEAVY)) at = i;   // the main view's last heavy pass
    for (int i = at + 1; i < f->ne && s < 0; i++) {
        const lo_ev *e = &f->e[i]; const lo_tgt *t = &f->t[e->t[0]];
        if (lo_pair(f, e) && e->n == 2 && lo_near(t, 8) && !(lo_square(t) && lo_pow2(t->w)) && t->w >= 96 && t->h >= 96 && (uint64_t)t->w * 5 <= (uint64_t)p->main_h * 3 &&
            (uint64_t)t->h * 5 <= (uint64_t)p->main_h * 3 && f->t[e->t[1]].w == t->w && f->t[e->t[1]].h == t->h) s = i;
    }
    if (s < 0) return LO_W_NOVIEW;
    int c = f->e[s].t[0], z = f->e[s].t[1]; uint32_t draws = 0;
    p->side = f->t[c].w; p->side_h = f->t[c].h; p->colour = f->t[c].id; p->zbuf = f->t[z].id;
    for (int i = s; i < f->ne; i++) if (lo_pair(f, &f->e[i]) && f->e[i].t[0] == c && f->e[i].t[1] == z) { last = i; draws += f->e[i].draws; }
    if (draws < LO_HEAVY) return LO_W_NOVIEW;
    for (int i = last + 1; i < f->ne; i++) {
        const lo_ev *e = &f->e[i]; const lo_tgt *t = &f->t[e->t[0]];
        if (!e->copy && e->n == 1 && !e->depth && e->draws && e->draws <= LO_OUT_DRAWS && t->r11 && lo_near(t, 8) && t->w >= p->side && t->w <= p->side + p->side / 8 &&
            t->h >= p->side_h && t->h <= p->side_h + p->side_h / 8 && t->grp != f->t[c].grp) o = i;
    }
    if (o < 0) return LO_W_NOOUT;
    int og = f->t[f->e[o].t[0]].grp;
    p->out = f->t[f->e[o].t[0]].id; p->outmem = f->t[f->e[o].t[0]].mem; p->out_side = f->t[f->e[o].t[0]].w; p->out_h = f->t[f->e[o].t[0]].h;
    // Its targets: the square and nearly square ones (a helper's sides are rounded up to eight or so at each step: 48x56 of 192x196) no larger than its finished picture that
    // nothing before its first pass or after its last one draws or copies into
    uint8_t in[LO_TG], no[LO_TG]; memset(in, 0, sizeof in); memset(no, 0, sizeof no);
    for (int i = 0; i < f->ne; i++) {
        const lo_ev *e = &f->e[i];
        if (i > at && i < s && e->n && !e->draws && e->copy != 1) {   // its own pair cleared between the main view and its first pass: left out with it (lo_mini_pre), so the pair keeps its last picture
            int own = 1;
            for (int k = 0; k < e->n; k++) own &= f->t[e->t[k]].grp == f->t[c].grp || f->t[e->t[k]].grp == f->t[z].grp;
            if (own) continue;
        }
        for (int k = 0; k < e->n; k++) {
            const lo_tgt *t = &f->t[e->t[k]];
            if (i >= s && i <= o && lo_near(t, 4) && t->w <= p->out_side && t->h <= p->out_h) in[t->grp] = 1; else no[t->grp] = 1;
            if (i != o && t->grp == og) return LO_W_NOOUT;   // (its finished picture has one pass)
        }
    }
    for (int i = 0; i < LO_TG; i++) if (no[i]) in[i] = 0;
    for (int again = 1; again;) {   // a pass into some of them and something else besides is drawn, so all its targets are the frame's
        again = 0;
        for (int i = s; i <= o; i++) {
            const lo_ev *e = &f->e[i]; int some = 0, all = 1;
            for (int k = 0; k < e->n; k++) { int v = in[f->t[e->t[k]].grp]; some |= v; all &= v; }
            if (some && !all) { again = 1; for (int k = 0; k < e->n; k++) in[f->t[e->t[k]].grp] = 0; }
        }
    }
    if (!in[f->t[c].grp] || !in[f->t[z].grp] || !in[og]) return LO_W_SHARED;
    return lo_fill(f, s, o, in, og + 1, p);
}
static inline int lo_probe_ev(const lo_frame *f, const lo_ev *e, uint32_t side) {   // draws into small square targets, a power of two each
    if (e->copy || !e->n) return 0;
    for (int k = 0; k < e->n; k++) { const lo_tgt *t = &f->t[e->t[k]]; if (!lo_square(t) || !lo_pow2(t->w) || t->w > side) return 0; }
    return 1;
}
static inline int lo_probe_find(const lo_frame *f, lo_plan *p) {
    memset(p, 0, sizeof *p);
    if (f->over) return LO_W_OVER;
    int m = lo_main(f), at = -1, s = -1;
    if (m < 0) return LO_W_NOMAIN;
    p->main = f->t[m].id; p->main_w = f->t[m].w; p->main_h = f->t[m].h;
    for (int i = 0; i < f->ne && at < 0; i++) if (!f->e[i].copy && f->e[i].n && f->e[i].t[0] == m) at = i;   // the main view's first pass
    for (int i = 0; i < at && s < 0; i++) {
        const lo_ev *e = &f->e[i]; const lo_tgt *t = &f->t[e->t[0]];
        if (lo_pair(f, e) && e->draws >= 8 && lo_square(t) && lo_pow2(t->w) && t->w >= 32 && t->w <= 256) s = i;
    }
    if (s < 0) return LO_W_NOVIEW;
    p->side = p->side_h = p->out_side = p->out_h = f->t[f->e[s].t[0]].w; p->colour = f->t[f->e[s].t[0]].id; p->zbuf = f->t[f->e[s].t[f->e[s].n - 1]].id;
    int a = s, b = s; uint32_t sizes = 0; int nsizes = 0;
    while (a > 0 && lo_probe_ev(f, &f->e[a - 1], p->side)) a--;
    while (b + 1 < at && lo_probe_ev(f, &f->e[b + 1], p->side)) b++;
    while (!f->t[f->e[a].t[0]].r11) a++;   // (small targets of another kind at its ends are not its own; its scene pass is r11, so both loops end there at the latest)
    while (!f->t[f->e[b].t[0]].r11) b--;
    for (int i = a; i <= b; i++) if (f->e[i].n >= 4 && !f->e[i].depth && f->t[f->e[i].t[0]].r11) sizes |= f->e[i].w;   // (powers of two: one bit a size)
    for (; sizes; sizes &= sizes - 1) nsizes++;
    if (nsizes < 3) return LO_W_NOVIEW;   // no blur chain: some other small picture
    uint8_t in[LO_TG]; memset(in, 0, sizeof in);
    for (int i = a; i <= b; i++) for (int k = 0; k < f->e[i].n; k++) in[f->t[f->e[i].t[k]].grp] = 1;
    for (int i = 0; i < f->ne; i++) {
        const lo_ev *e = &f->e[i];
        if (i >= a && i <= b) continue;
        for (int k = 0; k < e->n; k++) if (in[f->t[e->t[k]].grp]) return LO_W_SHARED;
        if (e->src >= 0 && in[f->t[e->src].grp]) return LO_W_SHARED;   // (copied on, maybe to this frame's side of a cube: its last content is not that side's)
    }
    if (f->e[a].disp != (b + 1 < f->ne ? f->e[b + 1].disp : f->disp)) return LO_W_COMPUTE;   // a dispatch between its first pass and the next work after it may take its content on
    return lo_fill(f, a, b, in, 0, p);
}
static inline int lo_inside(const lo_plan *p, const lo_frame *f, const lo_ev *e) {   // e draws or copies into p's own targets alone
    for (int k = 0; k < e->n; k++) { int hit = 0; for (int i = 0; i < p->n && !hit; i++) hit = p->id[i] == f->t[e->t[k]].id; if (!hit) return 0; }
    return e->n > 0;
}

// ---------- Which frames leave it out ----------
enum { LO_K_NONE, LO_K_DRAWN, LO_K_LEFT };   // a frame's kind for the comparison: not there (or still counting), drawn while it could have been left out, left out
typedef struct { lo_plan p; int streak, left, win, drop, seen, why, moved, pre, again; uint64_t stamp; } lo_mini;   // pre: a clear of its pair was left out in this frame, so the rest of it is too; again: count anew from the next frame; left: frames left out since it was last drawn; win: 0 before its first pass, 1 in it, 2 after its finished picture; stamp: that picture's image when it was last drawn (vka_tex_serials_stamp)
static inline int lo_mini_opens(const lo_mini *m, const lo_frame *f, const lo_ev *e) {   // e is its first pass in a frame that may leave it out: lo_mini_open is next
    return !m->win && m->streak >= LO_ARM && !e->copy && e->depth && e->n == 2 && f->t[e->t[0]].id == m->p.colour && f->t[e->t[1]].id == m->p.zbuf && lo_drawn(f, m->p.main) >= LO_HEAVY;
}
// e, a clear, is one of its pair before its first pass, in a frame that will leave it out (stamp as in lo_mini_open)
static inline int lo_mini_pre(lo_mini *m, const lo_frame *f, const lo_ev *e, int every, uint64_t stamp) {
    if (m->win || m->streak < LO_ARM || m->left >= every - 1 || !stamp || stamp != m->stamp || !e->n || e->draws || e->copy == 1 || lo_drawn(f, m->p.main) < LO_HEAVY) return 0;
    for (int k = 0; k < e->n; k++) { uint64_t id = f->t[e->t[k]].id; if (id != m->p.colour && id != m->p.zbuf) return 0; }
    return m->pre = 1;
}
static inline void lo_mini_stop(lo_mini *m) { if (m->pre || (m->win && m->drop)) m->again = 1; else m->streak = m->drop = 0; }   // its finished picture is written by something else: drawn from now on, but what has begun to be left out stays whole
// How often it is drawn (DM_VK_MINIVIEW_EVERY up to DM_VK_MINIVIEW_MAX): every `lo`-th frame while there is room, one frame more, up to `hi`, each time the frames of the last
// LO_LOAD ones took more than nine tenths of the period in GPU or recording time (the frame rate hangs on the slower of the two), and one less when both took under
// three quarters. A step saves a sixth or a twelfth of what the view costs, far less than the room between the two marks: it does not swing to and fro
enum { LO_LOAD = 60 };
static inline int lo_every(int now, int lo, int hi, double gpu_ms, double rec_ms, double period_ms) {   // gpu_ms, rec_ms: means of the last frames (<= 0: not known)
    double t = gpu_ms > rec_ms ? gpu_ms : rec_ms;
    if (hi < lo) hi = lo;
    if (now < lo) now = lo;
    if (now > hi) now = hi;
    if (t <= 0 || period_ms <= 0) return now;
    if (t > period_ms * 0.9 && now < hi) return now + 1;
    if (t < period_ms * 0.75 && now > lo) return now - 1;
    return now;
}
static inline void lo_mini_open(lo_mini *m, int every, uint64_t stamp) { m->win = 1; m->drop = m->pre || (m->left < every - 1 && stamp && stamp == m->stamp); }   // stamp: its finished picture's image now
static inline int lo_mini_ev(lo_mini *m, const lo_frame *f, const lo_ev *e) {   // at each event, after lo_mini_open: 1 = its work is left out
    if (m->win != 1) return 0;
    int out = !e->copy && e->n == 1 && f->t[e->t[0]].id == m->p.out;
    if (m->seen && !out) { m->win = 2; return 0; }
    m->seen |= out;
    return m->drop && lo_inside(&m->p, f, e);
}
static inline int lo_mini_end(lo_mini *m, const lo_frame *f) {   // the frame is whole: its kind. The caller stamps the finished picture of a frame that drew it (every kind but LO_K_LEFT)
    lo_plan q; int left = m->win && m->drop, armed = m->streak >= LO_ARM;
    m->why = lo_mini_find(f, &q);
    int again = m->again; m->win = m->drop = m->seen = m->pre = m->again = 0;
    if (m->why || again) { m->streak = m->left = 0; m->stamp = 0; return LO_K_NONE; }
    int same = m->streak && q.main == m->p.main && q.colour == m->p.colour && q.zbuf == m->p.zbuf && q.out == m->p.out;
    if (m->streak && !same) m->moved++;
    m->streak = same ? m->streak + (m->streak < 1000) : 1;
    if (m->streak == LO_ARM) m->moved = 0;
    m->p = q;
    if (left) { m->left++; return LO_K_LEFT; }
    m->left = 0;
    return armed ? LO_K_DRAWN : LO_K_NONE;
}

// The probe's frames: a game may draw one side of its cube a frame, so it is drawn for whole rounds (on frames: a multiple of the period seen in the layers it binds, six or
// more, which also holds a round of six that only its shaders know) and then left alone for off frames: what is left is a state the game itself shows. on + off is odd and
// one more than twice on, so a longer round no one sees is not always cut at the same place
enum { LO_HIST = 64, LO_NEED = 36, LO_PMAX = 12, LO_NOORDER = 600 };
typedef struct { lo_plan p; uint64_t hist[LO_HIST]; int nh, per, on, off, c, drop, win, why, moved, dead; uint64_t stamp; } lo_probe;   // c: the frame's place in on + off; dead: LO_NOORDER frames without an order
static inline int lo_period(const uint64_t *hist, int nh) {   // the shortest period of the last frames' orders (hist: a ring of LO_HIST, nh put in so far); 0: none
    if (nh < LO_NEED) return 0;
    for (int p = 1; p <= LO_PMAX; p++) {
        int i = nh - (LO_NEED - LO_PMAX);
        while (i < nh && hist[i % LO_HIST] == hist[(i - p) % LO_HIST]) i++;
        if (i == nh) return p;
    }
    return 0;
}
static inline void lo_probe_again(lo_probe *q) { q->nh = q->per = q->c = q->drop = 0; q->stamp = 0; }
static inline int lo_probe_begin(lo_probe *q) { q->win = 0; q->drop = q->per && q->c >= q->on; return q->drop; }   // 1: this frame leaves it out, unless its images changed (the caller: lo_probe_again)
static inline int lo_probe_ev_out(lo_probe *q, const lo_frame *f, const lo_ev *e) {   // at each event: 1 = its work is left out
    if (!q->drop || q->win) return 0;
    if (!e->copy && e->n && f->t[e->t[0]].id == q->p.main) { q->win = 1; return 0; }   // (the main view begun: nothing after it)
    return lo_inside(&q->p, f, e);
}
static inline int lo_probe_end(lo_probe *q, const lo_frame *f) {   // the frame is whole: its kind
    lo_plan n; int kind = q->drop ? LO_K_LEFT : q->per ? LO_K_DRAWN : LO_K_NONE;
    q->why = lo_probe_find(f, &n);
    if (q->why) { lo_probe_again(q); return LO_K_NONE; }
    if (q->nh && (n.targets != q->p.targets || (q->per && n.order != q->hist[(q->nh - q->per) % LO_HIST]))) { q->moved++; lo_probe_again(q); }
    q->p = n;
    q->hist[q->nh % LO_HIST] = n.order; q->nh++;
    if (q->nh >= LO_HIST * 1024) q->nh -= LO_HIST * 512;   // (a multiple of the ring: the places stay)
    if (q->per) { q->c = (q->c + 1) % (q->on + q->off); if (!q->c) q->moved = 0; return kind; }   // (a whole turn went well)
    q->per = lo_period(q->hist, q->nh);
    if (q->per) { q->on = q->per; while (q->on < 6) q->on += q->per; q->off = q->on + 1; q->c = 0; }
    else if (q->nh >= LO_NOORDER) q->dead = 1;
    return kind;
}
#endif
