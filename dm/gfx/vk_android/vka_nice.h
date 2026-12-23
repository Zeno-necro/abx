// The priority the replay (vka_exec.c replay_nice, DM_VK_REPLAY_NICE) and the command encoder (vka_enc.c enc_nice, DM_VK_ENC_NICE) threads ask for. Unset or out of
// range: -8, or -12 with the experimental performance switches (exp: DM_PERF_EXP), still behind the audio render thread's -16. Pure: dm/host/tests/t_android_nice.c
#ifndef VKA_NICE_H
#define VKA_NICE_H
enum { VKA_NICE_UNSET = 1000, VKA_NICE_DEF = -8, VKA_NICE_EXP = -12 };
static inline int vka_nice_pick(int env, int exp) {   // env: the switch's value, VKA_NICE_UNSET when it is not set. 0 is passed on (each caller says what it means)
    if (env >= -20 && env <= 19) return env;
    return exp ? VKA_NICE_EXP : VKA_NICE_DEF;
}
#endif
