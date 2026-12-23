// Mario Kart World's model and grass detail distance (DM_MKW_DETAIL; hle_fs.c detail_mount): the game keeps the distance at which a model or a patch of grass goes to its
// simpler form in its RomFS, in System/GymlArchive/general_format.<version>.sarc.zs, a zstd frame of a SARC of BYML files:
//   Gyml/GamePerformanceGraphicsConfigGParam/*   float LODDistanceRatio (2.0 in 1.8.0; higher keeps detailed models further away)
//     and integers named *For3D* / *Screen* (900, 1080 or 1440): the lines the 3D scene is drawn at (the 480p preset; DM_MKW_LINES, as dm/tools/scene_res.py rewrites them)
//   Gyml/ProceduralGrassLodDistanceParam/*       floats AreaDist and LodDist[]
// A BYML float lies in its node, so it changes in place and no member moves. The file goes back to the game as a zstd frame of stored blocks: the host links zstd's decoder only.
// Which file and which fields: kart-recomp's documentation (docs/how-it-works.md; only the facts are used, this file shares no code with it). Pure: tests/t_mkw_detail.c
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MKW_DETAIL_MIN 10
#define MKW_DETAIL_MAX 400
// The percent of the game's distances: env the switch (0 when unset), exp DM_PERF_EXP, low the 480p preset. A value out of range counts as unset
static inline int mkw_detail_pick(int env, int exp, int low) {
    if (env >= MKW_DETAIL_MIN && env <= MKW_DETAIL_MAX) return env;
    return !exp ? 100 : low ? 25 : 50;
}

typedef struct { uint8_t *d; size_t base, size; const char *member; uint32_t keys, nkeys; int kind; size_t *at; size_t n, cap; int lod, grass, bad; char *say; size_t sayn; int budget; int res, under; size_t rat[32]; int nres, resbad, cut; } mkw_dt;
enum { MKW_DT_GFX = 1, MKW_DT_GRASS = 2, MKW_DT_LOOK = 3 };   // LOOK: named in the log only, nothing in it is changed (lod, grass and res each test their own kind)
static int mkw_look(const char *s) {   // a member whose name says it sets shadows or a screen effect
    static const char *const w[] = {"Shadow", "Bloom", "AmbientOcclusion", "SSAO", "DepthOfField", "MotionBlur", "Reflect", "CubeMap", "Cubemap", "LightShaft", "PostEffect"};
    for (size_t i = 0; i < sizeof w / sizeof *w; i++) if (strstr(s, w[i])) return 1;
    return 0;
}

static inline uint32_t mkw_u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint32_t mkw_u24(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }
static inline int mkw_in(size_t off, size_t len, size_t size) { return off <= size && len <= size - off; }

// Key k of the member's key table, "" when it has none or it lies outside
static const char *mkw_key(const mkw_dt *t, uint32_t k) {
    const uint8_t *b = t->d + t->base;
    if (k >= t->nkeys || !mkw_in(t->keys, 8 + 4 * (size_t)t->nkeys, t->size)) return "";
    size_t s = (size_t)t->keys + mkw_u32(b + t->keys + 4 + 4 * (size_t)k);
    return s < t->size && memchr(b + s, 0, t->size - s) ? (const char *)b + s : "";
}
static void mkw_say(mkw_dt *t, const char *key, uint8_t type, uint32_t w) {
    if (!t->say || t->kind == MKW_DT_GRASS || !*key) return;
    size_t l = strlen(t->say); if (l + 96 > t->sayn) { t->cut++; return; }
    const char *sep = !l ? "" : t->say[l - 1] == ']' ? " " : ", ";
    float f; memcpy(&f, &w, 4);
    if (type == 0xD2) snprintf(t->say + l, t->sayn - l, "%s%.60s=%g", sep, key, f);
    else if (type == 0xD0) snprintf(t->say + l, t->sayn - l, "%s%.60s=%s", sep, key, w ? "true" : "false");
    else if (type == 0xD1 || type == 0xD3) snprintf(t->say + l, t->sayn - l, "%s%.60s=%d", sep, key, (int32_t)w);
    else snprintf(t->say + l, t->sayn - l, "%s%.60s=(type %02x)", sep, key, type);   // a string or a 64-bit value: named only
}
// One value: key is its own dictionary key, or (listed) that of the list it is in
static void mkw_value(mkw_dt *t, const char *key, int listed, uint8_t type, size_t at, float mul, int depth);
static void mkw_node(mkw_dt *t, size_t off, const char *key, float mul, int depth) {
    const uint8_t *b = t->d + t->base;
    if (depth > 12 || --t->budget < 0 || !mkw_in(off, 4, t->size)) return;
    uint32_t n = mkw_u24(b + off + 1);
    if (b[off] == 0xC1) {
        if (!mkw_in(off + 4, 8 * (size_t)n, t->size)) return;
        for (uint32_t i = 0; i < n; i++) { size_t e = off + 4 + 8 * (size_t)i; mkw_value(t, mkw_key(t, mkw_u24(b + e)), 0, b[e + 3], e + 4, mul, depth); }
    } else if (b[off] == 0xC0) {
        size_t v = off + 4 + (((size_t)n + 3) & ~(size_t)3);
        if (!mkw_in(off + 4, (((size_t)n + 3) & ~(size_t)3) + 4 * (size_t)n, t->size)) return;
        for (uint32_t i = 0; i < n; i++) mkw_value(t, key, 1, b[off + 4 + i], v + 4 * (size_t)i, mul, depth);
    }
}
static void mkw_value(mkw_dt *t, const char *key, int listed, uint8_t type, size_t at, float mul, int depth) {
    uint8_t *p = t->d + t->base + at;
    int named = strstr(key, "For3D") || strstr(key, "Screen");
    if (type == 0xC0 || type == 0xC1) { t->under += named; mkw_node(t, mkw_u32(p), key, mul, depth + 1); t->under -= named; return; }
    uint32_t w = mkw_u32(p); mkw_say(t, key, type, w);
    if (t->res && (named || t->under) && (type == 0xD1 || type == 0xD3)) {   // a scene height: kept in a list, written once all of them are known to be the game's own
        for (int i = 0; i < t->nres; i++) if (t->rat[i] == t->base + at) return;
        if ((w != 900 && w != 1080 && w != 1440) || t->nres == (int)(sizeof t->rat / sizeof *t->rat)) t->resbad++; else t->rat[t->nres++] = t->base + at;
        return;
    }
    int lod = t->kind == MKW_DT_GFX && !listed && !strcmp(key, "LODDistanceRatio");
    int grass = t->kind == MKW_DT_GRASS && ((!listed && !strcmp(key, "AreaDist")) || (listed && !strcmp(key, "LodDist")));
    if (type != 0xD2 || !(lod || grass)) return;
    for (size_t i = 0; i < t->n; i++) if (t->at[i] == t->base + at) return;   // a node several parents share is changed once
    float f; memcpy(&f, &w, 4);
    if (!isfinite(f) || f < 0 || (lod && (f < 0.05f || f > 50))) { t->bad++; return; }   // not the field this was written for: left alone
    if (t->n == t->cap) { size_t c = t->cap ? t->cap * 2 : 16; size_t *q = realloc(t->at, c * sizeof *q); if (!q) { t->bad++; return; } t->at = q; t->cap = c; }
    t->at[t->n++] = t->base + at;
    if (mul == 1) return;
    f *= mul; memcpy(p, &f, 4);
    if (lod) t->lod++; else t->grass++;
}

// Scales the distances of a whole SARC in place by pct percent (100: none), and with lines above 0 sets the scene heights to it, all of them or none (*res how many). The
// number of values changed; *lod, *grass how many distances of each, *bad how many had a value out of reason (left).
// say (may be NULL): the graphics config's keys and numbers as they were, for the log. 0 and nothing changed for anything that is not such an archive
static int mkw_detail_patch(uint8_t *d, size_t size, int pct, int lines, int *lod, int *grass, int *bad, int *res, char *say, size_t sayn) {
    *lod = *grass = *bad = *res = 0; if (say && sayn) say[0] = 0;
    if (size < 0x20 || memcmp(d, "SARC", 4) || d[6] != 0xFF || d[7] != 0xFE || mkw_u32(d + 8) != size) return 0;
    size_t hl = d[4] | (size_t)d[5] << 8, data = mkw_u32(d + 12);
    if (!mkw_in(hl, 12, size) || memcmp(d + hl, "SFAT", 4) || data > size) return 0;
    size_t n = d[hl + 6] | (size_t)d[hl + 7] << 8, names = hl + 12 + 16 * n;
    if (!mkw_in(names, 8, size) || memcmp(d + names, "SFNT", 4)) return 0;
    names += 8;
    mkw_dt t = {.d = d, .say = sayn ? say : NULL, .sayn = sayn};
    for (size_t i = 0; i < n; i++) {
        const uint8_t *e = d + hl + 12 + 16 * i; uint32_t attr = mkw_u32(e + 4); size_t s = mkw_u32(e + 8), z = mkw_u32(e + 12), nm = names + 4 * (size_t)(attr & 0xFFFFFF);
        if (!(attr >> 24) || nm >= data || !memchr(d + nm, 0, data - nm) || s > z || z > size - data || z - s < 16) continue;
        const char *name = (const char *)d + nm;
        t.kind = strstr(name, "GamePerformanceGraphicsConfigGParam/") ? MKW_DT_GFX : strstr(name, "ProceduralGrassLodDistanceParam/") ? MKW_DT_GRASS : mkw_look(name) ? MKW_DT_LOOK : 0;
        const uint8_t *b = d + data + s;
        if (!t.kind || b[0] != 'Y' || b[1] != 'B') continue;
        t.res = lines > 0 && t.kind == MKW_DT_GFX && strstr(name, "30_Extendted.") != NULL;   // the config the 480p preset's overlay changes too (the game's spelling)
        t.base = data + s; t.size = z - s; t.keys = mkw_u32(b + 4); t.nkeys = 0; t.budget = 4096;
        if (!mkw_in(t.keys, 4, t.size) || b[t.keys] != 0xC2) continue;
        t.nkeys = mkw_u24(b + t.keys + 1);
        if (t.say && t.kind != MKW_DT_GRASS) {
            const char *sl = strrchr(name, '/'); size_t l = strlen(t.say);
            if (l + 96 > t.sayn) t.cut++; else snprintf(t.say + l, t.sayn - l, "%s[%.60s]", l ? "; " : "", sl ? sl + 1 : name);
        }
        mkw_node(&t, mkw_u32(b + 12), "", pct / 100.0f, 0);
    }
    if (!t.resbad) for (int i = 0; i < t.nres; i++) { uint8_t *p = d + t.rat[i]; p[0] = (uint8_t)lines; p[1] = (uint8_t)(lines >> 8); p[2] = p[3] = 0; }
    if (t.say && t.cut) { size_t l = strlen(t.say); snprintf(t.say + l, t.sayn - l, "; +%d more", t.cut); }
    free(t.at); *lod = t.lod; *grass = t.grass; *bad = t.bad; *res = t.resbad ? 0 : t.nres;
    return t.lod + t.grass + *res;
}

// One zstd frame of stored blocks: its size for n bytes, and the frame itself (out has that many)
static inline size_t mkw_store_size(size_t n) { return 13 + n + 3 * (n ? (n + 0x1FFFF) / 0x20000 : 1); }
static void mkw_store(const uint8_t *in, size_t n, uint8_t *out) {
    static const uint8_t h[5] = {0x28, 0xB5, 0x2F, 0xFD, 0xE0};   // the magic; one segment, an 8-byte content size, no checksum, no dictionary
    memcpy(out, h, 5); for (int i = 0; i < 8; i++) out[5 + i] = (uint8_t)((uint64_t)n >> (8 * i));
    size_t o = 13, at = 0;
    do {
        size_t k = n - at < 0x20000 ? n - at : 0x20000; uint32_t b = (uint32_t)(at + k == n) | (uint32_t)k << 3;
        out[o] = (uint8_t)b; out[o + 1] = (uint8_t)(b >> 8); out[o + 2] = (uint8_t)(b >> 16); if (k) memcpy(out + o + 3, in + at, k);
        o += 3 + k; at += k;
    } while (at < n);
}
