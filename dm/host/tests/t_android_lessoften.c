// Parts of the picture drawn less often (dm/gfx/vk_android/vka_lessoften.h; DM_VK_MINIVIEW_EVERY, DM_VK_PROBE_CYCLE): frames shaped as Mario Kart World's, with what must
// be found, what must stop it, and which frames leave which work out
#include <stdio.h>
#include "../../gfx/vk_android/vka_lessoften.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

enum { R11 = 1, D24 = 2, RGBA8 = 3, R16F = 4, RGBA16F = 5 };
// What is odd about a frame
enum { X_NONE, X_NOVIEW, X_SHARED_OUT, X_SHARED_PAIR, X_WRITES, X_QUERY, X_QUERY_AROUND, X_COMPUTE_OUT, X_COMPUTE_IN, X_NEWPAIR, X_POW2, X_BIG, X_NOOUT, X_PROBE_COPY, X_PROBE_DISPATCH, X_NOBLUR, X_NOPROBE, X_FEWMAIN, X_CLEAR };
static lo_frame F; static lo_mini M; static lo_probe P;
static int g_odd, g_every, g_cycle; static uint64_t g_stamp;
static int g_clears_left; static int g_mini_left, g_probe_left, g_other_left, g_kept32;   // draws left out this frame: the small view's, the probe's, anything else's; draws into the 32x32 set both views share that were made
enum { K_MAIN, K_MINI, K_PROBE, K_SHARED };

static lo_tgt mk(int id, int w, int h, int fmt) {
    lo_tgt t; memset(&t, 0, sizeof t);
    t.id = (uint64_t)id; t.mem = (uint64_t)id * 0x4000000; t.size = 0x1000; t.w = (uint32_t)w; t.h = (uint32_t)h; t.fmt = fmt; t.r11 = fmt == R11;
    return t;
}
static int work(const lo_tgt *in, int n, int depth, int view, int draws, int kind) {   // draws as the replay asks them: 1 = left out
    lo_ev *e = lo_rt(&F, in, n, depth, (uint64_t)view); int left = 0;
    if (!e) return 0;
    if (g_every > 1) {
        if (lo_mini_opens(&M, &F, e)) lo_mini_open(&M, g_every, g_stamp);
        left |= lo_mini_ev(&M, &F, e);
    }
    if (g_cycle) left |= lo_probe_ev_out(&P, &F, e);
    e->draws += (uint32_t)draws;
    if (left && kind == K_MINI) g_mini_left += draws;
    if (left && kind == K_PROBE) g_probe_left += draws;
    if (left && (kind == K_MAIN || kind == K_SHARED)) g_other_left += draws;
    if (!left && kind == K_SHARED) g_kept32 += draws;
    return left;
}
static int one(int id, int w, int h, int fmt, int draws, int kind) { lo_tgt a[1]; a[0] = mk(id, w, h, fmt); return work(a, 1, 0, 0, draws, kind); }
static int pair(int id, int z, int w, int h, int fmt, int draws, int kind) { lo_tgt a[2]; a[0] = mk(id, w, h, fmt); a[1] = mk(z, w, h, D24); return work(a, 2, 1, 0, draws, kind); }
static void eight(int kind) { lo_tgt a[8]; for (int i = 0; i < 8; i++) a[i] = mk(500 + i, 32, 32, RGBA16F); work(a, 8, 0, 0, 1, kind); }
static void probe(int face) {
    if (g_odd == X_NOPROBE) return;
    for (int i = 0; i < 6; i++) { lo_tgt a[1]; a[0] = mk(100, 64, 64, R11); work(a, 1, 0, i + 1, 1, K_PROBE); }
    one(101, 8, 8, RGBA8, 1, K_PROBE);
    lo_tgt a[3]; a[0] = mk(102, 64, 64, R11); a[1] = mk(103, 64, 64, R11); a[2] = mk(104, 64, 64, D24); work(a, 3, 1, face + 1, 52 + 20 * face, K_PROBE);
    if (g_odd == X_PROBE_DISPATCH) F.disp++;
    for (int set = 0; set < 4 && g_odd != X_NOBLUR; set++) {
        int lv = 0;
        for (int s = set ? 32 : 64; s >= (set ? 1 : 64); s /= 2) { lo_tgt c[6]; for (int i = 0; i < 6; i++) { c[i] = mk(110 + set, set ? 32 : 64, set ? 32 : 64, R11); c[i].level = (uint8_t)lv; } work(c, 6, 0, 1000 * set + s, 1, K_PROBE); lv++; }
    }
}
static void clear_(const lo_ev *e) { if (g_every > 1 && lo_mini_pre(&M, &F, e, g_every, g_stamp)) g_clears_left++; }
static void frame(int face) {   // one frame of the game
    lo_frame_reset(&F);
    if (g_cycle) lo_probe_begin(&P);
    g_mini_left = g_probe_left = g_other_left = g_kept32 = g_clears_left = 0;
    probe(face);
    if (g_odd == X_PROBE_COPY) { lo_tgt d = mk(900, 64, 64, R11); lo_copy(&F, &d, 102); }
    lo_tgt sh[1]; sh[0] = mk(200, 2048, 2048, D24); for (int i = 0; i < 3; i++) work(sh, 1, 1, i, 26, K_MAIN);
    pair(300, 301, 1280, 720, R11, g_odd == X_FEWMAIN ? 40 : 523, K_MAIN);
    one(302, 640, 360, R11, 1, K_MAIN); one(303, 320, 180, R11, 1, K_MAIN);
    lo_query(&F, 0); pair(300, 301, 1280, 720, R11, g_odd == X_FEWMAIN ? 40 : 520, K_MAIN); lo_query(&F, 1);   // (the main view tests something of its own)
    one(303, 320, 180, R11, 1, K_MAIN); eight(K_SHARED);
    pair(300, 301, 1280, 720, R11, 1, K_MAIN);
    if (g_odd != X_NOVIEW) {
        int c = g_odd == X_NEWPAIR ? 410 : 400, s = g_odd == X_POW2 ? 256 : g_odd == X_BIG ? 600 : 292;
        F.disp += 4;
        lo_tgt z[1]; z[0] = mk(402, 146, 146, D24);
        if (g_odd == X_QUERY_AROUND) lo_query(&F, 1);
        if (g_odd == X_CLEAR) { lo_tgt d[1]; d[0] = mk(401, 292, 292, D24); clear_(lo_rt(&F, d, 1, 1, 0)); d[0] = mk(400, 292, 292, R11); lo_ev *e = lo_copy(&F, d, 0); e->copy = 2; clear_(e); }   // its pair cleared one by one
        pair(c, 401, s, s, R11, 392, K_MINI);
        work(z, 1, 1, 0, 1, K_MINI);
        one(403, s, s, R16F, 1, K_MINI); one(404, 73, 73, RGBA8, 1, K_MINI);
        if (g_odd == X_COMPUTE_IN) lo_compute(&F, 404, 0);
        if (g_odd == X_QUERY) lo_query(&F, 0);
        pair(c, 401, s, s, R11, 339, K_MINI);
        if (g_odd == X_QUERY) lo_query(&F, 1);
        if (g_odd == X_WRITES) F.e[F.ne - 1].bad |= LO_B_WRITES;
        one(405, 146, 146, R11, 1, K_MINI); one(406, 73, 73, R11, 1, K_MINI);
        eight(K_SHARED);
        lo_tgt x[2]; x[0] = mk(409, 32, 32, RGBA16F); x[1] = mk(501, 32, 32, RGBA16F); work(x, 2, 0, 0, 1, K_SHARED);   // one target of its own and one of the shared set: drawn
        pair(c, 401, s, s, R11, 1, K_MINI);
        if (g_odd != X_NOOUT) one(407, s + 2, s + 2, R11, 1, K_MINI);
        if (g_odd == X_COMPUTE_OUT) lo_compute(&F, 407, 0);
        if (g_odd == X_QUERY_AROUND) lo_query(&F, 1);
    }
    if (g_odd == X_SHARED_PAIR) pair(400, 401, 292, 292, R11, 3, K_MAIN);
    one(300, 1280, 720, R11, 6, K_MAIN);
    if (g_odd == X_SHARED_OUT) one(407, 294, 294, R11, 1, K_MAIN);
    one(600, 3840, 2160, RGBA8, 1, K_MAIN);
}
static int end_mini(void) { int k = lo_mini_end(&M, &F); if (!M.why && k != LO_K_LEFT) M.stamp = g_stamp; return k; }
static void fresh(int every, int cycle) { memset(&M, 0, sizeof M); memset(&P, 0, sizeof P); g_every = every; g_cycle = cycle; g_odd = X_NONE; g_stamp = 7; }

static void t_find(void) {
    static const int odd[] = {X_NONE, X_NOVIEW, X_SHARED_OUT, X_SHARED_PAIR, X_WRITES, X_QUERY, X_QUERY_AROUND, X_COMPUTE_OUT, X_COMPUTE_IN, X_POW2, X_BIG, X_NOOUT, X_FEWMAIN, X_CLEAR};
    static const int why[] = {LO_OK, LO_W_NOVIEW, LO_W_NOOUT, LO_W_NOOUT, LO_W_WRITES, LO_W_QUERY, LO_OK, LO_W_COMPUTE, LO_OK, LO_W_NOVIEW, LO_W_NOVIEW, LO_W_NOOUT, LO_W_NOMAIN, LO_OK};
    lo_plan p;
    for (int i = 0; i < (int)(sizeof odd / sizeof odd[0]); i++) {
        fresh(0, 0); g_odd = odd[i]; frame(0);
        int w = lo_mini_find(&F, &p);
        CHECK(w == why[i], "small view, oddity %d: %s", odd[i], lo_why(w));
    }
    fresh(0, 0); frame(0); lo_mini_find(&F, &p);
    CHECK(p.main == 300 && p.colour == 400 && p.zbuf == 401 && p.out == 407 && p.side == 292 && p.out_side == 294, "the small view's parts");
    CHECK(p.n == 8, "%d targets of its own (not the 32x32 set the main view draws too)", p.n);
    static const int podd[] = {X_NONE, X_PROBE_COPY, X_PROBE_DISPATCH, X_NOBLUR, X_NOPROBE, X_NOVIEW, X_FEWMAIN};
    static const int pwhy[] = {LO_OK, LO_W_SHARED, LO_W_COMPUTE, LO_W_NOVIEW, LO_W_NOVIEW, LO_OK, LO_W_NOMAIN};
    for (int i = 0; i < (int)(sizeof podd / sizeof podd[0]); i++) {
        fresh(0, 0); g_odd = podd[i]; frame(0);
        int w = lo_probe_find(&F, &p);
        CHECK(w == pwhy[i], "probe, oddity %d: %s", podd[i], lo_why(w));
    }
    fresh(0, 0); frame(0); lo_probe_find(&F, &p);
    CHECK(p.n == 9 && p.side == 64 && p.main == 300 && p.colour == 102, "the probe's parts (%d targets)", p.n);
}
static void t_mini(void) {
    for (int every = 2; every <= 4; every++) {
        fresh(every, 0); int left = 0, drawn = 0, run = 0;
        for (int f = 0; f < 200; f++) {
            frame(f % 6); int k = end_mini();
            CHECK(!g_other_left && g_kept32 == 3, "every %d frame %d: something else left out (%d, %d)", every, f, g_other_left, g_kept32);
            CHECK(g_mini_left == 0 || g_mini_left == 392 + 339 + 1 + 6, "every %d frame %d: %d draws left out: the view is left out whole or not at all", every, f, g_mini_left);
            CHECK((k == LO_K_LEFT) == (g_mini_left > 0), "every %d frame %d: kind %d", every, f, k);
            if (f < LO_ARM) CHECK(k == LO_K_NONE, "frame %d: left out before %d frames alike", f, LO_ARM);
            if (k == LO_K_LEFT) { left++; run++; } else { drawn += k == LO_K_DRAWN; run = 0; }
            CHECK(run < every, "every %d frame %d: %d frames in a row without it", every, f, run);
        }
        CHECK(left >= 190 * (every - 1) / every - 1 && drawn > 0, "every %d: left out in %d of 200 frames, drawn in %d", every, left, drawn);
    }
    // Every oddity in one frame while it runs: that frame may have left the view out, the next draws it, and no frame after a missing one shows an old picture
    for (int odd = X_NOVIEW; odd <= X_FEWMAIN; odd++) for (int at = 50; at < 52; at++) {
        fresh(2, 0);
        for (int f = 0; f < 100; f++) {
            g_odd = f == at ? odd : X_NONE; frame(0); end_mini();
            CHECK(!g_other_left, "oddity %d at %d, frame %d: something else left out", odd, at, f);
            if (f == at + 1 && M.streak < LO_ARM) CHECK(!g_mini_left, "oddity %d: the frame after it is drawn", odd);
        }
        CHECK(M.streak >= LO_ARM, "oddity %d: it goes on later", odd);
    }
    fresh(2, 0); g_odd = X_CLEAR; int cleared = 0;   // cleared before its first pass in every frame: left out all the same
    for (int f = 0; f < 60; f++) { frame(0); int k = end_mini(); cleared += k == LO_K_LEFT; CHECK(!g_other_left && g_kept32 == 3 && g_clears_left == (k == LO_K_LEFT ? 2 : 0) && (g_mini_left > 0) == (k == LO_K_LEFT), "cleared apart, frame %d: %d clears left out", f, g_clears_left); }
    CHECK(cleared == 26, "cleared apart: left out in %d of 60 frames", cleared);
    // Something else writes its finished picture: before anything is left out it is drawn in that frame, else the frame stays whole and the count starts again
    lo_mini m; memset(&m, 0, sizeof m); m.streak = 20; lo_mini_stop(&m); CHECK(!m.streak && !m.again, "written before it began");
    m.streak = 20; m.pre = 1; lo_mini_stop(&m); CHECK(m.streak == 20 && m.again, "written after its clear was left out"); lo_mini_open(&m, 2, 0); CHECK(m.drop, "a view whose clear was left out is left out");
    fresh(2, 0); for (int f = 0; f < 9; f++) { frame(0); if (f == 8) lo_mini_stop(&M); int k = end_mini(); if (f == 8) CHECK(k == LO_K_NONE && !M.streak && !M.again, "it counts from the start"); }
    fresh(2, 0);   // its picture's image made anew: drawn at once
    for (int f = 0; f < 60; f++) { if (f == 42) g_stamp = 9; frame(0); int k = end_mini(); if (f == 42) CHECK(!g_mini_left, "a new image is drawn (kind %d)", k); }
    fresh(2, 0);   // two pictures in turn: never left out
    for (int f = 0; f < 60; f++) { g_odd = f & 1 ? X_NEWPAIR : X_NONE; frame(0); CHECK(end_mini() == LO_K_NONE && !g_mini_left, "targets that change each frame"); }
    CHECK(M.moved == 59, "each change is counted (%d)", M.moved);
}
static void t_probe(void) {
    for (int period = 1; period <= 14; period++) {
        fresh(0, 1); int left = 0, run = 0, runs = 0; uint32_t faces = 0;
        for (int f = 0; f < 700 && !P.dead; f++) {
            frame(f % period); int per = P.per, k = lo_probe_end(&P, &F);
            CHECK(!g_other_left && g_kept32 == 3, "period %d frame %d: something else left out", period, f);
            CHECK((k == LO_K_LEFT) == (g_probe_left > 0), "period %d frame %d: kind %d, %d draws", period, f, k, g_probe_left);
            if (k == LO_K_DRAWN) { faces |= 1u << f % period; run++; }
            if (k == LO_K_LEFT) {
                left++;
                if (run) { runs++; CHECK(faces == (1u << period) - 1, "period %d: a side was not drawn before the pause (%x)", period, faces); }
                run = 0; faces = 0;
            }
            if (per) CHECK(P.on >= 6 && P.on % period == 0 && P.off == P.on + 1, "period %d: %d on, %d off", period, P.on, P.off);
        }
        if (period <= LO_PMAX) CHECK(left > 250 && runs > 10 && !P.dead, "period %d: left out in %d frames", period, left);
        else CHECK(!left && P.dead, "period %d: no order it knows: never left out (%d), given up", period, left);
    }
    for (int odd = X_PROBE_COPY; odd <= X_FEWMAIN; odd++) {   // an oddity ends it at once, and it starts counting again
        fresh(0, 1);
        for (int f = 0; f < 60; f++) { frame(f % 6); lo_probe_end(&P, &F); }
        CHECK(P.per == 6, "the period is known");
        g_odd = odd; frame(0); lo_probe_end(&P, &F); g_odd = X_NONE;
        CHECK(!P.per && !P.nh, "oddity %d: it counts from the start", odd);
        for (int f = 0; f < LO_NEED; f++) { frame(f % 6); lo_probe_end(&P, &F); CHECK(!g_probe_left, "drawn while it counts"); }
    }
    fresh(0, 1);   // the order of the sides changes: drawn again
    for (int f = 0; f < 45; f++) { frame(f % 6); lo_probe_end(&P, &F); }
    for (int f = 0; f < 8; f++) { frame(5); lo_probe_end(&P, &F); }
    CHECK(P.moved >= 1, "another order was seen");
}
static void t_both(void) {   // both at once: each its own
    fresh(2, 1); int m = 0, p = 0;
    for (int f = 0; f < 300; f++) { frame(f % 6); m += end_mini() == LO_K_LEFT; p += lo_probe_end(&P, &F) == LO_K_LEFT; CHECK(!g_other_left, "frame %d", f); }
    CHECK(m > 140 && p > 120, "both left out: %d and %d of 300", m, p);
}
// The same game at 848x480 (its pass order on an Adreno 740, 2026-12-25): the view is 192x196, its picture 195x196, and each helper's sides are rounded on their own
static int g_thin;   // the view's own size is odd: 1 far from square, 2 its picture is far taller, 3 a helper also drawn after it
static void frame480(void) {
    static const int up[][2] = {{24, 26}, {24, 26}, {12, 13}, {12, 13}, {6, 6}, {6, 6}, {3, 3}, {3, 3}, {6, 6}, {12, 13}, {24, 26}};
    int h = g_thin == 1 ? 240 : 196;
    lo_frame_reset(&F); g_mini_left = g_other_left = g_kept32 = 0;
    probe(0);
    pair(300, 301, 848, 480, R11, 740, K_MAIN); one(302, 424, 240, R11, 1, K_MAIN); one(303, 212, 120, R11, 1, K_MAIN); one(304, 216, 120, RGBA8, 1, K_MAIN); one(305, 53, 30, R11, 1, K_MAIN);
    one(306, 32, 32, RGBA8, 1, K_SHARED); pair(300, 301, 848, 480, R11, 790, K_MAIN);
    one(307, 256, 256, RGBA16F, 1, K_MAIN); one(308, 16, 1, RGBA8, 1, K_MAIN);
    pair(400, 401, 192, h, R11, 548, K_MINI);
    lo_tgt z[1]; z[0] = mk(402, 96, 98, D24); work(z, 1, 1, 0, 1, K_MINI);
    pair(403, 404, 48, 49, RGBA8, 1, K_MINI);
    one(405, 192, 196, R16F, 1, K_MINI); one(406, 96, 98, R16F, 1, K_MINI); one(407, 96, 98, RGBA16F, 1, K_MINI);
    one(408, 48, 56, RGBA8, 1, K_MINI); one(409, 24, 28, RGBA8, 1, K_MINI); one(410, 12, 14, RGBA8, 1, K_MINI); one(411, 6, 7, RGBA8, 1, K_MINI);
    one(306, 32, 32, RGBA8, 1, K_SHARED);
    pair(400, 401, 192, h, R11, 550, K_MINI);
    one(412, 96, 98, R11, 1, K_MINI); one(413, 48, 52, RGBA16F, 1, K_MINI);
    for (int i = 0; i < 11; i++) one(420 + i, up[i][0], up[i][1], RGBA16F, 1, K_MINI);
    pair(400, 401, 192, h, R11, 1, K_MINI); one(414, 48, 49, R11, 1, K_MINI); one(415, 24, 24, R11, 1, K_MINI); pair(400, 401, 192, h, R11, 1, K_MINI);
    one(416, 195, g_thin == 2 ? 240 : h == 240 ? 240 : 196, R11, 1, K_MINI);
    if (g_thin == 3) one(408, 48, 56, RGBA8, 1, K_MAIN);
    one(300, 848, 480, R11, 6, K_MAIN); one(600, 3840, 2160, RGBA8, 1, K_MAIN);
}
static void t_480(void) {
    lo_plan p; fresh(0, 0); g_thin = 0; frame480(); int w = lo_mini_find(&F, &p);
    CHECK(w == LO_OK && p.main == 300 && p.colour == 400 && p.zbuf == 401 && p.out == 416 && p.side == 192 && p.side_h == 196 && p.out_side == 195 && p.out_h == 196, "480p: %s", lo_why(w));
    CHECK(p.n == 28, "480p: %d targets of its own", p.n);
    g_thin = 1; frame480(); CHECK(lo_mini_find(&F, &p) == LO_W_NOVIEW, "far from square: no such view");
    g_thin = 2; frame480(); CHECK(lo_mini_find(&F, &p) == LO_W_NOOUT, "a picture of another shape is not its own");
    g_thin = 3; frame480(); w = lo_mini_find(&F, &p); CHECK(w == LO_OK && p.n == 27, "a helper drawn after it too stays the frame's (%d)", p.n);
    g_thin = 0;
    for (int every = 2; every <= 4; every++) {
        fresh(every, 0); int left = 0;
        for (int f = 0; f < 200; f++) {
            frame480(); int k = end_mini();
            CHECK(!g_other_left && g_kept32 == 2, "480p every %d frame %d: something else left out (%d, %d)", every, f, g_other_left, g_kept32);
            CHECK(g_mini_left == 0 || g_mini_left == 548 + 550 + 2 + 25, "480p every %d frame %d: %d draws left out", every, f, g_mini_left);
            left += k == LO_K_LEFT;
        }
        CHECK(left >= 190 * (every - 1) / every - 1, "480p every %d: left out in %d of 200 frames", every, left);
    }
}
static void t_load(void) {   // how often, by the load
    double per = 1000.0 / 60;
    CHECK(lo_every(2, 2, 3, 16.5, 12, per) == 3, "the GPU is the limit"); CHECK(lo_every(2, 2, 3, 12, 16.5, per) == 3, "the recording is the limit");
    CHECK(lo_every(3, 2, 3, 16.5, 12, per) == 3, "no further than the most"); CHECK(lo_every(3, 2, 3, 14, 12, per) == 3, "in between: as it is"); CHECK(lo_every(2, 2, 3, 14, 12, per) == 2, "in between: as it is");
    CHECK(lo_every(3, 2, 3, 11, 9, per) == 2 && lo_every(2, 2, 3, 11, 9, per) == 2, "room again"); CHECK(lo_every(2, 2, 0, 20, 20, per) == 2, "no most: as set"); CHECK(lo_every(2, 2, 3, 0, 0, per) == 2, "no times yet");
}
static void t_limits(void) {
    lo_frame_reset(&F); lo_tgt a[1]; lo_plan p;
    for (int i = 0; i < LO_TG + 5; i++) { a[0] = mk(i + 1, 16, 16, R11); lo_rt(&F, a, 1, 0, 0); }
    CHECK(F.over && F.nt == LO_TG && lo_mini_find(&F, &p) == LO_W_OVER && lo_probe_find(&F, &p) == LO_W_OVER, "too many targets");
    lo_frame_reset(&F);
    for (int i = 0; i < LO_EV + 5; i++) { a[0] = mk(1 + i % 2, 16, 16, R11); lo_rt(&F, a, 1, 0, 0); }
    CHECK(F.over && F.ne == LO_EV, "too many passes");
    lo_frame_reset(&F);   // the same targets again: one event; another level: another
    a[0] = mk(1, 16, 16, R11); lo_rt(&F, a, 1, 0, 0); lo_rt(&F, a, 1, 0, 0); CHECK(F.ne == 1, "one event"); lo_rt(&F, a, 1, 0, 1); CHECK(F.ne == 2, "two events");
    // One storage under two textures: of one size, or a level of the other
    lo_tgt x = mk(1, 64, 64, R11), y = mk(2, 64, 64, RGBA8);
    CHECK(!lo_alias(&x, &y), "apart"); y.mem = x.mem; CHECK(lo_alias(&x, &y), "one storage and size");
    y.w = y.h = 32; CHECK(!lo_alias(&x, &y), "another size and format"); y.fmt = R11; CHECK(lo_alias(&x, &y) && lo_alias(&y, &x), "a level"); y.w = 33; CHECK(!lo_alias(&x, &y), "no level");
}
int main(void) {
    t_find(); t_mini(); t_probe(); t_both(); t_480(); t_load(); t_limits();
    printf("t_android_lessoften: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
