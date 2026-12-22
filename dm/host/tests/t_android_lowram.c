// A profile's low-RAM keys (dm/gfx/vk_android/vka_lowram.h): they apply only for a profile that sets them and a MemTotal of 12 GiB or less (the texture cache's 12 GB
// class, vka_texlimit.h), not when MemTotal is unknown; DM_VK_LOW_RAM=0 turns them off and =1 applies them on any device, never for a profile without them; the image
// cache's ceiling only lowers the measured limit; the part size of placed pools (vklr_part_default) is the profile's where its keys apply, else 256 for every game at MemTotal
// 9 GiB or less (or DM_VK_LOW_RAM=1; =0 and MemTotal unknown keep 1024), else 1024; the upload batches' staging (vklr_upload_batch_mb, vklr_upload_inflight_mb) is 32 / 128 MiB
// on the same class, else 64 / 256
#include <stdio.h>
#include "../../gfx/vk_android/vka_lowram.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define MIB VKTL_MIB
#define GIB (1024 * MIB)

int main(void) {
    vktl_cfg fix = vktl_cfg_default(), off = vktl_cfg_default(); off.psi = 0;   // DM_VK_IMG_PSI=0: the build before the pressure rule
    // The threshold is the texture cache's 12 GB class: the reserve is an eighth there while the system stalls on memory (vka_texlimit.h vktl_reserve)
    CHECK(VKLR_MEM_TOTAL_MAX == 12 * GIB, "threshold %llu", (unsigned long long)VKLR_MEM_TOTAL_MAX);
    CHECK(vktl_reserve(VKLR_MEM_TOTAL_MAX, &fix, 1) == VKLR_MEM_TOTAL_MAX / 8 && vktl_reserve(VKLR_MEM_TOTAL_MAX + 4096, &fix, 1) != (VKLR_MEM_TOTAL_MAX + 4096) / 8, "same class as vktl_reserve");
    // Unset DM_VK_LOW_RAM: by MemTotal
    CHECK(vklr_applies(1, 11265 * MIB, -1), "an 11 GiB device (AYN Thor)");
    CHECK(vklr_applies(1, 12 * GIB, -1), "exactly 12 GiB");
    CHECK(!vklr_applies(1, 12 * GIB + 4096, -1), "just over 12 GiB");
    CHECK(!vklr_applies(1, 15433 * MIB, -1), "a 16 GB device (OnePlus Pad 3)");
    CHECK(!vklr_applies(1, 0, -1), "MemTotal not known");
    CHECK(!vklr_applies(0, 8 * GIB, -1), "a profile without the keys");
    // DM_VK_LOW_RAM
    CHECK(!vklr_applies(1, 8 * GIB, 0), "=0 on a small device");
    CHECK(vklr_applies(1, 15433 * MIB, 1), "=1 on a 16 GB device");
    CHECK(vklr_applies(1, 0, 1), "=1 with MemTotal not known");
    CHECK(!vklr_applies(0, 8 * GIB, 1), "=1 for a profile without the keys");
    // A profile with only low_ram_app_pool_mb has the keys (vka_tex.c vka_low_ram: has counts all three); the same predicate decides it (hle_svc.c app_pool)
    CHECK(vklr_applies(1, 11265 * MIB, -1) && !vklr_applies(1, 15433 * MIB, -1) && vklr_applies(1, 15433 * MIB, 1), "the application pool key on 11 GiB, 16 GB, 16 GB with =1");
    // The ceiling
    CHECK(vklr_ceiling(4300 * MIB, 1024 * MIB) == 1024 * MIB, "a measured limit above the ceiling");
    CHECK(vklr_ceiling(700 * MIB, 1024 * MIB) == 700 * MIB, "a measured limit below it (memory pressure) stays");
    CHECK(vklr_ceiling(4300 * MIB, 0) == 4300 * MIB, "no ceiling");
    // With the measured rule: a Thor-like 11 GiB device, 4 GiB available, 1.4 GiB of images; under pressure the rule goes below the ceiling
    vktl_in in = {.mem_total = 11265 * MIB, .mem_avail = 4 * GIB, .img_bytes = 1400 * MIB, .psi_some10 = -1};
    CHECK(vklr_ceiling(vktl_limit(&in, &fix, 0), 1024 * MIB) == 1024 * MIB, "the ceiling holds over the measured %llu MiB", (unsigned long long)(vktl_limit(&in, &fix, 0) >> 20));
    in.img_bytes = 900 * MIB; in.ws_bytes = 700 * MIB; in.psi_some10 = 30.0;
    CHECK(vklr_ceiling(vktl_limit(&in, &fix, 1), 1024 * MIB) == 900 * MIB - (900 * MIB - 700 * MIB) / VKTL_PSI_STEP, "pressure gives back an eighth of what is not the working set, under the ceiling");
    CHECK(vklr_ceiling(vktl_limit(&in, &off, 1), 1024 * MIB) == 1024 * MIB, "with the pressure term off the measured rule is upstream's, and the ceiling holds it");
    // The part size of placed pools (vka_mem.c part_min): the 8 GB class takes 256 for every game, below the 12 GB class so the 11 GiB phones keep what they are measured with
    CHECK(VKLR_SMALL_MAX == 9 * GIB && VKLR_SMALL_MAX < VKLR_MEM_TOTAL_MAX, "8 GB class %llu", (unsigned long long)VKLR_SMALL_MAX);
    CHECK(vklr_part_default(0, 7480 * MIB, -1) == 256, "an 8 GB device (MemTotal about 7.3 GiB)");
    CHECK(vklr_part_default(0, 9 * GIB, -1) == 256, "exactly 9 GiB");
    CHECK(vklr_part_default(0, 9 * GIB + 4096, -1) == 1024, "just over 9 GiB");
    CHECK(vklr_part_default(0, 11265 * MIB, -1) == 1024, "an 11 GiB device (AYN Thor) keeps 1024");
    CHECK(vklr_part_default(0, 15433 * MIB, -1) == 1024, "a 16 GB device keeps 1024");
    CHECK(vklr_part_default(0, 0, -1) == 1024, "MemTotal not known keeps 1024");
    CHECK(vklr_part_default(0, 7480 * MIB, 0) == 1024, "DM_VK_LOW_RAM=0 on an 8 GB device keeps 1024");
    CHECK(vklr_part_default(0, 15433 * MIB, 1) == 256 && vklr_part_default(0, 0, 1) == 256, "DM_VK_LOW_RAM=1 on a 16 GB device and with MemTotal not known");
    CHECK(vklr_part_default(256, 11265 * MIB, -1) == 256 && vklr_part_default(512, 7480 * MIB, -1) == 512 && vklr_part_default(128, 15433 * MIB, 1) == 128, "the profile's size wins");
    // The upload batches' staging (vka_dev.c): 64 / 256 MiB, 32 / 128 on the 8 GB class for every game, by the same class and DM_VK_LOW_RAM as the part size
    CHECK(vklr_upload_batch_mb(7480 * MIB, -1) == 32 && vklr_upload_inflight_mb(7480 * MIB, -1) == 128, "an 8 GB device takes 32 / 128");
    CHECK(vklr_upload_batch_mb(9 * GIB, -1) == 32 && vklr_upload_inflight_mb(9 * GIB, -1) == 128, "exactly 9 GiB takes 32 / 128");
    CHECK(vklr_upload_batch_mb(9 * GIB + 4096, -1) == 64 && vklr_upload_inflight_mb(9 * GIB + 4096, -1) == 256, "just over 9 GiB keeps 64 / 256");
    CHECK(vklr_upload_batch_mb(11265 * MIB, -1) == 64 && vklr_upload_inflight_mb(11265 * MIB, -1) == 256, "an 11 GiB device (AYN Thor) keeps 64 / 256");
    CHECK(vklr_upload_batch_mb(0, -1) == 64 && vklr_upload_inflight_mb(0, -1) == 256, "MemTotal not known keeps 64 / 256");
    CHECK(vklr_upload_batch_mb(7480 * MIB, 0) == 64 && vklr_upload_inflight_mb(7480 * MIB, 0) == 256, "DM_VK_LOW_RAM=0 on an 8 GB device keeps 64 / 256");
    CHECK(vklr_upload_batch_mb(15433 * MIB, 1) == 32 && vklr_upload_inflight_mb(0, 1) == 128, "DM_VK_LOW_RAM=1 on a 16 GB device and with MemTotal not known");
    CHECK(VKLR_UPLOAD_BATCH_MB_SMALL < VKLR_UPLOAD_INFLIGHT_MB_SMALL, "a batch is less than the staging in flight, so more than one batch stays on the queue");
    // The sparse dense cap (vka_tex.c dense_floor): 32 MiB on the same 8 GB class, else 128, DM_VK_LOW_RAM overrides like the other two rules
    CHECK(VKLR_SPARSE_DENSE_MB_SMALL == 32 && VKLR_SPARSE_DENSE_MB == 128, "the cap defaults");
    CHECK(vklr_sparse_dense_mb(7480 * MIB, -1) == 32 && vklr_sparse_dense_mb(9 * GIB, -1) == 32, "an 8 GB device and exactly 9 GiB take 32");
    CHECK(vklr_sparse_dense_mb(9 * GIB + 4096, -1) == 128 && vklr_sparse_dense_mb(11265 * MIB, -1) == 128 && vklr_sparse_dense_mb(0, -1) == 128, "over 9 GiB and MemTotal not known keep 128");
    CHECK(vklr_sparse_dense_mb(7480 * MIB, 0) == 128 && vklr_sparse_dense_mb(15433 * MIB, 1) == 32, "DM_VK_LOW_RAM=0 / =1 override the class");
    for (uint64_t t = 0; t <= 16 * GIB; t += 512 * MIB) for (int f = -1; f <= 1; f++)
        CHECK(vklr_small(t, f) == (vklr_part_default(0, t, f) == VKLR_PART_MB_SMALL) && vklr_small(t, f) == (vklr_upload_batch_mb(t, f) == VKLR_UPLOAD_BATCH_MB_SMALL) &&
              vklr_small(t, f) == (vklr_sparse_dense_mb(t, f) == VKLR_SPARSE_DENSE_MB_SMALL),
              "one class for the part size, the staging and the sparse dense cap (MemTotal %llu MiB, force %d)", (unsigned long long)(t >> 20), f);
    CHECK(VKLR_PART_MB_SMALL <= 256, "no larger than the join cap (DM_VK_PLACE_JOIN_MB, 256), so a run across every part of the smallest pool placed by parts can be joined");
    if (!fails) printf("t_android_lowram: ok\n");
    return fails != 0;
}
