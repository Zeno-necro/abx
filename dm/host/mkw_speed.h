// SPDX-License-Identifier: MIT
// Mario Kart World (Switch 2), main 1.8.0 (build ID d00e4f399e411d0613aa8d26b1c02fef): two of the game's own levers that make it draw less, reached in its code and data while the
// modules are loaded, so the pack stays as it is and no new Prepare is needed. dm/host/android/mkw_speed.c does the host's part. Pure: tests/t_mkw_speed.c, which also steps through
// the code words.
//
// 1. The small live map (DM_MKW_HIDE_MAP, live). In some modes the game shows a round live picture of the surroundings: a second camera's view of the whole scene (its SubMonitor),
//    1,100 of a frame's 2,700 draws on a phone. The manager's step (main+0x933d40) reads a request {int views, bool set; int second, bool set} every frame and draws the second view
//    while `second` is 1; 0 is what the game asks for itself when it closes the map. The load of `second`, main+0x933ff8 `ldr w10, [x10, #8]`, becomes a branch to a few words in the
//    unused end of the rewriter's patch area: the same load, then an AND with a word of the host's. All ones there: the game's own request; 0: no second view, so no culling, no
//    draws and no passes for it.
// 2. The distance factor (DM_MKW_LOD, live). Once a frame a method (main+0x230c20, in the slot main+0x359fd50 of its class's table) copies a float at +0x80 of its object, 1 from the
//    constructor, into a global that multiplies the distances of every model's tables: how far it is drawn, its simpler forms, its far form and its shadow. The slot gets the host's
//    function, which scales the float before it lets the game's own method run. LODDistanceRatio of the game's files (DM_MKW_DETAIL) is not that factor: 1.9.0 reads it and never uses
//    it, so it stays the game's while this is in place.
//
// Credit: both places, and what they do, are adriadam10's mkw-recomp (MIT; recomp/patches-mkw-180.txt `submap`, runtime/core/boot/lod_distance.c and version.c). Only those facts are
// used, the code here is our own. android/NOTICE.md
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MKW_SPEED_BUILD "d00e4f399e411d0613aa8d26b1c02fef"
enum { MKW_MAP_SITE = 0x933ff8, MKW_LOD_SLOT = 0x359fd50, MKW_LOD_FN = 0x230c20, MKW_LOD_FACTOR = 0x80 };
#define MKW_MAP_WORD 0xb940094au   // ldr w10, [x10, #8]
enum { MKW_STUB_WORDS = 10 };      // the stub: eight instructions, then the address of the host's word

// ---- 1. the small live map ----
static inline uint32_t mkw_branch(uint64_t from, uint64_t to) {   // `b`, 0 when it does not reach (128 MB either way)
    int64_t d = (int64_t)(to - from);
    return d & 3 || d < -(1ll << 27) || d >= 1ll << 27 ? 0 : 0x14000000u | ((uint32_t)(d >> 2) & 0x3ffffffu);
}
// Writes the stub at `at` (16-byte aligned, MKW_STUB_WORDS words) and the branch to it over the load. mask: the host's word. 0 and nothing written when the site holds another word or
// a branch does not reach. The two registers it needs go through the stack and no flag changes: the site is in the middle of a function
static int mkw_map_patch(uint8_t *base, uint8_t *at, const void *mask) {
    uint64_t s = (uint64_t)(uintptr_t)base + MKW_MAP_SITE, p = (uint64_t)(uintptr_t)at, m = (uint64_t)(uintptr_t)mask;
    uint32_t was, to = mkw_branch(s, p), back = mkw_branch(p + 6 * 4, s + 4); memcpy(&was, base + MKW_MAP_SITE, 4);
    if (was != MKW_MAP_WORD || !to || !back || p & 15 || m & 3) return 0;
    const uint32_t w[MKW_STUB_WORDS] = {
        MKW_MAP_WORD,
        0xa9bf47f0u,   // stp x16, x17, [sp, #-16]!
        0x580000d0u,   // ldr x16, <the address below>
        0xb9400210u,   // ldr w16, [x16]
        0x0a10014au,   // and w10, w10, w16
        0xa8c147f0u,   // ldp x16, x17, [sp], #16
        back,
        0xd503201fu,   // nop
        (uint32_t)m, (uint32_t)(m >> 32)};
    memcpy(at, w, sizeof w); memcpy(base + MKW_MAP_SITE, &to, 4);
    return 1;
}
// Whether one line of the rewriter's main.changed.tsv (offset and length of words whose instructions run from a copy elsewhere) covers the site: a change there would do nothing
static inline int mkw_map_moved(const char *line) {
    char *e; unsigned long long off = strtoull(line, &e, 16), n = e != line ? strtoull(e, NULL, 16) : 0;
    return n && off <= MKW_MAP_SITE && MKW_MAP_SITE < off + n;
}

// ---- 2. the distance factor ----
enum { MKW_LOD_MIN = 25, MKW_LOD_MAX = 400 };
// The percent of the game's distances: DM_MKW_LOD; unset, DM_MKW_DETAIL (not under MKW_LOD_MIN); neither, 50 with DM_PERF_EXP and 100 without. Out of range counts as unset
static inline int mkw_lod_pct(const char *lod, const char *detail, const char *exp) {
    int v = lod ? atoi(lod) : 0, d = detail ? atoi(detail) : 0;
    if (v >= MKW_LOD_MIN && v <= MKW_LOD_MAX) return v;
    if (d >= 10 && d <= MKW_LOD_MAX) return d < MKW_LOD_MIN ? MKW_LOD_MIN : d;
    return exp && atoi(exp) ? 50 : 100;
}
typedef struct { uintptr_t at; float base, last; uint32_t seen; } mkw_lod_obj;
// The objects seen: the game has one at a time; each keeps its own value, so none is scaled twice. Should the game make it anew at another address for each course, the place of one that
// was not met for MKW_LOD_OLD calls (a call a frame) is taken again
enum { MKW_LOD_OBJS = 8, MKW_LOD_OLD = 3600 };
typedef struct { mkw_lod_obj o[MKW_LOD_OBJS]; uint32_t n; } mkw_lod_tab;
// f: the object's factor, about to be used. What stands there is the game's own unless it is what was written last. 1: changed, 0: as it was, -1: not a factor (or no room), left alone
static int mkw_lod_step(mkw_lod_tab *t, float *f, int pct) {
    float cur, want; memcpy(&cur, f, 4);
    mkw_lod_obj *o = NULL; t->n++;
    for (int i = 0; i < MKW_LOD_OBJS && !o; i++) if (t->o[i].at == (uintptr_t)f) o = &t->o[i];
    if (!o || memcmp(&cur, &o->last, 4)) {
        if (!isfinite(cur) || cur < 0.05f || cur > 20) return -1;
        for (int i = 0; i < MKW_LOD_OBJS && !o; i++) if (!t->o[i].at) o = &t->o[i];
        if (!o) {
            o = &t->o[0]; for (int i = 1; i < MKW_LOD_OBJS; i++) if (t->n - t->o[i].seen > t->n - o->seen) o = &t->o[i];
            if (t->n - o->seen < MKW_LOD_OLD) return -1;
        }
        o->at = (uintptr_t)f; o->base = o->last = cur;
    }
    o->seen = t->n;
    want = pct == 100 ? o->base : o->base * (float)pct / 100.0f;
    o->last = want;
    if (!memcmp(&want, &cur, 4)) return 0;
    memcpy(f, &want, 4);
    return 1;
}

// The function for the slot: calls frame(x0) with every argument register kept, then goes on to the game's own method (the pointer in orig) as if that had been called. frame and
// orig are symbols of this library (hidden, not static)
#if defined(__aarch64__) && defined(__ELF__)
#define MKW_LOD_ENTRY(name, frame, orig) \
    __asm__(".pushsection .text\n.p2align 4\n.globl " #name "\n.hidden " #name "\n.type " #name ", %function\n" #name ":\n" \
            "stp x29, x30, [sp, #-0xe0]!\nmov x29, sp\n" \
            "stp x0, x1, [sp, #0x10]\nstp x2, x3, [sp, #0x20]\nstp x4, x5, [sp, #0x30]\nstp x6, x7, [sp, #0x40]\nstr x8, [sp, #0x50]\n" \
            "stp q0, q1, [sp, #0x60]\nstp q2, q3, [sp, #0x80]\nstp q4, q5, [sp, #0xa0]\nstp q6, q7, [sp, #0xc0]\n" \
            "bl " #frame "\n" \
            "ldp q0, q1, [sp, #0x60]\nldp q2, q3, [sp, #0x80]\nldp q4, q5, [sp, #0xa0]\nldp q6, q7, [sp, #0xc0]\n" \
            "ldp x0, x1, [sp, #0x10]\nldp x2, x3, [sp, #0x20]\nldp x4, x5, [sp, #0x30]\nldp x6, x7, [sp, #0x40]\nldr x8, [sp, #0x50]\n" \
            "ldp x29, x30, [sp], #0xe0\n" \
            "adrp x16, " #orig "\nldr x16, [x16, :lo12:" #orig "]\nbr x16\n" \
            ".size " #name ", . - " #name "\n.popsection\n"); \
    extern __attribute__((visibility("hidden"))) void name(void)
#endif
