// Mario Kart World's detail distance (dm/host/mkw_detail.h; DM_MKW_DETAIL): the percent picked, a SARC of made-up BYML files whose distances are scaled in place and nothing else,
// damaged archives left alone without a read outside them, and the stored zstd frame read back by the vendored decoder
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

int main(void) {
    CHECK(mkw_detail_pick(0, 0, 0) == 100 && mkw_detail_pick(0, 0, 1) == 100, "unset, not experimental");
    CHECK(mkw_detail_pick(0, 1, 0) == 50 && mkw_detail_pick(0, 1, 1) == 25, "experimental");
    CHECK(mkw_detail_pick(100, 1, 1) == 100 && mkw_detail_pick(75, 0, 0) == 75, "a set value wins");
    CHECK(mkw_detail_pick(9, 0, 0) == 100 && mkw_detail_pick(401, 1, 0) == 50, "out of range");

    const char *const names[3] = {"Gyml/GamePerformanceGraphicsConfigGParam/30_Extendted.x.bgyml", "Gyml/ShadowParam/x.bgyml", "Gyml/ProceduralGrassLodDistanceParam/Grass_Near.bgyml"};
    buf f[3] = {gfx(2), gfx(2), grass()}; size_t size, at[3]; int lod, gr, bad, res; char say[400];
    uint8_t *d = sarc(names, f, 3, &size, at), *orig = malloc(size); memcpy(orig, d, size);
    CHECK(mkw_detail_patch(d, size, 50, 480, &lod, &gr, &bad, &res, say, sizeof say) == 6 && lod == 1 && gr == 4 && res == 1 && !bad, "changed: %d model, %d grass, %d bad", lod, gr, bad);
    CHECK(getf(d, at[0] + g_lod) == 1 && getf(d, at[1] + g_lod) == 2, "the ratio of the graphics config only");
    CHECK(getf(d, at[2] + g_area) == 20 && getf(d, at[2] + g_other) == 7, "the grass area, not another value");
    for (int i = 0; i < 3; i++) CHECK(getf(d, at[2] + g_list + 4 * (size_t)i) == 5.0f * (float)(i + 1), "a list two parents share is scaled once");
    CHECK(!strcmp(say, "[30_Extendted.x.bgyml] LODDistanceRatio=2, ResolutionLowFor3D=900, UseShadow=true; [x.bgyml] LODDistanceRatio=2, ResolutionLowFor3D=900, UseShadow=true"), "the log text: %s", say);
    uint8_t *back = malloc(size); memcpy(back, d, size);
    CHECK(mkw_u32(d + at[0] + g_h) == 480 && mkw_u32(d + at[1] + g_h) == 900, "the scene height of the 30 fps config only");
    size_t w[6] = {at[0] + g_h, at[0] + g_lod, at[2] + g_area, at[2] + g_list, at[2] + g_list + 4, at[2] + g_list + 8};
    for (int i = 0; i < 6; i++) memcpy(back + w[i], orig + w[i], 4);
    CHECK(!memcmp(back, orig, size), "nothing else changed");

    f[0] = gfx(2); set32(&f[0], g_h, 700); uint8_t *h = sarc(names, f, 1, &size, at);
    CHECK(mkw_detail_patch(h, size, 100, 480, &lod, &gr, &bad, &res, NULL, 0) == 0 && mkw_u32(h + at[0] + g_h) == 700, "an unknown height is left");
    free(h); f[0] = gfx(2); h = sarc(names, f, 1, &size, at);
    CHECK(mkw_detail_patch(h, size, 100, 480, &lod, &gr, &bad, &res, NULL, 0) == 1 && res == 1 && getf(h, at[0] + g_lod) == 2, "the height alone, distances kept at 100 %%");
    free(h);
    f[0] = gfx(NAN); uint8_t *q = sarc(names, f, 1, &size, at), *q2 = malloc(size); memcpy(q2, q, size);
    CHECK(!mkw_detail_patch(q, size, 50, 0, &lod, &gr, &bad, &res, NULL, 0) && bad == 1 && !memcmp(q, q2, size), "a ratio out of reason is left");
    free(q); free(q2);

    // Every byte damaged in turn, and every cut: no read or write outside the exact allocation (the sanitizer stops the test)
    f[0] = gfx(2); f[1] = grass(); const char *const two[2] = {names[0], names[2]}; q = sarc(two, f, 2, &size, at);
    static const uint8_t v[] = {0, 1, 0x7F, 0xC0, 0xC1, 0xFF};
    for (size_t i = 0; i < size; i++) for (size_t j = 0; j < sizeof v; j++) {
        uint8_t *x = malloc(size); memcpy(x, q, size); x[i] = v[j]; mkw_detail_patch(x, size, 50, 480, &lod, &gr, &bad, &res, say, sizeof say); free(x);
    }
    for (size_t n = 0; n < size; n++) {
        uint8_t *x = malloc(n ? n : 1); memcpy(x, q, n); if (n >= 12) { x[8] = (uint8_t)n; x[9] = (uint8_t)(n >> 8); x[10] = x[11] = 0; }
        mkw_detail_patch(x, n, 50, 480, &lod, &gr, &bad, &res, say, sizeof say); free(x);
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
