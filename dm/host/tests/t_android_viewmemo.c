// The recording thread's memo of texture views (dm/gfx/vk_android/vka_viewmemo.h; vka_tex.c vm_find, vm_again, DM_VK_MEMO_REVAL): an entry whose generation alone moved is asked
// again under one lock. A model of the texture cache (registrations, images by serial, pools) is driven with random registrations, dropped mappings, images swapped in place,
// evicted (their address used again by the next image, or freed: the address sanitizer sees a read through it), level steps of sparse textures, finalized pools and video pool
// events, and every answer of the memo must be what the lookup without a memo gives at that moment
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct img { uint64_t vstamp; uint8_t stand; int is_video; const uint8_t *mem; uint64_t vep; int hnd, vmin, slot; } img;   // hnd: which VkImage it has now
#define VKA_VM_IM img
#define VKA_VM_VIEW uint64_t
#include "../../gfx/vk_android/vka_viewmemo.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 20) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static int pick(int n) { return (int)(rnd() % (uint64_t)n); }

// ---- The model ----
enum { NID = 100, NSER = 90, NPOOL = 4, NARENA = NSER };
typedef struct { int ser, lvl, pool; uint32_t pgen; } reg;   // ser 0: not registered
static reg R[NID]; static uint32_t ver[NID], gen, pool_gen[NPOOL];
static img *map[NSER]; static uint64_t stamps, epoch; static int hnds;
static vmemo T[VKVM_SETS][2];
static img arena[NARENA]; static int used[NARENA], heap;   // heap: images from malloc and freed, else an arena whose slots are used again at once
static uint8_t storage[1];

static img *img_new(void) {
    img *im = NULL;
    if (heap) im = malloc(sizeof *im); else for (int i = 0; i < NARENA && !im; i++) if (!used[i]) { used[i] = 1; im = &arena[i]; im->slot = i; }
    if (!im) { printf("no room for an image\n"); exit(2); }
    int s = heap ? -1 : im->slot; memset(im, 0, sizeof *im); im->slot = s;
    im->vstamp = ++stamps; im->hnd = ++hnds; im->mem = pick(8) ? storage : NULL; im->is_video = !pick(16);
    return im;
}
static void img_gone(img *im) {   // its last reference: every mapping of it goes, and the generation moves
    for (int s = 0; s < NSER; s++) if (map[s] == im) map[s] = NULL;
    gen++;
    if (heap) free(im); else used[im->slot] = 0;
}
static int dead(const reg *r) { return r->pgen != pool_gen[r->pool]; }
// The view of registration r with shape dim over im: another VkImage, another first level or another shape is another view; shape 3 has none on odd levels
static uint64_t view_of(const reg *r, const img *im, uint8_t dim) { if (dim == 3 && (r->lvl & 1)) return 0; int l = r->lvl > im->vmin ? r->lvl : im->vmin; return (uint64_t)im->hnd << 16 | (uint64_t)l << 8 | dim; }
// Without a memo, nothing changed by asking: 0 = no image yet, a dead pool, or no view of the shape
static uint64_t truth(int id, uint8_t dim) { const reg *r = &R[id]; return !r->ser || dead(r) || !map[r->ser] ? 0 : view_of(r, map[r->ser], dim); }
// The full lookup (id_view): makes the image at its first use, does the late video check, tries a refused stand-in again
static uint64_t full(int id, uint8_t dim, img **out) {
    const reg *r = &R[id]; *out = NULL;
    if (!r->ser || dead(r)) return 0;
    if (!map[r->ser]) map[r->ser] = img_new();
    img *im = map[r->ser]; im->vep = epoch;
    if (im->stand == 2 && pick(2)) { im->stand = 0; im->hnd = ++hnds; im->vstamp = ++stamps; gen++; }
    *out = im; return view_of(r, im, dim);
}
static int n_live, n_again, n_wrong;
static uint64_t ask(int id, uint8_t dim, int reval) {   // the memo's answer, 0 = none (vka_tex.c vm_find, vm_live, vm_again)
    vmemo *w = vkvm_set(T, id, dim);
    for (int k = 0; k < 2; k++) {
        vmemo *m = &w[k]; int st = vkvm_state(m, id, dim, ver[id], gen);
        if (st == 1) { n_live++; return m->v; }
        if (st != 2 || !reval) continue;
        const reg *r = &R[id];
        if (r->ser && vkvm_same(m, ver[id], map[r->ser], epoch) && !dead(r)) { CHECK(m->im->stand != 2, "a refused stand-in answered from an expired entry"); m->gen = gen; m->st = VKVM_AGAIN; n_again++; return m->v; }
        m->st = VKVM_DEAD; n_wrong++;
        CHECK(vkvm_state(m, id, dim, ver[id], gen) == 0, "a wrong entry is asked again");
    }
    return 0;
}
static void step(void) {
    int op = pick(100), s = 1 + pick(NSER - 1), id = 1 + pick(NID - 1); img *im = map[s];
    if (op < 12) { int p = pick(NPOOL); R[id] = (reg){pick(12) ? s : 0, pick(5), p, pool_gen[p]}; ver[id]++; }
    else if (op < 14) { if (im) {   // a mapping dropped: another serial may still name the image, else it goes
        int other = 0; map[s] = NULL; gen++; for (int k = 0; k < NSER; k++) other |= map[k] == im; if (!other) img_gone(im); } }
    else if (op < 16) { if (im) img_gone(im); }
    else if (op < 19) { if (im) { im->hnd = ++hnds; im->vstamp = ++stamps; gen++; } }   // swapped in place
    else if (op < 22) { if (im) { int v = pick(5); if (v != im->vmin) { im->vmin = v; im->vstamp = ++stamps; gen++; } } }   // sparse_refresh
    else if (op < 23) { pool_gen[pick(NPOOL)]++; gen++; }
    else if (op < 24) { epoch++; gen++; }
    else if (op < 25) { if (im) im->stand = 2; }
    else if (op < 27) { if (im && !map[1 + s % (NSER - 1)]) map[1 + s % (NSER - 1)] = im; }   // a new texture of the same storage shares the image
    else if (op < 40) gen++;   // another image went
}
static void run(int use_heap, int reval) {
    memset(T, 0, sizeof T); memset(R, 0, sizeof R); memset(map, 0, sizeof map); memset(used, 0, sizeof used); heap = use_heap; epoch = 1; n_live = n_again = n_wrong = 0;
    for (int it = 0; it < 600000; it++) {
        step();
        int id = 1 + pick(NID - 1); uint8_t dim = (uint8_t)(1 + pick(3));
        uint64_t v = ask(id, dim, reval);
        if (v) { CHECK(v == truth(id, dim), "ID %d shape %d: the memo says %#llx, the lookup %#llx", id, dim, (unsigned long long)v, (unsigned long long)truth(id, dim)); continue; }
        uint32_t g = gen; img *im; v = full(id, dim, &im);
        if (v) *vkvm_victim(T, id, dim, gen) = (vmemo){id, dim, VKVM_FRESH, ver[id], g, im, im->vstamp, v};
    }
    CHECK(reval ? n_again > 1000 && n_wrong > 1000 : !n_again && !n_wrong, "answers asked again: %d right, %d wrong (reval %d)", n_again, n_wrong, reval);
    CHECK(n_live > 500, "live answers %d", n_live);
    printf("%s, asking again %s: %d live answers, %d expired ones right, %d wrong\n", use_heap ? "freed images" : "addresses used again", reval ? "on" : "off", n_live, n_again, n_wrong);
    for (int s = 0; s < NSER; s++) if (map[s]) img_gone(map[s]);
}

int main(void) {
    // the check's own table
    img a = {.vstamp = 7, .mem = storage, .vep = 3}, b = a; vmemo m = {5, 1, VKVM_FRESH, 2, 10, &a, 7, 99};
    CHECK(vkvm_state(&m, 5, 1, 2, 10) == 1 && vkvm_state(&m, 5, 1, 2, 11) == 2, "live, then expired");
    CHECK(!vkvm_state(&m, 5, 2, 2, 10) && !vkvm_state(&m, 6, 1, 2, 10) && !vkvm_state(&m, 5, 1, 3, 10), "another shape, another ID, registered again");
    CHECK(vkvm_same(&m, 2, &a, 3), "the same image, unchanged");
    CHECK(!vkvm_same(&m, 2, NULL, 3) && !vkvm_same(&m, 2, &b, 3) && !vkvm_same(&m, 3, &a, 3), "no image, another image with the same stamp, registered again");
    a.vstamp = 8; CHECK(!vkvm_same(&m, 2, &a, 3), "swapped, or another image at the same address"); a.vstamp = 7;
    a.stand = 1; CHECK(vkvm_same(&m, 2, &a, 3), "a stand-in"); a.stand = 2; CHECK(!vkvm_same(&m, 2, &a, 3), "a refused stand-in"); a.stand = 0;
    CHECK(!vkvm_same(&m, 2, &a, 4), "a video pool came: the late check is due");
    a.is_video = 1; CHECK(vkvm_same(&m, 2, &a, 4), "a video image has no late check"); a.is_video = 0; a.mem = NULL; CHECK(vkvm_same(&m, 2, &a, 4), "nor has one without storage");
    // the ways of a set: the entry's own way, an expired one before a current one, then the older of two current ones
    {   int i0 = 1, i1 = 1 + VKVM_SETS, i2 = 1 + 2 * VKVM_SETS;   // (one set)
        vmemo *w = vkvm_set(T, i0, 1); CHECK(w == vkvm_set(T, i1, 1) && w == vkvm_set(T, i2, 1), "one set");
        *vkvm_victim(T, i0, 1, 4) = (vmemo){i0, 1, VKVM_FRESH, 0, 4, &a, 1, 10}; *vkvm_victim(T, i1, 1, 4) = (vmemo){i1, 1, VKVM_FRESH, 0, 4, &a, 1, 11};
        CHECK(vkvm_victim(T, i0, 1, 4) == &w[0] && vkvm_victim(T, i1, 1, 4) == &w[1], "an ID keeps its way");
        *vkvm_victim(T, i2, 1, 4) = (vmemo){i2, 1, VKVM_FRESH, 0, 4, &a, 1, 12};
        CHECK(w[0].id == i2 && w[1].id == i0, "the older insertion went: %d %d", w[0].id, w[1].id);
        w[1].gen = 3; CHECK(vkvm_victim(T, i1, 1, 4) == &w[1], "the expired one goes first"); }
    // sparse_refresh's missing move of the generation (fixed 2026-12-23): the views start at another level, the memo still answers with the old one
    {   memset(T, 0, sizeof T); img im = {.vstamp = 1, .mem = storage, .vep = 1, .hnd = 1}; map[1] = &im; R[1] = (reg){1, 0, 0, pool_gen[0]}; epoch = 1; img *o; uint64_t v = full(1, 1, &o);
        *vkvm_victim(T, 1, 1, gen) = (vmemo){1, 1, VKVM_FRESH, ver[1], gen, o, o->vstamp, v};
        im.vmin = 2; im.vstamp = 2; CHECK(ask(1, 1, 1) == v && v != truth(1, 1), "without the move the old view is answered");
        gen++; CHECK(ask(1, 1, 1) == 0, "with it the entry is asked again and found wrong"); map[1] = NULL; }
    for (int h = 0; h < 2; h++) for (int r = 0; r < 2; r++) run(h, r);
    if (fails) printf("%d failures\n", fails); else puts("view memo: ok");
    return fails != 0;
}
