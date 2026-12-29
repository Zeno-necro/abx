// Mario Kart World's detail settings (dm/host/mkw_detail.h; DM_MKW_DETAIL, DM_MKW_SUBVIEW, DM_MKW_LOAD, DM_MKW_LIGHTS): the values picked, a SARC of made-up BYML files whose
// distances, second view ratios, load levels and light counts are changed in place and nothing else, damaged archives left alone without a read outside them, and the stored zstd
// frame read back by the vendored decoder
#include "../mkw_detail.h"

size_t ZSTD_decompress(void *dst, size_t dst_cap, const void *src, size_t src_size);
unsigned long long ZSTD_getFrameContentSize(const void *src, size_t n);

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint8_t b[4096]; size_t n; } buf;
static void p32(buf *o, uint32_t v) { for (int i = 0; i < 4; i++) o->b[o->n++] = (uint8_t)(v >> (8 * i)); }
static void pf(buf *o, float f) { uint32_t v; memcpy(&v, &f, 4); p32(o, v); }
static void set32(buf *o, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) o->b[at + i] = (uint8_t)(v >> (8 * i)); }
static float getf(const uint8_t *d, size_t at) { float f; memcpy(&f, d + at, 4); return f; }
static void head(buf *o, const char *const *keys, int nk) {   // the header and the key table; the root's offset is set by the caller at 12
    memset(o, 0, sizeof *o); o->b[0] = 'Y'; o->b[1] = 'B'; o->b[2] = 7; o->n = 4; p32(o, 16); p32(o, 0); p32(o, 0);
    size_t t = o->n; p32(o, 0xC2u | (uint32_t)nk << 8); o->n += 4 * (size_t)(nk + 1);
    for (int i = 0; i < nk; i++) { set32(o, t + 4 + 4 * (size_t)i, (uint32_t)(o->n - t)); strcpy((char *)o->b + o->n, keys[i]); o->n += strlen(keys[i]) + 1; }
    set32(o, t + 4 + 4 * (size_t)nk, (uint32_t)(o->n - t)); while (o->n & 3) o->n++;
    set32(o, 12, (uint32_t)o->n);
}
static size_t entry(buf *o, uint32_t key, uint8_t type) { p32(o, key | (uint32_t)type << 24); p32(o, 0); return o->n - 4; }
static void setf(buf *o, size_t at, float f) { uint32_t v; memcpy(&v, &f, 4); set32(o, at, v); }

static size_t g_lod, g_h;   // where in the member
static buf gfx(float ratio) {
    static const char *const k[] = {"LODDistanceRatio", "ResolutionLowFor3D", "UseShadow"}; buf o; head(&o, k, 3);
    p32(&o, 0xC1u | 3u << 8); g_lod = entry(&o, 0, 0xD2); setf(&o, g_lod, ratio); g_h = entry(&o, 1, 0xD1); set32(&o, g_h, 900); set32(&o, entry(&o, 2, 0xD0), 1); return o;
}
static size_t g_area, g_list, g_other;
static buf grass(void) {   // two dictionaries share one LodDist list: its values are scaled once
    static const char *const k[] = {"AreaDist", "Fade", "LodDist", "Next"}; buf o; head(&o, k, 4);
    p32(&o, 0xC1u | 4u << 8); g_area = entry(&o, 0, 0xD2); setf(&o, g_area, 40); g_other = entry(&o, 1, 0xD2); setf(&o, g_other, 7);
    size_t l1 = entry(&o, 2, 0xC0), nx = entry(&o, 3, 0xC1);
    set32(&o, nx, (uint32_t)o.n); p32(&o, 0xC1u | 1u << 8); size_t l2 = entry(&o, 2, 0xC0);
    set32(&o, l1, (uint32_t)o.n); set32(&o, l2, (uint32_t)o.n); p32(&o, 0xC0u | 3u << 8); p32(&o, 0x00D2D2D2); g_list = o.n; pf(&o, 10); pf(&o, 20); pf(&o, 30); return o;
}
// A model's LodInfo2GParam: ratios, offsets and a table with neither word in its name for the load levels, the second view's two ratios, and a dictionary (Visible, also Other's)
// that holds a SubMonitorRatio of its own and the table without a word once more
enum { K_DEFAULT, K_DIST, K_HEAVY, K_LIGHT, K_MAX, K_OFFSET, K_OTHER, K_PLAIN, K_RATIO, K_SUBOFF, K_SUBLOD, K_SUBCULL, K_SHEAVY, K_SLIGHT, K_UHEAVY, K_ULIGHT, K_VISIBLE, K_ALL };
static const char *const g_keys[K_ALL] = {"Default", "Distances", "Heavy", "Light", "Max", "OffsetForLoad", "Other", "Plain", "RatioForLoad", "OffsetForSubMonitor", "RatioForSubMonitor", "SubMonitorRatio", "SuperHeavy", "SuperLight", "UltraHeavy", "UltraLight", "Visible"};
static size_t table(buf *o, uint8_t type, const float *v) {   // Default, Heavy, Light, SuperHeavy, SuperLight, UltraHeavy, UltraLight
    static const uint32_t k[7] = {K_DEFAULT, K_HEAVY, K_LIGHT, K_SHEAVY, K_SLIGHT, K_UHEAVY, K_ULIGHT}; size_t at = o->n; p32(o, 0xC1u | 7u << 8);
    for (int i = 0; i < 7; i++) { size_t e = entry(o, k[i], type); if (type == 0xD2) setf(o, e, v[i]); else set32(o, e, (uint32_t)(int32_t)v[i]); }
    return at;
}
static float tab(const uint8_t *d, size_t at, int i) { return getf(d, at + 8 + 8 * (size_t)i); }
static int tabi(const uint8_t *d, size_t at, int i) { return (int32_t)mkw_u32(d + at + 8 + 8 * (size_t)i); }
static const float g_ratio[7] = {1.25f, 1, 1.25f, 0.75f, 1.25f, 0.5f, 1.25f}, g_offs[7] = {0, 0, -1, 1, 3, 2, 0}, g_plain[7] = {1, 1, 1, 0.5f, 1, 0.5f, 1};
static size_t m_ratio, m_offs, m_plain, m_sublod, m_subcull, m_subcull2, m_suboff;
static buf model(uint8_t subtype, uint8_t ratiotype) {
    buf o; head(&o, g_keys, K_ALL); p32(&o, 0xC1u | 9u << 8);
    size_t di = entry(&o, K_DIST, 0xC0), of = entry(&o, K_OFFSET, 0xC1), ot = entry(&o, K_OTHER, 0xC1), pl = entry(&o, K_PLAIN, 0xC1), ra = entry(&o, K_RATIO, 0xC1);
    m_suboff = entry(&o, K_SUBOFF, 0xD1); set32(&o, m_suboff, 2);
    m_sublod = entry(&o, K_SUBLOD, subtype); setf(&o, m_sublod, 0.01f); m_subcull = entry(&o, K_SUBCULL, subtype); setf(&o, m_subcull, 1); size_t vi = entry(&o, K_VISIBLE, 0xC1);
    set32(&o, ra, (uint32_t)o.n); m_ratio = table(&o, ratiotype, g_ratio); set32(&o, of, (uint32_t)o.n); m_offs = table(&o, 0xD1, g_offs); set32(&o, pl, (uint32_t)o.n); m_plain = table(&o, 0xD2, g_plain);
    set32(&o, vi, (uint32_t)o.n); set32(&o, ot, (uint32_t)o.n); p32(&o, 0xC1u | 2u << 8); set32(&o, entry(&o, K_PLAIN, 0xC1), (uint32_t)m_plain); m_subcull2 = entry(&o, K_SUBCULL, 0xD2); setf(&o, m_subcull2, 0.5f);
    set32(&o, di, (uint32_t)o.n); p32(&o, 0xC0u | 2u << 8); p32(&o, 0x0000C1C1); p32(&o, (uint32_t)o.n + 8); p32(&o, (uint32_t)o.n + 4);   // two entries, the same dictionary
    p32(&o, 0xC1u | 1u << 8); setf(&o, entry(&o, K_MAX, 0xD2), 100); return o;
}
static int g_noblock;   // without the RatioForSubMonitor that tells the level distances from the drawing distance
static buf two_tables(const char *a, const char *b, const float *v) {   // one table under two names
    const char *k[K_ALL]; memcpy(k, g_keys, sizeof k); k[K_PLAIN] = a; k[K_RATIO] = b; buf o; head(&o, k, K_ALL);
    p32(&o, 0xC1u | 3u << 8); size_t x = entry(&o, K_PLAIN, 0xC1), y = entry(&o, K_RATIO, 0xC1); if (g_noblock) entry(&o, K_MAX, 0xD2); else setf(&o, entry(&o, K_SUBLOD, 0xD2), 0.5f); set32(&o, x, (uint32_t)o.n); set32(&o, y, (uint32_t)o.n); m_ratio = table(&o, 0xD2, v); return o;
}
static size_t g_light[5];
static buf lights(uint8_t type) {
    static const char *const k[] = {"MaxPointLightRig", "MaxPointLightRigObject", "MaxSpotLightRig", "MaxSpotLightRigObject", "MaxTorchRig"}; static const uint32_t v[5] = {16, 384, 16, 128, 16};
    buf o; head(&o, k, 5); p32(&o, 0xC1u | 5u << 8); for (int i = 0; i < 5; i++) { g_light[i] = entry(&o, (uint32_t)i, type); set32(&o, g_light[i], v[i]); } return o;
}
static uint8_t *sarc(const char *const *names, const buf *files, int n, size_t *size, size_t *at) {
    buf h; memset(&h, 0, sizeof h); memcpy(h.b, "SARC", 4); h.b[4] = 0x14; h.b[6] = 0xFF; h.b[7] = 0xFE; h.n = 0x14;
    memcpy(h.b + h.n, "SFAT", 4); h.n += 4; p32(&h, 12u | (uint32_t)n << 16); p32(&h, 0x65);
    size_t nodes = h.n; h.n += 16 * (size_t)n; memcpy(h.b + h.n, "SFNT", 4); h.b[h.n + 4] = 8; h.n += 8; size_t nm = h.n, data, o = 0;
    for (int i = 0; i < n; i++) { set32(&h, nodes + 16 * (size_t)i + 4, 0x01000000u | (uint32_t)((h.n - nm) / 4)); strcpy((char *)h.b + h.n, names[i]); h.n += strlen(names[i]) + 1; while (h.n & 3) h.n++; }
    data = h.n;
    for (int i = 0; i < n; i++) { at[i] = data + o; set32(&h, nodes + 16 * (size_t)i + 8, (uint32_t)o); o += files[i].n; set32(&h, nodes + 16 * (size_t)i + 12, (uint32_t)o); }
    *size = data + o; set32(&h, 8, (uint32_t)*size); set32(&h, 12, (uint32_t)data);
    uint8_t *d = malloc(*size); memcpy(d, h.b, data); for (int i = 0; i < n; i++) memcpy(d + at[i], files[i].b, files[i].n);
    return d;
}

static mkw_got g;
static int patch(uint8_t *d, size_t size, mkw_want w) { return mkw_detail_patch(d, size, &w, &g, NULL); }

static void test_models(void) {
    CHECK(mkw_lower_pick(0, 50) == 50 && mkw_lower_pick(9, 100) == 100 && mkw_lower_pick(101, 50) == 50 && mkw_lower_pick(100, 50) == 100 && mkw_lower_pick(10, 100) == 10, "a percent that only lowers");
    CHECK(mkw_load_pick(NULL, 1) == 1 && mkw_load_pick(NULL, 0) == 0 && mkw_load_pick("", 1) == 1 && mkw_load_pick("0", 1) == 0 && mkw_load_pick("1", 0) == 1, "the load level switch");

    const char *const names[4] = {"Gyml/a/CmnObj_Shadow_Near.gear__LodInfo2GParam.bgyml", "Gyml/a/Tree.gear__LodInfo2GParam.bgyml", "Gyml/a/CmnObj_Box.gear__LodInfo2GParam.bgyml", "Gyml/a/Box.gear__LodInfoGParam.bgyml"};
    buf f[4] = {model(0xD2, 0xD2), model(0xD2, 0xD2), model(0xD2, 0xD2), model(0xD2, 0xD2)}; size_t size, at[4]; uint8_t *d = sarc(names, f, 4, &size, at), *orig = malloc(size); memcpy(orig, d, size);
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 0, 100}) == 0 && !memcmp(d, orig, size) && g.models == 3, "100 %% and 0 change nothing (%d members)", g.models);

    // The second view alone: its level distances, not the drawing distance or the offset
    CHECK(patch(d, size, (mkw_want){100, 0, 50, 0, 100}) == 3 && g.sub == 3 && g.sub_models == 3 && !g.sub_left && !g.load, "second view: %d values, %d members, %d left", g.sub, g.sub_models, g.sub_left);
    for (int i = 0; i < 3; i++) {
        CHECK(getf(d, at[i] + m_sublod) == 0.01f * 0.5f && getf(d, at[i] + m_subcull) == 1 && getf(d, at[i] + m_subcull2) == 0.5f && mkw_u32(d + at[i] + m_suboff) == 2, "second view, member %d", i);
        memcpy(d + at[i] + m_sublod, orig + at[i] + m_sublod, 4);
    }
    CHECK(!memcmp(d, orig, size), "second view: nothing else changed, nor the other kind of member");
    CHECK(!strcmp(g.sub_eg, "CmnObj_Shadow_Near RatioForSubMonitor 0.01 -> 0.005"), "the example: %s", g.sub_eg);

    // The load levels alone: ratios down to UltraHeavy's; the offsets stay, and so does a table the drawing distance shares
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 18 && g.load == 18 && g.load_dicts == 3 && g.load_models == 3 && g.load_left == 6 && !g.sub, "load levels: %d values, %d tables, %d members, %d left", g.load, g.load_dicts, g.load_models, g.load_left);
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 7; j++) CHECK(tab(d, at[i] + m_ratio, j) == 0.5f && tabi(d, at[i] + m_offs, j) == (int)g_offs[j] && tab(d, at[i] + m_plain, j) == g_plain[j], "load levels, member %d, level %d", i, j);
        memcpy(d + at[i] + m_ratio, orig + at[i] + m_ratio, 60);
    }
    CHECK(!memcmp(d, orig, size), "load levels: nothing else changed");
    CHECK(!strcmp(g.load_eg, "CmnObj_Shadow_Near RatioForLoad.Default 1.25 -> 0.5"), "the example: %s", g.load_eg);

    // The log: the shadow model as before, one ordinary model with its keys' parents, the names; the numbers are the game's own although all are changed
    mkw_text say[MKW_SAYS] = {{.n = 4096}, {.n = 4096}, {.n = 4096}}; for (int i = 0; i < MKW_SAYS; i++) say[i].b = malloc(say[i].n);
    mkw_want all = {50, 480, 50, 1, 50}; CHECK(mkw_detail_patch(d, size, &all, &g, say) == 21, "all of them: %d and %d", g.sub, g.load);
    CHECK(strstr(say[MKW_SAY_ALL].b, "[CmnObj_Shadow_Near.gear__LodInfo2GParam.bgyml] Max=100, Max=100, Default=0, Heavy=0, Light=-1,") == say[MKW_SAY_ALL].b && !strstr(say[MKW_SAY_ALL].b, "Box"), "the shadows' text: %s", say[MKW_SAY_ALL].b);
    CHECK(strstr(say[MKW_SAY_ONE].b, "[CmnObj_Box.gear__LodInfo2GParam.bgyml] Distances.[0].Max=100, Distances.[1].Max=100, OffsetForLoad.Default=0,") == say[MKW_SAY_ONE].b, "the model's text: %s", say[MKW_SAY_ONE].b);
    CHECK(strstr(say[MKW_SAY_ONE].b, ", RatioForLoad.Default=1.25") && strstr(say[MKW_SAY_ONE].b, ", Visible.Plain.UltraLight=1, Visible.SubMonitorRatio=0.5"), "the model's parents: %s", say[MKW_SAY_ONE].b);
    CHECK(!strcmp(say[MKW_SAY_NAMES].b, "CmnObj_Shadow_Near, Tree, CmnObj_Box"), "the names: %s", say[MKW_SAY_NAMES].b);
    memcpy(d, orig, size); say[MKW_SAY_ONE].n = 200; say[MKW_SAY_ALL].n = 1; mkw_detail_patch(d, size, &all, &g, say);
    CHECK(strlen(say[MKW_SAY_ONE].b) < 200 && strstr(say[MKW_SAY_ONE].b, " more"), "a short buffer: %s", say[MKW_SAY_ONE].b);
    for (int i = 0; i < MKW_SAYS; i++) free(say[i].b);
    free(d); free(orig);

    // Two names of the archive for the same bytes: changed once
    d = sarc(names, f, 2, &size, at); memcpy(d + 0x14 + 12 + 16 + 8, d + 0x14 + 12 + 8, 8);
    CHECK(patch(d, size, (mkw_want){100, 0, 50, 1, 100}) == 7 && getf(d, at[0] + m_sublod) == 0.01f * 0.5f && getf(d, at[1] + m_sublod) == 0.01f && g.models == 2, "one file under two names: %d, %d", g.sub, g.load);
    free(d);

    // Left alone: ratios that are integers, zero, below it, or no number; a table of two types, one with a level missing, a ratio of 0, and one read as a ratio and as an offset
    static const float odd[] = {0, -1, NAN, INFINITY, 1001}, both[7] = {1, 1, 1, 1, 1, 2, 3}, zero[7] = {1, 1, 1, 1, 1, 0, 1}, more[7] = {1, 1, 1, 1, 0.5f, 2, 3};
    f[0] = model(0xD1, 0xD1); d = sarc(names, f, 1, &size, at); orig = malloc(size); memcpy(orig, d, size);
    CHECK(patch(d, size, (mkw_want){100, 0, 50, 0, 100}) == 0 && g.sub_left == 1 && !memcmp(d, orig, size), "second view ratios of a wrong type: %d left", g.sub_left);
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 0 && g.load_left == 3 && !memcmp(d, orig, size), "ratios that are integers: %d left", g.load_left);
    free(d); free(orig);
    for (size_t i = 0; i < sizeof odd / sizeof *odd; i++) {
        f[0] = model(0xD2, 0xD2); setf(&f[0], m_sublod, odd[i]); d = sarc(names, f, 1, &size, at);
        CHECK(patch(d, size, (mkw_want){100, 0, 50, 0, 100}) == 0 && g.sub_left == 1 && !memcmp(d + at[0] + m_sublod, f[0].b + m_sublod, 4), "a second view ratio out of reason, %d", (int)i);
        free(d); f[0] = model(0xD2, 0xD2); setf(&f[0], m_ratio + 8, odd[i]); d = sarc(names, f, 1, &size, at);
        CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 0 && g.load_left == 3 && !memcmp(d + at[0] + m_ratio, f[0].b + m_ratio, 60), "a load level out of reason, %d", (int)i);
        free(d);
    }
    f[0] = model(0xD2, 0xD2); f[0].b[m_ratio + 4 + 3] = 0xD1; d = sarc(names, f, 1, &size, at); CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 0 && !memcmp(d + at[0] + m_ratio, f[0].b + m_ratio, 60), "a table of two types"); free(d);
    f[0] = model(0xD2, 0xD2); f[0].b[m_ratio + 4] = K_MAX; d = sarc(names, f, 1, &size, at); CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 0 && !memcmp(d + at[0] + m_ratio, f[0].b + m_ratio, 60), "a table without Default"); free(d);
    static const struct { const char *a, *b; const float *v; int n, left; } c[] = {
        {"RatioA", "RatioB", both, 1, 0}, {"OffsetA", "OffsetB", both, 0, 1}, {"OffsetA", "RatioB", both, 0, 1}, {"RatioA", "RatioB", zero, 0, 1}, {"OffsetRatio", "OffsetRatio", both, 0, 1},
        {"Plain", "Other", both, 0, 1}, {"Plain", "Other", more, 0, 1}, {"Plain", "Other", g_ratio, 6, 0}, {"Plain", "RatioB", g_ratio, 6, 0}};
    for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
        f[0] = two_tables(c[i].a, c[i].b, c[i].v); d = sarc(names, f, 1, &size, at); int n = patch(d, size, (mkw_want){100, 0, 100, 1, 100});
        CHECK(n == c[i].n && g.load_left == c[i].left && g.load_dicts == (n > 0), "table %d: %d changed, %d left", (int)i, n, g.load_left); free(d);
    }

    g_noblock = 1; f[0] = two_tables("RatioA", "RatioB", g_ratio); g_noblock = 0; d = sarc(names, f, 1, &size, at);
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 0 && g.load_left == 1, "a table of the drawing distance: %d left", g.load_left); free(d);

    // A dictionary that holds itself three times ends at the walk's limit
    f[0] = two_tables("Plain", "RatioB", g_ratio); set32(&f[0], m_ratio + 4, K_DEFAULT | 0xC1u << 24); set32(&f[0], m_ratio + 12, K_HEAVY | 0xC1u << 24); set32(&f[0], m_ratio + 20, K_LIGHT | 0xC1u << 24);
    for (int i = 0; i < 3; i++) set32(&f[0], m_ratio + 8 + 8 * (size_t)i, (uint32_t)m_ratio);
    d = sarc(names, f, 1, &size, at); CHECK(patch(d, size, (mkw_want){100, 0, 100, 1, 100}) == 0 && g.cut == 1, "a loop: %d cut", g.cut); free(d);
}

static void test_lights(void) {
    CHECK(mkw_fewer(16, 50) == 8 && mkw_fewer(16, 30) == 4 && mkw_fewer(16, 10) == 4 && mkw_fewer(384, 50) == 192 && mkw_fewer(128, 10) == 12 && mkw_fewer(16, 100) == 16, "multiples of 4");
    CHECK(mkw_fewer(4, 10) == 4 && mkw_fewer(3, 10) == 1 && mkw_fewer(1, 10) == 1 && mkw_fewer(10, 50) == 5 && mkw_fewer(0, 50) == 0, "never raised, never under 1");
    const char *const names[2] = {"Gyml/GamePerformanceGraphicsConfigGParam/30_Extendted.x.bgyml", "Gyml/ShadowParam/x.bgyml"}; buf f[2] = {lights(0xD1), lights(0xD1)}; size_t size, at[2];
    uint8_t *d = sarc(names, f, 2, &size, at), *orig = malloc(size); memcpy(orig, d, size);
    CHECK(patch(d, size, (mkw_want){50, 0, 50, 1, 100}) == 0 && !memcmp(d, orig, size), "100 %% changes nothing");
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 0, 50}) == 4 && g.lights == 4 && !g.lights_left, "lights: %d changed, %d left", g.lights, g.lights_left);
    static const uint32_t v[5] = {8, 192, 8, 64, 16}; for (int i = 0; i < 5; i++) { CHECK(mkw_u32(d + at[0] + g_light[i]) == v[i], "light count %d", i); memcpy(d + at[0] + g_light[i], orig + at[0] + g_light[i], 4); }
    CHECK(!memcmp(d, orig, size), "lights: nothing else changed"); CHECK(!strcmp(g.lights_eg, "30_Extendted MaxPointLightRig 16 -> 8"), "the example: %s", g.lights_eg);
    free(d); free(orig); f[0] = lights(0xD2); d = sarc(names, f, 1, &size, at);
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 0, 50}) == 0 && g.lights_left == 4 && !memcmp(d + at[0], f[0].b, f[0].n), "light counts of a wrong type: %d left", g.lights_left); free(d);
    f[0] = lights(0xD3); set32(&f[0], g_light[0], 0); set32(&f[0], g_light[1], 70000); d = sarc(names, f, 1, &size, at);
    CHECK(patch(d, size, (mkw_want){100, 0, 100, 0, 50}) == 2 && g.lights_left == 2 && mkw_u32(d + at[0] + g_light[0]) == 0 && mkw_u32(d + at[0] + g_light[1]) == 70000, "light counts out of reason"); free(d);
}

int main(void) {
    CHECK(mkw_detail_pick(0, 0, 0) == 100 && mkw_detail_pick(0, 0, 1) == 100, "unset, not experimental");
    CHECK(mkw_detail_pick(0, 1, 0) == 50 && mkw_detail_pick(0, 1, 1) == 25, "experimental");
    CHECK(mkw_detail_pick(100, 1, 1) == 100 && mkw_detail_pick(75, 0, 0) == 75, "a set value wins");
    CHECK(mkw_detail_pick(9, 0, 0) == 100 && mkw_detail_pick(401, 1, 0) == 50, "out of range");
    CHECK(mkw_low_overlay("/p/scene_res/low") && mkw_low_overlay("/p/a:/p/scene_res/low432") && mkw_low_overlay("/p/scene_res/low360"), "480p and the presets under it");
    CHECK(!mkw_low_overlay(NULL) && !mkw_low_overlay("") && !mkw_low_overlay("/p/scene_res/performance") && !mkw_low_overlay("/p/scene_res/lower") && !mkw_low_overlay("/p/scene_res/low900") && !mkw_low_overlay("/p/scene_res/low 4")
          && !mkw_low_overlay("/p/low/standard") && !mkw_low_overlay("low"), "another preset or folder");

    const char *const names[4] = {"Gyml/GamePerformanceGraphicsConfigGParam/30_Extendted.x.bgyml", "Gyml/ShadowParam/x.bgyml", "Gyml/ProceduralGrassLodDistanceParam/Grass_Near.bgyml", "Gyml/a/CmnObj_Box.gear__LodInfo2GParam.bgyml"};
    buf f[4] = {gfx(2), gfx(2), grass()}; size_t size, at[4]; mkw_text say[MKW_SAYS] = {{.n = 400}}; char text[400]; say[MKW_SAY_ALL].b = text; mkw_want w = {50, 480, 50, 1, 50};
    uint8_t *d = sarc(names, f, 3, &size, at), *orig = malloc(size); memcpy(orig, d, size);
    CHECK(mkw_detail_patch(d, size, &w, &g, say) == 6 && g.lod == 1 && g.grass == 4 && g.res == 1 && !g.bad, "changed: %d model, %d grass, %d bad", g.lod, g.grass, g.bad);
    CHECK(getf(d, at[0] + g_lod) == 1 && getf(d, at[1] + g_lod) == 2, "the ratio of the graphics config only");
    CHECK(getf(d, at[2] + g_area) == 20 && getf(d, at[2] + g_other) == 7, "the grass area, not another value");
    for (int i = 0; i < 3; i++) CHECK(getf(d, at[2] + g_list + 4 * (size_t)i) == 5.0f * (float)(i + 1), "a list two parents share is scaled once");
    CHECK(!strcmp(text, "[30_Extendted.x.bgyml] LODDistanceRatio=2, ResolutionLowFor3D=900, UseShadow=true; [x.bgyml] LODDistanceRatio=2, ResolutionLowFor3D=900, UseShadow=true"), "the log text: %s", text);
    uint8_t *back = malloc(size); memcpy(back, d, size);
    CHECK(mkw_u32(d + at[0] + g_h) == 480 && mkw_u32(d + at[1] + g_h) == 900, "the scene height of the 30 fps config only");
    size_t o[6] = {at[0] + g_h, at[0] + g_lod, at[2] + g_area, at[2] + g_list, at[2] + g_list + 4, at[2] + g_list + 8};
    for (int i = 0; i < 6; i++) memcpy(back + o[i], orig + o[i], 4);
    CHECK(!memcmp(back, orig, size), "nothing else changed");

    f[0] = gfx(2); set32(&f[0], g_h, 700); uint8_t *h = sarc(names, f, 1, &size, at);
    CHECK(patch(h, size, (mkw_want){100, 480, 100, 0, 100}) == 0 && mkw_u32(h + at[0] + g_h) == 700, "an unknown height is left");
    free(h); f[0] = gfx(2); h = sarc(names, f, 1, &size, at);
    CHECK(patch(h, size, (mkw_want){100, 480, 100, 0, 100}) == 1 && g.res == 1 && getf(h, at[0] + g_lod) == 2, "the height alone, distances kept at 100 %%");
    free(h);
    f[0] = gfx(NAN); uint8_t *q = sarc(names, f, 1, &size, at), *q2 = malloc(size); memcpy(q2, q, size);
    CHECK(!patch(q, size, (mkw_want){50, 0, 100, 0, 100}) && g.bad == 1 && !memcmp(q, q2, size), "a ratio out of reason is left");
    free(q); free(q2);
    test_models(); test_lights();

    // Every byte damaged in turn, and every cut, with all settings on: no read or write outside the exact allocation (the sanitizer stops the test)
    f[0] = gfx(2); f[1] = lights(0xD1); f[2] = grass(); f[3] = model(0xD2, 0xD2); const char *const some[4] = {names[0], names[0], names[2], names[3]}; q = sarc(some, f, 4, &size, at);
    char small[3][300]; for (int i = 0; i < MKW_SAYS; i++) { say[i].b = small[i]; say[i].n = sizeof small[i]; }
    static const uint8_t v[] = {0, 1, 0x7F, 0xC0, 0xC1, 0xFF};
    for (size_t i = 0; i < size; i++) for (size_t j = 0; j < sizeof v; j++) {
        uint8_t *x = malloc(size); memcpy(x, q, size); x[i] = v[j]; mkw_detail_patch(x, size, &w, &g, say); free(x);
    }
    for (size_t n = 0; n < size; n++) {
        uint8_t *x = malloc(n ? n : 1); memcpy(x, q, n); if (n >= 12) { x[8] = (uint8_t)n; x[9] = (uint8_t)(n >> 8); x[10] = x[11] = 0; }
        mkw_detail_patch(x, n, &w, &g, say); free(x);
    }

    static const size_t len[] = {1, 1000, 0x20000, 0x20001, 0x20000 * 3 + 5};
    for (size_t i = 0; i < sizeof len / sizeof *len; i++) {
        size_t n = len[i], z = mkw_store_size(n); uint8_t *in = malloc(n), *out = malloc(z), *r = malloc(n);
        for (size_t j = 0; j < n; j++) in[j] = (uint8_t)(j * 31 + (j >> 9));
        mkw_store(in, n, out);
        CHECK(ZSTD_getFrameContentSize(out, z) == n, "the frame's size, %zu bytes", n);
        CHECK(ZSTD_decompress(r, n, out, z) == n && !memcmp(in, r, n), "read back, %zu bytes", n);
        free(in); free(out); free(r);
    }
    free(q); free(d); free(orig); free(back);
    printf("t_mkw_detail: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
