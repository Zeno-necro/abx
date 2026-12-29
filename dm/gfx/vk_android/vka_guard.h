// The watch over the recording thread (DM_VK_REPLAY_GUARD; its thread is in vka_worker.c). The launcher keeps the recording thread on the phone's one fastest core
// (nxlaunch.c DM_VK_PRIME), where the game's other threads do not get in its way. The system can still take that core: for a thread above any app's priority, or by pausing
// it (heat, core control). A thread that may run nowhere else then waits until the core is given back. In a Mario Kart World race on an AYN Thor the recording of single
// frames took 100 to 345 ms with 13 to 16 ms of CPU time in it, ready to run and without a core for most of the rest. So while a recording runs its thread's CPU time is
// looked at every other millisecond: ready to run and no CPU time for about 4 ms, and the thread goes to the other performance cores; it comes back between two
// recordings half a second later, and from the third move within ten seconds on it stays away longer each time. A thread that sleeps (a lock, the GPU) or waits for
// storage stays where it is: another core would not help it; those stalls are only counted, for the log.
// Pure (the caller gives the time, the CPU time and the thread's state): dm/host/tests/t_android_guard.c
#ifndef VKA_GUARD_H
#define VKA_GUARD_H
#include <stdint.h>
enum { VKG_OK = 0, VKG_LOOK, VKG_MOVE, VKG_BACK };                    // what the caller does: nothing; read the thread's state and call vkg_state; move the thread; put it back
enum { VKG_READY = 0, VKG_DISK, VKG_ASLEEP, VKG_KINDS };              // what a stall was: ready to run without a core, waiting for storage or swap, asleep
#define VKG_STIR_NS      100000ull   // less CPU time than this is standing still
#define VKG_STILL_NS    3000000ull   // standing still for this long within one recording: a stall, the state is read
#define VKG_SURE_NS     1000000ull   // still ready to run this much later: moved
#define VKG_STAY_NS   500000000ull   // how long it stays on the other cores (the longest time without its core in that race: 331 ms)
#define VKG_LONG_NS  5000000000ull   // and from the VKG_NEVth move within VKG_SPAN_NS on, doubled each time up to VKG_MAX_NS
#define VKG_SPAN_NS 10000000000ull
#define VKG_MAX_NS  30000000000ull
#define VKG_CALM_NS 60000000000ull   // this long without a move: the short stay again
enum { VKG_NEV = 3 };
typedef struct {
    uint64_t rec, cpu, t;              // the recording looked at (an odd number while one runs), the thread's CPU time when it last ran, and when that was
    uint64_t ready;                    // since when the stall going on has been seen ready to run (0: not)
    int stall, kind, tried;            // a stall goes on, what it is, a move was asked for (at most one a stall)
    uint64_t moved, stay;              // when it was moved (0: it is on its own cores), for how long
    uint64_t ev[VKG_NEV]; unsigned nev; uint64_t lng, last;   // the last moves; the next stay once they are long (0: short ones), the last move
    uint32_t n[VKG_KINDS]; uint64_t longest[VKG_KINDS];       // stalls that ended, by kind, and the longest (the caller takes them for its log and clears them)
} vka_guard;

// One look: rec the recording's number, cpu the thread's CPU time, both read just now
static inline int vkg_step(vka_guard *g, uint64_t now, uint64_t rec, uint64_t cpu) {
    int run = (int)(rec & 1);
    if (rec != g->rec || cpu - g->cpu >= VKG_STIR_NS || !run) {   // another recording, or it ran (a CPU time that went back is one read anew)
        if (g->stall) { uint64_t d = now - g->t; g->n[g->kind]++; if (d > g->longest[g->kind]) g->longest[g->kind] = d; }
        g->rec = rec; g->cpu = cpu; g->t = now; g->ready = 0; g->stall = g->kind = g->tried = 0;
        // Back between two recordings, or in one if there is never a gap to be seen
        return g->moved && now - g->moved >= g->stay && (!run || now - g->moved >= g->stay + VKG_STAY_NS) ? VKG_BACK : VKG_OK;
    }
    return now - g->t < VKG_STILL_NS ? VKG_OK : VKG_LOOK;
}
// After VKG_LOOK: the thread's state (the letter in /proc/self/task/<tid>/stat, 0 when it cannot be read)
static inline int vkg_state(vka_guard *g, uint64_t now, char s) {
    int k = s == 'R' ? VKG_READY : s == 'D' ? VKG_DISK : VKG_ASLEEP;
    if (!g->stall) { g->stall = 1; g->kind = k; }
    if (k != VKG_READY) { g->ready = 0; return VKG_OK; }
    if (!g->ready) { g->ready = now; return VKG_OK; }
    if (g->moved || g->tried || now - g->ready < VKG_SURE_NS) return VKG_OK;
    g->tried = 1; g->kind = VKG_READY;
    return VKG_MOVE;
}
// It was moved
static inline void vkg_moved(vka_guard *g, uint64_t now) {
    if (g->last && now - g->last >= VKG_CALM_NS) { g->lng = 0; g->nev = 0; }
    int many = g->lng || (g->nev >= VKG_NEV - 1 && now - g->ev[(g->nev - (VKG_NEV - 1)) % VKG_NEV] < VKG_SPAN_NS);
    g->ev[g->nev++ % VKG_NEV] = now; g->last = g->moved = now; g->stay = VKG_STAY_NS;
    if (many) { g->stay = g->lng ? g->lng : VKG_LONG_NS; g->lng = g->stay * 2 > VKG_MAX_NS ? VKG_MAX_NS : g->stay * 2; }
}
// It is back on its own cores; or could not go (they are still paused): later
static inline void vkg_back(vka_guard *g) { g->moved = 0; }
static inline void vkg_later(vka_guard *g, uint64_t now) { g->stay = now - g->moved + VKG_STAY_NS; }
// The cores a thread that may run on own goes to when it stands ready without one (perf: the performance cores; fast: those of them at the top clock), 0: it stays. Only a
// thread kept off some of the middle cores is helped: one that has them all waits because they are busy, and the fast core it has not got is another thread's (with
// DM_VK_PRIME_AUTO the game's main thread's), where the two would wait for each other
static inline uint64_t vkg_to(uint64_t own, uint64_t perf, uint64_t fast) {
    uint64_t mid = perf & ~fast ? perf & ~fast : perf;
    return mid & ~own ? (own & fast ? perf : mid) & ~own : 0;
}
// How long the watch sleeps before its next look: idle the time since a recording was last seen
static inline uint64_t vkg_nap_ns(const vka_guard *g, uint64_t idle) {
    return g->rec & 1 ? g->stall ? 1000000ull : 2000000ull : idle < 100000000ull ? 4000000ull : idle < 5000000000ull ? 20000000ull : 250000000ull;
}
#endif
