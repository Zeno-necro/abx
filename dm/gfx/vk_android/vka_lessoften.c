// Parts of the game's picture drawn less often than every frame (Android): the replay's side of vka_lessoften.h, where the parts and the rules are described.
//  DM_VK_MINIVIEW_EVERY=<n> (live; 2 with DM_PERF_EXP, else 0): a second small view of the whole scene (Mario Kart World's 292x292 one, on a phone 2-4 ms of GPU time and
//  500-1,300 draws a frame, 3-8 ms of recording) is drawn every n-th frame, and its finished picture stays in between. Its picture then moves at the frame rate / n.
//  DM_VK_MINIVIEW_MAX=<n> (live; 4 with DM_PERF_EXP and no DM_VK_MINIVIEW_EVERY set, else 0): while the frames take nearly the whole period, the view is drawn less often than
//  that, up to every n-th frame (lo_every), and as before once there is room again.
//  DM_VK_PROBE_CYCLE (live; default 0; with DM_PERF_EXP and nothing set, on while the small view is already drawn as seldom as DM_VK_MINIVIEW_MAX allows): the 64x64 environment probe and its blur chain (1-1.6 ms of GPU time, 50-150 draws, 31 passes) are drawn for whole rounds of
//  the cube, then left alone for as many frames and one more, so reflections follow the surroundings up to about half a second late.
// vka_exec.c exec asks vka_lo_op at every draw, clear and copy: 1 = the record is left out. That happens before anything of it is looked up, so a draw left out costs neither
// recording nor GPU time; it is not counted as a draw either (DM_VK_CHUNK's parts and the adaptive cut then see what is really recorded). State records, barriers, uniform
// updates and dispatches are replayed as ever: a dispatch over a part's kept targets gives what it gave before. Runs on the replay thread alone.
// What it saves is measured: in frames that could have left the part out and drew it, and in frames that left it out, the recording time and the GPU time. When neither is
// lower the switch turns itself off for the run and says so.
#if defined(__ANDROID__)
#include "vka.h"
#include "vka_lessoften.h"
#include <stdio.h>

int vka_lo_on;                                  // the records are followed (vka_exec.c)
static lo_frame F; static uint64_t g_lf;        // the frame being replayed, and its number
static uint64_t g_pid[LO_TG]; static int g_npid;   // the targets of the frame before it: a copy counts only into a target
static lo_ev *g_ev; static int g_rt_new = 1, g_left;   // the event the bound targets belong to (NULL: not followed); targets bound since; 0, or 1 + the part (enum) whose work this is and is left out
static lo_mini M; static lo_probe P;
enum { LP_MINI, LP_PROBE, LP_N };
static struct { double gpu, rec; int n, ng, every; } g_load;   // the frames since the last look at the load; how often the view is drawn now
static int g_every, g_cycle;                    // the switches as this frame uses them (0: off)
typedef struct { uint64_t n[3], ng[3], rec[3], draws; double gpu[3]; } lo_sum;   // by kind (LO_K_*): frames, frames with a GPU time, recording ns, GPU ms; draws left out
static lo_sum T[LP_N], T0[LP_N];                // since the start; at the last statistics line
static uint8_t g_kind[LP_N][64]; static uint64_t g_kf[64], g_rec0;   // each frame's kinds until its GPU time is in (g_kf: frame + 1); the recording time up to this frame
static uint8_t g_dead[LP_N], g_said[LP_N]; static uint32_t g_whys[LP_N]; static int g_since[LP_N][LO_W_N], g_nstat;   // turned off for the run; "found" said; the reasons against it said (bits) and how many frames each held
static const char *const k_name[LP_N] = {"second small view (DM_VK_MINIVIEW_EVERY)", "environment probe (DM_VK_PROBE_CYCLE)"};

static int tex_ok(const tex_t *t) { return t && t->magic == MAGIC('T', 'E', 'X', 0) && t->serial; }
static void tgt(const tex_t *t, const view_t *v, int hv, lo_tgt *o, uint64_t *view) {
    memset(o, 0, sizeof *o);
    o->id = t->serial; o->mem = (uint64_t)(uintptr_t)t->mem; o->size = t->L.size; o->w = t->d.width; o->h = t->d.height; o->fmt = t->d.format;
    o->r11 = (hv && v->set_format ? v->format : t->d.format) == NVN_FORMAT_R11G11B10F;
    o->level = hv && v->set_levels ? v->base_level : 0;
    *view = lo_mix(*view, hv && v->set_levels ? v->base_level + 1u : 0u);
    *view = lo_mix(*view, hv && v->set_layers ? (uint64_t)v->min_layer << 16 | v->nlayers : 0u);
}
static lo_ev *bound(const p_set_rt *rt) {   // the event of work into rt; NULL: not followed (no target, or one that is no texture any more)
    lo_tgt in[LO_RT]; int n = 0; uint64_t view = 1;
    for (int i = 0; i < rt->n && i < 8; i++) {
        if (!rt->color[i]) continue;
        if (!tex_ok(rt->color[i])) return NULL;
        tgt(rt->color[i], &rt->cview[i], rt->has_cview[i], &in[n++], &view);
    }
    if (rt->depth) { if (!tex_ok(rt->depth)) return NULL; tgt(rt->depth, &rt->dview, rt->has_dview, &in[n++], &view); }
    return n ? lo_rt(&F, in, n, rt->depth != NULL, view) : NULL;
}
static uint64_t mini_stamp(void);
static int g_timed;   // the small view was drawn as the frame's passes are timed: no measure of what it costs
static int decide(const lo_ev *e) {   // 0: its work is replayed; else 1 + the part it belongs to, left out in this frame
    int left = 0;
    if (g_every > 1) {
        if (lo_mini_opens(&M, &F, e)) { g_timed = vka_gp_active != 0; lo_mini_open(&M, g_every, mini_stamp()); }
        if (lo_mini_ev(&M, &F, e)) left = 1 + LP_MINI;
    }
    if (g_cycle && lo_probe_ev_out(&P, &F, e)) left = 1 + LP_PROBE;
    return left;
}
static int g_outw;   // a dispatch wrote the small view's finished picture before it was drawn in this frame
static int followed(uint64_t s) {   // a target of this frame so far or of the one before
    if (lo_known(&F, s) >= 0) return 1;
    for (int i = 0; i < g_npid; i++) if (g_pid[i] == s) return 1;
    return 0;
}
static uint64_t mini_stamp(void) { return vka_gp_active ? 0 : vka_tex_serials_stamp(&M.p.out, 1); }   // (0: a frame whose passes are timed draws it: DM_VK_GPUPROF, DM_VK_PASS_CENSUS)
static int pre(const lo_ev *e) { return g_every > 1 && !M.win && M.streak >= LO_ARM && lo_mini_pre(&M, &F, e, g_every, mini_stamp()); }   // a clear of the small view's pair before its first pass
static int copy(const tex_t *dst, const tex_t *src, int clear) {   // a copy or a texture clear; only those into or from a target count
    uint64_t d = tex_ok(dst) ? dst->serial : 0, s = tex_ok(src) ? src->serial : 0, view = 0; lo_tgt t;
    if (!(d && followed(d)) && !(s && lo_known(&F, s) >= 0)) return 0;
    if (d) tgt(dst, NULL, 0, &t, &view);
    lo_ev *e = lo_copy(&F, d ? &t : NULL, s);
    g_ev = NULL; g_rt_new = 1;   // (the next draw is an event after it)
    if (e && clear) e->copy = 2;
    return e && (decide(e) || (clear && pre(e)));
}
void vka_lo_set_rt(void) { g_rt_new = 1; }
int vka_lo_op(uint32_t op, const void *a, const p_set_rt *rt, int has_rt) {
    switch (op) {
    case OP_DISPATCH: case OP_DLSS: F.disp++; return 0;
    case OP_REPORT_COUNTER: case OP_RESET_COUNTER: { uint64_t t; memcpy(&t, a, 8); if (t == NVN_COUNTER_TYPE_SAMPLES_PASSED) lo_query(&F, op == OP_REPORT_COUNTER); return 0; }
    case OP_DRAW: case OP_DRAW_IDX: case OP_CLEAR_COLOR: case OP_CLEAR_DS: {
        if (g_rt_new) { g_rt_new = 0; g_ev = has_rt ? bound(rt) : NULL; g_left = g_ev ? decide(g_ev) : 0; }
        if (!g_ev) return 0;
        if (op == OP_DRAW || op == OP_DRAW_IDX) { g_ev->draws++; if (g_left) T[g_left - 1].draws++; }
        else if (!g_left && !g_ev->draws && pre(g_ev)) return 1;
        return g_left != 0; }
    case OP_COPY_B2T: { const p_copy_b2t *c = a; return copy(c->tex, NULL, 0); }
    case OP_COPY_T2T: { const p_copy_t2t *c = a; return copy(c->dst, c->src, 0); }
    case OP_COPY_T2B: { const p_copy_b2t *c = a; return copy(NULL, c->tex, 0); }   // (into a buffer: noted, never left out)
    case OP_CLEAR_TEX: { const p_clear_tex *c = a; return copy(c->tex, NULL, 1); }
    default: return 0;
    }
}
void vka_lo_mem_write(void) { if (g_ev) g_ev->bad |= LO_B_WRITES; }   // a draw of the present event writes memory (vka_draw.c)
void vka_lo_img_write(uint64_t serial, uint64_t mem, uint32_t w, uint32_t h) {   // a shader image is bound for writing (vka_tex.c id_view)
    if (!vka_lo_on) return;
    // Before this frame's own work into it: a kept picture would be written over with nothing drawn on it after, so this frame draws the part
    if (lo_known(&F, serial) < 0) {
        // (by its storage too: several textures may share one image, and the serial is the first one's)
        if (serial == M.p.out || (mem && mem == M.p.outmem && w == M.p.out_side && h == M.p.out_h)) {
            static int hits; if (!g_outw && hits < 60 && ++hits == 60) VLOG("%s: a dispatch writes its finished picture before it is drawn (60 frames so far): drawn in such frames", k_name[LP_MINI]);
            g_outw = 1; lo_mini_stop(&M);
        }
        for (int i = 0; i < P.p.n; i++) if (P.p.id[i] == serial || (mem && P.p.mem[i] == mem)) { lo_probe_again(&P); break; }
    }
    lo_compute(&F, serial, mem);
}

static double avg(const lo_sum *a, const lo_sum *b, int k, int gpu) {   // ms a frame of kind k from b (NULL: the start) to a; -1: no such frame
    uint64_t n = gpu ? a->ng[k] - (b ? b->ng[k] : 0) : a->n[k] - (b ? b->n[k] : 0);
    double v = gpu ? a->gpu[k] - (b ? b->gpu[k] : 0) : (double)(a->rec[k] - (b ? b->rec[k] : 0)) / 1e6;
    return n ? v / (double)n : -1;
}
static void off(int i, const char *why) { g_dead[i] = 1; VLOG("%s: %s: off for this run", k_name[i], why); }
static void stats(void) {   // every 300 frames
    for (int i = 0; i < LP_N; i++) {
        lo_sum *a = &T[i], *b = &T0[i]; uint64_t nd = a->n[LO_K_DRAWN] - b->n[LO_K_DRAWN], nl = a->n[LO_K_LEFT] - b->n[LO_K_LEFT];
        if (nl) {
            VLOG("%s: of the last 300 frames %llu drew it and %llu left it out (%.0f draws each); recording %.2f / %.2f ms, GPU %.2f / %.2f ms a frame with / without it (-1: no such frame)", k_name[i],
                 (unsigned long long)nd, (unsigned long long)nl, (double)(a->draws - b->draws) / (double)nl, avg(a, b, LO_K_DRAWN, 0), avg(a, b, LO_K_LEFT, 0), avg(a, b, LO_K_DRAWN, 1), avg(a, b, LO_K_LEFT, 1));
            // Over the whole run: a part that saves a tenth of a millisecond nowhere is not worth a picture that moves less often
            if (!g_dead[i] && a->n[LO_K_LEFT] >= 300 && a->n[LO_K_DRAWN] >= 100) {
                double rec = avg(a, NULL, LO_K_DRAWN, 0) - avg(a, NULL, LO_K_LEFT, 0), gpu = a->ng[LO_K_DRAWN] >= 50 && a->ng[LO_K_LEFT] >= 50 ? avg(a, NULL, LO_K_DRAWN, 1) - avg(a, NULL, LO_K_LEFT, 1) : 0;
                if (rec < 0.1 && gpu < 0.1) off(i, "leaving it out saved neither recording nor GPU time");
            }
        }
        *b = *a;
    }
}
static void note_why(int i, int why) {   // why nothing is left out, each reason once, when it has held for 60 frames in all (not drawn at all: 600)
    if (!why || g_whys[i] >> why & 1 || ++g_since[i][why] < (why == LO_W_NOVIEW ? 600 : 60)) return;
    g_whys[i] |= 1u << why;
    VLOG("%s: nothing left out: %s", k_name[i], lo_why(why));
}
static void frame_end(void) {   // the frame followed so far is whole
    uint64_t ops, subs, ns; vka_exec_counts(&ops, &subs, &ns);
    uint64_t rec = ns - g_rec0; g_rec0 = ns;
    unsigned k = (unsigned)(g_lf % 64);
    int kind[LP_N] = {LO_K_NONE, LO_K_NONE};
    if (g_every > 1) {
        kind[LP_MINI] = lo_mini_end(&M, &F);
        if (!M.why && kind[LP_MINI] != LO_K_LEFT) M.stamp = vka_tex_serials_stamp(&M.p.out, 1);
        if (M.streak == LO_ARM && !g_said[LP_MINI]) {
            g_said[LP_MINI] = 1;
            VLOG("%s: found: %ux%u beside the main view's %ux%u, %u draws in %u passes into %d targets of its own, finished into %ux%u; drawn every %d frames from now on, its last picture kept between",
                 k_name[LP_MINI], M.p.side, M.p.side_h, M.p.main_w, M.p.main_h, M.p.draws, M.p.events, M.p.n, M.p.out_side, M.p.out_h, g_every);
        }
        if (g_timed && kind[LP_MINI] == LO_K_DRAWN) kind[LP_MINI] = LO_K_NONE;
        note_why(LP_MINI, M.why);
        if (M.moved >= 120 && !T[LP_MINI].n[LO_K_LEFT]) off(LP_MINI, "its targets change from frame to frame");
    }
    if (g_cycle) {
        int per = P.per;
        kind[LP_PROBE] = lo_probe_end(&P, &F);
        if (P.per && kind[LP_PROBE] != LO_K_LEFT) P.stamp = vka_tex_serials_stamp(P.p.id, P.p.n);
        if (P.per && !per && !g_said[LP_PROBE]) {
            g_said[LP_PROBE] = 1;
            VLOG("%s: found: %ux%u, %u draws in %u passes into %d targets of its own, the same order of layers every %d frame(s); drawn for %d frames, then left alone for %d", k_name[LP_PROBE],
                 P.p.side, P.p.side, P.p.draws, P.p.events, P.p.n, P.per, P.on, P.off);
        }
        note_why(LP_PROBE, P.why);
        if (P.dead) off(LP_PROBE, "its layers come in no fixed order");
        else if (P.moved >= 60) off(LP_PROBE, "its targets or their order keep changing");
    }
    for (int i = 0; i < LP_N; i++) { T[i].n[kind[i]]++; T[i].rec[kind[i]] += rec; g_kind[i][k] = (uint8_t)kind[i]; }
    g_kf[k] = g_lf + 1; g_load.rec += (double)rec / 1e6; g_load.n++;
    if (g_lf >= 8) {   // the GPU time of a frame some back, in by now
        uint64_t f = g_lf - 8; unsigned j = (unsigned)(f % 64); double ms = g_kf[j] == f + 1 ? mtl_gpu_ms(f) : -1;
        if (ms > 0) { g_load.gpu += ms; g_load.ng++; }
        if (ms > 0) for (int i = 0; i < LP_N; i++) { T[i].ng[g_kind[i][j]]++; T[i].gpu[g_kind[i][j]] += ms; }
    }
    if (++g_nstat >= 300) { g_nstat = 0; stats(); }
    g_npid = F.nt; for (int i = 0; i < F.nt; i++) g_pid[i] = F.t[i].id;
}
static int by_load(int lo, int hi) {   // how often the small view is drawn from the next frame on (lo_every), looked at every LO_LOAD frames
    if (g_load.every < lo || g_load.every > (hi > lo ? hi : lo)) g_load.every = lo;
    if (g_load.n < LO_LOAD) return g_load.every;
    int64_t vka_floor_period_ns(void);
    double gpu = g_load.ng ? g_load.gpu / g_load.ng : 0, rec = g_load.rec / g_load.n, per = (double)vka_floor_period_ns() / 1e6;
    int now = lo_every(g_load.every, lo, hi, gpu, rec, per); static int said;
    if (now != g_load.every && M.streak >= LO_ARM && said < 40) { said++; VLOG("%s: every %d frames now, not every %d: GPU %.2f ms, recording %.2f ms a frame, period %.2f ms (DM_VK_MINIVIEW_MAX %d)", k_name[LP_MINI], now, g_load.every, gpu, rec, per, hi); }
    g_load.gpu = g_load.rec = 0; g_load.n = g_load.ng = 0; g_load.every = now;
    return now;
}
void vka_lo_sub_begin(uint64_t f) {   // each submission's start, a parked one's going on too
    g_ev = NULL; g_left = 0; g_rt_new = 1;   // (another queue's targets may be bound)
    if (g_lf && f <= g_lf) return;   // the frame goes on (a lower number: a queue that is behind, its work counted with this frame)
    if (vka_lo_on) frame_end();
    int exp = VKA_ENV("DM_PERF_EXP", 0) != 0, set = VKA_ENV("DM_VK_MINIVIEW_EVERY", -1), every = set >= 0 ? set : exp ? 2 : 0, most = VKA_ENV("DM_VK_MINIVIEW_MAX", set < 0 && exp ? 4 : 0), pc = VKA_ENV("DM_VK_PROBE_CYCLE", -1), cycle = pc > 0;
    every = every < 2 ? 0 : every > 4 ? 4 : every;   // (a target not drawn for more than four frames counts as new to the draws' asynchronous pipelines: vka_draw.c pass_redrawn)
    most = most > 4 ? 4 : most;
    if (every) every = by_load(every, most); else memset(&g_load, 0, sizeof g_load);
    if (pc < 0 && exp && every && most > 2 && every >= most) cycle = 1;   // (by the load too: the view already drawn as seldom as it may be)
    if (!every) g_dead[LP_MINI] = 0;   // (turned off by hand: asked for again later, it tries again)
    if (!cycle && !pc) g_dead[LP_PROBE] = 0;
    if (g_dead[LP_MINI]) every = 0;
    if (g_dead[LP_PROBE]) cycle = 0;
    if (every && !g_every) { memset(&M, 0, sizeof M); memset(&T[LP_MINI], 0, sizeof T[0]); memset(&T0[LP_MINI], 0, sizeof T0[0]); }
    if (cycle && !g_cycle) { memset(&P, 0, sizeof P); memset(&T[LP_PROBE], 0, sizeof T[0]); memset(&T0[LP_PROBE], 0, sizeof T0[0]); }
    g_every = every; g_cycle = cycle; g_lf = f;
    int was = vka_lo_on; vka_lo_on = every || cycle;
    if (!vka_lo_on) return;
    if (!was) { uint64_t ops, subs; vka_exec_counts(&ops, &subs, &g_rec0); g_npid = 0; }
    lo_frame_reset(&F); g_timed = g_outw = 0;
    if (cycle && lo_probe_begin(&P) && (!P.stamp || vka_tex_serials_stamp(P.p.id, P.p.n) != P.stamp)) { P.moved++; lo_probe_again(&P); }   // an image of it was made anew: its content may be gone
}
#endif
