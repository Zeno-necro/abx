// The present thread's waits before it takes the queue lock (dm/gfx/vk_android/vka_present_wait.h; vka_present.c vka_present_lock_ready), on a mock queue, lock and clock: no
// wait while the lock is held, the value never above the last one handed to the queue, a hang returns at once, the gate wait ends at its limit
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_present_wait.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// The mock: the clock moves only in the waits. gates_open: when the last gate opens (ns); hang_in_wait / hang_in_drain: the GPU hangs during that wait
static struct { int hung, locked, locks, waits, drains, hang_in_wait, hang_in_drain; uint64_t queued, now, waited_for, frame_ns, gates_open, queued_after; } m;
static int hung(void) { return m.hung; }
static uint64_t queued(void) { return m.queued; }
static void fence_wait(uint64_t f) {
    CHECK(!m.locked, "a fence wait with the lock held");
    m.waits++; m.waited_for = f; m.now += m.frame_ns;
    if (m.hang_in_wait) m.hung = 1;
    if (m.queued_after) m.queued = m.queued_after;
}
static void lock(void) { CHECK(!m.locked, "locked twice"); m.locked = 1; m.locks++; }
static void unlock(void) { CHECK(m.locked, "unlocked without the lock"); m.locked = 0; }
static int gates(void) { CHECK(m.locked, "the gates are looked at under the lock"); return m.now < m.gates_open ? 1 : 0; }
static void drain(uint64_t ns) {
    CHECK(!m.locked, "a gate wait with the lock held");
    CHECK(ns > 0, "a gate wait of nothing");
    m.drains++; uint64_t end = m.now + ns; m.now = m.gates_open < end ? m.gates_open : end;
    if (m.hang_in_drain) m.hung = 1;
}
static uint64_t now(void) { return m.now; }
static const vkpw_ops OPS = {hung, queued, fence_wait, lock, unlock, gates, drain, now};
static void fresh(void) { memset(&m, 0, sizeof m); m.queued = 100; m.now = 1000; m.frame_ns = 5000; }

int main(void) {
    uint64_t f; vkpw_out r;
    fresh(); f = 90; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && m.waits == 1 && m.waited_for == 90 && f == 90 && !r.clamped && !r.gate_had && !m.drains, "a frame already handed to the queue: waited for, then locked");
    fresh(); f = 0; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && !m.waits && f == 0, "no fence: no wait");
    fresh(); f = 90; r = vkpw_lock_ready(&OPS, &f, 0, 30000);
    CHECK(m.locked && !m.waits && f == 90, "DM_VK_PRESENT_PREWAIT=0: no wait");

    // a value nothing on the queue signals yet: not waited for, and held to the last one that was
    fresh(); f = 101; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && !m.waits && f == 100 && r.clamped == 101, "above the queued value: %llu", (unsigned long long)f);
    // more goes to the queue meanwhile: the frame's own value stays
    fresh(); f = 90; m.queued_after = 120; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(f == 90 && !r.clamped, "not raised: %llu", (unsigned long long)f);

    // a hang before or during a wait: back at once with the lock, no further wait
    fresh(); f = 90; m.hung = 1; m.gates_open = UINT64_MAX; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && !m.waits && !m.drains && m.now == 1000 && !r.gate_left, "hung before");
    fresh(); f = 90; m.hang_in_wait = 1; m.gates_open = UINT64_MAX; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && m.waits == 1 && !m.drains, "hung in the frame's wait");
    fresh(); f = 90; m.hang_in_drain = 1; m.gates_open = UINT64_MAX; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && m.drains == 1 && !r.gate_left, "hung in the gate wait");

    // gates: waited for without the lock until they open, or until the limit; 0 = not at all
    fresh(); f = 90; m.gates_open = 8000; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && m.locks == 2 && m.drains == 1 && r.gate_had && !r.gate_left && r.gate_waited == 2000, "a gate opened after 2000: %llu", (unsigned long long)r.gate_waited);
    fresh(); f = 90; m.gates_open = UINT64_MAX; r = vkpw_lock_ready(&OPS, &f, 1, 30000);
    CHECK(m.locked && m.drains == 1 && r.gate_had && r.gate_left == 1 && r.gate_waited == 30000 && r.gate_max == 30000, "a gate that never opens: %llu", (unsigned long long)r.gate_waited);
    fresh(); f = 90; m.gates_open = UINT64_MAX; r = vkpw_lock_ready(&OPS, &f, 1, 0);
    CHECK(m.locked && !m.drains && !r.gate_had && r.gate_left == 1 && !r.gate_waited, "no gate wait");

    if (fails) { printf("t_android_presentwait: %d failed\n", fails); return 1; }
    printf("t_android_presentwait: ok\n");
    return 0;
}
