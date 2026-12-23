// What the present thread does before a submission that waits for the frame's timeline value takes the queue lock (Android; vka_present.c vka_present_lock_ready, for the
// present's copy and the frame generation's work; checked by dm/host/tests/t_android_presentwait.c). A submission that waits for a value still pending can block inside
// vkQueueSubmit until it is signalled (Turnip on KGSL: 25-35 ms a frame with the lock held, so every replay submission behind it waited). In this order:
// 1. the frame's value waited for on the CPU, without the lock; only a value already handed to the queue (any other is dealt with in 3), and not after a hang;
// 2. the lock taken with no gate pending, or after gate_max ns with one still pending: let go of while it waits;
// 3. under the lock, the value held to the last one handed to the queue: the queue runs its batches in order, so a wait for a later one would never end.
// It returns with the lock held, whatever happened. Pure: every wait and the lock are the caller's functions
#ifndef VKA_PRESENT_WAIT_H
#define VKA_PRESENT_WAIT_H
#include <stdint.h>

typedef struct {
    int (*hung)(void);
    uint64_t (*queued)(void);               // the highest timeline value handed to the queue
    void (*fence_wait)(uint64_t fence);     // bounded by the hang time
    void (*lock)(void), (*unlock)(void);
    int (*gates)(void);                     // gates added and not yet opened
    void (*gate_drain)(uint64_t timeout_ns);
    uint64_t (*now)(void);                  // ns
} vkpw_ops;
// gate_waited: the time spent waiting for gates to open when it had to (gate_had); gate_left: gates still pending under the lock; clamped: fence was lowered from this value (0: not)
typedef struct vkpw_out { int gate_had, gate_left; uint64_t gate_waited, gate_max, clamped; } vkpw_out;

static inline vkpw_out vkpw_lock_ready(const vkpw_ops *o, uint64_t *fence, int prewait, uint64_t gate_max) {
    vkpw_out r = {0, 0, 0, gate_max, 0};
    if (*fence && prewait && !o->hung() && *fence <= o->queued()) o->fence_wait(*fence);
    uint64_t t0 = o->now();
    for (;;) {
        o->lock();
        r.gate_left = o->hung() ? 0 : o->gates();
        uint64_t dt = o->now() - t0;
        if (!r.gate_left || dt >= gate_max) break;
        o->unlock();   // (the gated submission and its opening need no lock of ours, but the replay's other submissions take this one)
        r.gate_had = 1; o->gate_drain(gate_max - dt);
    }
    if (r.gate_had) r.gate_waited = o->now() - t0;
    uint64_t q = o->queued();
    if (*fence > q) { r.clamped = *fence; *fence = q; }
    return r;
}
#endif
