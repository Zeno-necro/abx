// Image memory: small images share 64 MiB blocks instead of a VkDeviceMemory each (android/PORTING.md, NVN → Vulkan replay, Textures).
// Every image had a dedicated allocation of its own. Beside the placed pool segments (vka_mem.c) that runs into the device's maxMemoryAllocationCount: Mario Kart World's
// image allocations all failed from about 2,300 images on (beside 1,732 segments, "-2; 262 MiB in images", small images too), and Donkey Kong Bananza keeps about 7,200.
// The count problem is thousands of small images, so only an image under VKA_IMEM_MAX (4 MiB) whose memory requirements neither require nor prefer a dedicated allocation
// (VkMemoryDedicatedRequirements) takes space in a block of its memory type: exactly the 256-byte units its size needs, at its alignment, first fit (vka_extents.h). Larger
// images, the ones the driver wants dedicated, every image with DM_VK_IMGMEM=0, and an image whose block could not be allocated keep a dedicated allocation as before.
// Only optimal-tiling images live in the blocks, so bufferImageGranularity (which separates linear from optimal resources) does not apply between them.
// Memory overhead: block space no image uses is committed memory too (the "free in blocks" of the stats line), which matters to a game near the low-memory killer (Donkey Kong
// Bananza: 8.07 GB RSS, killed at about 9.2 GB); an earlier version rounded every image up to a power of two (a third more for mipped textures, up to half for 8-16 MiB ones).
// Lifetime: as before, an image's memory is given back in img_destroy, which runs once the GPU is done with the image (vka_after), after vkDestroyImage. A block with no image
// left is freed, except one empty block a memory type keeps for the next images. The 64 MiB vkAllocateMemory runs outside the lock (other threads' allocations and frees go on).
// Large never-written GPU-content images instead alias one zeroed allocation per create info (vka_imem_bind_zero; vka_tex.c "Zero-shared images"; stand-in images in a table of their own)
#if defined(__ANDROID__)
#include "vka.h"
#include "vka_extents.h"
#include "vka_zshare.h"
#include "vka_imspare.h"
#include <stdlib.h>
#include <sys/resource.h>

#define UNIT 256ull
#define BLOCK (64ull << 20)
#define VKA_IMEM_MAX (4ull << 20)            // images of at least 4 MiB keep their own allocation (DM_VK_IMGMEM_BIG: of at least that)
typedef struct iblock { struct iblock *next; VkDeviceMemory dm; uint32_t type; int ahead; vke_list free; } iblock;   // ahead: made by the helper below, no image in it yet
static iblock *g_blocks[VK_MAX_MEMORY_TYPES];
static pthread_mutex_t g_imu = PTHREAD_MUTEX_INITIALIZER;
// Stats (under g_imu): blocks, images in blocks (count, units' bytes, the images' own sizes), dedicated allocations (count, bytes), blocks freed, block allocations that failed
static struct { uint64_t blocks, runs, run_bytes, req_bytes, ded, ded_bytes, freed, fail; } S;

// ---------- Blocks made ahead ----------
// DM_VK_IMG_SPARE (live; default DM_PERF_EXP, 0): a block of 64 MiB is allocated by a helper thread (vk-imgspare) when no block of the memory type has SPARE_LOW free any more,
// instead of by the thread that records the frame when an image no longer fits. The kernel zeroes a GPU allocation's pages before it hands them out, so the call takes time by its size:
// Mario Kart World on an Adreno 640 phone spent 18 ms of this thread's CPU on frames with one new image and nothing uploaded, and new images often cost far more than their
// uploads ("new images 5, 29.0 ms" with 0.0 MB; "3, 35.0 ms" on the AYN Thor). Which part of that is the allocation the log line below says. The spare block goes to the end of the list, so it is used when no other block has room (first fit as before). Its cost is up to 64 MiB taken before
// they are needed: none is made while MemAvailable would fall under SPARE_KEEP. Off for the run when the allocation fails or takes under 1 ms (nothing to gain)
// DM_VK_IMGMEM_BIG=<MiB> (live; default 0 = off, by hand only, 16 is a fair value: the cache gets such an image's RAM back only with its whole block; 32 at most): with blocks made ahead, images from 4 MiB up to that size take room in a block when one has it, instead
// of an allocation each on the recording thread. One that finds no room gets its own as before, never a new block. Off for the run when an allocation of their own takes under 0.3 ms here
#define SPARE_LOW (16ull << 20)
#define SPARE_KEEP (192ull << 20)   // MemAvailable left after the block
static struct {   // under g_imu
    vkis_time ahead, own, ded;   // allocations: blocks by the helper, blocks by a thread that needed one, memory of its own for an image of 4 MiB or more
    uint64_t used, nomem, big, tell, retry; int off, bigoff, up, want; uint32_t type;
} SP = {.tell = 1};
static pthread_cond_t g_spcv = PTHREAD_COND_INITIALIZER;
static double big_mib(void) { return VKA_ENVF("DM_VK_IMGMEM_BIG", 0.0); }
static int spare_on(void) { return VKA_ENV("DM_VK_IMG_SPARE", VKA_ENV("DM_PERF_EXP", 0)) != 0; }
static uint64_t spare_low(void) { double b = big_mib() * 1048576.0; return b > (double)SPARE_LOW ? (b < (double)(BLOCK / 2) ? (uint64_t)b : BLOCK / 2) : SPARE_LOW; }   // room for the largest image that may ask
static uint64_t spare_room(uint32_t type) {   // the most free bytes in one block of the type (caller holds g_imu)
    uint64_t m = 0; for (iblock *b = g_blocks[type]; b; b = b->next) { uint64_t f = (uint64_t)(b->free.units - b->free.used) * UNIT; if (f > m) m = f; }
    return m;
}
static void *spare_main(void *a) {
    (void)a; pthread_setname_np(pthread_self(), "vk-imgspare"); vka_fp_host("vk-imgspare");
    setpriority(PRIO_PROCESS, 0, 5); vka_compiler_place(0);   // (it inherits its creator's nice and cores otherwise: the replay's, so a block was zeroed on the core that records the frame)
    pthread_mutex_lock(&g_imu);
    for (;;) {
        while (!SP.want) pthread_cond_wait(&g_spcv, &g_imu);
        uint32_t type = SP.type; uint64_t room = spare_room(type);
        pthread_mutex_unlock(&g_imu);
        int go = vkis_make(room, spare_low(), BLOCK, vka_mem_avail_mb() << 20, SPARE_KEEP), ok = 0; uint64_t ns = 0;
        iblock *nb = go > 0 ? calloc(1, sizeof *nb) : NULL;
        if (nb) {
            VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = BLOCK, .memoryTypeIndex = type};
            uint64_t t0 = now_ns();
            ok = vke_init(&nb->free, (uint32_t)(BLOCK / UNIT)) && !vk.vkAllocateMemory(V.dev, &ai, NULL, &nb->dm);
            ns = now_ns() - t0;
        }
        int failed = 0, quick = 0;
        pthread_mutex_lock(&g_imu);
        if (ok) {
            nb->type = type; nb->ahead = 1; iblock **p = &g_blocks[type]; while (*p) p = &(*p)->next;
            *p = nb; nb = NULL; S.blocks++; vkis_add(&SP.ahead, ns);
            if (vkis_quick(&SP.ahead, 4, 1.0)) SP.off = quick = 1;
        } else if (go > 0) SP.off = failed = 1;
        else if (go < 0) { SP.nomem++; SP.retry = now_ns() + 2000000000ull; }   // (little RAM: asked again in 2 s at the earliest)
        SP.want = 0;
        pthread_mutex_unlock(&g_imu);
        if (nb) { vke_fini(&nb->free); free(nb); }
        if (failed) VLOG("image memory ahead (DM_VK_IMG_SPARE): a block of 64 MiB was not allocated, off for this run");
        if (quick) VLOG("image memory ahead (DM_VK_IMG_SPARE): a block of 64 MiB takes under 1 ms here, nothing to gain, off for this run");
        pthread_mutex_lock(&g_imu);
    }
    return NULL;
}
// After an image took room in a block of the type, or found none (caller holds g_imu)
static void spare_ask(uint32_t type) {
    if (SP.off || SP.want || type >= VK_MAX_MEMORY_TYPES || !spare_on() || !VKA_ENV("DM_VK_IMGMEM", 1) || BLOCK > V.max_alloc || spare_room(type) >= spare_low() || now_ns() < SP.retry) return;
    if (!SP.up) { pthread_t th; if (pthread_create(&th, NULL, spare_main, NULL)) { SP.off = 1; return; } pthread_detach(th); SP.up = 1; }
    SP.type = type; SP.want = 1; pthread_cond_signal(&g_spcv);
}
static void spare_line(void) {   // the log line, each time what it counts has doubled
    char b[640]; b[0] = 0;
    if (!spare_on()) return;
    pthread_mutex_lock(&g_imu);
    uint64_t ev = SP.used + SP.own.n + SP.big;
    if (ev >= SP.tell) { SP.tell = 2 * ev;
        snprintf(b, sizeof b, "image memory ahead: %llu blocks of 64 MiB made by the helper thread (%.1f ms each, %.1f at most), %llu used; %llu made where they were needed (%.1f ms, %.1f at most), %llu times too little RAM; "
                              "images of 4 MiB and more: %llu in blocks (DM_VK_IMGMEM_BIG), %llu with memory of their own (%.1f ms, %.1f at most)",
                 (unsigned long long)SP.ahead.n, vkis_ms(&SP.ahead), (double)SP.ahead.most / 1e6, (unsigned long long)SP.used, (unsigned long long)SP.own.n, vkis_ms(&SP.own), (double)SP.own.most / 1e6,
                 (unsigned long long)SP.nomem, (unsigned long long)SP.big, (unsigned long long)SP.ded.n, vkis_ms(&SP.ded), (double)SP.ded.most / 1e6); }
    pthread_mutex_unlock(&g_imu);
    if (b[0]) VLOG("%s", b);
}
static int spare_up(void) { pthread_mutex_lock(&g_imu); int r = SP.up && !SP.off && !SP.bigoff; pthread_mutex_unlock(&g_imu); return r && spare_on(); }

// Shared memory for the image (it fits a block): 1, or 0 (a dedicated allocation)
static int sharable(VkImage img, uint32_t type, const VkMemoryRequirements *mr) {
    if (mr->size >= VKA_IMEM_MAX && big_mib() > 0 && !spare_on()) { static int said; if (!said++) VLOG("DM_VK_IMGMEM_BIG does nothing without DM_VK_IMG_SPARE=1"); }
    if (!VKA_ENV("DM_VK_IMGMEM", 1) || (mr->size >= VKA_IMEM_MAX && mr->size >= vkis_own_from(VKA_IMEM_MAX, BLOCK, spare_up(), big_mib())) || mr->alignment > VKA_IMEM_MAX || type >= VK_MAX_MEMORY_TYPES || BLOCK > V.max_alloc
        || !vk.vkGetImageMemoryRequirements2) return 0;
    VkMemoryDedicatedRequirements dr = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 r2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &dr};
    VkImageMemoryRequirementsInfo2 ri = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, NULL, img};
    vk.vkGetImageMemoryRequirements2(V.dev, &ri, &r2);
    return !dr.prefersDedicatedAllocation && !dr.requiresDedicatedAllocation;
}
static VkResult dedicated(VkImage img, uint32_t type, const VkMemoryRequirements *mr, vka_imem *m) {   // as before: one allocation for the image
    VkMemoryDedicatedAllocateInfo dai = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = img};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &dai, .allocationSize = mr->size, .memoryTypeIndex = type};
    VkResult r; uint64_t t0 = now_ns();
    if ((r = vk.vkAllocateMemory(V.dev, &ai, NULL, &m->dm))) { m->dm = VK_NULL_HANDLE; return r; }
    if ((r = vk.vkBindImageMemory(V.dev, img, m->dm, 0))) { vk.vkFreeMemory(V.dev, m->dm, NULL); m->dm = VK_NULL_HANDLE; return r; }
    uint64_t ns = now_ns() - t0; int quick = 0;
    m->size = mr->size;
    pthread_mutex_lock(&g_imu); S.ded++; S.ded_bytes += mr->size;
    if (mr->size >= VKA_IMEM_MAX) { vkis_add(&SP.ded, ns); if (!SP.bigoff && vkis_quick(&SP.ded, 16, 0.3)) SP.bigoff = quick = 1; }
    pthread_mutex_unlock(&g_imu);
    if (quick && spare_on() && big_mib() > 0) VLOG("images of 4 MiB and more in blocks (DM_VK_IMGMEM_BIG): memory of their own takes under 0.3 ms here, nothing to gain, off for this run");
    return VK_SUCCESS;
}
static int take(iblock *b, uint32_t n, uint32_t al, const VkMemoryRequirements *mr, vka_imem *m) {   // n units of b (caller holds g_imu): 1, or 0 when they do not fit
    int64_t u = vke_alloc(&b->free, n, al);
    if (u < 0) return 0;
    if (b->ahead) { b->ahead = 0; SP.used++; }
    S.runs++; S.run_bytes += n * UNIT; S.req_bytes += mr->size;
    m->dm = b->dm; m->off = (uint64_t)u * UNIT; m->blk = b; m->units = n; m->size = mr->size;
    return 1;
}

// The image's memory (type: the memory type the caller picked from mr's memoryTypeBits): space in a block, or a dedicated allocation as before; bound to the image.
// VK_SUCCESS, or the Vulkan error with nothing allocated
VkResult vka_imem_bind(VkImage img, uint32_t type, const VkMemoryRequirements *mr, vka_imem *m) {
    memset(m, 0, sizeof *m);
    if (!sharable(img, type, mr)) return dedicated(img, type, mr, m);
    uint32_t n = (uint32_t)((mr->size + UNIT - 1) / UNIT), al = mr->alignment > UNIT ? (uint32_t)(mr->alignment / UNIT) : 1;
    if (al & (al - 1)) return dedicated(img, type, mr, m);   // (Vulkan alignments are powers of two)
    pthread_mutex_lock(&g_imu);
    int got = 0;
    for (iblock *b = g_blocks[type]; b && !got; b = b->next) got = take(b, n, al, mr, m);
    int big = mr->size >= VKA_IMEM_MAX;
    if (got && big) SP.big++;
    if (got || big) spare_ask(type);   // (a small image with no room makes the block itself, below, and asks at the next one)
    pthread_mutex_unlock(&g_imu);
    if (!got && big) return dedicated(img, type, mr, m);   // (DM_VK_IMGMEM_BIG: room that is there only)
    if (!got) {   // a new block, allocated without the lock; another thread may have added one meanwhile, which is tried first
        iblock *nb = calloc(1, sizeof *nb);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = BLOCK, .memoryTypeIndex = type};
        uint64_t t0 = now_ns();
        int ok = nb && vke_init(&nb->free, (uint32_t)(BLOCK / UNIT)) && !vk.vkAllocateMemory(V.dev, &ai, NULL, &nb->dm);
        uint64_t ns = now_ns() - t0;
        if (nb && !ok) nb->dm = VK_NULL_HANDLE;
        pthread_mutex_lock(&g_imu);
        if (ok) vkis_add(&SP.own, ns);
        for (iblock *b = g_blocks[type]; b && !got; b = b->next) got = take(b, n, al, mr, m);
        if (!got && ok) { nb->type = type; nb->next = g_blocks[type]; g_blocks[type] = nb; S.blocks++; got = take(nb, n, al, mr, m); nb = NULL; }
        if (!ok) S.fail++;
        pthread_mutex_unlock(&g_imu);
        if (nb) { if (nb->dm) vk.vkFreeMemory(V.dev, nb->dm, NULL); vke_fini(&nb->free); free(nb); }   // not needed (another thread's block had room) or not allocated
        if (!got) return dedicated(img, type, mr, m);   // the block could not be allocated: this image as before
    }
    VkResult r;
    if ((r = vk.vkBindImageMemory(V.dev, img, m->dm, m->off))) { vka_imem_free(m); return r; }
    spare_line();
    return VK_SUCCESS;
}

// Zero-shared memory (vka_zshare.h; vka_tex.c "Zero-shared images"): the image is bound at offset 0 of the allocation its key names, made (size mr->size, type) at the key's
// first image. *fresh: 1 when this call made it (the caller counts its bytes once). VK_SUCCESS, or the Vulkan error with nothing bound (the caller binds the image as before).
// An image the driver requires a dedicated allocation for is refused (VK_ERROR_FEATURE_NOT_PRESENT): a dedicated allocation names one image.
// stand: a stand-in image's (vka_tex.c "Stand-in images"): the same sharing in a table of its own (ZS, m->z 2), so the stats tell the two apart
static vkz_tab Z, ZS;
VkResult vka_imem_bind_zero(VkImage img, uint32_t type, const VkMemoryRequirements *mr, const void *key, uint32_t klen, vka_imem *m, int *fresh, int stand, int *pre) {
    vkz_tab *zt = stand ? &ZS : &Z;
    memset(m, 0, sizeof *m); *fresh = 0; if (pre) *pre = 0;
    if (klen > VKZ_KEY) return VK_ERROR_FEATURE_NOT_PRESENT;
    if (vk.vkGetImageMemoryRequirements2) {
        VkMemoryDedicatedRequirements dr = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
        VkMemoryRequirements2 r2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &dr};
        VkImageMemoryRequirementsInfo2 ri = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, NULL, img};
        vk.vkGetImageMemoryRequirements2(V.dev, &ri, &r2);
        if (dr.requiresDedicatedAllocation) return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    pthread_mutex_lock(&g_imu);
    int i = vkz_ref(zt, key, klen);
    VkDeviceMemory dm = i >= 0 ? (VkDeviceMemory)(uintptr_t)zt->e[i].h : VK_NULL_HANDLE;
    pthread_mutex_unlock(&g_imu);
    VkResult r;
    if (i < 0) {   // the key's first image: its allocation (callers hold vka_tex.c's table lock, so no other image of the key comes meanwhile)
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr->size, .memoryTypeIndex = type};
        // A stand-in image ("Stand-in images", vka_tex.c): its ASTC 12x12 void-extent blocks are constant, (0, 0, 0, 1) without alpha or (0, 0, 0, 0) with it
        // (vkz_fmt_alpha of its real format), and every image of the key shares them. The allocation is mapped and filled once here instead of by a fill copy on
        // each image's first use (an ASTC image cannot be cleared, and one fill per shape is copied to every stand-in of it instead of a command buffer each: hundreds a
        // second on Mario Kart World). Not host-visible and coherent (or the map failed): zeroed memory with the fill left to the first use (vka_tex.c stand_fill_ok 0)
        int pre_ = 0;
        if (stand && mr->size && (mr->size & 15) == 0 && mr->size <= V.max_alloc) {
            VkPhysicalDeviceMemoryProperties mp; vk.vkGetPhysicalDeviceMemoryProperties(V.pd, &mp);
            if (type < mp.memoryTypeCount && (~mp.memoryTypes[type].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) == 0) {
                void *p = NULL; uint64_t alpha = 0; memcpy(&alpha, (const uint8_t *)key + klen - sizeof alpha, sizeof alpha);   // (the key's last word: vkz_fmt_alpha)
                if (!vk.vkAllocateMemory(V.dev, &ai, NULL, &dm) && !vk.vkMapMemory(V.dev, dm, 0, VK_WHOLE_SIZE, 0, &p) && p) {
                    uint8_t blk[16]; vkz_astc_const(blk, 0, 0, 0, alpha ? 0 : 0xFFFF);
                    for (size_t k = 0; k < mr->size; k += 16) memcpy((uint8_t *)p + k, blk, 16);
                    vk.vkUnmapMemory(V.dev, dm);
                    pre_ = 1;
                } else if (dm) { vk.vkFreeMemory(V.dev, dm, NULL); dm = VK_NULL_HANDLE; }
            }
        }
        if (!pre_ && (r = vk.vkAllocateMemory(V.dev, &ai, NULL, &dm))) return r;
        if ((r = vk.vkBindImageMemory(V.dev, img, dm, 0))) { vk.vkFreeMemory(V.dev, dm, NULL); return r; }
        pthread_mutex_lock(&g_imu); int k = vkz_add(zt, key, klen, (uint64_t)(uintptr_t)dm, mr->size); pthread_mutex_unlock(&g_imu);
        if (k < 0) { m->dm = dm; return VK_SUCCESS; }   // no room in the table: the allocation is this image's own (size 0: freed outside the stats)
        *fresh = 1; if (pre) *pre = pre_;
    } else if ((r = vk.vkBindImageMemory(V.dev, img, dm, 0))) {
        pthread_mutex_lock(&g_imu); vkz_unref(zt, (uint64_t)(uintptr_t)dm); pthread_mutex_unlock(&g_imu);   // (not the last: the entry's other images hold it)
        return r;
    }
    m->dm = dm; m->size = mr->size; m->z = stand ? 2 : 1;
    return VK_SUCCESS;
}
uint64_t vka_imem_zbytes(void) { uint64_t b, s; pthread_mutex_lock(&g_imu); vkz_stats(&Z, NULL, NULL, &b, NULL); vkz_stats(&ZS, NULL, NULL, &s, NULL); pthread_mutex_unlock(&g_imu); return b + s; }
uint64_t vka_imem_zbytes_nolock(void) { uint64_t b = 0; for (int i = 0; i < Z.n; i++) b += Z.e[i].size; for (int i = 0; i < ZS.n; i++) b += ZS.e[i].size; return b; }   // (a log line's value, read without the lock)
void vka_imem_zowned(int stand) { pthread_mutex_lock(&g_imu); vkz_note_own(stand ? &ZS : &Z); pthread_mutex_unlock(&g_imu); }
void vka_imem_sstats(uint64_t *images, uint64_t *allocs, uint64_t *bytes, uint64_t *owned) {
    pthread_mutex_lock(&g_imu); vkz_stats(&ZS, images, allocs, bytes, NULL); if (owned) *owned = ZS.owned; pthread_mutex_unlock(&g_imu);
}

// The memory back (after vkDestroyImage of the image bound to it, once the GPU is done with it)
void vka_imem_free(vka_imem *m) {
    if (!m->dm) return;
    if (m->z) {   // a zero-shared allocation: freed with its last image (2: a stand-in's, ZS)
        pthread_mutex_lock(&g_imu); int last = vkz_unref(m->z == 2 ? &ZS : &Z, (uint64_t)(uintptr_t)m->dm); pthread_mutex_unlock(&g_imu);
        if (last < 0) VRED_ONCE("zero-shared image memory given back twice or never taken (left as it is)");
        if (last == 1) vk.vkFreeMemory(V.dev, m->dm, NULL);
        memset(m, 0, sizeof *m); return;
    }
    if (!m->blk) {
        vk.vkFreeMemory(V.dev, m->dm, NULL);
        if (m->size) { pthread_mutex_lock(&g_imu); S.ded--; S.ded_bytes -= m->size; pthread_mutex_unlock(&g_imu); }   // (size 0: an allocation made elsewhere, vka_framegen.c)
        memset(m, 0, sizeof *m); return;
    }
    iblock *b = m->blk, *gone = NULL;
    pthread_mutex_lock(&g_imu);
    int fr = vke_free(&b->free, (uint32_t)(m->off / UNIT), m->units);
    if (fr == -2) VRED_ONCE("image memory block: units %llu+%u given back twice or never given (left as they are)", (unsigned long long)(m->off / UNIT), m->units);
    else if (fr) { VRED_ONCE("image memory block: free extent list not grown, %u units lost to reuse until the block empties", m->units); b->free.used -= m->units; }   // still counted free: the block can be released
    if (fr != -2) { S.runs--; S.run_bytes -= m->units * UNIT; S.req_bytes -= m->size; }   // a bad free was never a run
    if (vke_empty(&b->free)) {   // freed unless it is the memory type's only empty block
        int empties = 0; for (iblock *x = g_blocks[b->type]; x; x = x->next) empties += vke_empty(&x->free);
        if (empties > 1) {
            for (iblock **p = &g_blocks[b->type]; *p; p = &(*p)->next) if (*p == b) { *p = b->next; break; }
            gone = b; S.blocks--; S.freed++;
        }
    }
    pthread_mutex_unlock(&g_imu);
    if (gone) { vk.vkFreeMemory(V.dev, gone->dm, NULL); vke_fini(&gone->free); free(gone); }
    memset(m, 0, sizeof *m);
}

// For the stats line: the blocks, the bytes the images in them take, what rounding to units and the blocks' free space leave unused, the dedicated allocations
void vka_imem_stats(char *o, size_t n) {
    pthread_mutex_lock(&g_imu);
    snprintf(o, n, "image memory: %llu blocks (%.0f MiB, %llu freed), used %.1f MiB by %llu images (wasted %.2f MiB rounding to units, %.1f MiB free in blocks), %llu dedicated (%.0f MiB)",
             (unsigned long long)S.blocks, S.blocks * (double)BLOCK / 1048576.0, (unsigned long long)S.freed, S.req_bytes / 1048576.0, (unsigned long long)S.runs,
             (S.run_bytes - S.req_bytes) / 1048576.0, (S.blocks * (double)BLOCK - S.run_bytes) / 1048576.0, (unsigned long long)S.ded, S.ded_bytes / 1048576.0);
    if (S.fail) { size_t l = strlen(o); snprintf(o + l, n - l, "; %llu block allocations failed (those images dedicated)", (unsigned long long)S.fail); }
    if (Z.made) { uint64_t zi, za, zb, zs; vkz_stats(&Z, &zi, &za, &zb, &zs); size_t l = strlen(o);
        snprintf(o + l, n - l, "; zero-shared: %llu images in %llu allocations (%.0f MiB, %.0f MiB saved), %llu made their own", (unsigned long long)zi, (unsigned long long)za, zb / 1048576.0, zs / 1048576.0, (unsigned long long)Z.owned); }
    pthread_mutex_unlock(&g_imu);
}
uint64_t vka_imem_allocations(void) { pthread_mutex_lock(&g_imu); uint64_t c = S.blocks + S.ded + (uint64_t)Z.n + (uint64_t)ZS.n; pthread_mutex_unlock(&g_imu); return c; }
#endif
