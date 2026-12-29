// The way from one frame's last GPU work to the next frame's first (Android; the "between frames" line of the replay statistics, checked by
// dm/host/tests/t_android_relay.c). A game that waits for its frame on the GPU before it submits the next one leaves the GPU idle for the length of that way: the completion
// thread sees the end, the game's thread wakes up, it submits, the replay worker begins the submission and ends its first part, the encoder thread gives that to the queue.
// Each step is timed on the host's clock and added up over the ways that ran through all of them. No Vulkan here: C11 atomics only
#ifndef VKA_RELAY_H
#define VKA_RELAY_H
#include <stdatomic.h>
#include <stdint.h>

#define VKRL_BREAK_NS 30000000ull   // a way with a step this long is no frame's (a loading screen, a pause, a stall that has its own lines): left out
enum { VKRL_RING = 64 };
enum { VKRL_WAKE, VKRL_SUBMIT, VKRL_WALK, VKRL_BEGIN, VKRL_RECORD, VKRL_QUEUE, VKRL_STEPS };   // VKRL_WALK is a part of VKRL_SUBMIT
typedef struct {
    struct { _Atomic uint64_t fence, t; } done[VKRL_RING];             // when a fence was seen done (the completion thread)
    _Atomic uint64_t woke, lag;                                        // the game's last blocked wait that ended (0: none since the last submission), and its VKRL_WAKE + 1
    struct { _Atomic uint64_t fence; uint64_t t, lag, sub, walk; } push[VKRL_RING];   // a submission that continues a way (the game's thread; its fence written last)
    uint64_t step[VKRL_STEPS], t; int on;                              // the way being recorded (the replay thread, then the thread that gives the part to the queue)
    _Atomic uint64_t sum[VKRL_STEPS], n;
} vkrl;

static inline void vkrl_done(vkrl *r, uint64_t fence, uint64_t t) {
    unsigned k = (unsigned)(fence % VKRL_RING);
    atomic_store(&r->done[k].fence, 0); atomic_store(&r->done[k].t, t); atomic_store(&r->done[k].fence, fence);
}
// The game's wait for fence blocked, and ended at t with the fence done
static inline void vkrl_woke(vkrl *r, uint64_t fence, uint64_t t) {
    unsigned k = (unsigned)(fence % VKRL_RING);
    uint64_t d = atomic_load(&r->done[k].t);
    if (atomic_load(&r->done[k].fence) != fence) return;
    atomic_store(&r->lag, (t > d ? t - d : 0) + 1); atomic_store(&r->woke, t);
}
// The game submits (its work in the host from t0 to t, handing over at t): the first submission after a wait continues that wait's way
static inline int vkrl_push(vkrl *r, uint64_t fence, uint64_t t0, uint64_t t) {
    uint64_t w = atomic_exchange(&r->woke, 0), l = atomic_load(&r->lag);
    if (!w || !l || t < w) return 0;
    unsigned k = (unsigned)(fence % VKRL_RING);
    atomic_store(&r->push[k].fence, 0);
    r->push[k].t = t; r->push[k].lag = l - 1; r->push[k].sub = t - w; r->push[k].walk = t > t0 ? t - t0 : 0;
    atomic_store(&r->push[k].fence, fence);
    return 1;
}
// The replay begins the submission with this fence at t
static inline void vkrl_begin(vkrl *r, uint64_t fence, uint64_t t) {
    unsigned k = (unsigned)(fence % VKRL_RING);
    r->on = 0;
    if (!fence || atomic_load(&r->push[k].fence) != fence) return;
    r->step[VKRL_WAKE] = r->push[k].lag; r->step[VKRL_SUBMIT] = r->push[k].sub; r->step[VKRL_WALK] = r->push[k].walk;
    r->step[VKRL_BEGIN] = t > r->push[k].t ? t - r->push[k].t : 0;
    r->t = t; r->on = 1;
    atomic_store(&r->push[k].fence, 0);   // (a submission gone on with after a park does not begin twice)
}
// A part (or the whole submission) ended at t. 1: it is the first of a way, whose vkrl_queued follows on the thread that gives it to the queue
static inline int vkrl_hand(vkrl *r, uint64_t t) {
    if (!r->on) return 0;
    r->on = 0; r->step[VKRL_RECORD] = t > r->t ? t - r->t : 0; r->t = t;
    return 1;
}
static inline void vkrl_queued(vkrl *r, uint64_t t) {
    r->step[VKRL_QUEUE] = t > r->t ? t - r->t : 0;
    for (int i = 0; i < VKRL_STEPS; i++) if (r->step[i] >= VKRL_BREAK_NS) return;
    for (int i = 0; i < VKRL_STEPS; i++) atomic_fetch_add_explicit(&r->sum[i], r->step[i], memory_order_relaxed);
    atomic_fetch_add(&r->n, 1);
}
#endif
