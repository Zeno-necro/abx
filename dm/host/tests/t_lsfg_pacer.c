// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation's pacer (dm/gfx/vk_android/lsfg/lsfg_pacer.c) on a clock of the test's own: which steady game rates get generated frames, with the fixed multiplier and
// with a target rate, the shared passes left out while the panel has no room, the GPU time's average, and the floor of a game whose speed follows its measured rate (DM_LSFG_MIN_FPS): a game held at the floor's own rate measures just under it
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/lsfg/lsfg.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Generated frames per game frame, seconds from..to of a game at fps (every other frame jitter seconds longer, the ones between as much shorter)
static double run(double fps, double jitter, int mult, int target, int decoupled, float floor_fps, double from, double to) {
    lsfg_pacer p; lsfg_pacer_reset(&p);
    size_t frames = 0, gens = 0; double t = 0;
    for (int i = 0; t < to; i++) {
        p.decoupled = decoupled; p.min_base = floor_fps;
        lsfg_plan pl = lsfg_pacer_plan(&p, 3, mult, target, 1000.0 + t);
        if (t >= from) { frames++; gens += pl.generations; }
        t += 1.0 / fps + (i & 1 ? jitter : -jitter);
    }
    return frames ? (double)gens / (double)frames : 0;
}

// A game with two window textures and frame generation x2 on a 60 Hz panel (4 swapchain images), 30 s: 43 ms of CPU and GPU work a frame from 4 to 8 s, cpu / gpu ms before and
// after. The GPU's one queue: a copy into a swapchain image waits there until the panel lets go of it, and the game's next frame behind it. Returns the game's rate from 15 s on
enum { SIM_MAX = 8192, SIM_IMGS = 4 };
static double sim(double cpu, double gpu, int catchup) {
    static double shown[SIM_MAX]; const double R = 1000 / 60.0;
    double done = 0, last = 0, sm = 0, lt = 0, pt = 0, gt = 0, g = 0, pv = -R; size_t ns = 0, frames = 0;
    for (int i = 0; gt < 30000 && ns + 2 < SIM_MAX; i++) {
        int heavy = gt > 4000 && gt < 8000; double j = (i * 7 % 11 - 5) * 0.01;   // -5..5 %
        double st = gt > done ? gt : done, c = (heavy ? 43 : cpu) * (1 + j);
        gt = st + c; g = (g > st + c / 2 ? g : st + c / 2) + (heavy ? 43 : gpu) * (1 - j); if (g < gt) g = gt;
        double now = pt > gt ? pt : gt;
        if (lt > 0) { double iv = now - lt; if (sm <= 0) sm = iv; else if (iv < 100) sm += (iv - sm) * 0.25; }
        lt = now; if (g > now) now = g;   // (the present waits for the frame)
        pt = now;
        double iv = sm > R ? sm : R; size_t ng = lsfg_room(iv, R, 1);
        double hold = ng ? lsfg_hold(iv, R, ng, catchup && last > 0 ? last + iv / 2 - pt : 0) : R;
        for (size_t k = 0; k <= ng; k++) {
            double want = last > 0 && last + hold > pt ? last + hold : pt; last = want;
            if (ns >= SIM_IMGS && shown[ns - SIM_IMGS] > pt) pt = shown[ns - SIM_IMGS];
            if (ns >= SIM_IMGS - 1 && shown[ns - SIM_IMGS + 1] > g) g = shown[ns - SIM_IMGS + 1];
            g += 0.6;
            double v = ceil((want - R / 2 > g ? want - R / 2 : g) / R - 1e-9) * R; if (v < pv + R) v = pv + R;
            shown[ns++] = pv = v;
        }
        done = pt; if (pt >= 15000 && pt < 29000) frames++;
    }
    return (double)frames / 14;
}

int main(void) {
    double r;
    // an image's time on screen: the interval's share with none waiting, whole refreshes when close to them; shorter with images waiting, never under a refresh
    const double R60 = 1 / 60.0;
#define NEAR(a, b) (fabs((a) - (b)) < 1e-6)
    CHECK(NEAR(lsfg_hold(0.043, R60, 1, 0), 0.0215) && NEAR(lsfg_hold(0.043, R60, 1, -1), 0.0215) && NEAR(lsfg_hold(0.043, R60, 1, 0.020), 0.0215), "a slow game keeps its spacing");
    CHECK(NEAR(lsfg_hold(0.034, R60, 1, 0), R60) && NEAR(lsfg_hold(0.066, R60, 1, 0), 2 * R60) && NEAR(lsfg_hold(0.034, 0, 1, 1), 0.017), "whole refreshes; panel not known");
    CHECK(NEAR(lsfg_hold(0.043, R60, 1, 0.060), R60) && lsfg_hold(0.043, R60, 1, 0.030) < 0.0215 && lsfg_hold(0.043, R60, 1, 0.030) > R60, "shorter with images waiting");
    CHECK(NEAR(lsfg_hold(1 / 30.0, R60 / 2, 1, 0.015), R60), "30 fps on 120 Hz, a frame 15 ms early: still two refreshes an image");
    // a heavy scene over: the game is back at the 30 fps the panel has room for. Held for the whole measured interval it stayed slow (the AYN Thor's 23.3 fps)
    for (int k = 0; k < 3; k++) {
        double cpu = 8 + 3 * k, gpu = 16 + 4 * k, was = sim(cpu, gpu, 0), is = sim(cpu, gpu, 1);
        CHECK(was < 28 && is > 29, "after a heavy scene, %g + %g ms: %.1f fps, without the catch-up %.1f", cpu, gpu, is, was);
    }
    r = sim(40, 20, 1); CHECK(r > 24 && r < 26, "a 25 fps game stays one: %.1f", r);
    // the fixed multiplier: every steady rate from 20 to 30 fps, with a little jitter, gets its frames within a second or two
    for (int fps = 20; fps <= 30; fps += 5)
        for (int mult = 2; mult <= 4; mult++) { r = run(fps, 0.002, mult, 0, 0, 30, 2, 10); CHECK(r > mult - 1.01, "%d fps x%d: %.2f a frame", fps, mult, r); }
    r = run(8, 0, 2, 0, 0, 30, 0, 10); CHECK(r == 0, "8 fps is too slow: %.2f", r);
    // a target of 60: 30 and 25 fps games are filled up to it, a 60 fps game needs nothing
    r = run(30, 0.001, 2, 60, 0, 30, 5, 20); CHECK(r > 0.9 && r < 1.1, "30 to 60: %.2f", r);
    r = run(25, 0, 2, 60, 0, 30, 5, 20); CHECK(r > 1.2 && r < 1.6, "25 to 60: %.2f", r);
    r = run(60, 0, 2, 60, 0, 30, 5, 20); CHECK(r == 0, "60 to 60: %.2f", r);
    // a game whose speed follows its rate, held at 30 with the floor at 30: 29.8 and 29.97 fps are at the floor (they got a generated frame in one of 13 frames)
    r = run(29.8, 0, 2, 60, 1, 30, 3, 30); CHECK(r > 0.9, "29.8 at a floor of 30: %.2f", r);
    r = run(29.97, 0, 2, 60, 1, 30, 3, 30); CHECK(r > 0.9, "29.97 at a floor of 30: %.2f", r);
    // under the floor: only the probes, which wait longer each time; no floor: as many as fit
    r = run(25, 0, 2, 60, 1, 30, 3, 30); CHECK(r < 0.2, "25 at a floor of 30: %.2f", r);
    r = run(25, 0, 2, 60, 1, 0, 5, 20); CHECK(r > 1.2, "25 with no floor: %.2f", r);
    // a single long frame in a steady 25 fps game (a shader compiled): none for that one, warm, and the next frame generates again; two in a row, or one of 600 ms, start over
    lsfg_pacer p; lsfg_plan pl = {0, 0}; double t = 1000;
    for (int mode = 0; mode < 3; mode++) {
        lsfg_pacer_reset(&p);
        for (int i = 0; i < 50; i++) { t += 0.04; pl = lsfg_pacer_plan(&p, 3, 2, 0, t); }
        CHECK(pl.generations == 1, "steady before the long frame");
        t += mode == 2 ? 0.6 : 0.15; pl = lsfg_pacer_plan(&p, 3, 2, 0, t);
        CHECK(pl.generations == 0 && pl.warm == (mode != 2), "mode %d: none at the long frame, warm %d", mode, pl.warm);
        if (mode == 1) { t += 0.15; pl = lsfg_pacer_plan(&p, 3, 2, 0, t); CHECK(!pl.generations && !pl.warm, "a second long frame starts over"); }
        t += 0.04; pl = lsfg_pacer_plan(&p, 3, 2, 0, t);
        CHECK(pl.generations == (mode == 0), "mode %d: %zu after it", mode, pl.generations);
        for (int i = 0; i < 40; i++) { t += 0.04; pl = lsfg_pacer_plan(&p, 3, 2, 0, t); }
        CHECK(pl.generations == 1, "mode %d: generating again", mode);
    }
    lsfg_pacer_reset(&p); p.min_base = 30;
    CHECK(!lsfg_pacer_under_floor(&p, 29.0f) && lsfg_pacer_under_floor(&p, 28.0f), "the floor's tolerance is 5 percent");
    // the panel's room: refreshes in a game frame less the game's own, at most max; unknown times: no limit
    CHECK(lsfg_room(1 / 60.0, 1 / 60.0, 3) == 0 && lsfg_room(1 / 60.0, 1 / 120.46, 3) == 1 && lsfg_room(1 / 30.0, 1 / 60.0, 3) == 1 && lsfg_room(1 / 20.0, 1 / 60.0, 3) == 2, "room");
    CHECK(lsfg_room(0.0155, 1 / 120.0, 3) == 0 && lsfg_room(1 / 30.0, 1 / 120.0, 3) == 3 && lsfg_room(1 / 10.0, 1 / 120.0, 3) == 3, "under 1.9 refreshes none, never above max");
    CHECK(lsfg_room(1 / 30.0, 0, 3) == 3 && lsfg_room(0, 1 / 60.0, 3) == 3, "not known: no limit");
    // 60 fps on 60 Hz (no room): the shared passes run for 29 frames and stop at the 30th, always "no refresh left"; back at 30 fps they run at once, and the third frame
    // generates (beta reads three frames' alpha images)
    lsfg_warmup w; int warm, capped; size_t ng; lsfg_plan x2 = {1, 1}, cold = {0, 0}, x4 = {3, 1}; memset(&w, 0, sizeof w);
    for (int i = 1; i <= 100; i++) {
        ng = lsfg_warmup_step(&w, x2, 0, &warm, &capped);
        CHECK(!ng && capped && warm == (i < LSFG_CAPPED_FRAMES), "no room, frame %d: %zu generated, warm %d, capped %d", i, ng, warm, capped);
    }
    for (int i = 1; i <= 5; i++) {
        ng = lsfg_warmup_step(&w, x2, 1, &warm, &capped);
        CHECK(warm && !capped && ng == (i >= 3 ? 1u : 0u), "room again, frame %d: %zu generated, warm %d, capped %d", i, ng, warm, capped);
    }
    // a single frame without room in a steady game: none for it, warm, and the next one generates; the first frames after a pause of the pacer's own: from the second
    ng = lsfg_warmup_step(&w, x2, 0, &warm, &capped); CHECK(!ng && warm && capped, "one frame without room");
    ng = lsfg_warmup_step(&w, x2, 1, &warm, &capped); CHECK(ng == 1 && warm && !capped, "the frame after it");
    ng = lsfg_warmup_step(&w, cold, 1, &warm, &capped); CHECK(!ng && !warm && !capped, "the pacer pauses");
    ng = lsfg_warmup_step(&w, x2, 1, &warm, &capped); CHECK(!ng && warm, "the first frame after it");
    ng = lsfg_warmup_step(&w, x2, 1, &warm, &capped); CHECK(ng == 1 && warm, "the second");
    // less room than frames wanted: as many as fit; a game with nothing to generate (the pacer's plan is empty) is not called capped
    ng = lsfg_warmup_step(&w, x4, 1, &warm, &capped); CHECK(ng == 1 && warm && capped, "x4 with room for one: %zu", ng);
    ng = lsfg_warmup_step(&w, cold, 0, &warm, &capped); CHECK(!ng && !warm && !capped, "nothing wanted");
    // the GPU time: not known before the first sample, nonsense left out, an average after that; a frame that generated none says nothing about a generated one
    lsfg_cost c; memset(&c, 0, sizeof c);
    lsfg_cost_add(&c, 0, 1, 1); lsfg_cost_add(&c, 2, -1, 1); lsfg_cost_add(&c, 5000, 1, 1); CHECK(c.frame_ms == 0 && c.shared_ms == 0 && c.gen_ms == 0, "not known");
    lsfg_cost_add(&c, 2, 0, 0); CHECK(c.frame_ms == 2 && c.shared_ms == 2 && c.gen_ms == 0, "no generated frame yet");
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 200; i++) lsfg_cost_add(&c, i & 1 ? 2.2 : 1.8, 3, 2);
    CHECK(c.shared_ms > 1.9f && c.shared_ms < 2.1f && c.gen_ms > 1.49f && c.gen_ms < 1.51f && c.frame_ms > 4.9f && c.frame_ms < 5.1f, "2 ms shared, two frames of 1.5: %.2f %.2f %.2f", c.shared_ms, c.gen_ms, c.frame_ms);
    lsfg_cost_add(&c, 50, 3, 2); CHECK(c.frame_ms < 10, "one slow frame does not become the figure: %.2f", c.frame_ms);
    if (fails) { printf("t_lsfg_pacer: %d failed\n", fails); return 1; }
    printf("t_lsfg_pacer: ok\n");
    return 0;
}
