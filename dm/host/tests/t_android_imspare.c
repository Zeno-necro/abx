// Image memory made ahead of its use (dm/gfx/vk_android/vka_imspare.h; DM_VK_IMG_SPARE, DM_VK_IMGMEM_BIG): when a block is made, which images take room in one, the times
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_imspare.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define MIB (1ull << 20)

int main(void) {
    CHECK(vkis_make(16 * MIB, 16 * MIB, 64 * MIB, 0, 192 * MIB) == 0, "room enough");
    CHECK(vkis_make(16 * MIB - 256, 16 * MIB, 64 * MIB, 1000 * MIB, 192 * MIB) == 1, "low on room");
    CHECK(vkis_make(0, 16 * MIB, 64 * MIB, 0, 192 * MIB) == 1, "MemAvailable not known");
    CHECK(vkis_make(0, 16 * MIB, 64 * MIB, 256 * MIB, 192 * MIB) == 1, "just enough RAM");
    CHECK(vkis_make(0, 16 * MIB, 64 * MIB, 255 * MIB, 192 * MIB) == -1, "too little RAM");

    CHECK(vkis_own_from(4 * MIB, 64 * MIB, 1, 16) == 16 * MIB, "16 MiB");
    CHECK(vkis_own_from(4 * MIB, 64 * MIB, 0, 16) == 4 * MIB, "no blocks made ahead: as before");
    CHECK(vkis_own_from(4 * MIB, 64 * MIB, 1, 0) == 4 * MIB, "off");
    CHECK(vkis_own_from(4 * MIB, 64 * MIB, 1, -3) == 4 * MIB, "negative");
    CHECK(vkis_own_from(4 * MIB, 64 * MIB, 1, 2) == 4 * MIB, "never under the small images' size");
    CHECK(vkis_own_from(4 * MIB, 64 * MIB, 1, 500) == 32 * MIB, "half a block at most");

    vkis_time t; memset(&t, 0, sizeof t);
    CHECK(vkis_ms(&t) == 0 && !vkis_quick(&t, 1, 1.0), "no call yet");
    for (int i = 0; i < 3; i++) vkis_add(&t, 500000);
    CHECK(!vkis_quick(&t, 4, 1.0), "too few calls to say");
    vkis_add(&t, 500000);
    CHECK(vkis_quick(&t, 4, 1.0) && !vkis_quick(&t, 4, 0.5), "0.5 ms each");
    vkis_add(&t, 8000000);
    CHECK(t.n == 5 && t.most == 8000000 && vkis_ms(&t) == 2.0 && !vkis_quick(&t, 4, 1.0), "%.3f ms", vkis_ms(&t));
    printf("t_android_imspare: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
