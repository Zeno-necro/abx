// Which thread gets the prime core (DM_VK_PRIME_AUTO; nxlaunch.c pa_main, twice a second): the replay thread, or the game's main thread. The other one runs on the
// middle cluster with the rest of the frame's threads. Pure: dm/host/tests/t_android_prime.c
//   · All shares are per mille of the wall time: a thread's time on a core (run) and the time it was ready and waited for one (wait), /proc schedstat, smoothed over ticks.
//   · The two are compared as if both ran on the middle cluster: time on the prime core counts `ratio` / 1000 times (the capacities of the two clusters), so moving a thread
//     does not turn the comparison round by itself.
//   · The main thread gets the core while the replay has room (its work and waits on the middle cluster stay under VKP_ROOM of the time: it works a frame behind the game, so
//     a slower replay costs nothing until it fills the frame) and while the move is worth it: what the main thread saves is more than the work the exchange adds to each
//     middle core (VKP_MARGIN to each side keeps it from going back and forth). Else the replay has it, as with DM_VK_PRIME=1 alone.
//   · A choice must hold for VKP_PERSIST ticks and a placement lasts at least VKP_DWELL. A main thread whose work and waits a frame did not fall by 2 % VKP_JUDGE ticks after
//     it got the core gives it back, and so it does when the replay runs out of room; the next try then waits, twice as long each time. VKP_BAD tries in a row that did not
//     help end it for the run (off).
//   · Widened (the owner may use the middle cluster too): it waited more than half as long as it ran on the prime core (something else holds it). Kept only when the wait
//     falls by a quarter, looked at again after VKP_WIDE_LEN: DM_VK_PRIME alone widens for as long as the thread waits, and on a busy middle cluster widening is what
//     makes it wait (AYN Thor in a heavy race: 32 % of its time on the prime core, 4.2 ms of waiting a frame)
#ifndef VKA_PRIME_H
#define VKA_PRIME_H
enum { VKP_REPLAY = 0, VKP_MAIN = 1 };
enum { VKP_PERSIST = 3, VKP_DWELL = 6, VKP_JUDGE = 10, VKP_ROOM = 700, VKP_FULL = 850, VKP_LEAST = 200, VKP_MARGIN = 20, VKP_HOLD0 = 20, VKP_HOLDMAX = 240, VKP_BAD = 3,
       VKP_WIDE_WAIT = 60, VKP_WIDE_TRY = 8, VKP_WIDE_LEN = 40, VKP_WIDE_HOLD = 120 };
typedef struct {
    int ratio, nmid;            // the prime core's capacity in per mille of a middle core's (1000 or more), and the middle cores
    int owner, wide, off;       // who has the prime core, whether it may use the middle cluster too, and "this did not help": the caller goes back to its own placement
    int run[2], wait[2], seen;  // smoothed shares since the last change of owner, and how many ticks went in
    int same, dwell;            // ticks the other choice has held, ticks since the last change
    int hold, hold_next;        // ticks before the main thread may have the core (again), and the hold after the next try that ends early
    int cost, cost0, bad;       // the main thread's work and waits a frame, us: now, and when it got the core; tries in a row that did not lower it
    int wwait, wtick, whold;    // widening: the owner's wait before it, ticks widened or waiting for it, ticks before the next try
} vka_prime;
static inline void vka_prime_init(vka_prime *p, int ratio, int nmid) {
    *p = (vka_prime){0};
    p->ratio = ratio < 1000 ? 1000 : ratio > 2000 ? 2000 : ratio; p->nmid = nmid < 1 ? 1 : nmid; p->hold_next = VKP_HOLD0;
}
// A thread's work as time on the middle cluster (per mille of the wall time)
static inline int vka_prime_work(const vka_prime *p, int who) {
    int speed = who != p->owner ? 1000 : p->wide ? (1000 + p->ratio) / 2 : p->ratio;
    return p->run[who] * speed / 1000;
}
static inline int vka_prime_want(const vka_prime *p) {
    int nr = vka_prime_work(p, VKP_REPLAY), nm = vka_prime_work(p, VKP_MAIN), own = p->owner == VKP_MAIN;
    int gain = nm - nm * 1000 / p->ratio, cost = nr > nm ? (nr - nm) / p->nmid : 0;   // what the main thread saves; what each middle core gets on top
    if (own) return p->run[VKP_REPLAY] + p->wait[VKP_REPLAY] > VKP_FULL || nm < VKP_LEAST * 3 / 4 || gain + VKP_MARGIN < cost ? VKP_REPLAY : VKP_MAIN;
    if (p->hold > 0 || nm < VKP_LEAST || nr + p->wait[VKP_REPLAY] > VKP_ROOM) return VKP_REPLAY;
    return gain > cost + VKP_MARGIN ? VKP_MAIN : VKP_REPLAY;
}
static inline void vka_prime_give(vka_prime *p, int who) {   // the prime core changes hands
    p->owner = who; p->wide = 0; p->seen = 0; p->same = 0; p->dwell = 0; p->wtick = 0;
}
static inline void vka_prime_back(vka_prime *p) {   // a try ended early: the next one later
    p->hold = p->hold_next; p->hold_next = p->hold_next * 2 > VKP_HOLDMAX ? VKP_HOLDMAX : p->hold_next * 2;
    vka_prime_give(p, VKP_REPLAY);
}
// One tick: both threads' run and wait shares since the last one, and the main thread's work and waits a frame in us. Returns 1 when the placement changed
static inline int vka_prime_step(vka_prime *p, const int run[2], const int wait[2], int main_us) {
    if (p->off) return 0;
    int owner = p->owner, wide = p->wide;
    for (int i = 0; i < 2; i++) {
        p->run[i] = p->seen ? (p->run[i] + run[i]) / 2 : run[i];
        p->wait[i] = p->seen ? (p->wait[i] + wait[i]) / 2 : wait[i];
    }
    p->cost = p->seen ? (int)(((long long)p->cost * 3 + main_us) / 4) : main_us;
    p->seen++; p->dwell++;
    if (p->hold > 0) p->hold--;
    if (p->whold > 0) p->whold--;
    // The main thread has had the core for a while: did it help?
    if (p->owner == VKP_MAIN && p->dwell == VKP_JUDGE && p->cost0 > 0) {
        if ((long long)p->cost * 100 > (long long)p->cost0 * 98) {
            if (++p->bad >= VKP_BAD) p->off = 1;
            vka_prime_back(p);
            return 1;
        }
        p->bad = 0;
    }
    if (p->owner == VKP_MAIN && p->dwell == 120) p->hold_next = VKP_HOLD0;   // a minute with the core: the next try is not held back
    int want = vka_prime_want(p);
    p->same = want == p->owner ? 0 : p->same + 1;
    if (p->same >= VKP_PERSIST && p->dwell >= VKP_DWELL) {
        if (want == VKP_MAIN) { p->cost0 = p->cost; vka_prime_give(p, VKP_MAIN); }
        else if (p->run[VKP_REPLAY] + p->wait[VKP_REPLAY] > VKP_FULL) vka_prime_back(p);   // the replay ran out of room
        else vka_prime_give(p, VKP_REPLAY);
        return 1;
    }
    // Widening
    int w = p->wait[p->owner];
    if (!p->wide) {
        p->wtick = w >= VKP_WIDE_WAIT && w * 2 > p->run[p->owner] && !p->whold ? p->wtick + 1 : 0;
        if (p->wtick >= VKP_PERSIST) { p->wide = 1; p->wtick = 0; p->wwait = w; }
    } else {
        p->wtick++;
        if (p->wtick == VKP_WIDE_TRY && w * 4 > p->wwait * 3) { p->wide = 0; p->wtick = 0; p->whold = VKP_WIDE_HOLD; }   // no better: the prime core alone again
        else if (p->wtick >= VKP_WIDE_LEN) { p->wide = 0; p->wtick = 0; }
    }
    return p->owner != owner || p->wide != wide;
}
#endif
