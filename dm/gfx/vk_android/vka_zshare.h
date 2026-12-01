// Zero-shared image memory (vka_imgmem.c vka_imem_bind_zero, vka_tex.c img_own): the bookkeeping, free of Vulkan so the Mac's unit test (dm/host/tests/t_android_zshare.c)
// can check it. A large image whose content is the GPU's (ST_ZERO) and that nothing has written yet holds zeros; images of one create info (the key: flags with
// VK_IMAGE_CREATE_ALIAS_BIT, format, extent, levels, layers, samples, usage, format list, memory type, size, alignment) are bound at offset 0 of one zeroed allocation,
// which Vulkan's aliasing rules let them read alike. An entry is that allocation (handle, size) and the images bound to it (refs); the allocation is freed with its last image
#ifndef VKA_ZSHARE_H
#define VKA_ZSHARE_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { VKZ_KEY = 128 };
typedef struct { uint8_t key[VKZ_KEY]; uint32_t klen; uint64_t h, size; int refs; } vkz_ent;
typedef struct { vkz_ent *e; int n, cap; uint64_t made, owned; } vkz_tab;   // made: allocations ever made; owned: images that left their entry for memory of their own (vkz_note_own)

// An image is a candidate when it is dense (no residency image), single-sampled, not 3D, not block-compressed, not linear and not a display (window) texture, and its storage
// takes at least min_bytes and at most max_bytes (0: no upper limit). Whether its content is the GPU's (ST_ZERO) is the caller's: only those are bound to shared memory.
// The upper limit (vkz_max): upstream's a319e773 capped every image at 32 MiB against a giant depth duplication on Ocarina of Time, which also left out Mario Kart World's
// 341 MiB color images that the game samples and never writes (1.8.0: two 16384² R8 and four 8192² RG16 ones, about 2 GB with memory of their own: killed on a 12 GB
// device). So a depth or stencil image keeps the cap, and a color image has none on Turnip, where sharing them is measured (2.2 GB saved, a full race). On Qualcomm's driver
// (V@0863, Adreno 740) the GPU hung during loading with the four 16384² R8 images shared, 3 runs of 3, and ran with the cap: other drivers keep it (DM_VK_ZSHARE_MAX_MB)
#define VKZ_CAP (32ull * 1024 * 1024)
static inline uint64_t vkz_max(int depth, int big_color_ok, int64_t env_mb) {   // env_mb: DM_VK_ZSHARE_MAX_MB for color images (< 0: not set; 0: no limit)
    if (depth) return VKZ_CAP;
    if (env_mb >= 0) return (uint64_t)env_mb << 20;
    return big_color_ok ? 0 : VKZ_CAP;
}
static inline int vkz_candidate(uint64_t storage_bytes, uint64_t min_bytes, uint64_t max_bytes, int res, uint32_t samples, int is3d, int compressed, int linear_or_display) {
    return min_bytes && storage_bytes >= min_bytes && (!max_bytes || storage_bytes <= max_bytes) && !res && samples <= 1 && !is3d && !compressed && !linear_or_display;
}
static inline int vkz_find(const vkz_tab *t, const void *key, uint32_t klen) {
    for (int i = 0; i < t->n; i++) if (t->e[i].klen == klen && !memcmp(t->e[i].key, key, klen)) return i;
    return -1;
}
static inline int vkz_find_h(const vkz_tab *t, uint64_t h) { for (int i = 0; i < t->n; i++) if (t->e[i].h == h) return i; return -1; }
// One more image of key: the entry's index (refs counted), or -1 when there is none (the caller allocates and calls vkz_add)
static inline int vkz_ref(vkz_tab *t, const void *key, uint32_t klen) { int i = klen <= VKZ_KEY ? vkz_find(t, key, klen) : -1; if (i >= 0) t->e[i].refs++; return i; }
// A new allocation h of size bytes for key, with its first image: the index, or -1 (no room; the caller frees h and binds the image as before)
static inline int vkz_add(vkz_tab *t, const void *key, uint32_t klen, uint64_t h, uint64_t size) {
    if (klen > VKZ_KEY || !h) return -1;
    if (t->n == t->cap) { int c = t->cap ? 2 * t->cap : 16; vkz_ent *e = (vkz_ent *)realloc(t->e, (size_t)c * sizeof *e); if (!e) return -1; t->e = e; t->cap = c; }
    vkz_ent *e = &t->e[t->n]; memset(e, 0, sizeof *e); memcpy(e->key, key, klen); e->klen = klen; e->h = h; e->size = size; e->refs = 1; t->made++;
    return t->n++;
}
// An image of allocation h let go: 1 when it was the last (the entry is gone; the caller frees h), 0 when others remain, -1 when h is no entry's
static inline int vkz_unref(vkz_tab *t, uint64_t h) {
    int i = vkz_find_h(t, h); if (i < 0) return -1;
    if (--t->e[i].refs > 0) return 0;
    t->e[i] = t->e[--t->n];
    return 1;
}
static inline void vkz_note_own(vkz_tab *t) { t->owned++; }
// The table now: images bound, allocations, their bytes, and the bytes they save (each image beyond an allocation's first would have had its own)
static inline void vkz_stats(const vkz_tab *t, uint64_t *images, uint64_t *allocs, uint64_t *bytes, uint64_t *saved) {
    uint64_t im = 0, by = 0, sv = 0;
    for (int i = 0; i < t->n; i++) { im += (uint64_t)t->e[i].refs; by += t->e[i].size; sv += (uint64_t)(t->e[i].refs - 1) * t->e[i].size; }
    if (images) *images = im; if (allocs) *allocs = (uint64_t)t->n; if (bytes) *bytes = by; if (saved) *saved = sv;
}

// ---------- Stand-in images (vka_tex.c "Stand-in images", DM_VK_ZSTAND) ----------
// A never-written zero-shared colour image may instead be a VK_FORMAT_ASTC_12x12_UNORM_BLOCK image of the same extent, levels and layers whose every block is one void-extent
// (constant colour) block: sampled, it reads what a zero texel of a float-class format without alpha reads, (0, 0, 0, 1), at every texel, level and filter, in 1/144 of the
// texels' blocks. Vulkan format numbers are written as numbers here (this header has no Vulkan include: the Mac's unit test checks it)
// The numeric type a view of the format returns: 1 = float (UNORM, SNORM, SFLOAT, UFLOAT, SRGB: the packed, 8-, 16-, 32- and 64-bit core colour formats in their enum order,
// then B10G11R11, E5B9G9R9 and the BC, ETC2 / EAC and ASTC blocks), 0 = UINT, SINT, USCALED, SSCALED, depth / stencil, UNDEFINED and every extension format (left out)
static inline int vkz_fmt_float(uint32_t f) {
    if (f >= 1 && f <= 8) return 1;                                                // R4G4 ... A1R5G5B5: UNORM
    if (f >= 9 && f <= 57) { uint32_t k = (f - 9) % 7; return k <= 1 || k == 6; }    // R8 ... A8B8G8R8: UNORM, SNORM, USCALED, SSCALED, UINT, SINT, SRGB in turn
    if (f >= 58 && f <= 69) return (f - 58) % 6 <= 1;                              // A2R10G10B10, A2B10G10R10: UNORM, SNORM, USCALED, SSCALED, UINT, SINT
    if (f >= 70 && f <= 97) { uint32_t k = (f - 70) % 7; return k <= 1 || k == 6; }  // R16 ... R16G16B16A16: UNORM, SNORM, USCALED, SSCALED, UINT, SINT, SFLOAT
    if (f >= 98 && f <= 121) return (f - 98) % 3 == 2;                             // R32 ... R64G64B64A64: UINT, SINT, SFLOAT
    if (f == 122 || f == 123) return 1;                                            // B10G11R11_UFLOAT, E5B9G9R9_UFLOAT
    return f >= 131 && f <= 184;                                                   // BC1 ... ASTC_12x12_SRGB (124-130: depth / stencil)
}
// The format has an alpha channel (a zero texel of it reads alpha 0, not the 1 the void-extent block below holds): the 4-component core formats and every block format that
// may carry alpha
static inline int vkz_fmt_alpha(uint32_t f) {
    return (f >= 2 && f <= 3) || (f >= 6 && f <= 8) || (f >= 37 && f <= 69) || (f >= 91 && f <= 97) || (f >= 107 && f <= 109) || (f >= 119 && f <= 121) ||
           (f >= 133 && f <= 138) || f == 145 || f == 146 || (f >= 149 && f <= 152) || (f >= 157 && f <= 184);
}
// An ASTC LDR void-extent block of constant colour (r, g, b, a), UNORM16 each, little endian (Khronos Data Format Specification, ASTC "Void-Extent Blocks"):
//   bits 0-8    block mode 0x1FC (the void-extent marker)
//   bit 9       0: LDR (the colour is UNORM16; 1 would be HDR, FP16)
//   bits 10-11  reserved, both 1
//   bits 12-63  the extent's S and T bounds, 13 bits each (min S, max S, min T, max T): all ones = no extent (the colour holds for the whole image)
//   bits 64-127 R, G, B, A, 16 bits each
// So the first 8 bytes are FC FD FF FF FF FF FF FF (vka_tex.c k_astc_zero and vka_nanscan.c make the same header). A UNORM view decodes 0x0000 to 0.0 and 0xFFFF to 1.0
// exactly; an sRGB view and the decode-mode extensions take the top 8 bits (0x00, 0xFF), which decode to the same 0.0 and 1.0
static inline void vkz_astc_const(uint8_t out[16], uint16_t r, uint16_t g, uint16_t b, uint16_t a) {
    uint64_t lo = 0x1FCull | 0ull << 9 | 3ull << 10 | 0xFFFFFFFFFFFFFull << 12;
    uint16_t c[4] = {r, g, b, a};
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)(lo >> (8 * i));
    for (int i = 0; i < 4; i++) { out[8 + 2 * i] = (uint8_t)c[i]; out[9 + 2 * i] = (uint8_t)(c[i] >> 8); }
}
// The image's side of the choice (vka_tex.c stand_ok adds the device's: ASTC 12x12 sampled, filtered and a copy destination at this shape, textureCompressionASTC_LDR, the
// fill buffer). zshared: it would be zero-shared now; zmax: the colour limit vkz_max gave (0: none, the driver shares large colour images: Turnip); sparse_gpu: a sparse
// pool's GPU-written target (SPARSE with COMPRESSIBLE: Mario Kart World's terrain targets; one with NVN's IMAGE flag is never zero-shared, vka_tex.c g_zwant, and storage
// below refuses it too), the only kind it is meant for; kind: vka_fmt.kind (0 colour);
// vkfmt: the image's VkFormat, float-class and without alpha; cube: made cube-compatible; storage: storage use or NVN's IMAGE flag; nviews: formats in its view format list
// (any: a view in another format than its own would need the real image)
static inline int vkz_stand_candidate(int zshared, uint64_t zmax, int sparse_gpu, int kind, uint32_t vkfmt, int is3d, int cube, uint32_t samples, int storage, int nviews) {
    return zshared && !zmax && sparse_gpu && kind == 0 && vkz_fmt_float(vkfmt) && !vkz_fmt_alpha(vkfmt) && !is3d && !cube && samples <= 1 && !storage && !nviews;
}
// Block rows of a level w texels wide that one copy region takes from a fill buffer of buf_bytes of 16-byte blocks (12x12 texels a block); 0: not one row fits
static inline uint32_t vkz_stand_rows(uint32_t w, uint64_t buf_bytes) {
    uint64_t row = (uint64_t)((w + 11) / 12) * 16;
    return w && row <= buf_bytes ? (uint32_t)(buf_bytes / row) : 0;
}
#endif
