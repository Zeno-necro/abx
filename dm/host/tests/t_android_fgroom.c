// The display queue's room for generated frames (dm/gfx/vk_android/vka_fgroom.h; DM_LSFG_ROOM): what is known when, the learned delay, and a game held to 30 fps that catches up
// after late frames on a model of a 60 Hz FIFO display with four images: acquires wait two refreshes without the rule, and at most its limit with it
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_fgroom.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define MS 1000000ull
enum { N = 6000, IMGS = 4 };
static const uint64_t T = 16683350ull;

typedef struct { uint64_t most, wait, last; unsigned cut, shown, off; } res;   // from the game frame the rule starts at on; last: when the last game frame was handed over
static res run(int room, int late_every) {
    static uint64_t shown[2 * N + 2]; unsigned n = 0;   // when each image comes on the screen
    fgr r; memset(&r, 0, sizeof r);
    res o; memset(&o, 0, sizeof o);
    uint64_t sched = 1000 * MS, lim = T + T / 4, desired = 0, ready = sched, done[2] = {0, 0};
    for (unsigned i = 0; i < N; i++) {
        // The game: 24 ms of work a frame, 70 for a late one, begun when it is due (30 a second, time owed up to 100 ms) and once the frame before last was handed over
        uint64_t s = ready > sched ? ready : sched; if (done[i & 1] > s) s = done[i & 1];
        if (s > sched + 100 * MS) sched = s - 100 * MS;
        sched += 33333333ull;
        ready = s + (late_every && i % (unsigned)late_every == 7 ? 70 : 24) * MS;
        uint64_t t = ready > done[(i + 1) & 1] ? ready : done[(i + 1) & 1], wait = 0, hold = T; int ng = 1;
        if (room && r.phase == 1) ng = fgr_room(&r, IMGS, 1, T, t, lim);
        int cut = !ng;
        for (int g = 0; g <= ng; g++) {
            uint64_t a = t;
            if (n >= IMGS) { uint64_t f = shown[n - IMGS + 1] + 3 * MS; if (f > a) a = f; }   // the image before that one goes back 3 ms after it is on the screen
            fgr_acquired(&r, IMGS, t, a + MS / 5);
            wait += a - t; t = a + MS / 5;
            desired = desired && desired + hold > t ? desired + hold : t;
            fgr_present(&r, desired);
            uint64_t v = desired - T / 2 > t + 2 * MS ? desired - T / 2 : t + 2 * MS; v = (v / T + 1) * T;
            if (n && v < shown[n - 1] + T) v = shown[n - 1] + T;
            shown[n++] = v;
        }
        done[i & 1] = t;
        if (i >= 2 * FGR_WATCH) { o.wait += wait; if (wait > o.most) o.most = wait; o.cut += (unsigned)cut; }
        if (fgr_frame(&r, wait, cut, lim) == FGR_OFF) o.off = 1;
    }
    o.shown = n; o.last = done[(N - 1) & 1];
    return o;
}

int main(void) {
    fgr r; memset(&r, 0, sizeof r);
    CHECK(fgr_room(&r, 4, 3, T, 1000 * MS, T) == 3, "nothing known: all go");
    for (unsigned i = 0; i < 6; i++) fgr_present(&r, 1000 * MS + i * T);   // images 0 to 5; the next, 6, can be acquired once image 4 is on the screen
    CHECK(fgr_free_at(&r, 4, 0, T) == 0, "no acquire has waited: not known");
    fgr_acquired(&r, 4, 1000 * MS + 3 * T, 1000 * MS + 4 * T + 5 * MS);
    CHECK(r.known && r.delay == (int64_t)(5 * MS), "learned from one that waited: %lld", (long long)r.delay);
    CHECK(fgr_free_at(&r, 4, 0, T) == 1000 * MS + 4 * T + 5 * MS, "the next image");
    CHECK(fgr_free_at(&r, 4, 1, T) == 1000 * MS + 5 * T + 5 * MS, "the one after it");
    CHECK(fgr_free_at(&r, 4, 2, T) == 1000 * MS + 6 * T + 5 * MS, "one that waits for the next image itself");
    CHECK(fgr_wait(&r, 4, 0, T, 1000 * MS + 9 * T) == 0, "free by now");
    uint64_t now = 1000 * MS + 4 * T + 5 * MS;   // waits: 0, T, 2 T, 3 T
    CHECK(fgr_room(&r, 4, 3, T, now, T + T / 4) == 1, "one of three fits");
    CHECK(fgr_room(&r, 4, 3, T, now, T / 2) == 0, "none fits");
    CHECK(fgr_room(&r, 4, 3, T, now, 4 * T) == 3, "all fit");
    fgr_acquired(&r, 4, now - 2 * MS, now - 2 * MS + 1000);   // free 2 ms before the model said (and a moment)
    CHECK(r.delay == (int64_t)(3 * MS) + 1000, "an acquire that did not wait shortens the delay: %lld", (long long)r.delay);
    fgr_acquired(&r, 4, now, now + 500 * MS);
    CHECK(r.delay == (int64_t)(3 * MS) + 1000, "a stall is not the display's delay");
    CHECK(fgr_free_at(&r, 2, 0, T) == 0 && fgr_free_at(&r, 17, 0, T) == 0, "image counts outside the model");
    fgr_present(&r, 0); CHECK(r.n == 0 && fgr_free_at(&r, 4, 0, T) == 0, "an image without a time ends the chain");
    fgr_queue_new(&r); CHECK(!r.known, "a new swapchain is learned anew");

    // Watched without a wait: said once, nothing starts
    memset(&r, 0, sizeof r); int idle = 0, other = 0;
    for (int i = 0; i < 5 * FGR_WATCH; i++) { int e = fgr_frame(&r, 100000, 0, T); idle += e == FGR_IDLE; other += e != FGR_IDLE && e != FGR_NONE; }
    CHECK(idle == 1 && !other && r.phase == 0, "watched: %d %d", idle, other);
    // Too many left out: off at the second window, then silent
    memset(&r, 0, sizeof r); r.known = 1; int start = 0, off = 0, rep = 0;
    for (int i = 0; i < FGR_WATCH + 4 * FGR_WINDOW; i++) { int e = fgr_frame(&r, 100000, i & 1, T); start += e == FGR_START; rep += e == FGR_REPORT; off += e == FGR_OFF; }
    CHECK(start == 1 && rep == 1 && off == 1 && r.phase == 2, "off: %d %d %d", start, rep, off);

    for (int k = 0; k < 2; k++) {
        res a = run(0, k ? 30 : 0), b = run(1, k ? 30 : 0);
        printf("%s: without: %.1f ms at most, %.1f a game frame, %u images; with: %.1f at most, %.1f a game frame, %u images, %u game frames lost theirs\n", k ? "a late frame in 30" : "steady",
               a.most / 1e6, a.wait / 1e6 / (N - 2 * FGR_WATCH), a.shown, b.most / 1e6, b.wait / 1e6 / (N - 2 * FGR_WATCH), b.shown, b.cut);
        if (k) CHECK(a.most > T + T / 2, "the queue fills without the rule: %.1f ms", a.most / 1e6);
        CHECK(b.most <= T + T / 4 + MS, "no acquire over the limit with it: %.1f ms", b.most / 1e6);
        CHECK(!b.off && b.cut * 10 < N, "few images left out: %u", b.cut);
        CHECK(b.last <= a.last + 40 * MS, "the game is no slower");
    }
    printf("t_android_fgroom: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
