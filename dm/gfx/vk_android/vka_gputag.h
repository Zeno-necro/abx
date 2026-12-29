// Each frame's GPU time (Android; vka_exec.c "GPU time", checked by dm/host/tests/t_android_gputag.c): a ring of the last VKGT_N frames, to which each submission adds its
// busy time and span once its fence is done, under the frame it was recorded for. The replay worker runs behind the game, so that frame is the submission's own (vka_exec.c
// sub_frame), not the one the game presents by then: tagged with the latter, one frame got the submissions of two and the next none (46.2 / 0.0 / 54.4 ms in a row).
// A frame's sum is whole only when all its submissions are begun and done. Nothing marks its last one, so a frame counts as open until a later frame's first submission
// begins, and an open frame reads -1 ("not in yet"), as does one with a submission still running. (A submission parked at a GPU wait and gone on with after the next
// frame's first one adds to its frame late: the sum read before that is short of it.) No Vulkan here: C11 atomics only, one thread begins, any thread reads
#ifndef VKA_GPUTAG_H
#define VKA_GPUTAG_H
#include <stdatomic.h>
#include <stdint.h>

enum { VKGT_N = 64 };   // frames kept
typedef struct {
    struct { _Atomic uint64_t key, ns, span; _Atomic int pending; } r[VKGT_N];   // key: frame + 1 (0: none)
    _Atomic uint64_t open;   // the highest frame begun + 1 (0: none yet)
} vkgt;

// A submission of frame f begins. 0: a newer frame has f's place in the ring already (f is VKGT_N or more frames behind), so nothing of it is kept
static inline int vkgt_begin(vkgt *g, uint64_t f) {
    unsigned k = (unsigned)(f % VKGT_N); uint64_t key = atomic_load(&g->r[k].key);
    if (key > f + 1) return 0;
    if (f + 1 > atomic_load(&g->open)) atomic_store(&g->open, f + 1);   // (before the place changes hands: a reader of f sees it open)
    if (key != f + 1) {
        atomic_store(&g->r[k].key, 0);
        atomic_store(&g->r[k].ns, 0); atomic_store(&g->r[k].span, 0); atomic_store(&g->r[k].pending, 0);
        atomic_store(&g->r[k].key, f + 1);
    }
    atomic_fetch_add(&g->r[k].pending, 1);
    return 1;
}
// A submission of frame f (one vkgt_begin took) is done, with its busy time and span; both 0 when its timestamps could not be read. 0: another frame has the place by now
static inline int vkgt_done(vkgt *g, uint64_t f, uint64_t busy_ns, uint64_t span_ns) {
    unsigned k = (unsigned)(f % VKGT_N);
    if (atomic_load(&g->r[k].key) != f + 1) return 0;
    atomic_fetch_add(&g->r[k].ns, busy_ns); atomic_fetch_add(&g->r[k].span, span_ns);
    atomic_fetch_sub(&g->r[k].pending, 1);
    return 1;
}
// Frame f's GPU ms: its submissions' busy times, or (span) first part's start to last part's end of each. -1: not in yet, no submission, or no longer kept
static inline double vkgt_ms(vkgt *g, uint64_t f, int span) {
    unsigned k = (unsigned)(f % VKGT_N);
    if (f + 1 >= atomic_load(&g->open) || atomic_load(&g->r[k].key) != f + 1 || atomic_load(&g->r[k].pending)) return -1;
    uint64_t v = atomic_load(span ? &g->r[k].span : &g->r[k].ns);
    return atomic_load(&g->r[k].key) == f + 1 ? (double)v / 1e6 : -1;   // (the place may have changed hands meanwhile)
}

// Where the GPU stood still (the "GPU idle" line): inside a submission (it had run the parts handed over and waited for the recording of the next), between two
// submissions of a frame, and between two frames (what the game, its wait for the GPU and the start of the next frame's recording took). Fed once per submission, in the
// order the queue ran them, by one thread; a gap is only taken between two that followed each other (seq), and one of VKGT_BREAK_NS or more is no frame's (a loading
// screen, a pause, a stall that has its own lines): counted apart
#define VKGT_BREAK_NS 30000000ull
typedef struct {
    uint64_t seq, frame, end; int have;       // the submission fed last
    uint64_t in_ns, sub_ns, frm_ns;           // sums since the start
    uint64_t frames, breaks;                  // gaps between frames taken, and left out
} vkgt_idle;
// begin, end: its first part's top and last part's bottom, ns; in_ns: its span less its busy time
static inline void vkgt_gap(vkgt_idle *g, uint64_t seq, uint64_t frame, uint64_t begin, uint64_t end, uint64_t in_ns) {
    if (in_ns < VKGT_BREAK_NS) g->in_ns += in_ns; else g->breaks++;
    if (g->have && seq == g->seq + 1) {
        uint64_t gap = begin > g->end ? begin - g->end : 0;   // (a top is written while the work before it still runs: no gap)
        if (gap >= VKGT_BREAK_NS) g->breaks++;
        else if (frame == g->frame) g->sub_ns += gap;
        else { g->frm_ns += gap; g->frames++; }
    }
    g->have = 1; g->seq = seq; g->frame = frame; g->end = end;
}
#endif
