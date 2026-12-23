// SPDX-License-Identifier: GPL-3.0-or-later

// The order of one generated frame's compute passes (lsfg_chain.c lsfg_chain_generate; checked by dm/host/tests/t_lsfg_order.c): gamma (5 passes) at each of the 7 levels,
// coarsest first, delta (10 passes) at the 3 finest, then generate. Passes of one step share no image that one of them writes, so one barrier before the step is enough.
// par 0: Eden's order, one pass a step: 66 steps. par 1: 41 steps. A level's gamma and delta read only the level before (gamma's out, delta's out1 and out2) and their own
// scratch images, so they run side by side; and a delta's passes 5 to 9 need nothing of their own level's gamma, so they run beside the next level's passes 0 to 4.
// No Vulkan here
#pragma once
#include <stdint.h>

enum { LSFG_OP_GAMMA, LSFG_OP_DELTA, LSFG_OP_GENERATE };
enum { LSFG_GAMMA_LEVELS = 7, LSFG_GAMMA_PASSES = 5, LSFG_DELTA_LEVELS = 3, LSFG_DELTA_PASSES = 10, LSFG_NOPS = LSFG_GAMMA_LEVELS * LSFG_GAMMA_PASSES + LSFG_DELTA_LEVELS * LSFG_DELTA_PASSES + 1 };
typedef struct { uint8_t step, what, level, pass; } lsfg_op;   // level: gamma's 0 to 6, delta's 0 to 2 (delta d is at gamma's level 4 + d)

static inline int lsfg_order(int par, lsfg_op out[LSFG_NOPS]) {   // the passes in the order they are recorded, step never falling; the number of steps returned
    enum { FIRST = LSFG_GAMMA_LEVELS - LSFG_DELTA_LEVELS };   // the first level with a delta
    int n = 0, step = 0;
#define LSFG_PUT(w, l, p) (out[n++] = (lsfg_op){(uint8_t)step, (uint8_t)(w), (uint8_t)(l), (uint8_t)(p)})
    if (!par) {
        for (int l = 0; l < LSFG_GAMMA_LEVELS; l++) {
            for (int k = 0; k < LSFG_GAMMA_PASSES; k++, step++) LSFG_PUT(LSFG_OP_GAMMA, l, k);
            if (l >= FIRST) for (int k = 0; k < LSFG_DELTA_PASSES; k++, step++) LSFG_PUT(LSFG_OP_DELTA, l - FIRST, k);
        }
    } else {
        // Level l's gamma, its delta's passes 0 to 4 and the delta of the level before's passes 5 to 9; the last level's 5 to 9 have a turn of their own (l = 7)
        for (int l = 0; l <= LSFG_GAMMA_LEVELS; l++) for (int k = 0; k < LSFG_GAMMA_PASSES; k++, step++) {
            if (l > FIRST) LSFG_PUT(LSFG_OP_DELTA, l - FIRST - 1, LSFG_GAMMA_PASSES + k);
            if (l == LSFG_GAMMA_LEVELS) continue;
            LSFG_PUT(LSFG_OP_GAMMA, l, k);
            if (l >= FIRST) LSFG_PUT(LSFG_OP_DELTA, l - FIRST, k);
        }
    }
    LSFG_PUT(LSFG_OP_GENERATE, 0, 0);
#undef LSFG_PUT
    return step + 1;
}
