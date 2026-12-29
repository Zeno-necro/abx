// DM_VK_STAGE_MEMO: what a shader stage of a draw keeps from the draw before (vka_draw.c "The stage memo"). Most draws bind what the draw before bound but for a few
// uniform buffers, and each one walked its stages' binding records again, asked several things of every texture, tested every descriptor for being the one already in its place
// and compared the whole set with the last push. Kept instead, per NVN stage:
//   the records     (vka_walk's answer) while the shader stands and no texture, sampler or image handle of the stage changed (s_tex, a stamp: vka_state_op). The records
//                   filled from the uniform and storage buffer slots are compared with the slots at every draw (vksg_bufs). A shader with a record that reads a handle or an
//                   address from guest memory, or whose walk may refuse a buffer's address, is walked at every draw; a new walk is compared with the last record by record
//   the facts       about its textures (vka_draw.c stage_facts: each has its image, the integer views, which of them the open pass draws into) while the IDs were not
//                   registered again and the view memo's generation stands
//   the block       of descriptor writes made from the records: where it starts in the writes array, what its entries stood on besides their records (tok: one number),
//                   which records changed since (chg) and which entries are made again at every draw all the same (redo). Whatever else writes into its place ends it (vksg_drop)
// and for the whole set the places built since the last push: only they can differ from it (vksg_push).
// Pure: tested by dm/host/tests/t_android_stagememo.c
#ifndef VKA_STAGEMEMO_H
#define VKA_STAGEMEMO_H
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "vka_bind.h"

enum { VKSG_MAX = 512, VKSG_WORDS = VKSG_MAX / 64, VKSG_NBUF = 64, VKSG_NTEX = 64 };

// A set of places
typedef struct { uint64_t w[VKSG_WORDS]; } vksg_bits;
static inline void vksg_set(vksg_bits *b, uint32_t i) { b->w[i >> 6] |= 1ull << (i & 63); }
static inline void vksg_unset(vksg_bits *b, uint32_t i) { b->w[i >> 6] &= ~(1ull << (i & 63)); }
static inline int vksg_has(const vksg_bits *b, uint32_t i) { return (int)(b->w[i >> 6] >> (i & 63) & 1); }
static inline uint64_t vksg_low(uint32_t n, uint32_t word) { return n >= (word + 1) * 64 ? ~0ull : n <= word * 64 ? 0 : (1ull << (n - word * 64)) - 1; }   // the bits of that word below n
static inline void vksg_first(vksg_bits *b, uint32_t n) { for (uint32_t w = 0; w < VKSG_WORDS; w++) b->w[w] = vksg_low(n, w); }                          // the first n and no other
static inline void vksg_clear(vksg_bits *b, uint32_t n) { for (uint32_t w = 0; w < VKSG_WORDS; w++) b->w[w] &= ~vksg_low(n, w); }                        // none of the first n

enum { VKSG_COLOR = 1, VKSG_DEPTH = 2, VKSG_ASK = 128 };                  // vksg_memo.inp
typedef struct { uint16_t k; uint8_t reg, ssbo, storage; } vksg_buf;      // record k is filled from ubo[reg] or ssbo[reg]; storage: its address is rounded down (vka_walk)
typedef struct { int32_t id; uint32_t ver; const void *im; } vksg_tex;    // a texture: its ID, that registration's number and its image
typedef struct {
    // the records
    const void *sh; uint64_t s_tex; uint32_t env;   // what they stand on: the shader (NULL: nothing is kept), the stamp of the stage's handles, the switches
    int n, pool;
    uint8_t rewalk, wr, other;                      // walked at every draw; the shader writes memory; it has a storage image or a texel buffer, which the facts do not cover
    uint16_t nb; vksg_buf b[VKSG_NBUF];
    uint8_t dim0[VKSG_MAX];                         // each record's shape as walked (vksg_retype changes the record's)
    vksg_bits chg;                                  // records changed since their descriptors were written
    // the facts
    uint8_t facts, inp; uint16_t nt; uint32_t reg, tgen, pass; uint64_t um, sm;   // inp: which targets of the open pass (pass) it reads; VKSG_ASK: not asked yet
    vksg_tex t[VKSG_NTEX];
    // the block
    uint8_t blk; uint32_t k0; uint64_t tok; vksg_bits redo;
} vksg_memo;

static inline void vksg_forget(vksg_memo *m) { m->sh = NULL; m->facts = 0; m->blk = 0; }
// One draw in VKSG_CHECK is compared with doing all of it (vka_draw.c sg_mode). A prime: a frame's draws take turns
enum { VKSG_CHECK = 257 };
static inline int vksg_turn(uint32_t *since) { if (++*since < VKSG_CHECK) return 0; *since = 0; return 1; }

// What a shader's records are filled from, in the order vka_walk answers them
static inline void vksg_plan(vksg_memo *m, const dmsh_vk_entry *e, const dmsh_vk_bind *bs, uint32_t align) {
    m->nb = 0; m->rewalk = m->wr = m->other = 0;
    unsigned k = 0;
    for (unsigned i = 0; i < e->bind_count; i++) {
        const dmsh_vk_bind *b = &bs[i];
        if (b->set == DMSH_VK_SET_POOL || b->kind == DMSH_VK_KIND_TEX_POOL || b->kind == DMSH_VK_KIND_SAMP_POOL) continue;
        unsigned cnt = b->count ? b->count : 1;
        int storage = b->desc == 7 /* VK_DESCRIPTOR_TYPE_STORAGE_BUFFER */;
        if ((b->flags & DMSH_VK_BF_RW) || b->kind == DMSH_VK_KIND_GMEM_LOG) m->wr = 1;
        if (b->desc >= 3 && b->desc <= 5) m->other = 1;   // STORAGE_IMAGE, UNIFORM_TEXEL_BUFFER, STORAGE_TEXEL_BUFFER
        switch (b->kind) {
        case DMSH_VK_KIND_CBUF: case DMSH_VK_KIND_SBUF: case DMSH_VK_KIND_UBO_PTR:
            if ((b->flags & DMSH_VK_BF_NOSLOT) || b->reg < 0 || b->reg >= 16) break;   // (nothing is bound there: the record never changes)
            if ((storage && !align) || m->nb + cnt > VKSG_NBUF || k + cnt > VKSG_MAX) { m->rewalk = 1; break; }
            for (unsigned j = 0; j < cnt; j++) m->b[m->nb++] = (vksg_buf){(uint16_t)(k + j), (uint8_t)b->reg, b->kind == DMSH_VK_KIND_SBUF, (uint8_t)storage};
            break;
        case DMSH_VK_KIND_SBUF_UBO: case DMSH_VK_KIND_TEX_UBO: case DMSH_VK_KIND_IMG_UBO: case DMSH_VK_KIND_SAMP_UBO: m->rewalk = 1; break;
        case DMSH_VK_KIND_IMG: case DMSH_VK_KIND_TBUF: m->other = 1; break;
        default: break;
        }
        if (b->skind == DMSH_VK_KIND_SAMP_UBO) m->rewalk = 1;
        k += cnt;
    }
}
// The records filled from the buffer slots, brought up to date
static inline void vksg_bufs(vksg_memo *m, const vka_bstate *s, int st, uint32_t align, vka_res *r) {
    for (unsigned i = 0; i < m->nb; i++) {
        const vksg_buf *b = &m->b[i]; const vka_range *u = b->ssbo ? &s->ssbo[st][b->reg] : &s->ubo[st][b->reg]; vka_res *x = &r[b->k];
        uint64_t a = u->addr, n = a ? u->size : 0; uint8_t what = a ? VKA_R_BUF : VKA_R_NULL;
        if (b->storage && a) { uint64_t d = a & (align - 1); a -= d; if (n) n += d; }   // (as vka_walk rounds it)
        if (x->addr == a && x->size == n && x->what == what) continue;
        x->what = what; x->addr = a; x->size = n; vksg_set(&m->chg, b->k);
    }
}
// A stage's records for a draw, as vka_walk gives them but for the shapes (vksg_retype). r: the last draw's; tmp: room for a walk. Their count, or VKA_WALK_REFUSE
static inline int vksg_walk(vksg_memo *m, const void *sh, uint64_t s_tex, uint32_t env, const vka_bstate *s, int st, const dmsh_vk_entry *e, const dmsh_vk_bind *b, uint32_t align,
                            uint64_t dev_align, vka_read_fn rd, void *ctx, vka_res *r, vka_res *tmp, int *pool, char *why, size_t whyn) {
    int same = m->sh == sh && m->env == env;
    if (same && m->s_tex == s_tex && !m->rewalk) { vksg_bufs(m, s, st, align, r); *pool = m->pool; return m->n; }
    int p = 0, n = vka_walk(s, st, e, b, align, dev_align, rd, ctx, same ? tmp : r, VKSG_MAX, &p, why, whyn);
    *pool = p;
    if (n < 0) { vksg_forget(m); return n; }
    if (same && n == m->n) {   // the same shader's records in the same places: only what fills them can differ
        for (int i = 0; i < n; i++) {
            vka_res *o = &r[i]; const vka_res *x = &tmp[i];
            if (o->what == x->what && o->tid == x->tid && o->sid == x->sid && o->addr == x->addr && o->size == x->size) continue;
            if (o->tid != x->tid) m->facts = 0;            // another texture: what was known of the stage's is asked again
            uint8_t dim = o->dim; *o = *x; o->dim = dim;   // (the shape its descriptor was written with: vksg_retype compares it)
            vksg_set(&m->chg, (uint32_t)i);
        }
    } else {
        if (same) memcpy(r, tmp, (size_t)n * sizeof *r);
        vksg_plan(m, e, b, align);
        for (int i = 0; i < n; i++) m->dim0[i] = r[i].dim;
        vksg_first(&m->chg, (uint32_t)n); m->facts = 0; m->blk = 0;
    }
    m->sh = sh; m->env = env; m->s_tex = s_tex; m->n = n; m->pool = p;
    return n;
}
// A stage whose facts are not known: its records with the shapes as walked, which the draw asks and writes each on its own. Nothing is kept of it
static inline void vksg_give(vksg_memo *m, vka_res *r) { for (int i = 0; i < m->n; i++) r[i].dim = m->dim0[i]; vksg_forget(m); }
// The facts are made: the textures at bindings lo + i of um / sm are read through uint / sint views (vka_draw.c stage_masks), every other one as walked
static inline void vksg_retype(vksg_memo *m, vka_res *r, uint64_t lo, uint64_t um, uint64_t sm) {
    m->um = um; m->sm = sm;
    for (int i = 0; i < m->n; i++) {
        uint8_t dim = m->dim0[i];
        if ((um | sm) && (r[i].what == VKA_R_TEX || r[i].what == VKA_R_IMG) && r[i].binding >= lo && r[i].binding < lo + 64 && ((um | sm) >> (r[i].binding - lo) & 1))
            dim |= um >> (r[i].binding - lo) & 1 ? DMSH_VK_DIM_UINT : DMSH_VK_DIM_SINT;
        if (r[i].dim != dim) { r[i].dim = dim; vksg_set(&m->chg, (uint32_t)i); }
    }
}
// Whether the facts stand. reg: a count of all registrations, tgen: the view memo's generation, both read before anything else is asked; ver: each ID's registration
static inline int vksg_facts_ok(vksg_memo *m, uint32_t reg, uint32_t tgen, const _Atomic uint32_t *ver) {
    if (!m->facts || m->tgen != tgen) return m->facts = 0;
    if (m->reg == reg) return 1;
    for (unsigned i = 0; i < m->nt; i++) if (atomic_load_explicit(&ver[m->t[i].id], memory_order_acquire) != m->t[i].ver) return m->facts = 0;
    m->reg = reg;
    return 1;
}

// The stage's writes go to the places from k0 on: which of them are made (todo). 1 = the others hold what making them again gives; 0 = all are made
static inline int vksg_block(vksg_memo *m, uint32_t k0, uint64_t tok, vksg_bits *todo) {
    if (m->blk && m->k0 == k0 && m->tok == tok) { for (int w = 0; w < VKSG_WORDS; w++) todo->w[w] = m->chg.w[w] | m->redo.w[w]; return 1; }
    m->blk = 0; vksg_first(todo, (uint32_t)m->n); memset(&m->redo, 0, sizeof m->redo);
    return 0;
}
// They were made: tok was read before the first of them
static inline void vksg_made(vksg_memo *m, uint32_t k0, uint64_t tok) { m->blk = 1; m->k0 = k0; m->tok = tok; memset(&m->chg, 0, sizeof m->chg); }
// The places [lo, hi) are written by something else than stage but's block: the blocks there end
static inline void vksg_drop(vksg_memo *m, int nst, int but, uint32_t lo, uint32_t hi) {
    for (int st = 0; st < nst; st++) if (m[st].blk && st != but && m[st].k0 < hi && lo < m[st].k0 + (uint32_t)m[st].n) m[st].blk = 0;
}

// The words that decide what a push does with the write at a place: its binding, type and count, then its descriptor
typedef void (*vksg_words_fn)(const void *ctx, uint32_t k, uint64_t w[4]);
// The places below n built since the last push, compared with it (last: 4 words a place, brought up to date): the ones that differ go to out, their count is returned.
// *moved: one of them has another binding, type or count than the last push had there
static inline uint32_t vksg_push(uint64_t *last, vksg_bits *built, uint32_t n, vksg_words_fn words, const void *ctx, uint16_t *out, int *moved) {
    uint32_t c = 0; *moved = 0;
    for (uint32_t w = 0; w * 64 < n; w++) {
        uint64_t b = built->w[w] & vksg_low(n, w); built->w[w] &= ~b;
        for (; b; b &= b - 1) {
            uint32_t k = w * 64 + (uint32_t)__builtin_ctzll(b); uint64_t x[4], *o = last + 4 * (size_t)k;
            words(ctx, k, x);
            if (!memcmp(o, x, sizeof x)) continue;
            if (o[0] != x[0]) *moved = 1;
            memcpy(o, x, sizeof x); out[c++] = (uint16_t)k;
        }
    }
    return c;
}
#endif
