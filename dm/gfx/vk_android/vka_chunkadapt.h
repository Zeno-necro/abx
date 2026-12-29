// GPU-aware part cutting (Android; used by vka_exec.c chunk_check with DM_VK_CHUNK_ADAPT, checked by dm/host/tests/t_android_chunkadapt.c).
// A submission goes to the queue in parts (vka_exec.c chunk) by draw count only: DM_VK_CHUNK draws between passes, DM_VK_CHUNK_PASS inside one. Most submissions
// that stay below that count reach the GPU only at their commit, and an idle GPU clocks down meanwhile; a split inside a pass stores and reloads its attachments on a
// tiler and buys nothing while the GPU still has work. With the switch on: between passes a part is also cut once it has DM_VK_CHUNK_MIN draws when the GPU is idle
// (starved), and inside a pass it is split only when the GPU is idle (otherwise asked again VKCA_EVERY draws later). Parts are also ended by the time their recording took
// (vkca_by_time, below). Pure functions: no Vulkan, so they run on the Mac
#ifndef VKA_CHUNKADAPT_H
#define VKA_CHUNKADAPT_H
#include <stdint.h>

enum { VKCA_EVERY = 32 };   // draws between two looks at the GPU (a look reads a fence value and one timestamp query)

// The GPU has nothing left to run: the bottom timestamp of the last work handed to the queue was written (last_bottom: the last part of this submission, or the previous
// submission's end while none of this one was handed over; one queue, in order, so everything before it ran too; work still on the encoder thread has none). While nothing
// of this submission was handed over the previous one's fence (prev_done) says it as well, later: the completion thread publishes it. Without timestamps (ts_ok 0) handed
// parts count as busy
static inline int vkca_starved(int prev_done, uint32_t handed, int ts_ok, int last_bottom) {
    if (ts_ok && last_bottom) return 1;
    return !handed && prev_done;
}
// A bottom timestamp read without waiting: got (the query read VK_SUCCESS), v its value, and the value read when the part was handed (old, old_ok): the slot's queries
// keep their previous use's values until the GPU runs this use's reset, so a value equal to that one is not this part's
static inline int vkca_bottom_new(int got, uint64_t v, int old_ok, uint64_t old) { return got && (!old_ok || v != old); }

// The GPU looked at once in VKCA_EVERY draws: the answer is kept until then (valid 0: look at the next ask)
typedef int (*vkca_probe)(void *ctx);
typedef struct { uint64_t at; int v, valid; } vkca_rate;
static inline int vkca_starved_rl(vkca_rate *r, uint64_t draws, vkca_probe p, void *ctx) {
    if (r->valid && draws - r->at < VKCA_EVERY) return r->v;
    r->at = draws; r->valid = 1; r->v = p(ctx) != 0;
    return r->v;
}

// Between passes (the draw about to come opens a pass, split_ok): cut at chunk draws as without the switch, or earlier at minp draws when the GPU is starved.
// chunk <= 0 (one part a submission) cuts nothing. The GPU is looked at only when the answer matters
enum { VKCA_KEEP = 0, VKCA_CUT = 1, VKCA_CUT_STARVED = 2 };
static inline int vkca_between(uint64_t in, int chunk, int minp, int split_ok, vkca_rate *r, uint64_t draws, vkca_probe p, void *ctx) {
    if (chunk <= 0 || !split_ok) return VKCA_KEEP;
    if (in >= (uint64_t)chunk) return VKCA_CUT;
    if (minp < 1) minp = 1;
    if (in >= (uint64_t)minp && vkca_starved_rl(r, draws, p, ctx)) return VKCA_CUT_STARVED;
    return VKCA_KEEP;
}
// Inside an open pass (open) with cp draws in the part (DM_VK_CHUNK_PASS; 0 off): split only when the GPU is starved. big: the pass's targets are too large to store and
// load (never split, as without the switch)
enum { VKCA_NOSPLIT = 0, VKCA_SPLIT = 1, VKCA_SKIP_BUSY = 2 };
static inline int vkca_in_pass(uint64_t in, int cp, int open, int big, vkca_rate *r, uint64_t draws, vkca_probe p, void *ctx) {
    if (cp <= 0 || in < (uint64_t)cp || !open || big) return VKCA_NOSPLIT;
    return vkca_starved_rl(r, draws, p, ctx) ? VKCA_SPLIT : VKCA_SKIP_BUSY;
}

// By the recording's clock (DM_VK_CHUNK_US, DM_VK_CHUNK_PASS_US, DM_VK_CHUNK_AHEAD_US, DM_VK_CHUNK_GROW). Draws alone leave the GPU idle at the start of a frame that
// begins with dispatches and passes of one draw: a race frame of Mario Kart World holds 1.9-2.4 ms of GPU work in its first ~100 steps, with 0-1 draws each, and
// DM_VK_CHUNK_MIN's 128 draws were reached only after them, so the GPU stood still for 2-3 ms at the start of every frame. A part also ends
//   between passes, before a clear that begins one, or before a dispatch (between 1), once idle_us of it were recorded and the GPU has nothing left to run;
//   inside an open pass (between 0) once pass_us were recorded and the GPU has nothing left to run: later, as the split stores and loads the attachments;
//   between passes once ahead_us were recorded, whatever the GPU does: the next part is then queued before the GPU has finished the one it runs.
// Each part the submission handed over before asks grow % as much again of the first two (at most VKCA_GROW_MAX times the first); from max_parts parts on nothing is cut
// by time, so a very long submission keeps parts for the cuts by draws. work: what the part holds (draws, dispatches, clears, copies; 0: nothing to hand over)
// held: helper threads still unpack textures first used in it (DM_VK_UPLOAD_ASYNC). A part's end waits for them, and the recording thread does what they have not begun, in the very frames
// that already have the most to record; so a cut that is due is put off (VKCA_HELD) and asked for again at the next pass, clear or dispatch. The cuts by draws are not
typedef struct { uint32_t idle_us, pass_us, ahead_us, grow, max_parts; } vkca_times;
enum { VKCA_LOOK_NS = 50000, VKCA_GROW_MAX = 4 };   // the GPU is looked at at most every 50 us by this rule
enum { VKCA_PASS_PX = 1920 * 1088 };   // a pass over more pixels is not split by time (a 2048x2048 shadow map: 16 MB stored and loaded for a few draws)
enum { VKCA_CUT_AHEAD = 3, VKCA_HELD = 4 };   // (beside VKCA_KEEP, VKCA_CUT, VKCA_CUT_STARVED)
static inline uint64_t vkca_need_ns(uint32_t us, uint32_t grow, uint32_t parts) {
    uint64_t n = (uint64_t)us * 1000, cap = n * VKCA_GROW_MAX;
    if (grow <= 100) return n;
    for (uint32_t i = 0; i < parts && n < cap; i++) n = n * grow / 100 + 1;
    return n < cap ? n : cap;
}
static inline int vkca_starved_ns(vkca_rate *r, uint64_t now, vkca_probe p, void *ctx) {
    if (r->valid && now - r->at < VKCA_LOOK_NS) return r->v;
    r->at = now; r->valid = 1; r->v = p(ctx) != 0;
    return r->v;
}
static inline int vkca_by_time(const vkca_times *c, int between, int held, uint64_t el, uint32_t parts, uint64_t work, uint64_t now, vkca_rate *r, vkca_probe p, void *ctx) {
    if (!work || parts >= c->max_parts) return VKCA_KEEP;
    if (between && c->ahead_us && el >= (uint64_t)c->ahead_us * 1000) return held ? VKCA_HELD : VKCA_CUT_AHEAD;
    uint32_t us = between ? c->idle_us : c->pass_us;
    if (!us || el < vkca_need_ns(us, c->grow, parts)) return VKCA_KEEP;
    if (held) return VKCA_HELD;
    return vkca_starved_ns(r, now, p, ctx) ? VKCA_CUT_STARVED : VKCA_KEEP;
}
#endif
