// The replay and encoder threads' priority (dm/gfx/vk_android/vka_nice.h; DM_VK_REPLAY_NICE, DM_VK_ENC_NICE): the default with and without DM_PERF_EXP, a set value, the range
#include <stdio.h>
#include "../../gfx/vk_android/vka_nice.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    CHECK(vka_nice_pick(VKA_NICE_UNSET, 0) == -8, "unset");
    CHECK(vka_nice_pick(VKA_NICE_UNSET, 1) == -12, "unset, experimental");
    for (int exp = 0; exp < 2; exp++) {
        for (int n = -20; n <= 19; n++) CHECK(vka_nice_pick(n, exp) == n, "set to %d (exp %d)", n, exp);   // (0 among them)
        CHECK(vka_nice_pick(-21, exp) == (exp ? -12 : -8), "below the range (exp %d)", exp);
        CHECK(vka_nice_pick(20, exp) == (exp ? -12 : -8), "above the range (exp %d)", exp);
    }
    printf("t_android_nice: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
