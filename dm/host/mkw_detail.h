// Mario Kart World's detail settings (DM_MKW_DETAIL, DM_MKW_LINES, DM_MKW_SUBVIEW, DM_MKW_LOAD, DM_MKW_LIGHTS; hle_fs.c detail_mount): the game keeps the distance at which a
// model or a patch of grass goes to its simpler form in its RomFS, in System/GymlArchive/general_format.<version>.sarc.zs, a zstd frame of a SARC of BYML files:
//   Gyml/GamePerformanceGraphicsConfigGParam/*   float LODDistanceRatio (2.0 in 1.8.0; higher keeps detailed models further away)
//     and integers named *For3D* / *Screen* (900, 1080 or 1440): the lines the 3D scene is drawn at (the 480p preset; DM_MKW_LINES, as dm/tools/scene_res.py rewrites them)
//     and integers Max{Point,Spot}LightRig (16) and Max{Point,Spot}LightRigObject (384, 128): how many such lights a frame and its objects take (DM_MKW_LIGHTS)
//   Gyml/ProceduralGrassLodDistanceParam/*       floats AreaDist and LodDist[]
//   *__LodInfo2GParam.*                          one a model: its levels' distances, and what those are multiplied by
//     float RatioForSubMonitor, the level distances in the small second view of the scene (DM_MKW_SUBVIEW; SubMonitorRatio beside other tables is the drawing distance there: left)
//     dictionaries of one number a load level, UltraLight .. Default .. UltraHeavy, the game's own quality steps of a course: the ratios
//     beside RatioForSubMonitor (DM_MKW_LOAD); offsets added to the level, and the drawing distance's tables, are left
// A BYML float or 32-bit integer lies in its node, so it changes in place and no member moves. All of them are changed after the last member is read: the walk and the log see
// the game's own numbers only. The file goes back to the game as a zstd frame of stored blocks: the host links zstd's decoder only.
// Which file and which fields: kart-recomp's documentation (docs/how-it-works.md; only the facts are used, this file shares no code with it) and, for the LodInfo2GParam and light
// fields, the names and numbers in our own phone logs. Pure: tests/t_mkw_detail.c
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MKW_DETAIL_MIN 10
#define MKW_DETAIL_MAX 400
// Whether the last overlay (DM_ROMFS_OVERLAY) is the scene of a preset of 480 lines or fewer: .../scene_res/low, low432, low360 (game.tsv res_preset)
static inline int mkw_low_overlay(const char *ov) {
    const char *s = ov ? strrchr(ov, '/') : NULL;
    if (!s || strncmp(s, "/low", 4)) return 0;
    if (!s[4]) return 1;
    char *e; long n = strtol(s + 4, &e, 10);
    return s[4] >= '0' && s[4] <= '9' && !*e && n > 0 && n <= 480;
}
// The percent of the game's distances: env the switch (0 when unset), exp DM_PERF_EXP, low a preset of 480 lines or fewer. A value out of range counts as unset
static inline int mkw_detail_pick(int env, int exp, int low) {
    if (env >= MKW_DETAIL_MIN && env <= MKW_DETAIL_MAX) return env;
    return !exp ? 100 : low ? 25 : 50;
}
// DM_MKW_SUBVIEW and DM_MKW_LIGHTS: a percent of 10 to 100 (these only lower), anything else counts as unset. DM_MKW_LOAD: 0 or 1, unset or empty is `unset`
static inline int mkw_lower_pick(int env, int unset) { return env >= MKW_DETAIL_MIN && env <= 100 ? env : unset; }
static inline int mkw_load_pick(const char *env, int unset) { return env && *env ? atoi(env) != 0 : unset != 0; }

#define MKW_NAMES 60      // the LodInfo2GParam members the log names
#define MKW_LEVELS 64     // the most load level dictionaries of one member (the ones in the log have three)
#define MKW_STEPS (1 << 20)   // the most entries of those
#define MKW_BUDGET 4096   // the most dictionaries and lists walked in one member (the LodInfo2GParam members in the log have well under 100)
typedef struct { int pct, lines, sub, load, lights, lod_own; } mkw_want;   // the settings; 100, 0, 100, 0, 100 change nothing. lod_own: LODDistanceRatio stays as it is (DM_MKW_LOD, mkw_speed.h, sets the models' distances)
typedef struct {
    int lod, grass, bad, res;                                 // DM_MKW_DETAIL: distances changed, and left as their value was out of reason; DM_MKW_LINES: scene heights set
    int models, cut;                                          // LodInfo2GParam members seen; members of any kind whose walk ended at MKW_BUDGET or MKW_STEPS
    int sub, sub_models, sub_left;                            // DM_MKW_SUBVIEW: values changed, members they are in, values left (not a float above 0)
    int load, load_dicts, load_models, load_left;             // DM_MKW_LOAD: values and dictionaries changed, members, dictionaries left (it is not clear what their numbers mean)
    int lights, lights_left;                                  // DM_MKW_LIGHTS
    char sub_eg[176], load_eg[176], lights_eg[176];           // the first change of each: "member key before -> after"
} mkw_got;
typedef struct { char *b; size_t n; int cut; } mkw_text;      // a text for the log (b may be NULL) and how many things had no room in it
enum { MKW_SAY_ALL, MKW_SAY_ONE, MKW_SAY_NAMES, MKW_SAYS };   // the graphics config, shadows and effects; one ordinary model with its keys' parents; the LodInfo2GParam members' names

typedef struct { size_t at; uint32_t v; } mkw_edit;
typedef struct { size_t off, e[7]; uint8_t type; int dir; char name[48]; } mkw_level;   // a load level dictionary: its node, its values (mkw_level_key's order); dir: mkw_levels
typedef struct {
    const uint8_t *d; size_t base, size; const mkw_want *w; mkw_got *g; uint32_t keys, nkeys; int kind, budget, steps, lvl, res, under, idx, hit; mkw_text *all, *one; char who[48], path[160];
    uint8_t *seen; mkw_edit *ed; size_t ned, cap; mkw_level *lv; int nlv; size_t rat[32]; int nres, resbad;
} mkw_dt;
enum { MKW_DT_GFX = 1, MKW_DT_GRASS = 2, MKW_DT_LOOK = 3, MKW_DT_MODEL = 4 };   // LOOK: named in the log only, nothing in it is changed (each change tests its own kind)
static int mkw_look(const char *s) {   // a member whose name says it sets shadows or a screen effect
    static const char *const w[] = {"Shadow", "Bloom", "AmbientOcclusion", "SSAO", "DepthOfField", "MotionBlur", "Reflect", "CubeMap", "Cubemap", "LightShaft", "PostEffect"};
    for (size_t i = 0; i < sizeof w / sizeof *w; i++) if (strstr(s, w[i])) return 1;
    return 0;
}
static int mkw_model(const char *s) { return strstr(s, "__LodInfo2GParam.") != NULL; }

static inline uint32_t mkw_u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint32_t mkw_u24(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16; }
static inline int mkw_in(size_t off, size_t len, size_t size) { return off <= size && len <= size - off; }
static inline const char *mkw_file(const char *name) { const char *s = strrchr(name, '/'); return s ? s + 1 : name; }
static inline float mkw_f(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }

// Key k of the member's key table, "" when it has none or it lies outside
static const char *mkw_key(const mkw_dt *t, uint32_t k) {
    const uint8_t *b = t->d + t->base;
    if (k >= t->nkeys || !mkw_in(t->keys, 8 + 4 * (size_t)t->nkeys, t->size)) return "";
    size_t s = (size_t)t->keys + mkw_u32(b + t->keys + 4 + 4 * (size_t)k);
    return s < t->size && memchr(b + s, 0, t->size - s) ? (const char *)b + s : "";
}
static void mkw_num(char *o, size_t n, uint8_t type, uint32_t w) {
    if (type == 0xD2) snprintf(o, n, "%g", (double)mkw_f(w));
    else if (type == 0xD0) snprintf(o, n, "%s", w ? "true" : "false");
    else if (type == 0xD1 || type == 0xD3) snprintf(o, n, "%d", (int32_t)w);
    else snprintf(o, n, "(type %02x)", type);   // a string or a 64-bit value: named only
}
static void mkw_put(mkw_text *o, const char *path, const char *key, uint8_t type, uint32_t w) {
    size_t l = strlen(o->b); char v[32]; if (l + strlen(path) + 96 > o->n) { o->cut++; return; }
    mkw_num(v, sizeof v, type, w);
    snprintf(o->b + l, o->n - l, "%s%s%.60s=%s", !l ? "" : o->b[l - 1] == ']' ? " " : ", ", path, key, v);
}
static void mkw_say(mkw_dt *t, const char *key, int listed, uint8_t type, uint32_t w) {
    if (!*key) return;
    if (t->all) mkw_put(t->all, "", key, type, w);
    if (t->one) { char i[24]; snprintf(i, sizeof i, "[%d]", t->idx); mkw_put(t->one, t->path, listed ? i : key, type, w); }
}
static void mkw_eg(char *o, size_t n, const mkw_dt *t, const char *in, const char *key, uint8_t type, uint32_t from, uint32_t to) {
    char a[32], b[32]; if (o[0]) return;
    mkw_num(a, sizeof a, type, from); mkw_num(b, sizeof b, type, to);
    snprintf(o, n, "%s %s%s%s %s -> %s", t->who, in, *in ? "." : "", key, a, b);
}
// Whether the value at this place of the archive was met before: a node several parents share, or a member two names share, is changed once
static int mkw_seen(mkw_dt *t, size_t at) {
    uint8_t m = (uint8_t)(1u << (at & 7)); if (t->seen[at >> 3] & m) return 1;
    t->seen[at >> 3] = (uint8_t)(t->seen[at >> 3] | m); return 0;
}
static int mkw_change(mkw_dt *t, size_t at, uint32_t v) {   // written by mkw_detail_patch at the end; 0 without memory for it
    if (t->ned == t->cap) { size_t c = t->cap ? t->cap * 2 : 256; mkw_edit *q = realloc(t->ed, c * sizeof *q); if (!q) return 0; t->ed = q; t->cap = c; }
    t->ed[t->ned].at = at; t->ed[t->ned++].v = v; return 1;
}

// Load levels (DM_MKW_LOAD). The seven names; the first is the game's cheapest, which the others get where it is cheaper than their own
static const char *mkw_level_key(int i) { static const char *const k[7] = {"UltraHeavy", "Default", "Light", "Heavy", "SuperLight", "SuperHeavy", "UltraLight"}; return k[i]; }
static double mkw_level_num(uint8_t type, uint32_t w) { return type == 0xD2 ? (double)mkw_f(w) : type == 0xD1 ? (double)(int32_t)w : (double)w; }
// A dictionary (inside the member: mkw_node checked it) with all seven names, all of one of the types float, int32 and uint32, is noted; which way is cheaper, by the parent's name:
// -1 a ratio (*Ratio*, floats above 0): the smaller one is, the nearer a model goes to its simpler form (the shadow models: Default 1.25, Heavy 1, SuperHeavy 0.75, UltraHeavy 0.5)
//  0 left alone: an offset (*Offset*: a level past the model's last one might show nothing), a table that is not in the dictionary of RatioForSubMonitor (t->lvl: the drawing
//    distance has such tables too, and there objects would come later), or not known. A name with neither word is taken for a ratio only when all are floats above 0 and UltraHeavy is the smallest: 0 or below is no factor
static void mkw_levels(mkw_dt *t, size_t off, uint32_t n, const char *key) {
    const uint8_t *b = t->d + t->base; size_t e[7] = {0}; uint8_t type = 0; int have = 0;
    if (n < 7) return;
    for (uint32_t i = 0; i < n; i++) {
        size_t p = off + 4 + 8 * (size_t)i; const char *k = mkw_key(t, mkw_u24(b + p));
        for (int j = 0; j < 7; j++) {
            if (strcmp(k, mkw_level_key(j))) continue;
            if ((have & (1 << j)) || (have && b[p + 3] != type)) return;
            type = b[p + 3]; have |= 1 << j; e[j] = p + 4;
        }
    }
    if (have != 0x7F || (type != 0xD1 && type != 0xD2 && type != 0xD3)) return;
    double v[7]; int same = 1, pos = 1, least = 1;
    for (int j = 0; j < 7; j++) {
        v[j] = mkw_level_num(type, mkw_u32(b + e[j]));
        if (!isfinite(v[j])) pos = 0;
        if (!(v[j] > 0 && v[j] <= 1000)) pos = 0;
        if (!(v[j] >= v[0])) least = 0;
        if (v[j] != v[0]) same = 0;
    }
    if (same) return;   // nothing to copy
    int off_name = strstr(key, "Offset") != NULL, ratio_name = strstr(key, "Ratio") != NULL, dir = 0;
    if (off_name || !t->lvl) dir = 0;
    else if (ratio_name) dir = pos && type == 0xD2 ? -1 : 0;
    else dir = pos && least && type == 0xD2 ? -1 : 0;
    for (int i = 0; i < t->nlv; i++) if (t->lv[i].off == off) { if (t->lv[i].dir != dir) t->lv[i].dir = 0; return; }   // shared: once, and not at all when two parents read it in opposite ways
    if (t->nlv == MKW_LEVELS) { t->g->load_left++; return; }
    mkw_level *l = &t->lv[t->nlv++]; l->off = off; memcpy(l->e, e, sizeof e); l->type = type; l->dir = dir; snprintf(l->name, sizeof l->name, "%.40s", key);
}
static void mkw_levels_change(mkw_dt *t) {   // after the member's walk
    int any = 0;
    for (int i = 0; i < t->nlv; i++) {
        const mkw_level *l = &t->lv[i]; const uint8_t *b = t->d + t->base; uint32_t to = mkw_u32(b + l->e[0]); double c = mkw_level_num(l->type, to); int n = 0;
        if (!l->dir) { t->g->load_left++; continue; }
        for (int j = 1; j < 7; j++) {
            uint32_t w = mkw_u32(b + l->e[j]); double v = mkw_level_num(l->type, w);
            if (c >= v) continue;
            if (mkw_seen(t, t->base + l->e[j]) || !mkw_change(t, t->base + l->e[j], to)) continue;
            n++; mkw_eg(t->g->load_eg, sizeof t->g->load_eg, t, l->name, mkw_level_key(j), l->type, w, to);
        }
        if (n) { t->g->load += n; t->g->load_dicts++; any = 1; }
    }
    t->g->load_models += any; t->nlv = 0;
}

// DM_MKW_LIGHTS: a light count at a percent, rounded down to a multiple of 4 when the game's own is one, at least 4 (else 1), never raised
static uint32_t mkw_fewer(uint32_t n, int pct) {
    uint32_t k = (uint32_t)((uint64_t)n * (uint32_t)pct / 100), least = n % 4 ? 1 : 4;
    if (n % 4 == 0) k &= ~3u;
    if (k < least) k = least;
    return k < n ? k : n;
}
static void mkw_light(mkw_dt *t, const char *key, uint8_t type, size_t at, uint32_t w) {
    if (mkw_seen(t, at)) return;
    uint32_t to = mkw_fewer(w, t->w->lights);
    if ((type != 0xD1 && type != 0xD3) || w < 1 || w > 65536 || (to != w && !mkw_change(t, at, to))) { t->g->lights_left++; return; }
    if (to != w) { t->g->lights++; mkw_eg(t->g->lights_eg, sizeof t->g->lights_eg, t, "", key, type, w, to); }
}
static int mkw_light_key(const char *key) {
    static const char *const k[] = {"MaxPointLightRig", "MaxPointLightRigObject", "MaxSpotLightRig", "MaxSpotLightRigObject"};
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) if (!strcmp(key, k[i])) return 1;
    return 0;
}

// One value: key is its own dictionary key, or (listed) that of the list it is in
static void mkw_value(mkw_dt *t, const char *key, int listed, uint8_t type, size_t at, int depth);
static void mkw_node(mkw_dt *t, size_t off, const char *key, int depth) {
    const uint8_t *b = t->d + t->base;
    if (depth > 12 || --t->budget < 0 || t->steps < 0 || !mkw_in(off, 4, t->size)) return;
    uint32_t n = mkw_u24(b + off + 1); int up = t->lvl;
    if (b[off] == 0xC1) {
        if (!mkw_in(off + 4, 8 * (size_t)n, t->size) || (t->steps -= (int)n) < 0) return;
        if (t->kind == MKW_DT_MODEL && t->w->load) {
            mkw_levels(t, off, n, key); t->lvl = 0;
            for (uint32_t i = 0; i < n && !t->lvl; i++) t->lvl = !strcmp(mkw_key(t, mkw_u24(b + off + 4 + 8 * (size_t)i)), "RatioForSubMonitor");
        }
        for (uint32_t i = 0; i < n; i++) { size_t e = off + 4 + 8 * (size_t)i; mkw_value(t, mkw_key(t, mkw_u24(b + e)), 0, b[e + 3], e + 4, depth); }
        t->lvl = up;
    } else if (b[off] == 0xC0) {
        size_t v = off + 4 + (((size_t)n + 3) & ~(size_t)3);
        if (!mkw_in(off + 4, (((size_t)n + 3) & ~(size_t)3) + 4 * (size_t)n, t->size) || (t->steps -= (int)n) < 0) return;
        for (uint32_t i = 0; i < n; i++) { t->idx = (int)i; mkw_value(t, key, 1, b[off + 4 + i], v + 4 * (size_t)i, depth); }
    }
}
static void mkw_value(mkw_dt *t, const char *key, int listed, uint8_t type, size_t at, int depth) {
    const uint8_t *p = t->d + t->base + at;
    int named = strstr(key, "For3D") || strstr(key, "Screen");
    if (type == 0xC0 || type == 0xC1) {
        size_t l = strlen(t->path);
        if (t->one && listed) snprintf(t->path + l, sizeof t->path - l, "[%d].", t->idx);
        else if (t->one) snprintf(t->path + l, sizeof t->path - l, "%.40s.", key);
        t->under += named; mkw_node(t, mkw_u32(p), key, depth + 1); t->under -= named; t->path[l] = 0; return;
    }
    uint32_t w = mkw_u32(p); mkw_say(t, key, listed, type, w);
    if (t->res && (named || t->under) && (type == 0xD1 || type == 0xD3)) {   // a scene height: kept in a list, written once all of them are known to be the game's own
        for (int i = 0; i < t->nres; i++) if (t->rat[i] == t->base + at) return;
        if ((w != 900 && w != 1080 && w != 1440) || t->nres == (int)(sizeof t->rat / sizeof *t->rat)) t->resbad++; else t->rat[t->nres++] = t->base + at;
        return;
    }
    if (t->kind == MKW_DT_GFX && !listed && t->w->lights != 100 && mkw_light_key(key)) { mkw_light(t, key, type, t->base + at, w); return; }
    int lod = t->kind == MKW_DT_GFX && !listed && !t->w->lod_own && !strcmp(key, "LODDistanceRatio");
    int grass = t->kind == MKW_DT_GRASS && ((!listed && !strcmp(key, "AreaDist")) || (listed && !strcmp(key, "LodDist")));
    int sub = t->kind == MKW_DT_MODEL && !listed && t->w->sub != 100 && !strcmp(key, "RatioForSubMonitor");
    if (!(sub || (type == 0xD2 && (lod || grass)))) return;
    if (mkw_seen(t, t->base + at)) return;
    float f = mkw_f(w), k = (float)(sub ? t->w->sub : t->w->pct) / 100.0f; uint32_t to;
    int ok = type == 0xD2 && isfinite(f) && f >= 0 && !(lod && (f < 0.05f || f > 50)) && !(sub && (f <= 0 || f > 1000));   // else not the field this was written for: left alone
    f *= k; memcpy(&to, &f, 4);
    if (!ok || (k != 1 && !mkw_change(t, t->base + at, to))) { if (sub) t->g->sub_left++; else t->g->bad++; return; }
    if (k == 1) return;
    if (lod) t->g->lod++; else if (grass) t->g->grass++; else { t->g->sub++; t->hit = 1; mkw_eg(t->g->sub_eg, sizeof t->g->sub_eg, t, "", key, type, w, to); }
}

// Entry i of the archive's file table (nodes at the first one, its names at names, the files from data on): its name, and where its bytes start and end from data on; NULL: not usable
static const char *mkw_member(const uint8_t *d, size_t size, size_t nodes, size_t names, size_t data, size_t i, size_t *s, size_t *z) {
    const uint8_t *e = d + nodes + 16 * i; uint32_t attr = mkw_u32(e + 4); size_t nm = names + 4 * (size_t)(attr & 0xFFFFFF);
    *s = mkw_u32(e + 8); *z = mkw_u32(e + 12);
    if (!(attr >> 24) || nm >= data || !memchr(d + nm, 0, data - nm) || *s > *z || *z > size - data || *z - *s < 16) return NULL;
    return (const char *)d + nm;
}
static void mkw_head(mkw_text *o, const char *file) {
    size_t l = strlen(o->b);
    if (l + 96 > o->n) o->cut++; else snprintf(o->b + l, o->n - l, "%s[%.60s]", l ? "; " : "", file);
}
// Changes a whole SARC in place as w says: the distances by a percent, the scene heights all of them or none, the second view's ratios, the load levels, the light counts. Returns
// the number of values changed, and in g what they were. say (may be NULL, else MKW_SAYS texts): the numbers as they were, for the log. 0 and nothing changed for anything that is
// not such an archive
static int mkw_detail_patch(uint8_t *d, size_t size, const mkw_want *w, mkw_got *g, mkw_text *say) {
    memset(g, 0, sizeof *g);
    mkw_text *txt[MKW_SAYS] = {0};
    for (int i = 0; say && i < MKW_SAYS; i++) if (say[i].b && say[i].n) { txt[i] = &say[i]; say[i].b[0] = 0; say[i].cut = 0; }
    if (size < 0x20 || memcmp(d, "SARC", 4) || d[6] != 0xFF || d[7] != 0xFE || mkw_u32(d + 8) != size) return 0;
    size_t hl = d[4] | (size_t)d[5] << 8, data = mkw_u32(d + 12);
    if (!mkw_in(hl, 12, size) || memcmp(d + hl, "SFAT", 4) || data > size) return 0;
    size_t n = d[hl + 6] | (size_t)d[hl + 7] << 8, nodes = hl + 12, names = nodes + 16 * n, s, z, one = n;
    if (!mkw_in(names, 8, size) || memcmp(d + names, "SFNT", 4)) return 0;
    names += 8;
    mkw_dt t = {.d = d, .w = w, .g = g, .seen = calloc(size / 8 + 1, 1), .lv = malloc(MKW_LEVELS * sizeof(mkw_level))};
    if (!t.seen || !t.lv) { free(t.seen); free(t.lv); return 0; }
    for (size_t i = 0; txt[MKW_SAY_ONE] && i < n; i++) {   // the ordinary model the log shows in full: the first of the game's common objects, else the first that is no shadow or effect
        const char *name = mkw_member(d, size, nodes, names, data, i, &s, &z);
        if (!name || !mkw_model(name) || mkw_look(name)) continue;
        if (one == n) one = i;
        if (!strncmp(mkw_file(name), "CmnObj", 6)) { one = i; break; }
    }
    for (size_t i = 0; i < n; i++) {
        const char *name = mkw_member(d, size, nodes, names, data, i, &s, &z); if (!name) continue;
        int look = mkw_look(name);
        t.kind = strstr(name, "GamePerformanceGraphicsConfigGParam/") ? MKW_DT_GFX : strstr(name, "ProceduralGrassLodDistanceParam/") ? MKW_DT_GRASS : mkw_model(name) ? MKW_DT_MODEL : look ? MKW_DT_LOOK : 0;
        const uint8_t *b = d + data + s;
        if (!t.kind || b[0] != 'Y' || b[1] != 'B') continue;
        t.res = w->lines > 0 && t.kind == MKW_DT_GFX && strstr(name, "30_Extendted.") != NULL;   // the config the 480p preset's overlay changes too (the game's spelling)
        t.base = data + s; t.size = z - s; t.keys = mkw_u32(b + 4); t.nkeys = 0; t.budget = MKW_BUDGET; t.steps = MKW_STEPS; t.lvl = 0; t.hit = 0;
        if (!mkw_in(t.keys, 4, t.size) || b[t.keys] != 0xC2) continue;
        t.nkeys = mkw_u24(b + t.keys + 1);
        const char *file = mkw_file(name); snprintf(t.who, sizeof t.who, "%.*s", (int)strcspn(file, "."), file);
        if (t.kind == MKW_DT_MODEL && ++g->models <= MKW_NAMES && txt[MKW_SAY_NAMES]) {
            mkw_text *o = txt[MKW_SAY_NAMES]; size_t l = strlen(o->b);
            if (l + sizeof t.who + 2 > o->n) o->cut++; else snprintf(o->b + l, o->n - l, "%s%s", l ? ", " : "", t.who);
        }
        t.all = t.kind != MKW_DT_GRASS && (t.kind == MKW_DT_GFX || look) ? txt[MKW_SAY_ALL] : NULL;
        t.one = i == one ? txt[MKW_SAY_ONE] : NULL;
        if (t.all) mkw_head(t.all, file);
        if (t.one) mkw_head(t.one, file);
        if (t.kind == MKW_DT_MODEL && w->sub == 100 && !w->load && !t.all && !t.one) continue;   // nothing to change or to say
        mkw_node(&t, mkw_u32(b + 12), "", 0);
        if (t.budget < 0 || t.steps < 0) g->cut++;
        mkw_levels_change(&t); g->sub_models += t.hit;
    }
    for (size_t i = 0; i < t.ned; i++) { uint8_t *p = d + t.ed[i].at; for (int j = 0; j < 4; j++) p[j] = (uint8_t)(t.ed[i].v >> (8 * j)); }
    if (!t.resbad) for (int i = 0; i < t.nres; i++) { uint8_t *p = d + t.rat[i]; p[0] = (uint8_t)w->lines; p[1] = (uint8_t)(w->lines >> 8); p[2] = p[3] = 0; }
    for (int i = 0; i < MKW_SAYS; i++) if (txt[i] && txt[i]->cut) { size_t l = strlen(txt[i]->b); snprintf(txt[i]->b + l, txt[i]->n - l, "; +%d more", txt[i]->cut); }
    free(t.seen); free(t.ed); free(t.lv); g->res = t.resbad ? 0 : t.nres;
    return g->lod + g->grass + g->res + g->sub + g->load + g->lights;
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
