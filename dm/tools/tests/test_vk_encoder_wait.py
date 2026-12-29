"""Run the production encoder ring and futex handshake on Linux; mock only driver calls and AArch64 WFE.

By Nociif, from 71f6a73a on branch fix/mkw of inazuma2k8/BananaNative; the DM_VK_ENC_NAP part is this tree's own.
"""
from pathlib import Path
import shutil
import sys
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]


class EncoderWait(unittest.TestCase):
    @unittest.skipUnless(shutil.which("cc"), "C compiler required")
    @unittest.skipUnless(sys.platform.startswith("linux"), "needs Linux (linux/futex.h, the encoder's futex)")
    def test_ring_sleep_flush_and_wrap(self):
        src = (ROOT / "dm/gfx/vk_android/vka_enc.c").read_text()
        ring = src[src.index("enum { RING ="):src.index("// ---------- The records:")]
        a = ring.index("static inline uint64_t wait_change(")
        b = ring.index("static uint64_t mono_ns(", a)
        # Linux x86 has no WFE: model an event-stream wake at 100 us. Keep all
        # production publication, flag/sequence ordering, futex and ring code.
        ring = ring[:a] + r'''
        static _Atomic unsigned monitor_waits;
        static inline uint64_t wait_change(_Atomic uint64_t *a, uint64_t old) {
            if (a == &g_head) atomic_fetch_add(&monitor_waits, 1);
            uint64_t v = atomic_load_explicit(a, memory_order_acquire);
            if (v == old) { struct timespec ts = {0, 100000}; nanosleep(&ts, NULL); }
            return v;
        }
        ''' + ring[b:]
        start = src.index("static _Atomic uint32_t g_tail_every =")   # the encoder's statistics, priority and main loop
        worker = src[start:src.index("// ---------- Interface", start)]
        cnt = "__asm__ volatile(\"mrs %0, cntvct_el0\" : \"=r\"(v));"   # the virtual counter: another clock here
        self.assertIn(cnt, worker)
        worker = worker.replace(cnt, "v = mono_ns();")
        nice = (ROOT / "dm/gfx/vk_android/vka_nice.h").read_text()
        pre = r'''
        #define _GNU_SOURCE
        #include <assert.h>
        #include <errno.h>
        #include <linux/futex.h>
        #include <pthread.h>
        #include <sched.h>
        #include <stdatomic.h>
        #include <stdint.h>
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include <sys/resource.h>
        #include <sys/syscall.h>
        #include <time.h>
        #include <unistd.h>
        typedef void *VkCommandBuffer;
        enum { E_WRAP = 0, E_CALL = 1, E_N = 2 };
        #define VRED(...) do { fprintf(stderr, __VA_ARGS__); abort(); } while (0)
        #define VLOG(...) do { fprintf(stderr, __VA_ARGS__); fputc('\\n', stderr); } while (0)
        #define VKA_ENV(key, def) (def)
        static void vka_perf_thread(int nice) { (void)nice; }
        static void vka_core_sample(int who, unsigned every) { (void)who; (void)every; }
        static void vka_fp_host(const char *name) { (void)name; }
        ''' + nice
        driver = r'''
        static uint64_t expected;
        static void run(const hdr *r) {
            const uint64_t *p = (const uint64_t *)(r + 1);
            assert(r->id == E_CALL && p[0] == expected++);
            for (unsigned i = 1; i < (r->size - sizeof *r) / sizeof *p; ++i)
                assert(p[i] == (p[0] ^ (UINT64_C(0x8123987654321000) + i)));
        }
        '''
        post = r'''
        static void idle(void) {
            uint64_t t0 = mono_ns();
            while (!atomic_load(&g_csleep)) {
                assert(mono_ns() - t0 < 2000000000);
                sched_yield();
            }
        }
        static void record(uint64_t seq) {
            size_t n = 64 + seq % 31 * 8;
            hdr *r = rec_alloc(E_CALL, n);
            uint64_t *p = (uint64_t *)(r + 1); p[0] = seq;
            for (unsigned i = 1; i < (n - sizeof *r) / sizeof *p; ++i)
                p[i] = seq ^ (UINT64_C(0x8123987654321000) + i);
            rec_done(n);
        }
        static void drain(void) { uint64_t t0 = mono_ns(); wait_tail(g_ph); assert(mono_ns() - t0 < 700000000); }
        static void reached(uint64_t want, unsigned ms) {   // the encoder got there, by itself
            for (uint64_t t0 = mono_ns(); atomic_load(&g_tail) < want; sched_yield()) assert(mono_ns() - t0 < ms * UINT64_C(1000000));
        }
        static void lies(int how) {
            for (uint64_t t0 = mono_ns(); atomic_load(&g_csleep) != how; sched_yield()) assert(mono_ns() - t0 < 2000000000);
        }
        int main(void) {
            g_ring = malloc(RING); assert(g_ring);
            pthread_t th; assert(!pthread_create(&th, NULL, enc_main, NULL));
            idle();
            // A 200 us deadline cannot turn into 64 event-stream wakes.
            assert(atomic_load(&monitor_waits) <= 4);
            atomic_store_explicit(&g_spin_ns, 0, memory_order_relaxed);
            unsigned before = atomic_load(&monitor_waits);
            // A record below the normal batch threshold must be forced out by sync.
            record(0); assert(atomic_load(&g_head) == 0);
            wait_tail(g_ph); idle();
            assert(atomic_load(&monitor_waits) == before);
            // Wake a sleeping consumer with a run of batches; the flush at the wait stays mandatory.
            uint64_t seq = 1;
            for (; seq < 500; seq++) record(seq);
            wait_tail(g_ph); idle();
            // Many transitions between idle, publishing, and producer tail waits.
            g_batch = 0;
            for (; seq < 20000; seq++) {
                if (!(seq % 97)) atomic_store_explicit(&g_spin_ns, seq % 2 ? 200000 : 0, memory_order_relaxed);
                record(seq);
                if (!(seq % 7)) wait_tail(g_ph);
            }
            // Fill past ring capacity with pending unpublished data: rec_alloc must
            // flush before waiting for room. Unequal record sizes force wrap padding.
            g_batch = RING * 2;
            for (; seq < 250000; seq++) record(seq);
            wait_tail(g_ph); idle();
            assert(atomic_load(&g_tail) == g_ph && expected == seq && g_ph > RING * 4);
            // DM_VK_ENC_NAP: no WFE, batches leave a napping encoder lying, a flush brings it, however little there is.
            // Every wait is far below a sleep's own second: a lost wake shows. A nap of 400 ms here: long enough to look at
            atomic_store(&g_nap_ns, 400000000); atomic_store_explicit(&g_spin_ns, 200000, memory_order_relaxed);
            g_batch = 4096; record(seq++); drain(); lies(NAP);
            before = atomic_load(&monitor_waits);
            uint64_t tail = g_ph;
            while (g_ph - tail < 16384) record(seq++);
            usleep(20000);
            assert(atomic_load(&g_csleep) == NAP && atomic_load(&g_tail) == tail && atomic_load(&g_head) - tail >= 12288);
            flush_pub(); reached(g_ph, 200); lies(NAP);
            // The last record published by itself during a nap, then a flush with nothing new to publish
            g_batch = 0; tail = g_ph;
            for (int i = 0; i < 10; i++) record(seq++);
            usleep(20000);
            assert(atomic_load(&g_csleep) == NAP && atomic_load(&g_tail) == tail && g_pub == g_ph);
            flush_pub(); reached(g_ph, 200); lies(NAP);
            // Enough of it ends the nap without a flush
            tail = g_ph; while (g_ph - tail < NAP_BYTES) record(seq++);
            reached(tail + NAP_BYTES - 512, 200);
            // Nothing ends it but its own time
            drain(); lies(NAP); record(seq++); usleep(20000); assert(atomic_load(&g_tail) != g_ph); reached(g_ph, 700);
            // Four naps with nothing to do: asleep, and the next batch wakes it
            atomic_store(&g_nap_ns, 100000); record(seq++); drain(); lies(ASLEEP);
            record(seq++); reached(g_ph, 200); lies(ASLEEP);
            g_batch = 4096; tail = g_ph; while (g_ph - tail < 8192) record(seq++);
            reached(tail + 4096, 200);
            // Runs of any length, flushed, waited for or neither, with batches of any size
            uint64_t x = 88172645463325252u;
            for (int i = 0; i < 60000; i++) {
                x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                g_batch = x >> 8 & 1 ? 4096 : x >> 9 & 1 ? 0 : 1024;
                for (unsigned k = 0; k < (x >> 16 & 15); k++) record(seq++);
                if ((x >> 24 & 7) == 0) flush_pub();
                if ((x >> 28 & 15) == 0) drain();
                if ((x >> 34 & 1023) == 0) usleep(200);
            }
            g_batch = RING * 2;
            for (uint64_t end = seq + 120000; seq < end; seq++) record(seq);
            drain(); idle();
            assert(atomic_load(&g_tail) == g_ph && expected == seq);
            assert(atomic_load(&monitor_waits) == before);
            puts("production ring: deadlines, zero spin, sleep/wake, flush, capacity, wrap and naps passed");
            return 0;
        }
        '''
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "encoder.c"
            binary = Path(tmp) / "encoder"
            source.write_text(pre + ring + driver + worker + post)
            subprocess.run(["cc", "-O2", "-g", "-std=c11", "-Wall", "-Wextra",
                            "-Wno-unused-function", "-Wno-unused-variable", "-Werror",
                            "-pthread", "-fsanitize=address,undefined", str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], timeout=60, check=True)


if __name__ == "__main__":
    unittest.main()
