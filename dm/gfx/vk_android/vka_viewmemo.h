// The recording thread's memo of texture ID -> view (vka_tex.c vka_tex_id_view_rec, DM_VK_TEX_MEMO): its table, when an entry answers, and when one that expired can be asked
// again. An entry holds while its ID was not registered again (ver) and the generation every image that goes or is swapped moves (gen) stands still. That generation is one
// counter for all images, so one image let go ends every entry, and each texture binding then takes the locked lookups again, though its own image did not change.
// DM_VK_MEMO_REVAL asks such an entry again under one lock (vkvm_same): the ID's texture still stands for the same image, whose stamp (vka_img.vstamp: a new number at each
// creation, swap and change of what its views show) is the entry's. The stamp covers an image address used again: another image, another number.
// The includer defines VKA_VM_IM (the image: vstamp, stand, is_video, mem, vep) and VKA_VM_VIEW, and holds the texture lock for vkvm_same. Tested by dm/host/tests/t_android_viewmemo.c
#ifndef VKA_VIEWMEMO_H
#define VKA_VIEWMEMO_H
#include <stddef.h>
#include <stdint.h>

// st: VKVM_FRESH = from a full lookup; VKVM_AGAIN = asked again and still right (DM_VK_MEMO_REVAL=2 has not compared it yet); VKVM_DEAD = asked again and wrong: it does not
// answer and is not asked any more, until a full lookup replaces it
enum { VKVM_FRESH, VKVM_AGAIN, VKVM_DEAD };
enum { VKVM_SETS = 4096 };
typedef struct { int id; uint8_t dim, st; uint32_t ver, gen; VKA_VM_IM *im; uint64_t stamp; VKA_VM_VIEW v; } vmemo;

// Two ways of 4096 sets (was one way of 2048: a frame binding over 1000 distinct IDs evicted its own entries)
static inline vmemo *vkvm_set(vmemo (*t)[2], int id, uint8_t dim) { return t[((unsigned)id * 7u + dim) & (VKVM_SETS - 1)]; }
// What m says about (id, dim) at the ID's version and the generation now: 0 = nothing (another ID, registered again, or wrong), 1 = it answers, 2 = only the generation moved
static inline int vkvm_state(const vmemo *m, int id, uint8_t dim, uint32_t ver, uint32_t gen) {
    if (m->id != id || m->dim != dim || m->ver != ver || m->st == VKVM_DEAD) return 0;
    return m->gen == gen ? 1 : 2;
}
// The way a new entry for (id, dim) goes into: its set's entry of the same ID and shape, else an empty or older-generation one, else the older of the two (the newer moves to way 1)
static inline vmemo *vkvm_victim(vmemo (*t)[2], int id, uint8_t dim, uint32_t gen) {
    vmemo *w = vkvm_set(t, id, dim);
    if (w[0].id == id && w[0].dim == dim) return &w[0];
    if (w[1].id == id && w[1].dim == dim) return &w[1];
    if (!w[0].im || w[0].gen != gen) return &w[0];   // (empty, or of an older generation)
    if (!w[1].im || w[1].gen != gen) return &w[1];
    w[1] = w[0]; return &w[0];   // both current: the older insertion (way 1) goes, the newer moves there
}
// Whether an expired entry's view is still the one a full lookup gives. ver: the ID's version, mapped: the image its registration's serial stands for now (NULL: none), epoch:
// the video pools' count, all read under the lock. The pointers are compared before anything is read through them: m->im may be freed memory, mapped is alive while the lock is
// held. Not for a stand-in whose real image was refused (stand 2: the full lookup asks for it again), nor for an image due its late video check (vka_tex_get)
static inline int vkvm_same(const vmemo *m, uint32_t ver, const VKA_VM_IM *mapped, uint64_t epoch) {
    return mapped && mapped == m->im && m->ver == ver && mapped->vstamp == m->stamp && mapped->stand != 2 && (mapped->is_video || !mapped->mem || mapped->vep == epoch);
}
#endif
