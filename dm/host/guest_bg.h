// The game's background threads behind the frame's (DM_GUEST_BG; hle_thread.c gbg_frame): which threads are background work, and whether moving them helps, measured in the
// same scene by taking it back for a moment. Pure: dm/host/tests/t_guest_bg.c
#ifndef GUEST_BG_H
#define GUEST_BG_H
#include <stdint.h>
enum { GBG_NICE = 5, GBG_CPU_MIN = 10, GBG_UNDO_MAX = 3 };
// The window's part in frames: 2 the presenting and the main thread (roots, the caller knows them), 1 a thread that ended a wait of theirs in at least every eighth frame
static inline int gbg_on_frame(int root_waits, int frames) { return root_waits > 0 && root_waits * 8 >= frames; }
// Background: below the main thread in the game's own priorities (a larger number), at least 1 % of a core, ended no wait of the roots in this window or the last one and
// none of the frame's other threads regularly, and was not needed GBG_UNDO_MAX times while it was moved
static inline int gbg_pick(int prio, int main_prio, int root_waits, int frame_waits, int frames, int cpu_pm, int undone) {
    return prio > main_prio && !root_waits && frame_waits * 8 < frames && cpu_pm >= GBG_CPU_MIN && undone < GBG_UNDO_MAX;
}
// The check: after `len` windows with threads moved they are put back for GBG_OFF windows, and the frame's threads' waits for a core, as a share of their work and waits, in
// the last GBG_ON windows before are compared with those (the first window after a change is left out). Not lower with the threads moved: a miss; three in a row end it
// (dead). Lower: the next check comes twice as late, up to GBG_LEN_MAX windows. Hardly any waiting either way (under 1 %) says nothing and is no miss
enum { GBG_LEN = 15, GBG_LEN_MAX = 120, GBG_ON = 3, GBG_OFF = 2, GBG_MISSES = 3 };
enum { GBG_NOTHING = 0, GBG_HELPED = 1, GBG_MISSED = 2, GBG_IDLE = 3 };   // gbg_step's result: no check ended, or how it ended
typedef struct {
    int moved, dead, n, len, miss;           // moved: 1 the background threads may be moved, 0 a check has them back; n windows in this state
    uint64_t run[2], wait[2], len_us[2]; uint32_t frames[2];   // [0] back, [1] moved: the windows that count, us
    int pm[2]; uint32_t us[2], mfps[2];     // the last check's result: the waits' share in per mille and us a frame, thousandths of a frame a second
} gbg_state;
static inline void gbg_init(gbg_state *s) { *s = (gbg_state){0}; s->moved = 1; s->len = GBG_LEN; }
static inline void gbg_clear(gbg_state *s, int k) { s->run[k] = s->wait[k] = s->len_us[k] = 0; s->frames[k] = 0; }
static inline void gbg_add(gbg_state *s, int k, uint64_t run_us, uint64_t wait_us, uint32_t frames, uint64_t len_us) { s->len_us[k] += len_us; s->run[k] += run_us; s->wait[k] += wait_us; s->frames[k] += frames; }
// One window has ended: nmoved threads were moved during it, the frame's threads ran run_us and waited wait_us for a core over `frames` frames in len_us. Fewer waits at a frame rate more than 5 %
// lower are no help: the frame then waits for the moved threads' work, which is no waiting for a core
static inline int gbg_step(gbg_state *s, int nmoved, uint64_t run_us, uint64_t wait_us, uint32_t frames, uint64_t len_us) {
    if (s->dead) return GBG_NOTHING;
    if (s->moved) {
        if (!nmoved) { s->n = 0; gbg_clear(s, 1); return GBG_NOTHING; }   // nothing is moved: nothing to check
        s->n++;
        if (s->n > s->len - GBG_ON) gbg_add(s, 1, run_us, wait_us, frames, len_us);
        if (s->n >= s->len) { s->moved = 0; s->n = 0; gbg_clear(s, 0); }
        return GBG_NOTHING;
    }
    if (++s->n > 1) gbg_add(s, 0, run_us, wait_us, frames, len_us);
    if (s->n < 1 + GBG_OFF) return GBG_NOTHING;
    for (int k = 0; k < 2; k++) {
        uint64_t all = s->run[k] + s->wait[k];
        s->pm[k] = all ? (int)(s->wait[k] * 1000 / all) : 0; s->us[k] = s->frames[k] ? (uint32_t)(s->wait[k] / s->frames[k]) : 0;
        s->mfps[k] = s->len_us[k] ? (uint32_t)(s->frames[k] * 1000000000ull / s->len_us[k]) : 0;
    }
    s->moved = 1; s->n = 0; gbg_clear(s, 1);
    int longer = s->len * 2 > GBG_LEN_MAX ? GBG_LEN_MAX : s->len * 2;
    int slower = (uint64_t)s->mfps[1] * 100 < (uint64_t)s->mfps[0] * 95;
    if (!slower && s->pm[0] < 10 && s->pm[1] < 10) { s->len = longer; return GBG_IDLE; }
    if (!slower && s->pm[1] < s->pm[0]) { s->miss = 0; s->len = longer; return GBG_HELPED; }
    s->len = GBG_LEN; if (++s->miss >= GBG_MISSES) { s->dead = 1; s->moved = 0; }
    return GBG_MISSED;
}
// A break (a loading screen, the app away): the count starts again, with the threads moved once frames come
static inline void gbg_break(gbg_state *s) { if (!s->dead) { s->moved = 1; s->n = 0; gbg_clear(s, 0); gbg_clear(s, 1); } }
#endif
