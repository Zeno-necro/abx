// SPDX-License-Identifier: MIT
// Mario Kart World (Switch 2), main 1.8.0: the small live map left out (DM_MKW_HIDE_MAP) and the models' distances (DM_MKW_LOD), both live. What and where: dm/host/mkw_speed.h.
//
// The loader calls in twice: dm_main_text while main's code is still writable (loader.c map_image, before the seal), and dm_main_data after the relocations. Both do nothing on
// another build, and leave the game as it is, with a [RED] line, where a word is not the one expected.
#include "hle.h"
#include "dm.h"
#include "mkw_speed.h"
#include <stdatomic.h>
#include <stdio.h>

static _Alignas(16) _Atomic uint32_t g_map_mask = ~0u;   // what the stub ANDs the game's request with
static int g_map_in, g_lod_in;                           // the stub, the slot are in place
static int is_mkw(const module_t *m) { return !m->nro && !strcmp(m->name, "main") && !strcmp(m->build_id, MKW_SPEED_BUILD); }

// ---- the small live map ----
static void map_set(void) {
    if (!g_map_in) return;
    const char *e = getenv("DM_MKW_HIDE_MAP"); uint32_t v = e && atoi(e) > 0 ? 0 : ~0u;
    if (atomic_exchange_explicit(&g_map_mask, v, memory_order_relaxed) != v) LOG("small live map (DM_MKW_HIDE_MAP): %s", v ? "drawn when the game asks for it" : "left out, the game draws no second view of the scene");
}
static int map_moved(const char *dir) {   // 1: the word runs from a copy; 0: not, or not known (a pack without the list)
    char p[1100], line[256]; snprintf(p, sizeof p, "%s/main.changed.tsv", dir);
    FILE *f = fopen(p, "r"); int moved = 0; if (!f) return 0;
    while (!moved && fgets(line, sizeof line, f)) moved = line[0] != '#' && mkw_map_moved(line);
    fclose(f); return moved;
}
void dm_main_text(module_t *m, const char *dir, uint8_t *cave, size_t n) {   // cave: the unused end of the patch area
    if (!is_mkw(m)) return;
    size_t pad = -(uintptr_t)cave & 15;
    if (m->text_end < MKW_MAP_SITE + 4 || n < pad + MKW_STUB_WORDS * 4) { LOG("[RED] small live map (DM_MKW_HIDE_MAP): no room for it in this pack (%zu bytes): the game's own", n); return; }
    if (map_moved(dir)) { LOG("[RED] small live map (DM_MKW_HIDE_MAP): the rewriter moved main+%#x: the game's own", MKW_MAP_SITE); return; }
    if (!mkw_map_patch(m->base, cave + pad, &g_map_mask)) { uint32_t w; memcpy(&w, m->base + MKW_MAP_SITE, 4); LOG("[RED] small live map (DM_MKW_HIDE_MAP): main+%#x is %08x, not %08x: the game's own", MKW_MAP_SITE, w, MKW_MAP_WORD); return; }
    g_map_in = 1; LOG("small live map (DM_MKW_HIDE_MAP, live): can be left out"); map_set();
}

// ---- the distance factor ----
#if defined(__aarch64__) && defined(__ELF__)
__attribute__((visibility("hidden"))) void *mkw_lod_orig;
static _Atomic int g_lod_pct = 100;   // read by the game's thread each frame, set at the start and when a switch changes
static int lod_set(void) {
    int pct = mkw_lod_pct(getenv("DM_MKW_LOD"), getenv("DM_MKW_DETAIL"), getenv("DM_PERF_EXP"));
    atomic_store_explicit(&g_lod_pct, pct, memory_order_relaxed); return pct;
}
__attribute__((visibility("hidden"), used)) void mkw_lod_frame(uint64_t self) {   // once a frame, on the game's thread
    static mkw_lod_tab tab; static atomic_flag busy = ATOMIC_FLAG_INIT; static int said_pct = -1, bad;
    if (!self || self & 3 || atomic_flag_test_and_set_explicit(&busy, memory_order_acquire)) return;
    float *f = (float *)(uintptr_t)(self + MKW_LOD_FACTOR), was = *f;
    int pct = atomic_load_explicit(&g_lod_pct, memory_order_relaxed), r = mkw_lod_step(&tab, f, pct);
    if (r < 0) { if (!bad++) LOG("[RED] model distances (DM_MKW_LOD): the factor at %#llx is %g, not one this knows: the game's own", (unsigned long long)(self + MKW_LOD_FACTOR), was); }
    else if (pct != said_pct) { said_pct = pct; LOG("model distances (DM_MKW_LOD): %d %% of the game's (factor %g -> %g)", pct, was, *f); }
    atomic_flag_clear_explicit(&busy, memory_order_release);
}
MKW_LOD_ENTRY(mkw_lod_entry, mkw_lod_frame, mkw_lod_orig);
void dm_main_data(module_t *m) {
    if (!is_mkw(m)) return;
    uint64_t v = 0, want = (uint64_t)(uintptr_t)m->base + MKW_LOD_FN, to = (uint64_t)(uintptr_t)mkw_lod_entry;
    if (MKW_LOD_SLOT + 8 <= m->size) memcpy(&v, m->base + MKW_LOD_SLOT, 8);
    if (v != want) { LOG("[RED] model distances (DM_MKW_LOD): main+%#x holds %#llx, not main+%#x: the game's own", MKW_LOD_SLOT, (unsigned long long)v, MKW_LOD_FN); return; }
    mkw_lod_orig = (void *)(uintptr_t)v; memcpy(m->base + MKW_LOD_SLOT, &to, 8); g_lod_in = 1;
    LOG("model distances (DM_MKW_LOD, live): in place, %d %% of the game's", lod_set());
}
#else
static int lod_set(void) { return 100; }
#endif
void dm_game_env_changed(void) { map_set(); if (g_lod_in) lod_set(); }   // vka_ctl.c, after a switch was set in the running game
int dm_mkw_lod_live(void) { return g_lod_in; }   // hle_fs.c detail_mount: LODDistanceRatio then stays the game's, so the setting never counts twice
