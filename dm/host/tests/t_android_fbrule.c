// The file-backed pools' rules (dm/gfx/vk_android/vka_fbrule.h; DM_MEM_FILEBACK_SHORT, DM_MEM_FILEBACK_AHEAD): pools that come and go are left in RAM once two in a row did, a pool
// that lives longer ends that, the bytes left have a cap and come back to zero, a release or a second Initialize forgets a pool; and the chunks of a block to read ahead
#include <stdio.h>
#include "../../gfx/vk_android/vka_fbrule.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define S 1000000000ull
#define MB (1ull << 20)

static vkfr r;
static uint64_t sum(void) { uint64_t b = 0; int n = 0; for (int i = 0; i < VKFR_N; i++) if (r.e[i].size) { n++; if (r.e[i].left) b += r.e[i].size; } CHECK(n == r.n, "count %d, table %d", r.n, n); return b; }

int main(void) {
    CHECK(vkfr_full(1, 2) && vkfr_full(10, 10) && !vkfr_full(4, 9) && !vkfr_full(0, 8) && !vkfr_full(0, 0), "full: half of the pages or more");

    // Mario Kart World's log: pairs of pools a load apart. The first pair is moved, the later ones are left
    uint64_t t = 26 * S;
    CHECK(!vkfr_add(&r, 0x1000000, 21 * MB, t) && !vkfr_add(&r, 0x4000000, 21 * MB, t + 1), "nothing learnt yet: moved");
    CHECK(vkfr_end(&r, 0x4000000, t + S) == 1 && !vkfr_add(&r, 0x8000000, 21 * MB, t + S), "one short pool is not enough");
    CHECK(vkfr_end(&r, 0x1000000, t + 2 * S) == 1 && r.streak == 2, "two short pools");
    CHECK(vkfr_add(&r, 0xc000000, 21 * MB, t + 3 * S) == 1 && vkfr_add(&r, 0x10000000, 54 * MB, t + 3 * S) == 1 && r.left_now == 75 * MB && sum() == r.left_now, "left in RAM from here on");
    CHECK(!vkfr_add(&r, 0x20000000, 60 * MB, t + 3 * S) && r.cap_n == 1 && r.left_now == 75 * MB, "over the cap: moved");
    CHECK(!vkfr_add(&r, 0x30000000, 129 * MB, t + 3 * S) && r.cap_n == 2, "larger than the cap: moved");
    CHECK(vkfr_end(&r, 0xc000000, t + 4 * S) == 1 && vkfr_end(&r, 0x10000000, t + 4 * S) == 1 && !r.left_now && r.short_n == 2 && r.short_b == 75 * MB && r.left_b == 75 * MB, "they ended young");
    CHECK(vkfr_end(&r, 0xc000000, t + 4 * S) == 0 && vkfr_end(&r, 0x77, t) == 0, "a pool not known");

    // one that lives longer: the streak ends, the next two are moved, then the rule is back. It counts once
    CHECK(vkfr_add(&r, 0xc000000, 21 * MB, t + 5 * S) == 1, "left");
    CHECK(vkfr_add(&r, 0x50000000, 16 * MB, t + 5 * S + VKFR_YOUNG_NS) == 0 && r.streak == 0 && r.late_n == 1, "a pool left in RAM lived longer");
    CHECK(vkfr_end(&r, 0xc000000, t + 200 * S) == 2 && r.late_n == 1 && !r.left_now, "its end teaches nothing");
    vkfr_release(&r, 0, UINTPTR_MAX); CHECK(!r.n && !sum(), "all released"); r.streak = 0;
    t += 300 * S;
    for (int i = 0; i < 2; i++) { CHECK(!vkfr_add(&r, 0x1000000, 21 * MB, t), "moved while it learns again (%d)", i); CHECK(vkfr_end(&r, 0x1000000, t + S) == 1, "young"); t += 2 * S; }
    CHECK(vkfr_add(&r, 0x1000000, 21 * MB, t) == 1, "learnt again");
    CHECK(vkfr_add(&r, 0x1800000, 21 * MB, t) == 1 && r.n == 1 && r.left_now == 21 * MB && sum() == 21 * MB, "a pool over an earlier one's range replaces it");
    vkfr_release(&r, 0x2000000, 0x2001000); CHECK(!r.n && !r.left_now, "a release inside it forgets it");
    // a clock that seems to step back is not an age
    CHECK(vkfr_add(&r, 0x1000000, MB, 100 * S) == 1 && vkfr_end(&r, 0x1000000, 1 * S) == 1, "no age before its time");

    // the table is full: moved, nothing kept
    memset(&r, 0, sizeof r); r.streak = 2;
    for (int i = 0; i < VKFR_N; i++) CHECK(vkfr_add(&r, 0x1000000 + (uintptr_t)i * 0x200000, MB, t) == 1, "slot %d", i);
    CHECK(!vkfr_add(&r, 0x70000000, MB, t) && r.n == VKFR_N && !vkfr_add(&r, 0x70000000, 0, t), "no slot");

    // the chunks to read ahead
    unsigned char v[VKFR_BLOCK]; uint32_t m;
    memset(v, 1, sizeof v); CHECK(vkfr_chunks(v, VKFR_BLOCK, &m) == 0 && m == 0, "all in RAM");
    v[0] = 0; v[31] = 0; v[32] = 2; v[511] = 0;   // (only bit 0 has a meaning)
    CHECK(vkfr_chunks(v, VKFR_BLOCK, &m) == (1u | 2u | 1u << 15) && m == 4, "chunks 0, 1 and 15: %u missing", m);
    CHECK(vkfr_chunks(v, 32, &m) == 1u && m == 2, "only the first pages asked");
    memset(v, 0, sizeof v); CHECK(vkfr_chunks(v, VKFR_BLOCK, &m) == 0xffff && m == VKFR_BLOCK && vkfr_chunks(v, 0, &m) == 0 && m == 0, "none in RAM; no pages");

    printf("t_android_fbrule: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
