// The steps from one frame's GPU end to the next frame's first work (dm/gfx/vk_android/vka_relay.h): a run of frames adds each step up, a submission without a wait before
// it continues no way, only the first submission after a wait does, a loading screen is left out, and a place of the rings that changed hands is not read
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_relay.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define US 1000ull

static vkrl r;
int main(void) {
    // 100 frames of three submissions; the game waits for its previous frame before the first one
    uint64_t t = 1000000 * US, fence = 0;
    for (int f = 0; f < 100; f++) {
        if (f) { vkrl_done(&r, fence, t); vkrl_woke(&r, fence, t + 200 * US); t += 1200 * US; }
        for (int s = 0; s < 3; s++) {
            fence++;
            int way = vkrl_push(&r, fence, t - 100 * US, t);
            CHECK(way == (f && !s), "frame %d submission %d: way %d", f, s, way);
            vkrl_begin(&r, fence, t + 50 * US);
            int first = vkrl_hand(&r, t + 650 * US);
            CHECK(first == (f && !s), "frame %d submission %d: first part %d", f, s, first);
            CHECK(!vkrl_hand(&r, t + 900 * US), "its second part is not the first");
            if (first) vkrl_queued(&r, t + 700 * US);
            t += 3000 * US;
        }
    }
    static const uint64_t want[VKRL_STEPS] = {200 * US, 1000 * US, 100 * US, 50 * US, 600 * US, 50 * US};
    CHECK(atomic_load(&r.n) == 99, "ways: %d", (int)atomic_load(&r.n));
    for (int i = 0; i < VKRL_STEPS; i++) CHECK(atomic_load(&r.sum[i]) == 99 * want[i], "step %d: %.1f us", i, atomic_load(&r.sum[i]) / 99e3);

    // A loading screen between a wait and the next submission is no frame's way
    vkrl_done(&r, fence, t); vkrl_woke(&r, fence, t); t += 400000 * US; fence++;
    CHECK(vkrl_push(&r, fence, t, t) == 1, "continued"); vkrl_begin(&r, fence, t); CHECK(vkrl_hand(&r, t) == 1, "its first part"); vkrl_queued(&r, t);
    CHECK(atomic_load(&r.n) == 99, "left out");
    // A fence whose end was not kept (another took its place, or none was seen): the wait begins no way
    vkrl_done(&r, 5, t); vkrl_done(&r, 5 + VKRL_RING, t);
    vkrl_woke(&r, 5, t); CHECK(!vkrl_push(&r, ++fence, t, t), "an end no longer kept");
    vkrl_woke(&r, 7777, t); CHECK(!vkrl_push(&r, ++fence, t, t), "an end not seen");
    // A submission parked and begun again counts once
    vkrl_done(&r, fence, t); vkrl_woke(&r, fence, t); fence++;
    CHECK(vkrl_push(&r, fence, t, t) == 1, "continued"); vkrl_begin(&r, fence, t); vkrl_begin(&r, fence, t); CHECK(!vkrl_hand(&r, t), "begun again: no way of its own");
    // Clocks read out of order never wrap
    vkrl_done(&r, fence, t); vkrl_woke(&r, fence, t - 5 * US); fence++;
    CHECK(vkrl_push(&r, fence, t + US, t) == 1, "continued"); vkrl_begin(&r, fence, t - US); CHECK(vkrl_hand(&r, t - 2 * US) == 1, "its first part"); vkrl_queued(&r, t - 3 * US);
    CHECK(atomic_load(&r.n) == 100, "counted"); for (int i = 0; i < VKRL_STEPS; i++) CHECK(atomic_load(&r.sum[i]) <= 99 * want[i] + 5 * US, "step %d did not wrap", i);

    if (fails) { printf("t_android_relay: %d failed\n", fails); return 1; }
    printf("t_android_relay: ok\n");
    return 0;
}
