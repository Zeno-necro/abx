// Mario Kart World's two levers (dm/host/mkw_speed.h; DM_MKW_HIDE_MAP, DM_MKW_LOD): the code words for the small live map, stepped through by a small reader of just these
// instructions, what stops the change, the percent picked, and the factor scaled once however often it is seen
#include "../mkw_speed.h"
#include <stdio.h>
#include <sys/mman.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Steps from pc until `stop`: only the instructions of the stub; anything else fails
typedef struct { uint64_t x[32], pc; } cpu;   // x[31]: sp
static int step(cpu *c) {
    uint32_t w; memcpy(&w, (void *)(uintptr_t)c->pc, 4); uint64_t next = c->pc + 4; unsigned rt = w & 31, rn = w >> 5 & 31, rt2 = w >> 10 & 31;
    if (w >> 26 == 5) { int64_t d = (int64_t)((uint64_t)(w & 0x3ffffff) << 38) >> 36; next = c->pc + (uint64_t)d; }              // b
    else if (w >> 22 == 0x2e5) { uint32_t v; memcpy(&v, (void *)(uintptr_t)(c->x[rn] + (w >> 10 & 0xfff) * 4), 4); c->x[rt] = v; }   // ldr w, [x, #imm]
    else if (w >> 24 == 0x58) { int64_t d = (int64_t)((uint64_t)(w >> 5 & 0x7ffff) << 45) >> 43; memcpy(&c->x[rt], (void *)(uintptr_t)(c->pc + (uint64_t)d), 8); }   // ldr x, label
    else if (w >> 22 == 0x2a6 && rn == 31) { int d = (int)((w >> 15 & 127) << 25) >> 22; c->x[31] += (uint64_t)(int64_t)d; memcpy((void *)(uintptr_t)c->x[31], &c->x[rt], 8); memcpy((void *)(uintptr_t)(c->x[31] + 8), &c->x[rt2], 8); }   // stp, pre-index
    else if (w >> 22 == 0x2a3 && rn == 31) { int d = (int)((w >> 15 & 127) << 25) >> 22; memcpy(&c->x[rt], (void *)(uintptr_t)c->x[31], 8); memcpy(&c->x[rt2], (void *)(uintptr_t)(c->x[31] + 8), 8); c->x[31] += (uint64_t)(int64_t)d; }    // ldp, post-index
    else if (w >> 21 == 0x50 && !(w >> 10 & 63)) c->x[rt] = (uint32_t)c->x[rn] & (uint32_t)c->x[w >> 16 & 31];                   // and w, w, w
    else if (w != 0xd503201fu) return 0;
    c->pc = next; return 1;
}

static void map_test(void) {
    enum { IMG = 0xa00000 };
    uint8_t *img = mmap(NULL, IMG + 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); static _Alignas(16) uint32_t mask = ~0u, keep[64];
    CHECK(img != MAP_FAILED, "mmap"); if (img == MAP_FAILED) return;
    uint8_t *cave = img + IMG, *site = img + MKW_MAP_SITE; uint32_t w = MKW_MAP_WORD, v;
    CHECK(!mkw_map_patch(img, cave, &mask), "another word at the site: nothing done"); memcpy(&v, site, 4); CHECK(!v, "the site was written: %08x", v);
    memcpy(site, &w, 4);
    CHECK(!mkw_map_patch(img, cave + 4, &mask), "a stub off its alignment");
    CHECK(mkw_map_patch(img, cave, &mask), "the change"); memcpy(&v, site, 4); CHECK(v >> 26 == 5, "a branch at the site: %08x", v);
    for (int r = 0; r < 8; r++) {
        uint32_t req[4] = {1, 1, r & 1, 1}; mask = r & 2 ? ~0u : 0;
        cpu c; for (int i = 0; i < 32; i++) c.x[i] = 0x1111111111111111ull * (unsigned)(i + 1);
        c.x[10] = (uint64_t)(uintptr_t)req; c.x[31] = (uint64_t)(uintptr_t)(keep + 32); c.pc = (uint64_t)(uintptr_t)site;
        cpu was = c; int n = 0;
        while (n < 16 && c.pc != (uint64_t)(uintptr_t)(site + 4)) { if (!step(&c)) break; n++; }
        CHECK(c.pc == (uint64_t)(uintptr_t)(site + 4) && n == 8, "back behind the load after %d steps", n);
        CHECK(c.x[10] == ((r & 1) && (r & 2)), "the second view: asked %d, allowed %d, got %llx", r & 1, r >> 1 & 1, (unsigned long long)c.x[10]);
        was.x[10] = c.x[10]; was.pc = c.pc; CHECK(!memcmp(&was, &c, sizeof c), "another register changed");
    }
    CHECK(!mkw_map_patch(img, cave, &mask), "a second time: nothing done");
    munmap(img, IMG + 0x4000);
    // Where a branch reaches: 128 MB either way
    CHECK(mkw_branch(0x10000000, 0x10000004) == 0x14000001 && mkw_branch(0x10000004, 0x10000000) == 0x17ffffff, "one word on, one back");
    CHECK(mkw_branch(0x10000000, 0x17fffffc) == 0x15ffffff && !mkw_branch(0x10000000, 0x18000000), "the last word on");
    CHECK(mkw_branch(0x10000000, 0x08000000) == 0x16000000 && !mkw_branch(0x10000000, 0x07fffffc), "the last word back");
    CHECK(!mkw_branch(0x10000000, 0x10000002), "no whole word");
    CHECK(mkw_map_moved("0x933ff8\t0x4\n") && mkw_map_moved("0x933ff0\t0x10\n") && mkw_map_moved("0x933000\t0x1000"), "the word moved");
    CHECK(!mkw_map_moved("0x933ffc\t0x4\n") && !mkw_map_moved("0x933ff4\t0x4\n") && !mkw_map_moved("0x933ff8") && !mkw_map_moved("") && !mkw_map_moved("x\ty"), "another word, no line");
}

static void lod_test(void) {
    CHECK(mkw_lod_pct(NULL, NULL, NULL) == 100 && mkw_lod_pct(NULL, NULL, "0") == 100 && mkw_lod_pct(NULL, NULL, "1") == 50, "nothing set");
    CHECK(mkw_lod_pct(NULL, "75", "1") == 75 && mkw_lod_pct(NULL, "10", "1") == MKW_LOD_MIN && mkw_lod_pct(NULL, "100", "1") == 100 && mkw_lod_pct("", "5", "1") == 50, "the detail distance");
    CHECK(mkw_lod_pct("30", "75", "1") == 30 && mkw_lod_pct("400", "75", NULL) == 400 && mkw_lod_pct("9", "75", NULL) == 75 && mkw_lod_pct("500", NULL, NULL) == 100, "its own switch");
    mkw_lod_tab t = {0}; float a = 1, b = 0.8f;
    CHECK(mkw_lod_step(&t, &a, 50) == 1 && a == 0.5f, "half: %g", a);
    for (int i = 0; i < 100; i++) CHECK(!mkw_lod_step(&t, &a, 50) && a == 0.5f, "never scaled twice: %g", a);
    CHECK(mkw_lod_step(&t, &a, 25) == 1 && a == 0.25f && mkw_lod_step(&t, &a, 100) == 1 && a == 1 && !mkw_lod_step(&t, &a, 100), "another percent from the game's own value: %g", a);
    CHECK(mkw_lod_step(&t, &a, 50) == 1 && a == 0.5f, "half again"); a = 3;
    CHECK(mkw_lod_step(&t, &a, 50) == 1 && a == 1.5f, "the game set another value: %g", a);
    CHECK(mkw_lod_step(&t, &b, 50) == 1 && b == 0.4f && !mkw_lod_step(&t, &a, 50) && a == 1.5f, "a second object has its own: %g %g", a, b);
    a = NAN; CHECK(mkw_lod_step(&t, &a, 50) == -1 && isnan(a), "not a number"); a = 0; CHECK(mkw_lod_step(&t, &a, 50) == -1 && a == 0, "zero"); a = 1e9f; CHECK(mkw_lod_step(&t, &a, 50) == -1 && a == 1e9f, "far too large");
    a = 1; CHECK(mkw_lod_step(&t, &a, 50) == 1 && a == 0.5f, "good again");
    float c[MKW_LOD_OBJS]; for (int i = 0; i < MKW_LOD_OBJS; i++) c[i] = 1;
    for (int i = 0; i < MKW_LOD_OBJS - 2; i++) CHECK(mkw_lod_step(&t, &c[i], 50) == 1 && c[i] == 0.5f, "object %d", i + 3);
    CHECK(mkw_lod_step(&t, &c[MKW_LOD_OBJS - 1], 50) == -1 && c[MKW_LOD_OBJS - 1] == 1, "no room for one more: left alone");
    // the game goes on with one of them (a); the others are gone, and the one it makes anew at a new address takes a place of theirs, never a's
    for (int i = 0; i < MKW_LOD_OLD; i++) CHECK(!mkw_lod_step(&t, &a, 50) && a == 0.5f, "the one in use: %g", a);
    CHECK(mkw_lod_step(&t, &c[MKW_LOD_OBJS - 1], 50) == 1 && c[MKW_LOD_OBJS - 1] == 0.5f, "a course later: %g", c[MKW_LOD_OBJS - 1]);
    CHECK(!mkw_lod_step(&t, &a, 50) && a == 0.5f && !mkw_lod_step(&t, &c[MKW_LOD_OBJS - 1], 50) && c[MKW_LOD_OBJS - 1] == 0.5f, "both kept, none scaled twice");
}

int main(void) {
    map_test(); lod_test();
    if (fails) { printf("t_mkw_speed: %d failed\n", fails); return 1; }
    printf("t_mkw_speed: ok\n"); return 0;
}
