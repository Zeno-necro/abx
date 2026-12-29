// A frame's GPU time (dm/gfx/vk_android/vka_gputag.h, vka_exec.c "GPU time"): submissions of two frames interleaved with the presents, each frame's own sum, never a partial
// one, "not in yet" for an open frame, a frame without submissions, and the ring's places changing hands
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_gputag.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define MS 1000000ull

int main(void) {
    static vkgt g;
    CHECK(vkgt_ms(&g, 0, 0) == -1 && vkgt_ms(&g, 7, 0) == -1, "nothing begun: nothing known");

    // 4 submissions a frame, the GPU two submissions behind the recording: at every step each frame reads -1 or its own whole sum (frame f: 4 times f + 1 ms busy)
    enum { NF = 200, NS = 4 }; int seen = 0;
    for (int i = 0; i < NF * NS + 2; i++) {
        if (i < NF * NS) CHECK(vkgt_begin(&g, (uint64_t)(i / NS)), "begin %d", i);
        if (i >= 2) { uint64_t f = (uint64_t)((i - 2) / NS); CHECK(vkgt_done(&g, f, (f + 1) * MS, (f + 2) * MS), "done %d", i); }
        for (uint64_t f = 0; f < NF; f++) {
            double b = vkgt_ms(&g, f, 0), s = vkgt_ms(&g, f, 1);
            if (b < 0) { CHECK(s < 0, "frame %d: a span and no busy time", (int)f); continue; }
            seen++;
            CHECK(b == 4.0 * (double)(f + 1) && s == 4.0 * (double)(f + 2), "step %d frame %d: %.1f busy, %.1f span", i, (int)f, b, s);
        }
    }
    CHECK(seen > 1000, "values were read (%d)", seen);
    CHECK(vkgt_ms(&g, NF - 1, 0) == -1, "the last frame is open: more of it may come");
    CHECK(vkgt_ms(&g, NF - 2, 0) == 4.0 * (NF - 1), "the one before it is in");

    // Between two submissions of a frame nothing runs: still open, so no partial sum; the next frame's first submission closes it
    memset(&g, 0, sizeof g);
    vkgt_begin(&g, 10); vkgt_done(&g, 10, 5 * MS, 6 * MS);
    CHECK(vkgt_ms(&g, 10, 0) == -1, "one submission done, another may come");
    vkgt_begin(&g, 10); vkgt_begin(&g, 11);
    CHECK(vkgt_ms(&g, 10, 0) == -1, "closed, its second one still running");
    vkgt_done(&g, 11, 1 * MS, 1 * MS);
    CHECK(vkgt_ms(&g, 10, 0) == -1, "the next frame's being done changes nothing");
    vkgt_done(&g, 10, 7 * MS, 9 * MS);
    CHECK(vkgt_ms(&g, 10, 0) == 12 && vkgt_ms(&g, 10, 1) == 15, "whole");
    vkgt_begin(&g, 13);
    CHECK(vkgt_ms(&g, 12, 0) == -1, "a frame without submissions");
    CHECK(vkgt_ms(&g, 11, 0) == 1, "the one before it");

    // Places change hands after VKGT_N frames; what is that far behind is dropped, at its begin and at its end
    memset(&g, 0, sizeof g);
    vkgt_begin(&g, 1); vkgt_begin(&g, 2); vkgt_done(&g, 2, 3 * MS, 3 * MS);
    vkgt_begin(&g, 1 + VKGT_N);
    CHECK(vkgt_ms(&g, 1, 0) == -1 && vkgt_ms(&g, 2, 0) == 3, "frame 1's place taken, frame 2's not");
    CHECK(!vkgt_done(&g, 1, 9 * MS, 9 * MS), "a late end is dropped");
    CHECK(!vkgt_begin(&g, 1), "a late begin is dropped");
    vkgt_done(&g, 1 + VKGT_N, 2 * MS, 2 * MS); vkgt_begin(&g, 2 + VKGT_N);
    CHECK(vkgt_ms(&g, 1 + VKGT_N, 0) == 2, "the new owner's own time: %.1f", vkgt_ms(&g, 1 + VKGT_N, 0));
    CHECK(vkgt_ms(&g, 2, 0) == -1, "frame 2 is no longer kept");

    // Where the GPU stood still. Two frames of two submissions: 0.3 ms idle inside each submission, 0.5 between a frame's two, 4 between the frames
    vkgt_idle d; memset(&d, 0, sizeof d);
    uint64_t t = 100 * MS;
    for (uint64_t s = 1; s <= 8; s++) { vkgt_gap(&d, s, (s + 1) / 2, t, t + 6 * MS, 3 * MS / 10); t += 6 * MS + (s & 1 ? MS / 2 : 4 * MS); }
    CHECK(d.in_ns == 24 * MS / 10 && d.sub_ns == 2 * MS && d.frm_ns == 12 * MS && d.frames == 3 && d.breaks == 0, "four frames: %.1f in, %.1f between, %.1f frames (%d)", d.in_ns / 1e6, d.sub_ns / 1e6, d.frm_ns / 1e6, (int)d.frames);
    // A submission not fed (its timestamps not read) leaves no gap across it; the next pair counts again
    vkgt_gap(&d, 10, 5, t + 10 * MS, t + 12 * MS, 0);
    CHECK(d.frm_ns == 12 * MS && d.frames == 3 && d.breaks == 0, "no gap over a submission left out");
    vkgt_gap(&d, 11, 6, t + 13 * MS, t + 14 * MS, 0);
    CHECK(d.frm_ns == 13 * MS && d.frames == 4, "the next pair counts");
    // A top written while the submission before it still ran: no gap, never a wrapped one
    vkgt_gap(&d, 12, 7, t + 13 * MS, t + 15 * MS, 0);
    CHECK(d.frm_ns == 13 * MS && d.frames == 5, "work handed over in time: nothing idle");
    // A loading screen's gap and a stall inside a submission are breaks, not idle time of a frame
    vkgt_gap(&d, 13, 8, t + 415 * MS, t + 416 * MS, 0);
    vkgt_gap(&d, 14, 9, t + 417 * MS, t + 900 * MS, 480 * MS);
    CHECK(d.breaks == 2 && d.frm_ns == 14 * MS && d.in_ns == 24 * MS / 10, "breaks apart: %d, %.1f ms", (int)d.breaks, d.frm_ns / 1e6);

    if (fails) { printf("t_android_gputag: %d failed\n", fails); return 1; }
    printf("t_android_gputag: ok\n");
    return 0;
}
