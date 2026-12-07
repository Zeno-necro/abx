// GPU-aware part cutting (Android; used by vka_exec.c chunk_check with DM_VK_CHUNK_ADAPT, checked by dm/host/tests/t_android_chunkadapt.c).
// A submission goes to the queue in parts (vka_exec.c chunk) by draw count only: DM_VK_CHUNK draws between passes, DM_VK_CHUNK_PASS inside one. Most submissions
// that stay below that count reach the GPU only at their commit, and an idle GPU clocks down meanwhile; a split inside a pass stores and reloads its attachments on a
// tiler and buys nothing while the GPU still has work. With the switch on: between passes a part is also cut once it has DM_VK_CHUNK_MIN draws when the GPU is idle
// (starved), and inside a pass it is split only when the GPU is idle (otherwise asked again VKCA_EVERY draws later). Pure functions: no Vulkan, so they run on the Mac
#ifndef VKA_CHUNKADAPT_H
#define VKA_CHUNKADAPT_H
#include <stdint.h>

enum { VKCA_EVERY = 32 };   // draws between two looks at the GPU (a look reads a fence value and one timestamp query)

// The GPU has nothing left to run: the previous submission's fence was reached (prev_done) and, once parts of this submission were handed to the queue (handed > 0),
// the last one's bottom timestamp was written (last_bottom; a part still on the encoder thread has none). Without timestamps (ts_ok 0) handed parts count as busy
static inline int vkca_starved(int prev_done, uint32_t handed, int ts_ok, int last_bottom) {
    if (!prev_done) return 0;
    if (!handed) return 1;
    return ts_ok && last_bottom;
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
#endif
