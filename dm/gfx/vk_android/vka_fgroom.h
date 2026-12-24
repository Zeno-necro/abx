// Whether the display queue has room for a game frame's generated images (Android; DM_LSFG_ROOM, vka_present.c vka_present_room; checked by
// dm/host/tests/t_android_fgroom.c). With frame generation x2 on a 60 Hz panel every game frame hands over two images, and FIFO shows one a refresh. After a late frame the
// game runs quicker than two refreshes a frame to catch up; the swapchain's images fill, and vkAcquireNextImageKHR then blocks until the compositor lets the oldest one
// go: up to two refreshes, with the present thread, and the game behind it (mtl_present_wait), standing still. No image can be shown for less than a refresh (lsfg_hold), so
// a full queue never drains while every game frame has two images; it only adds its length to the time a button takes to be seen. One generated image left out drains it by
// a refresh.
// The model: image i of a swapchain of n images can be acquired once image i - n + 2 is on the screen, since that lets image i - n + 1 go. When it is on the screen is
// the time asked for it plus a delay the phone decides (the compositor's, the panel's), which is learned from acquires that did block: when they returned, less that time.
// Until one blocked, nothing is known and nothing is left out. Times are CLOCK_MONOTONIC in ns; no Vulkan here
#ifndef VKA_FGROOM_H
#define VKA_FGROOM_H
#include <stdint.h>

enum { FGR_RING = 16, FGR_WATCH = 300, FGR_WINDOW = 600 };   // FGR_WATCH: game frames only watched before the first image may be left out; FGR_WINDOW: a report's
#define FGR_BLOCKED 2000000ull      // an acquire that took longer waited for an image (a free one is handed out well under this)
#define FGR_DELAY_MAX 100000000ll   // a delay beyond this either way is a stall of something else, not the display's
enum { FGR_NONE, FGR_IDLE, FGR_START, FGR_REPORT, FGR_OFF };   // fgr_frame's answers
typedef struct {
    uint64_t at[FGR_RING]; uint32_t n;   // the time asked for each image presented since the chain of times began, by its number; n of them
    int64_t delay; int known;            // the learned delay
    int phase;                           // 0 watching, 1 leaving images out, 2 off
    uint32_t frames, cut, over, bad; int idle;   // the window's game frames, those with images left out, those that waited over the limit all the same; windows in a row that say no
    uint64_t wait, most;                 // the window's acquire waits
    double before, before_most;          // a game frame's while only watched, ms
    struct { uint32_t frames, cut; double wait, most; } last;   // the last window, for its log line (ms)
} fgr;

static inline void fgr_queue_new(fgr *r) { r->n = 0; r->known = 0; r->delay = 0; }   // a new swapchain: other images, perhaps another number of them
static inline void fgr_present(fgr *r, uint64_t at) { if (!at) { r->n = 0; return; } r->at[r->n++ % FGR_RING] = at; }   // an image handed over for time at (0: without a time, which ends the chain)
// The time the image extra places after the next one can be acquired, the images between them shown hold ns each; 0 = not known
static inline uint64_t fgr_free_at(const fgr *r, uint32_t images, uint32_t extra, uint64_t hold) {
    if (!r->known || images < 3 || images > FGR_RING || r->n < images) return 0;
    uint32_t k = r->n + extra + 2 - images;
    uint64_t t = k < r->n ? r->at[k % FGR_RING] : r->at[(r->n - 1) % FGR_RING] + (uint64_t)(k - r->n + 1) * hold;
    return (uint64_t)((int64_t)t + r->delay);
}
static inline uint64_t fgr_wait(const fgr *r, uint32_t images, uint32_t extra, uint64_t hold, uint64_t now) {
    uint64_t t = fgr_free_at(r, images, extra, hold); return t > now ? t - now : 0;
}
// An acquire of the next image, from t0 to t1. One that waited says when the image came free; one that did not says it was free by then, so the delay is no longer than that
static inline void fgr_acquired(fgr *r, uint32_t images, uint64_t t0, uint64_t t1) {
    if (images < 3 || images > FGR_RING || r->n < images) return;
    int64_t d = (int64_t)(t1 - r->at[(r->n + 2 - images) % FGR_RING]);
    if (t1 - t0 >= FGR_BLOCKED) {
        if (d > FGR_DELAY_MAX || d < -FGR_DELAY_MAX) return;
        if (r->known) r->delay += (d - r->delay) / 4; else { r->delay = d; r->known = 1; }
    } else if (r->known && d < r->delay) r->delay = d;
}
// How many of ng generated images can go before the game's own with no acquire waiting longer than limit (the game's image is the last, so its wait is the longest)
static inline int fgr_room(const fgr *r, uint32_t images, int ng, uint64_t hold, uint64_t now, uint64_t limit) {
    int g = ng; while (g > 0 && fgr_wait(r, images, (uint32_t)g, hold, now) > limit) g--;
    return g;
}
// One game frame that wanted generated images: its acquires waited wait ns, cut: some were left out. FGR_IDLE: watched, and no acquire waited (said once, still watching);
// FGR_START: images may be left out from here on; FGR_REPORT: a window for the log (last); FGR_OFF: that, and off for good: more than a third of the game frames
// lose images, or frames still wait over the limit though images are left out, twice in a row. The queue does not follow the model on this phone
static inline int fgr_frame(fgr *r, uint64_t wait, int cut, uint64_t limit) {
    if (r->phase == 2) return FGR_NONE;
    r->frames++; r->cut += cut != 0; r->over += wait > limit + 4000000ull; r->wait += wait; if (wait > r->most) r->most = wait;
    if (r->frames < (r->phase ? FGR_WINDOW : FGR_WATCH)) return FGR_NONE;
    double mean = (double)r->wait / 1e6 / r->frames, most = (double)r->most / 1e6;
    int no = r->phase && (r->cut * 3 > r->frames || (r->cut * 20 >= r->frames && r->over * 4 > r->frames)), e;
    r->bad = no ? r->bad + 1 : 0;
    r->last.frames = r->frames; r->last.cut = r->cut; r->last.wait = mean; r->last.most = most;
    if (r->phase) { e = r->bad >= 2 ? FGR_OFF : FGR_REPORT; if (e == FGR_OFF) r->phase = 2; }
    else if (r->known) { r->phase = 1; r->before = mean; r->before_most = most; e = FGR_START; }
    else e = r->idle++ ? FGR_NONE : FGR_IDLE;
    r->frames = r->cut = r->over = 0; r->wait = r->most = 0;
    return e;
}
#endif
