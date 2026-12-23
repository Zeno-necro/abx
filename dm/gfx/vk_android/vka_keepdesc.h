// DM_VK_KEEP_DESC: a draw's descriptor kept from the draw before (vka_draw.c stage_writes). The writes array (g_w) is filled from its start at every draw, so a position
// still holds what an earlier draw put there. When that was built from the same record and everything else the build read stands still, building it again gives the same
// bytes and the position is left alone. Only two kinds are kept (everything else is built at every draw):
//   VKKD_IMG   a sampled texture whose view the recording memo answers (vka_viewmemo.h), with its sampler: the ID's and the sampler ID's registrations (tver, sver), the
//              memo's generation (tgen) and the open pass's attachments (pass) as they were before it was built; the frame and the last fence too, since each binding
//              stamps its image with them (last_frame, last_fence): unchanged, the stamps are already there
//   VKKD_UBUF  a uniform buffer bound in place in guest memory: the placed segments (mgen). The caller also asks that no deferred update lies over it
// A position any other code writes is ended (kind VKKD_NONE). Pure: tested by dm/host/tests/t_android_keepdesc.c
#ifndef VKA_KEEPDESC_H
#define VKA_KEEPDESC_H
#include <stdint.h>

enum { VKKD_NONE, VKKD_IMG, VKKD_UBUF };
typedef struct { uint8_t what, desc, flags, dim; uint16_t binding, elem; int32_t tid, sid; uint64_t addr, size; } vkkd_rec;   // the binding's record (vka_bind.h vka_res)
typedef struct { uint32_t tver, sver, tgen, pass; uint64_t frame, fence, mgen; } vkkd_now;
typedef struct { uint8_t kind; vkkd_rec r; uint64_t key; vkkd_now at; } vkkd_ent;   // key: the shader (a texture's class mismatch is noted once a shader)

// Built from the same record. Field by field: the records have padding
static inline int vkkd_same(const vkkd_ent *e, int kind, const vkkd_rec *r, uint64_t key) {
    const vkkd_rec *o = &e->r;
    if (kind == VKKD_NONE || e->kind != kind || o->binding != r->binding || o->elem != r->elem || o->what != r->what || o->desc != r->desc || o->flags != r->flags || o->dim != r->dim) return 0;
    if (kind == VKKD_IMG) return o->tid == r->tid && o->sid == r->sid && e->key == key;
    return o->addr == r->addr && o->size == r->size;
}
// Nothing else its build read has changed since
static inline int vkkd_fresh(int kind, const vkkd_now *a, const vkkd_now *b) {
    if (kind == VKKD_IMG) return a->tver == b->tver && a->sver == b->sver && a->tgen == b->tgen && a->pass == b->pass && a->frame == b->frame && a->fence == b->fence;
    return kind == VKKD_UBUF && a->mgen == b->mgen;
}
#endif
