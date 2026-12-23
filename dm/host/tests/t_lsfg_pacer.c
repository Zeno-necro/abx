// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation's pacer (dm/gfx/vk_android/lsfg/lsfg_pacer.c) on a clock of the test's own: which steady game rates get generated frames, with the fixed multiplier and
// with a target rate, and the floor of a game whose speed follows its measured rate (DM_LSFG_MIN_FPS): a game held at the floor's own rate measures just under it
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

int main(void) {
    double r;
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
    if (fails) { printf("t_lsfg_pacer: %d failed\n", fails); return 1; }
    printf("t_lsfg_pacer: ok\n");
    return 0;
}
