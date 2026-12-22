// A profile's low-RAM keys (dm/games/README.md low_ram_place_part_mb, low_ram_img_cache_max_mb, low_ram_app_pool_mb): defaults the Vulkan replay takes only on a device of 12 GB or less, for a
// profile that sets them. One predicate for both (vka_tex.c vka_low_ram): the profile sets one of the keys and MemTotal is at most 12 GiB, the class vka_texlimit.h's
// reserve uses. DM_VK_LOW_RAM=0 turns them off and =1 applies them on any device (an A/B; a profile without the keys still gets none of them, only the part size and the upload staging every game takes on the 8 GB class, vklr_part_default, vklr_upload_batch_mb). They sit beside the texture cache's
// limit (vka_texlimit.h), not in it: the image cache's key is a ceiling on the limit that rule measures, applied after it (vklr_ceiling), so the rule's RAM, budget and memory
// pressure parts still act below it. DM_VK_IMG_LIMIT_MB and DM_VK_PLACE_PART_MB still replace what they replace. Free of Vulkan: the Mac's unit test
// (dm/host/tests/t_android_lowram.c) checks it
#ifndef VKA_LOWRAM_H
#define VKA_LOWRAM_H
#include <stdint.h>
#include "vka_texlimit.h"

#define VKLR_MEM_TOTAL_MAX (12 * 1024 * VKTL_MIB)   // the 12 GB class of vktl_reserve

// Whether the profile's low-RAM keys apply: has = the profile sets one of them; mem_total = MemTotal in bytes (0 = not known: they do not apply);
// force = DM_VK_LOW_RAM (-1 unset, 0 never, 1 on any device)
static inline int vklr_applies(int has, uint64_t mem_total, int force) {
    if (!has || !force) return 0;
    if (force > 0) return 1;
    return mem_total && mem_total <= VKLR_MEM_TOTAL_MAX;
}
// The image cache's limit under a ceiling (0 = none): the smaller of the two
static inline uint64_t vklr_ceiling(uint64_t limit, uint64_t ceiling) { return ceiling && limit > ceiling ? ceiling : limit; }

// The 8 GB class: MemTotal of 9 GiB or less (an 8 GB phone reports about 7.3 GiB). Below the 12 GB class on purpose: the 12 GB phones (MemTotal 11 GiB) keep the default they are
// measured with, and only the class where every placed MiB counts takes the smaller part size for every game
#define VKLR_SMALL_MAX (9 * 1024 * VKTL_MIB)
// Whether the 8 GB class's defaults apply: mem_total = MemTotal in bytes (0 = not known: they do not); force = DM_VK_LOW_RAM (-1 unset: by MemTotal, 0 never, 1 on any device)
static inline int vklr_small(uint64_t mem_total, int force) { return force > 0 || (force && mem_total && mem_total <= VKLR_SMALL_MAX); }
// The default of DM_VK_PLACE_PART_MB in MiB (vka_mem.c part_min): profile_mb = the profile's low_ram_place_part_mb where the keys apply (vka_low_ram_place_part_mb; 0 none), which wins;
// else 256 on the 8 GB class, for every game (mem_total = MemTotal in bytes, 0 = not known: 1024); force = DM_VK_LOW_RAM (-1 unset by MemTotal, 0 never, 1 on any device); else 1024.
// The size only decides which pools the GPU is given addresses in by parts (the pools of 256-1023 MiB here), not what they hold
#define VKLR_PART_MB 1024
#define VKLR_PART_MB_SMALL 256
static inline int vklr_part_default(int profile_mb, uint64_t mem_total, int force) {
    if (profile_mb) return profile_mb;
    return vklr_small(mem_total, force) ? VKLR_PART_MB_SMALL : VKLR_PART_MB;
}
// The defaults of the upload batches' staging in MiB (vka_dev.c "Upload batches"), for every game: DM_VK_UPLOAD_BATCH_MB 64 and DM_VK_UPLOAD_INFLIGHT_MB 256, halved to 32 and 128 on
// the 8 GB class (vklr_small: MemTotal 9 GiB or less, or DM_VK_LOW_RAM=1; =0 and MemTotal not known keep 64 and 256). Staging reached the 256 MiB cap while Mario Kart World loaded (m13-m14,
// measured on a 16 GB phone); on an 8 GB phone that peak lands in the same seconds as the first draws' render targets and the pipeline compiles, with no headroom left. Half of
// it still keeps four batches on the queue. The 12 GB phones keep what they are measured with. The switches replace these
#define VKLR_UPLOAD_BATCH_MB 64
#define VKLR_UPLOAD_BATCH_MB_SMALL 32
#define VKLR_UPLOAD_INFLIGHT_MB 256
#define VKLR_UPLOAD_INFLIGHT_MB_SMALL 128
static inline int vklr_upload_batch_mb(uint64_t mem_total, int force) { return vklr_small(mem_total, force) ? VKLR_UPLOAD_BATCH_MB_SMALL : VKLR_UPLOAD_BATCH_MB; }
static inline int vklr_upload_inflight_mb(uint64_t mem_total, int force) { return vklr_small(mem_total, force) ? VKLR_UPLOAD_INFLIGHT_MB_SMALL : VKLR_UPLOAD_INFLIGHT_MB; }
// The default of DM_VK_SPARSE_DENSE_MB in MiB (vka_tex.c dense_floor), for every game: 128, or 32 on the 8 GB class (vklr_small: MemTotal 9 GiB or less, or DM_VK_LOW_RAM=1; =0 and
// MemTotal not known keep 128). A sampled sparse texture whose format has no sparse residency (the block-compressed terrain arrays) becomes a dense image starting at the finest
// level whose chain takes at most this much, leaving the finer levels out; on Mario Kart World 1.8.0 at its mapped 3-12 %, cap 32 starts the 8192² ASTC 8x8 and BC6H arrays
// at levels 3 / 4 (26 MiB each instead of 94 at 128), about 305 MiB less image memory (measured by the level arithmetic, not on a phone) at the cost of blurrier terrain near
// the camera. The switch replaces this default
#define VKLR_SPARSE_DENSE_MB 128
#define VKLR_SPARSE_DENSE_MB_SMALL 32
static inline int vklr_sparse_dense_mb(uint64_t mem_total, int force) { return vklr_small(mem_total, force) ? VKLR_SPARSE_DENSE_MB_SMALL : VKLR_SPARSE_DENSE_MB; }

int vka_low_ram(void);                 // the predicate, decided once (vka_tex.c)
int vka_low_ram_place_part_mb(void);   // the profile's low_ram_place_part_mb where the keys apply, else 0
int vka_low_ram_app_pool_mb(void);     // the profile's low_ram_app_pool_mb where the keys apply, else 0 (hle_svc.c app_pool: read at the SDK's start, before Vulkan)
uint64_t vka_mem_total(void);          // MemTotal in bytes, read once whatever the profile (vka_tex.c; 0 = not known)
#endif
