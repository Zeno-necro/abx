// The pure parts of the file-backed pools' two rules (vka_fileback.h, vka_mem.c "File-backed pools"), free of system calls: dm/host/tests/t_android_fbrule.c
// 1. Pools that come and go (DM_MEM_FILEBACK_SHORT). A game may read a screen's textures into its heap first, make a memory pool over them, draw them once and finalize the pool with
//    the screen: Mario Kart World's menus and loads do, a pair of 14-54 MiB pools each time. Moved to the file, such a pool was written to flash while the game's thread waited (13-173 ms),
//    dropped from RAM, read back from flash by the replay for its images (19.6 MB in 349 ms, 22.7 MB in 526 ms) and read back once more at Finalize (11-51 ms): about 860 of 1,046 MiB moved
//    in one run came and went so. The rule learns it: a pool that holds data in half of its pages or more at Initialize ("full") is moved as before until VKFR_STREAK of them in a
//    row were finalized within VKFR_YOUNG_NS; from then on a full pool stays anonymous memory, as it was before the pool and is again after it. A full pool that lives longer
//    ends the streak (the next ones are moved until the rule has learnt again), and pools left in RAM hold at most VKFR_LEFT_MAX together
// 2. Read ahead (DM_MEM_FILEBACK_AHEAD): which 128 KiB chunks of a block have a page that is not in RAM (vkfr_chunks), from mincore's answer
#ifndef VKA_FBRULE_H
#define VKA_FBRULE_H
#include <stdint.h>
#include <string.h>

enum { VKFR_N = 64, VKFR_STREAK = 2 };
#define VKFR_YOUNG_NS 60000000000ull
#define VKFR_LEFT_MAX (128ull << 20)
typedef struct { uintptr_t lo; uint64_t size, t; int left, old; } vkfr_ent;   // size 0: a free slot
typedef struct {
    vkfr_ent e[VKFR_N]; int n, streak;   // n: live full pools known; streak: full pools finalized young since the last one that lived longer
    uint64_t left_now;                   // bytes of the live pools left in RAM (at most VKFR_LEFT_MAX)
    uint64_t left_n, left_b;             // pools ever left in RAM and their bytes
    uint64_t short_n, short_b;           // of those, the ones finalized young: each byte neither written to the file nor read back
    uint64_t late_n, cap_n;              // of those, the ones that lived longer; pools moved because VKFR_LEFT_MAX was reached
} vkfr;

// Whether a pool with data pages of its pages is full
static inline int vkfr_full(uint64_t data, uint64_t pages) { return pages && data * 2 >= pages; }
static inline void vkfr_free(vkfr *r, vkfr_ent *e) { if (e->left) r->left_now -= e->size; memset(e, 0, sizeof *e); r->n--; }
// Pools past the age: each counts once
static inline void vkfr_tick(vkfr *r, uint64_t now) {
    for (int i = 0; i < VKFR_N; i++) {
        vkfr_ent *e = &r->e[i];
        if (!e->size || e->old || now < e->t || now - e->t < VKFR_YOUNG_NS) continue;
        e->old = 1; r->streak = 0; if (e->left) r->late_n++;
    }
}
// A range released under its pools (or pools made again without a Finalize): forgotten, they teach nothing
static inline void vkfr_release(vkfr *r, uintptr_t lo, uintptr_t hi) {
    for (int i = 0; i < VKFR_N; i++) if (r->e[i].size && r->e[i].lo < hi && lo < r->e[i].lo + r->e[i].size) vkfr_free(r, &r->e[i]);
}
// A full pool is made. 1 = it stays in RAM, 0 = it is moved as before
static inline int vkfr_add(vkfr *r, uintptr_t lo, uint64_t size, uint64_t now) {
    if (!size) return 0;
    vkfr_tick(r, now); vkfr_release(r, lo, lo + size);
    int k = 0; while (k < VKFR_N && r->e[k].size) k++;
    if (k == VKFR_N) return 0;   // (more full pools than the table holds: not the short-lived kind)
    int left = r->streak >= VKFR_STREAK;
    if (left && (size > VKFR_LEFT_MAX || r->left_now > VKFR_LEFT_MAX - size)) { left = 0; r->cap_n++; }
    r->e[k] = (vkfr_ent){lo, size, now, left, 0}; r->n++;
    if (left) { r->left_now += size; r->left_n++; r->left_b += size; }
    return left;
}
// The pool at lo is finalized. 0 = not a full pool this knows, 1 = it was young, 2 = it had lived longer
static inline int vkfr_end(vkfr *r, uintptr_t lo, uint64_t now) {
    vkfr_tick(r, now);
    for (int i = 0; i < VKFR_N; i++) {
        vkfr_ent *e = &r->e[i]; if (!e->size || e->lo != lo) continue;
        int young = !e->old;
        if (young) { if (r->streak < VKFR_STREAK) r->streak++; if (e->left) { r->short_n++; r->short_b += e->size; } }
        vkfr_free(r, e); return young ? 1 : 2;
    }
    return 0;
}

enum { VKFR_CHUNK = 32, VKFR_BLOCK = 512 };   // pages: 128 KiB, the least the kernel reads ahead for one madvise(MADV_WILLNEED) by default; 2 MiB asked of mincore at once
// vec: mincore's answer for n pages (at most VKFR_BLOCK; bit 0 = in RAM). Bit i of the result: chunk i has a page that is not; *miss: how many are not
static inline uint32_t vkfr_chunks(const unsigned char *vec, uint32_t n, uint32_t *miss) {
    uint32_t m = 0, c = 0;
    for (uint32_t i = 0; i < n && i < VKFR_BLOCK; i++) if (!(vec[i] & 1)) { m++; c |= 1u << (i / VKFR_CHUNK); }
    *miss = m; return c;
}
#endif
