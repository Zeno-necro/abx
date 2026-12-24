// Image memory made ahead of its use (Android; vka_imgmem.c, DM_VK_IMG_SPARE and DM_VK_IMGMEM_BIG): the rules and the times the log line gives. No Vulkan, no locking (the
// caller's); checked by dm/host/tests/t_android_imspare.c
#ifndef VKA_IMSPARE_H
#define VKA_IMSPARE_H
#include <stdint.h>

typedef struct { uint64_t n, ns, most; } vkis_time;   // calls, their time, the longest
static inline void vkis_add(vkis_time *t, uint64_t ns) { t->n++; t->ns += ns; if (ns > t->most) t->most = ns; }
static inline double vkis_ms(const vkis_time *t) { return t->n ? (double)t->ns / 1e6 / (double)t->n : 0; }
// So quick on this phone, over the first min calls and since, that doing it ahead gains nothing
static inline int vkis_quick(const vkis_time *t, uint64_t min, double ms) { return t->n >= min && vkis_ms(t) < ms; }
// A block made ahead: 1 when no block has low bytes free; 0 when one has; -1 when it is wanted, but RAM would fall under keep bytes (avail: what is available, 0 = not known)
static inline int vkis_make(uint64_t room, uint64_t low, uint64_t block, uint64_t avail, uint64_t keep) {
    if (room >= low) return 0;
    return avail && avail < block + keep ? -1 : 1;
}
// The size from which an image has memory of its own: small, or big MiB while blocks are made ahead (within [small, block / 2]: a block holds two at least)
static inline uint64_t vkis_own_from(uint64_t small, uint64_t block, int ahead, double big_mib) {
    if (!ahead || !(big_mib > 0)) return small;
    double b = big_mib * 1048576.0;
    return b >= (double)(block / 2) ? block / 2 : b > (double)small ? (uint64_t)b : small;
}
#endif
