"""The nn::codec video decoder's early properties read (dm/host/hle_codec_video.c cv_wait_fill) on Linux: SDK 19's players abort on 3604, so a read that comes before the picture
waits for it. The host file is compiled with stand-ins for hle.h, libvpx and the guest (t_codec_video.c, which decodes real frames, needs the Mac), with the address and
undefined behaviour sanitizers. Skipped without cc or off Linux."""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
SRC = REPO / 'dm/host/hle_codec_video.c'

PRELUDE = r'''#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
typedef uint32_t Result;
#define LOG(...) do { flockfile(stderr); fprintf(stderr, "[dm] " __VA_ARGS__); fputc('\n', stderr); funlockfile(stderr); } while (0)
#define die(...) do { LOG("FATAL " __VA_ARGS__); abort(); } while (0)
#define HLE_FORCE(mangled, why, ret, cname, ...) static ret cname(__VA_ARGS__)
#define DM_SYNC_NEVER 0x4e436d44u
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static double dm_rel_s(void) { return 0; }
static void plat_thread_set_name(const char *n) { (void)n; }
static int plat_cond_timedwait_rel(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *rel) {
    struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec += rel->tv_sec; t.tv_nsec += rel->tv_nsec;
    if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    return pthread_cond_timedwait(cv, mu, &t);
}
static _Atomic int g_native;   // guest threads in a native wait
static void dm_thread_native_wait(int entering) { atomic_fetch_add(&g_native, entering ? 1 : -1); }
static void hle_bind_system_event(void *e, int a) { (void)e; (void)a; }
static void hle_signal_system_event(void *e) { (void)e; }
static void hle_clear_system_event(void *e) { (void)e; }
static void ev_destroy(void *e) { (void)e; }
static void *guest_sym(const char *n) { (void)n; return (void *)ev_destroy; }
'''

TESTS = r'''
// A decoder that takes 40 ms a packet and gives one 16x16 picture for each
static __thread int t_have; static vpx_image_t t_img; static uint8_t t_px[16 * 16 * 2];
vpx_codec_iface_t *vpx_codec_vp9_dx(void) { return NULL; }
vpx_codec_iface_t *vpx_codec_vp8_dx(void) { return NULL; }
vpx_codec_err_t vpx_codec_dec_init_ver(vpx_codec_ctx_t *c, vpx_codec_iface_t *i, const vpx_codec_dec_cfg_t *g, vpx_codec_flags_t f, int v) { (void)c; (void)i; (void)g; (void)f; (void)v; return VPX_CODEC_OK; }
vpx_codec_err_t vpx_codec_destroy(vpx_codec_ctx_t *c) { (void)c; return VPX_CODEC_OK; }
vpx_codec_err_t vpx_codec_decode(vpx_codec_ctx_t *c, const uint8_t *d, unsigned int n, void *u, long l) { (void)c; (void)d; (void)n; (void)u; (void)l; usleep(40000); t_have = 1; return VPX_CODEC_OK; }
vpx_image_t *vpx_codec_get_frame(vpx_codec_ctx_t *c, vpx_codec_iter_t *it) { (void)c; (void)it; if (!t_have) return NULL; t_have = 0; return &t_img; }
const char *vpx_codec_error(const vpx_codec_ctx_t *c) { (void)c; return ""; }
const char *vpx_codec_error_detail(const vpx_codec_ctx_t *c) { (void)c; return NULL; }
static void img_set(vpx_image_t *m, uint8_t *px) { m->fmt = VPX_IMG_FMT_I420; m->d_w = m->d_h = 16; m->planes[0] = px; m->planes[1] = px + 256; m->planes[2] = px + 320; m->stride[0] = 16; m->stride[1] = m->stride[2] = 8; }
vpx_image_t *vpx_img_alloc(vpx_image_t *m, vpx_img_fmt_t f, unsigned int w, unsigned int h, unsigned int al) { (void)m; (void)f; (void)al; assert(w == 16 && h == 16); vpx_image_t *n = calloc(1, sizeof *n + 512); img_set(n, (uint8_t *)(n + 1)); return n; }
void vpx_img_free(vpx_image_t *m) { free(m); }
void md_rgba(const vpx_image_t *im, uint8_t *dst, int w, int h) { (void)im; memset(dst, 1, (size_t)w * h * 4); }
void md_nv12(const vpx_image_t *im, uint8_t *dst, int w, int h) { (void)im; memset(dst, 1, (size_t)w * h * 3 / 2); }
mavc *mavc_new(void) { return NULL; } void mavc_free(mavc *a) { (void)a; } void mavc_drop(mavc *a) { (void)a; }
void mavc_param_sets(mavc *a, const uint8_t *p, size_t n) { (void)a; (void)p; (void)n; }
int mavc_decode(mavc *a, const uint8_t *p, int n, int64_t t) { (void)a; (void)p; (void)n; (void)t; return 0; }
int mavc_take(mavc *a, int f, uint8_t *d, int w, int h, int64_t *t) { (void)a; (void)f; (void)d; (void)w; (void)h; (void)t; return 0; }
mav1 *mav1_new(void) { return NULL; } void mav1_free(mav1 *a) { (void)a; } void mav1_reset(mav1 *a) { (void)a; } void mav1_set_time(mav1 *a, int64_t t) { (void)a; (void)t; }
const char *mav1_backend(const mav1 *a) { (void)a; return "none"; } int mav1_async(const mav1 *a) { (void)a; return 0; }
int mav1_decode(mav1 *a, const uint8_t *d, size_t n, mav1_picture *o) { (void)a; (void)d; (void)n; (void)o; return 0; }
int mav1_send(mav1 *a, const uint8_t *d, size_t n, int64_t t, mav1_emit e, void *c) { (void)a; (void)d; (void)n; (void)t; (void)e; (void)c; return 0; }
int mav1_flush(mav1 *a, mav1_emit e, void *c) { (void)a; (void)e; (void)c; return 0; }

static _Alignas(16) uint8_t dec[0x400], pool[2][0x40], mem[2][0x4000];
static uint64_t id;
static void up(void) {
    memset(dec, 0, sizeof dec); cv_pref p = h_cv_pref19(16, 16, 3, 0);
    for (int i = 0; i < 2; i++) assert(!h_cv_pool(pool[i], mem[i], sizeof mem[i], &p, 1, 0));
    assert(!h_cv_vp9rm19(dec, 0, 0, 16, 16, 1, 3, 3));
    for (uint32_t i = 0; i < 2; i++) assert(!h_cv_vp9reg(dec, i, pool[i], 0));
    assert(!h_cv_vp9start(dec));
}
static void down(void) { assert(!h_cv_vp9fin(dec)); for (int i = 0; i < 2; i++) h_cv_poolfin(pool[i]); assert(!atomic_load(&g_native)); }
static cv_sync acq(uint32_t want) { cv_sync s; uint32_t i; assert(!h_cv_vp9acq(&i, &s, dec) && i == want); return s; }
static void send(int64_t ts) { assert(!h_cv_vp9submit(&id, dec, "x", 1, ts, false)); }
static Result props(uint32_t i, int64_t *ts) { uint16_t w, h, cw, ch; uint32_t cs; bool eos; return h_cv_vp9props19(&w, &h, &cw, &ch, &cs, ts, &eos, dec, i); }
static double ms_since(uint64_t t) { return (now_ns() - t) / 1e6; }
static void *late_send(void *a) { usleep(60000); send((int64_t)(intptr_t)a); return NULL; }
static _Atomic int g_waiting; static Result g_r;
static void *reader(void *a) { int64_t ts; atomic_store(&g_waiting, 1); g_r = props((uint32_t)(uintptr_t)a, &ts); return NULL; }
static void start_reader(pthread_t *th) {   // returns once the reader waits
    atomic_store(&g_waiting, 0); g_r = 0; assert(!pthread_create(th, NULL, reader, (void *)0));
    for (int k = 0; k < 4000 && !atomic_load(&g_native); k++) usleep(500);
    assert(atomic_load(&g_waiting) && atomic_load(&g_native) == 1);
}

int main(void) {
    int64_t ts; pthread_t th; uint64_t t0; img_set(&t_img, t_px);
    // Released, its packet still being decoded: the read waits for the picture
    up(); cv_sync s = acq(0); h_cv_vp9rel(dec, 0, s); send(1000); ts = 0;
    assert(!props(0, &ts) && ts == 1000);
    down();
    // Never released (generation 0: its handle reads as reached), the packet comes later from another thread: the crash of the user's log
    up(); s = acq(0); assert(!s.gen && h_gs_trywait(&s)); assert(!pthread_create(&th, NULL, late_send, (void *)2000)); ts = 0;
    assert(!props(0, &ts) && ts == 2000); pthread_join(th, NULL);
    // and the protocol goes on: released once, the next picture lands in it with the new generation
    h_cv_vp9rel(dec, 0, s); assert(cv_of(dec)->pcount == 1);
    s = acq(1); cv_sync s0 = acq(0); assert(s0.gen == 1 && !h_gs_trywait(&s0)); send(3000); assert(!props(0, &ts) && ts == 3000 && h_gs_trywait(&s0));
    assert(!cv_of(dec)->pcount);
    down();
    // Released by another thread while it is lent: queued once, not twice
    up(); s = acq(0); start_reader(&th); assert(cv_of(dec)->pcount == 1); h_cv_vp9rel(dec, 0, s); assert(cv_of(dec)->pcount == 1); send(4000); pthread_join(th, NULL); assert(!g_r && !cv_of(dec)->pcount);
    down();
    // Nothing comes: 3604 after the bound, a lent buffer is taken back, and the next early read is answered at once
    setenv("DM_CODEC_WAIT_MS", "200", 1);
    up(); s = acq(0); t0 = now_ns(); assert(props(0, &ts) == CV_NONE && ms_since(t0) >= 150 && !cv_of(dec)->pcount);
    t0 = now_ns(); assert(props(0, &ts) == CV_NONE && ms_since(t0) < 100);
    h_cv_vp9rel(dec, 0, s); send(5000); for (int k = 0; k < 4000 && !cv_of(dec)->pictures; k++) usleep(500);
    assert(!props(0, &ts) && ts == 5000 && !cv_of(dec)->wait_off);
    down();
    // 0: as before; an unreleased buffer still in the queue and the other SDKs' form never wait
    setenv("DM_CODEC_WAIT_MS", "0", 1); up(); s = acq(0); h_cv_vp9rel(dec, 0, s); t0 = now_ns(); assert(props(0, &ts) == CV_NONE && ms_since(t0) < 100); down();
    unsetenv("DM_CODEC_WAIT_MS"); up(); t0 = now_ns(); assert(props(1, &ts) == CV_NONE); s = acq(0); h_cv_vp9rel(dec, 0, s);
    { uint16_t w, h, cw, ch; bool eos; assert(h_cv_vp9props(&w, &h, &cw, &ch, &ts, &eos, dec, 0) == CV_NONE); }
    assert(ms_since(t0) < 500); down();
    // Flush, Unregister and Finalize end a wait at once; Finalize frees nothing under the waiting thread
    setenv("DM_CODEC_WAIT_MS", "5000", 1);
    up(); s = acq(0); h_cv_vp9rel(dec, 0, s); start_reader(&th); t0 = now_ns(); assert(!h_cv_vp9flush(dec)); pthread_join(th, NULL); assert(g_r == CV_NONE && ms_since(t0) < 2000); down();
    up(); s = acq(0); start_reader(&th); t0 = now_ns(); assert(!h_cv_vp9unreg(dec, 0)); pthread_join(th, NULL); assert(g_r == CV_NONE && ms_since(t0) < 2000 && !cv_of(dec)->pcount); down();
    up(); s = acq(0); h_cv_vp9rel(dec, 0, s); start_reader(&th); t0 = now_ns(); down(); pthread_join(th, NULL); assert(g_r == CV_NONE && ms_since(t0) < 2000);
    puts("ok"); return 0;
}
'''


@unittest.skipUnless(sys.platform == 'linux' and shutil.which('cc'), 'needs Linux and cc')
class CodecWait(unittest.TestCase):
    def test_early_properties_read(self):
        src = SRC.read_text(encoding='utf-8')
        self.assertEqual(src.count('#include "hle.h"\n'), 1)
        with tempfile.TemporaryDirectory(prefix='codecwait_') as t:
            c, exe = Path(t) / 't.c', Path(t) / 't'
            c.write_text(PRELUDE + src.replace('#include "hle.h"\n', '') + TESTS, encoding='utf-8')
            r = subprocess.run(['cc', '-std=gnu17', '-O1', '-g', '-Wall', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-format-truncation', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                '-I', str(REPO / 'dm/host'), '-I', str(REPO / 'dm/third_party/libvpx'), '-o', str(exe), str(c), '-lpthread'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr[-6000:])
            r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=120)
            self.assertEqual((r.returncode, r.stdout), (0, 'ok\n'), r.stderr[-6000:])
            self.assertIn("properties read before its picture (never released, generation 0): it came", r.stderr)


if __name__ == '__main__':
    unittest.main()
