// The boot hold's rules (vka_pso.c "The boot hold", DM_VK_PREPARE), free of Vulkan so a unit test (dm/host/tests/t_android_prep.c) can check them. In the hold the game waits
// before a submission (mtl_prepare, outside the graphics gate) until the prewarm threads have made the pipelines earlier runs needed. Nothing is submitted meanwhile, so several
// compiles may run at once on Turnip too, where that lost the device beside a game that submits (docs/reference/rendering.md "Concurrent background pipeline compiles lose the
// device on Turnip"). Here: how many compiles run at once, which of them may start, when the hold gives up, the time left, and the text the launcher reads.
// After Alpine Native's boot hold (builds 506-512, GPL; NOTICE.md), whose measurements on the same chip gave the maps of a compile, the long ones' share and the finding that
// the performance cores, not the slots, are the bound
#ifndef VKA_PREP_H
#define VKA_PREP_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include "vka_psogate.h"

enum { VKPREP_CAP_MAX = VKPG_CAP_MAX,   // DM_VK_PREPARE_SLOTS at most, and the most prewarm threads
       VKPREP_CORES_TURNIP = 6,         // ... and the most it takes by itself, one a performance core: on Turnip ...
       VKPREP_CORES_OTHER = 4,          // ... and on another driver (none measured: the prewarm's own number of threads)
       VKPREP_MEM_STEP_MB = 400,        // MemAvailable for one compile more: 2 at 800 MiB, 5 at 2,000 (the game has not loaded its scene yet)
       VKPREP_MAPS_PER = 6000,          // the memory maps one compile more may take (Turnip on the Adreno 740: 3,400-4,200 for a compile of 3-4 s) ...
       VKPREP_LONG_MAPS = 15000,        // ... and one more long one
       VKPREP_LONG_PCT = 90,            // the share of vm.max_map_count the long ones may fill
       VKPREP_LONG_MB = 800,            // MemAvailable for one long compile more
       VKPREP_SHOW_MS = 2000 };         // the launcher's screen appears after this much of the hold: a warm start is mostly over before (vkprep_status)

// Compiles at once while the game waits: at least 1, at most cap; avail_mb 0 and maps_max <= 0 or maps < 0 = not known, that bound is not applied
static inline int vkprep_slots(uint64_t avail_mb, long maps, long maps_max, int cap) {
    if (cap < 1) cap = 1;
    if (cap > VKPREP_CAP_MAX) cap = VKPREP_CAP_MAX;
    long n = cap;
    if (avail_mb) { long m = (long)(avail_mb / VKPREP_MEM_STEP_MB); if (m < n) n = m; }
    if (maps_max > 0 && maps >= 0) {
        long room = maps_max * VKPG_MAPS_BUDGET_PCT / 100 - maps, m = room <= 0 ? 1 : 1 + room / VKPREP_MAPS_PER;
        if (m < n) n = m;
    }
    return n < 1 ? 1 : (int)n;
}
// Compiles of shaders known to compile long (the .heavy list) at once: they hold hundreds of MiB and thousands of maps each
static inline int vkprep_long_slots(uint64_t avail_mb, long maps, long maps_max) {
    long n = VKPREP_CAP_MAX;
    if (avail_mb) { long m = (long)(avail_mb / VKPREP_LONG_MB); if (m < n) n = m; }
    if (maps_max > 0 && maps >= 0) { long m = (maps_max * VKPREP_LONG_PCT / 100 - maps) / VKPREP_LONG_MAPS; if (m < n) n = m; }
    return n < 1 ? 1 : (int)n;
}
// Whether a thread may start its compile now (vka_psogate.h's state and words). A long compile is one more in the slots, at most long_slots of them; a pipeline a draw waits for
// (the submissions before the hold) still goes first
static inline int vkprep_may_enter(const vkpg_state *s, int slots, int frame, int heavy, int long_slots) {
    if (slots < 1) slots = 1;
    if (long_slots < 1) long_slots = 1;
    if (!frame && (s->frame_wait > 0 || s->frame_heavy_wait > 0)) return 0;
    if (heavy && s->heavy_busy >= long_slots) return 0;
    return s->busy < slots;
}

// The cores a compile belongs on: those at three quarters of the top clock or more, as the launcher's thread placement counts them (nxlaunch.c pinThreads). khz: each core's top
// clock, 0 = not known; mask: their bits. With no clock known every core, counted as half of them
static inline int vkprep_cores(const long *khz, int n, uint64_t *mask) {
    if (n > 64) n = 64;
    long top = 0; int c = 0; *mask = 0;
    for (int i = 0; i < n; i++) if (khz[i] > top) top = khz[i];
    for (int i = 0; i < n; i++) if (!top || khz[i] * 4 >= top * 3) { *mask |= 1ull << i; c++; }
    if (!top) c = (n + 1) / 2;
    return c < 1 ? 1 : c;
}
// The cores of a compile beside the game: every core, but not the ones at the top clock while the replay thread is kept on some of the cores (rep: its mask, 0 = not known; the
// launcher's placement gives it the fastest ones) and other performance cores are left for the compiles
static inline uint64_t vkprep_beside(const long *khz, int n, uint64_t rep) {
    if (n > 64) n = 64;
    uint64_t all = n >= 64 ? ~0ull : (1ull << (n > 0 ? n : 0)) - 1, fast = 0, perf; long top = 0;
    for (int i = 0; i < n; i++) if (khz[i] > top) top = khz[i];
    for (int i = 0; i < n; i++) if (top && khz[i] == top) fast |= 1ull << i;
    if (!(rep & all) || (rep & all) == all || !(rep & fast)) return all;
    vkprep_cores(khz, n, &perf);
    return perf & ~fast ? all & ~fast : all;
}

// Why the hold gives up now: waited_ns the game's wait so far, still_ns the time since a pipeline was last done with; max_s, stall_s: 0 = no such bound
enum { VKPREP_GO_ON = 0, VKPREP_LIMIT = 1, VKPREP_STALL = 2 };
static inline int vkprep_over(uint64_t waited_ns, int max_s, uint64_t still_ns, int stall_s) {
    if (max_s > 0 && waited_ns >= (uint64_t)max_s * 1000000000ull) return VKPREP_LIMIT;
    if (stall_s > 0 && still_ns >= (uint64_t)stall_s * 1000000000ull) return VKPREP_STALL;
    return VKPREP_GO_ON;
}

// The time left, from the last seconds' rate: the records come sorted by kind, and those the pipeline cache has take a fiftieth of a compile, so the rate since the start says
// little about what is left. A ring of samples, one a second or more apart
enum { VKPREP_NETA = 12 };
typedef struct { uint64_t t[VKPREP_NETA]; uint32_t done[VKPREP_NETA]; int n; } vkprep_eta;   // t: rising; the oldest first
static inline void vkprep_eta_add(vkprep_eta *e, uint64_t t_ns, uint32_t done) {
    if (e->n && t_ns < e->t[e->n - 1] + 900000000ull) return;
    if (e->n == VKPREP_NETA) { for (int i = 1; i < e->n; i++) { e->t[i - 1] = e->t[i]; e->done[i - 1] = e->done[i]; } e->n--; }
    e->t[e->n] = t_ns; e->done[e->n] = done; e->n++;
}
static inline void vkprep_eta_away(vkprep_eta *e, uint64_t d_ns) { for (int i = 0; i < e->n; i++) e->t[i] += d_ns; }   // time that was not the hold's (the app in the background)
// Seconds left, rounded up; -1 = not known yet (under 3 s of samples, or none done in them)
static inline int vkprep_eta_left(const vkprep_eta *e, uint64_t t_ns, uint32_t done, uint32_t total) {
    if (done >= total) return 0;
    if (!e->n || t_ns < e->t[0] + 3000000000ull || done <= e->done[0]) return -1;
    double s = (double)(t_ns - e->t[0]) / 1e9 * (double)(total - done) / (double)(done - e->done[0]);
    return s > 3600 ? 3600 : (int)(s + 0.999);
}

// The launcher's text (Native.prepareStatus, PrepareScreen.java): "<done> <total> <seconds left or -1>", or "" while there is nothing to show: a hold under show_ms is a warm
// start's, over before a screen would have been read
static inline void vkprep_status(char *b, size_t n, uint64_t waited_ns, int show_ms, uint32_t done, uint32_t total, int left) {
    if (!n) return;
    b[0] = 0;
    if (!total || waited_ns < (uint64_t)(show_ms > 0 ? show_ms : 0) * 1000000ull) return;
    snprintf(b, n, "%u %u %d", (unsigned)(done < total ? done : total), (unsigned)total, left);
}
#endif
