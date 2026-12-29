// The launcher's JNI shim (dev.nxnative.android.Native): starts the host's nxhost_main on a thread of its own and carries the host's output to a log file and to logcat.
// It also hands the game screen's Surface, the input events and the Activity lifecycle on to the host, and runs the Vulkan selftest, through the C entry points libnxhost.so
// exports (dm/host/android/input_android.h, dm/gfx/vk_android/vk_android.h). They are weak, so a host without one still loads, and the call does nothing (android/README.md).
#define _GNU_SOURCE   // cpu_set_t and sched_setaffinity (thread placement)
#include <android/log.h>
#include <dirent.h>
#include <sched.h>
#include <android/native_window_jni.h>
#include <errno.h>
#include <fcntl.h>
#include <jni.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <stdint.h>
#include <ucontext.h>
#include <time.h>
#include <unistd.h>

#define TAG "nxnative"
#define HOST_STACK (8u << 20)   // guest code runs on this thread (main.c guest_main): a deep stack, as the Mac's main thread has

int nxhost_main(int argc, char **argv);

// ---- The host's launcher interface: the headers are the host's own, so a signature change there fails here at compile time; every entry point is weak ----
#include "input_android.h"
#include "vk_android.h"
#include "vka_prime.h"   // DM_VK_PRIME_AUTO's decisions (pure)
#pragma weak nxhost_env_changed
void nxhost_env_changed(void);
#pragma weak nxhost_set_window
#pragma weak nxhost_vk_selftest
#pragma weak nxhost_input_device_added
#pragma weak nxhost_input_device_removed
#pragma weak nxhost_input_key
#pragma weak nxhost_input_axes
#pragma weak nxhost_input_motion
#pragma weak nxhost_input_touch
#pragma weak nxhost_touch_layout
#pragma weak nxhost_touch_controls_enable
#pragma weak nxhost_touch_controls_set
#pragma weak nxhost_touch_controls_state
#pragma weak nxhost_motion_start
#pragma weak nxhost_motion_stop
#pragma weak nxhost_motion_rotation
#pragma weak nxhost_motion_sens
void nxhost_motion_sens(float factor);
#pragma weak nxhost_lifecycle
#pragma weak nxhost_paused
#pragma weak nxhost_audio_interrupt
#pragma weak nxhost_audio_route_changed
#pragma weak nxhost_fps
#pragma weak nxhost_overlay_set
#pragma weak nxhost_overlay_state
#pragma weak nxhost_framegen_set
#pragma weak nxhost_framegen_status
#pragma weak nxhost_picture_place
#pragma weak nxhost_fps_cap_set
#pragma weak nxhost_fps_cap_status
#pragma weak nxhost_input_device_player
#pragma weak nxhost_input_device_first
#pragma weak nxhost_rumble_callback
#pragma weak nxhost_rumble_route
#pragma weak nxhost_fps_limit_set
void nxhost_fps_limit_set(int fps);   // hle_fpslock.c: the frame limiter, live from the in-game panel
#pragma weak nxhost_fps_decouple_set
void nxhost_fps_decouple_set(int on);
#pragma weak nxhost_fps_hold60_set
void nxhost_fps_hold60_set(int on);   // hle_fpslock.c: a steps framework held at one step a frame at the cap of 60, live from the in-game panel   // hle_fpslock.c: sead's controller at the measured rate, live from the in-game panel
#pragma weak nxhost_threads_back
#pragma weak nxhost_main_tid
int nxhost_main_tid(void);   // hle_thread.c: the game's main thread
int nxhost_threads_back(int *tids, int n, uint64_t mid, uint64_t back);   // hle_thread.c: DM_GUEST_BG's background threads of the game, and the cores for them
#pragma weak nxhost_replay_held
int nxhost_replay_held(void);   // vka_worker.c: 1 while the watch over the recording keeps the replay thread away from its core (DM_VK_REPLAY_GUARD): its cores are not placed
#pragma weak nxhost_pso_holding
int nxhost_pso_holding(void);   // vka_pso.c: 1 while the game's first submission waits for its pipelines (the boot hold, DM_VK_PREPARE)
#pragma weak nxhost_text_input_callback
#pragma weak nxhost_user_select_callback
#pragma weak nxhost_ctrl_callback
#pragma weak nxhost_ctrl_state
#pragma weak nxhost_ctrl_button

// ---- Log: the host's stdout and stderr go straight into the log file (nothing is lost when the process dies), and a thread copies new lines to logcat ----
// At the end of the file the thread sleeps until the file is written (inotify IN_MODIFY), not on a 20 ms timer: the timer woke it 50 times a second for the whole game,
// though the host writes a few lines a second once a level runs (power: every wakeup of an idle core costs). Without inotify it falls back to the timer
static int g_log_fd = -1;
static char g_log_path[1024];
static void log_wait(int in) {
    if (in >= 0) { char ev[512]; if (read(in, ev, sizeof ev) > 0 || errno == EINTR) return; }   // blocks until a write (several events in one read)
    struct timespec ts = {0, 20000000}; nanosleep(&ts, NULL);
}
static void *logcat_tail(void *p) {
    (void)p; prctl(PR_SET_NAME, "nxlog");
    int fd = open(g_log_path, O_RDONLY | O_CLOEXEC); if (fd < 0) return NULL;
    int in = inotify_init1(IN_CLOEXEC);   // (blocking reads)
    if (in >= 0 && inotify_add_watch(in, g_log_path, IN_MODIFY) < 0) { close(in); in = -1; }
    char buf[8192]; size_t have = 0;
    for (;;) {
        ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
        if (n <= 0) { log_wait(in); continue; }   // (a write between the read and the wait leaves an event: the wait returns at once)
        have += (size_t)n; buf[have] = 0;
        char *s = buf, *e;
        while ((e = memchr(s, '\n', have - (size_t)(s - buf)))) {
            *e = 0;
            int prio = strstr(s, "FATAL") || strstr(s, "CRASH") ? ANDROID_LOG_ERROR : strstr(s, "[RED]") ? ANDROID_LOG_WARN : ANDROID_LOG_INFO;
            __android_log_write(prio, TAG, s);
            s = e + 1;
        }
        have -= (size_t)(s - buf);
        if (have == sizeof buf - 1) { __android_log_write(ANDROID_LOG_INFO, TAG, buf); have = 0; }   // a line longer than the buffer goes out in pieces
        else memmove(buf, s, have);
    }
    return NULL;
}
static int log_open(const char *path) {
    if (g_log_fd >= 0) return 0;   // one log per process
    snprintf(g_log_path, sizeof g_log_path, "%s", path);
    g_log_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (g_log_fd < 0) { __android_log_print(ANDROID_LOG_ERROR, TAG, "cannot open the log %s: %s", path, strerror(errno)); return -1; }
    fflush(stdout); fflush(stderr);
    dup2(g_log_fd, 1); dup2(g_log_fd, 2);
    setvbuf(stdout, NULL, _IOLBF, 0); setvbuf(stderr, NULL, _IONBF, 0);
    pthread_t t; if (!pthread_create(&t, NULL, logcat_tail, NULL)) pthread_detach(t);
    return 0;
}

// ---- The run's exit record (ExitWatch.java): the launcher wrote "state=running" before the start; how the process ends is appended here, so the launcher can tell
// the player what happened. A native crash or an abort appends "state=native" from a signal handler installed before the host's own (crash.c on_crash prints the
// whole crash into the log and then hands the signal on to the handler that was there before: this one, which hands it on to debuggerd for the tombstone). Only
// async-signal-safe calls in the handler: open, write, close, sigaction, raise; the numbers are formatted by hand ----
static char g_exit_path[1024];
static _Atomic int g_exit_written;
static struct sigaction g_exit_prev[NSIG];
static const int g_exit_sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT, SIGFPE};
static size_t rec_str(char *b, size_t n, const char *s) { while (*s) b[n++] = *s++; return n; }
static size_t rec_num(char *b, size_t n, unsigned long long v, int hex) {
    char t[24]; int k = 0;
    if (hex) { n = rec_str(b, n, "0x"); do { t[k++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v); }
    else do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) b[n++] = t[--k];
    return n;
}
static void exit_append(const char *text, size_t len) {
    if (!g_exit_path[0]) return;
    int fd = open(g_exit_path, O_WRONLY | O_APPEND | O_CLOEXEC);
    if (fd < 0) return;
    if (write(fd, text, len) < 0) {}
    close(fd);
}
static void on_exit_signal(int sig, siginfo_t *si, void *uc_) {
    if (!atomic_exchange(&g_exit_written, 1)) {   // the first crashing thread only
        char b[160]; size_t n = 0;
        n = rec_str(b, n, "state=native\nsig="); n = rec_num(b, n, (unsigned)sig, 0);
        n = rec_str(b, n, "\naddr="); n = rec_num(b, n, (unsigned long long)(uintptr_t)si->si_addr, 1);
#if defined(__aarch64__)
        n = rec_str(b, n, "\npc="); n = rec_num(b, n, (unsigned long long)((ucontext_t *)uc_)->uc_mcontext.pc, 1);
#endif
        n = rec_str(b, n, "\n");
        exit_append(b, n);
    }
    // On to the handler before this one (debuggerd's): a fault returns and runs the instruction again into it, the others are raised again (as crash.c does)
    sigaction(sig, &g_exit_prev[sig], NULL);
    if (sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGTRAP || sig == SIGFPE) return;
    sigset_t un; sigemptyset(&un); sigaddset(&un, sig); pthread_sigmask(SIG_UNBLOCK, &un, NULL);
    raise(sig);
}
static void exit_record_install(const char *path) {
    if (!path || !*path || g_exit_path[0]) return;
    snprintf(g_exit_path, sizeof g_exit_path, "%s", path);
    struct sigaction sa = {.sa_sigaction = on_exit_signal, .sa_flags = SA_SIGINFO | SA_ONSTACK};
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof g_exit_sigs / sizeof *g_exit_sigs; i++) sigaction(g_exit_sigs[i], &sa, &g_exit_prev[g_exit_sigs[i]]);
    fprintf(stderr, "[nxlaunch] exit record: %s\n", path);
}
// DM_TEST_CRASH=native (the test app only: the launcher drops the line in the play app and the release): a fault on a thread of its own 10 s after the start, to try the
// crash path and the launcher's notice
static void *test_crash_thread(void *p) {
    (void)p; prctl(PR_SET_NAME, "nxtestcrash");
    struct timespec ts = {10, 0}; nanosleep(&ts, NULL);
    fprintf(stderr, "[RED] [nxlaunch] DM_TEST_CRASH=native: faulting on purpose\n");
    *(volatile int *)(uintptr_t)8 = 1;
    return NULL;
}

// ---- The host thread ----
static struct { int argc; char **argv; } g_run;
static _Atomic int g_started;
static void *host_thread(void *p) {
    (void)p; prctl(PR_SET_NAME, "nxhost");
    fprintf(stderr, "[nxlaunch] nxhost_main starts on its own thread (%u MiB stack)\n", HOST_STACK >> 20);
    int rc = nxhost_main(g_run.argc, g_run.argv);
    fprintf(stderr, "[nxlaunch] nxhost_main returned %d: the game ended\n", rc);
    { char b[48]; size_t n = rec_str(b, 0, "state=host_exit\nrc="); if (rc < 0) { b[n++] = '-'; n = rec_num(b, n, (unsigned long long)-(long long)rc, 0); } else n = rec_num(b, n, (unsigned)rc, 0); b[n++] = '\n'; exit_append(b, n); }
    struct timespec ts = {0, 300000000}; nanosleep(&ts, NULL);   // logcat_tail's last lines
    _exit(rc);   // the host cannot be started twice in one process: the game process ends with it
}
static char *jstr(JNIEnv *env, jstring s) { const char *c = (*env)->GetStringUTFChars(env, s, NULL); char *r = strdup(c ? c : ""); if (c) (*env)->ReleaseStringUTFChars(env, s, c); return r; }

// ---- The keyboard applet's input box (nxhost_text_input_callback): TextInput.ask shows the dialog on the UI thread and blocks until it is confirmed. The guest thread that
// opened the keyboard does not enter the VM itself: a thread of this shim, attached for the call, makes it while the guest thread waits in pthread_join (guest threads
// carry the guest's state in their registers and slots, and one that ended while attached would abort the process). Strings cross as UTF-8 byte arrays: NewStringUTF
// takes modified UTF-8, which a character outside the BMP in the game's text would break ----
static JavaVM *g_vm;
static jclass g_ti_class; static jmethodID g_ti_ask;
typedef struct { const char *title, *sub, *guide, *initial; int max_chars, min_chars; char *out; int out_cap, ok; } text_req;
static jbyteArray jbytes(JNIEnv *env, const char *s) {
    jsize n = (jsize)strlen(s); jbyteArray a = (*env)->NewByteArray(env, n);
    if (a && n) (*env)->SetByteArrayRegion(env, a, 0, n, (const jbyte *)s);
    return a;
}
static void *text_input_thread(void *p) {
    text_req *q = p; JNIEnv *env = NULL;
    JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxkeyboard", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] keyboard: cannot attach to the VM: cancel\n"); return NULL; }
    jbyteArray t = jbytes(env, q->title), s = jbytes(env, q->sub), g = jbytes(env, q->guide), i = jbytes(env, q->initial);
    jbyteArray r = (*env)->CallStaticObjectMethod(env, g_ti_class, g_ti_ask, t, s, g, i, (jint)q->max_chars, (jint)q->min_chars);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] keyboard: TextInput.ask threw: cancel\n"); r = NULL; }
    if (r && q->out_cap > 0) {
        jsize n = (*env)->GetArrayLength(env, r); if (n > q->out_cap - 1) n = q->out_cap - 1;
        (*env)->GetByteArrayRegion(env, r, 0, n, (jbyte *)q->out); q->out[n] = 0; q->ok = 1;
    }
    (*g_vm)->DetachCurrentThread(g_vm);   // (frees the local references)
    return NULL;
}
static int text_input(void *ctx, const char *title, const char *sub, const char *guide, const char *initial, int max_chars, int min_chars, char *out, int out_cap) {
    (void)ctx; text_req q = {title, sub, guide, initial, max_chars, min_chars, out, out_cap, 0};
    pthread_t t; int e = pthread_create(&t, NULL, text_input_thread, &q);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] keyboard: cannot start its thread: %s: cancel\n", strerror(e)); return 0; }
    pthread_join(t, NULL);
    return q.ok;
}
static void text_input_setup(JNIEnv *env) {
    if (!nxhost_text_input_callback) { fprintf(stderr, "[nxlaunch] keyboard: not in this host (the applet cancels)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/TextInput");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "ask", "([B[B[B[BII)[B") : NULL;
    if (!m || (*env)->GetJavaVM(env, &g_vm) != JNI_OK) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] keyboard: no TextInput.ask: the applet cancels\n"); return; }
    g_ti_class = (*env)->NewGlobalRef(env, k); g_ti_ask = m;
    nxhost_text_input_callback(text_input, NULL);
}

// ---- The user selector (nxhost_user_select_callback): UserPicker.ask shows the picker on the UI thread and blocks until a user is picked or it is cancelled; called the
// way the input box is (a thread of this shim attached for the call while the guest thread waits). The names cross as one UTF-8 byte array, one name a line ----
static jclass g_up_class; static jmethodID g_up_ask;
typedef struct { const char *const *names; const int *offered; int n, def, pick; } user_req;
static void *user_select_thread(void *p) {
    user_req *q = p; JNIEnv *env = NULL; q->pick = -1;
    JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxusers", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] user selector: cannot attach to the VM: cancel\n"); return NULL; }
    size_t len = 0; for (int i = 0; i < q->n; i++) len += strlen(q->names[i]) + 1;
    char *all = calloc(1, len + 1);
    if (all) { for (int i = 0; i < q->n; i++) { strcat(all, q->names[i]); strcat(all, "\n"); } }
    jbyteArray nm = jbytes(env, all ? all : ""); free(all);
    jintArray of = (*env)->NewIntArray(env, q->n);
    if (of) (*env)->SetIntArrayRegion(env, of, 0, q->n, (const jint *)q->offered);
    q->pick = (*env)->CallStaticIntMethod(env, g_up_class, g_up_ask, nm, of, (jint)q->def);
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] user selector: UserPicker.ask threw: cancel\n"); q->pick = -1; }
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}
static int user_select(void *ctx, const char *const *names, const int *offered, int n, int def) {
    (void)ctx; user_req q = {names, offered, n, def, -1};
    pthread_t t; int e = pthread_create(&t, NULL, user_select_thread, &q);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] user selector: cannot start its thread: %s: cancel\n", strerror(e)); return -1; }
    pthread_join(t, NULL);
    return q.pick;
}
static void user_select_setup(JNIEnv *env) {
    if (!nxhost_user_select_callback) { fprintf(stderr, "[nxlaunch] user selector: not in this host (the preselected user)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/UserPicker");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "ask", "([B[II)I") : NULL;
    if (!m || (!g_vm && (*env)->GetJavaVM(env, &g_vm) != JNI_OK)) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] user selector: no UserPicker.ask: the preselected user\n"); return; }
    g_up_class = (*env)->NewGlobalRef(env, k); g_up_ask = m;
    nxhost_user_select_callback(user_select, NULL);
}

// ---- The controller applet's join screen (nxhost_ctrl_callback): the host says when it opens and ends, from the guest thread that waits on it; CtrlScreen.changed shows or
// hides the screen on the UI thread and returns at once, on a thread of this shim attached for the call. The screen reads the state (Native.ctrlState) while it shows ----
static jclass g_cs_class; static jmethodID g_cs_changed;
static void *ctrl_thread(void *p) {
    JNIEnv *env = NULL; JavaVMAttachArgs a = {JNI_VERSION_1_6, "nxctrl", NULL};
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, &a) != JNI_OK) { fprintf(stderr, "[RED] [nxlaunch] controller applet: cannot attach to the VM\n"); return NULL; }
    (*env)->CallStaticVoidMethod(env, g_cs_class, g_cs_changed, (jboolean)(p != NULL));
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] controller applet: CtrlScreen.changed threw\n"); }
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}
static void ctrl_changed(void *ctx, int open) {
    (void)ctx; pthread_t t; int e = pthread_create(&t, NULL, ctrl_thread, open ? (void *)1 : NULL);
    if (e) { fprintf(stderr, "[RED] [nxlaunch] controller applet: cannot start its thread: %s: cancel\n", strerror(e)); if (open && nxhost_ctrl_button) nxhost_ctrl_button(0); return; }
    pthread_join(t, NULL);
}
static void ctrl_setup(JNIEnv *env) {
    if (!nxhost_ctrl_callback) { fprintf(stderr, "[nxlaunch] controller applet: not in this host (it answers at once)\n"); return; }
    jclass k = (*env)->FindClass(env, "dev/nxnative/android/CtrlScreen");
    jmethodID m = k ? (*env)->GetStaticMethodID(env, k, "changed", "(Z)V") : NULL;
    if (!m || (!g_vm && (*env)->GetJavaVM(env, &g_vm) != JNI_OK)) { (*env)->ExceptionClear(env); fprintf(stderr, "[RED] [nxlaunch] controller applet: no CtrlScreen.changed: it answers at once\n"); return; }
    g_cs_class = (*env)->NewGlobalRef(env, k); g_cs_changed = m;
    nxhost_ctrl_callback(ctrl_changed, NULL);
}
JNIEXPORT jbyteArray JNICALL Java_dev_nxnative_android_Native_ctrlState(JNIEnv *env, jclass cls) {   // UTF-8: the game's texts may hold any character
    (void)cls; char buf[2048] = "closed\n";
    if (nxhost_ctrl_state) nxhost_ctrl_state(buf, sizeof buf);
    return jbytes(env, buf);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_ctrlButton(JNIEnv *env, jclass cls, jint what) { (void)env; (void)cls; if (nxhost_ctrl_button) nxhost_ctrl_button(what); }

// A surface can arrive while the readiness dialog is still up, before Native.start opens the log file and applies env.txt / env-<id>.txt (DM_VK_DRIVER, DM_VK_GPL,
// DM_VK_MESH, DM_VK_VALIDATE, ...). Hold the window here and hand it to nxhost_set_window only once Native.start has set the environment
static ANativeWindow *g_window;
static pthread_mutex_t g_win_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_win_ready;

// start(args, env, log path, cwd): args[0] is the program name (main.c reads args[1] as the pack folder), env is KEY=VALUE strings. 0 = started; the host runs on
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_start(JNIEnv *env, jclass cls, jobjectArray args, jobjectArray envs, jstring log, jstring cwd) {
    (void)cls;
    if (atomic_exchange(&g_started, 1)) return -1;
    char *lp = jstr(env, log); int lr = log_open(lp); free(lp);
    if (lr) return -2;
    for (jsize i = 0, n = (*env)->GetArrayLength(env, envs); i < n; i++) {   // the build first: every log says which build it came from
        char *kv = jstr(env, (jstring)(*env)->GetObjectArrayElement(env, envs, i));
        if (!strncmp(kv, "NX_BUILD_TAG=", 13)) fprintf(stderr, "[nxlaunch] build %s\n", kv + 13);
        free(kv);
    }
    for (jsize i = 0, n = (*env)->GetArrayLength(env, envs); i < n; i++) {
        char *kv = jstr(env, (jstring)(*env)->GetObjectArrayElement(env, envs, i)); char *eq = strchr(kv, '=');
        if (eq) { *eq = 0; setenv(kv, eq + 1, 1); fprintf(stderr, "[nxlaunch] env %s=%s\n", kv, eq + 1); }
        free(kv);
    }
    pthread_mutex_lock(&g_win_mu);
    g_win_ready = 1;
    if (g_window && nxhost_set_window) nxhost_set_window(g_window);
    pthread_mutex_unlock(&g_win_mu);
    exit_record_install(getenv("NX_EXIT_RECORD"));   // before the host thread: the host's crash handler (crash.c) takes this one as the handler before its own
    { const char *tc = getenv("DM_TEST_CRASH"); pthread_t ct; if (tc && !strcmp(tc, "native") && !pthread_create(&ct, NULL, test_crash_thread, NULL)) pthread_detach(ct); }
    if (nxhost_env_changed) nxhost_env_changed();   // the replay's cached switches read the environment again (some were read before it, with the window)
    char *wd = jstr(env, cwd); if (chdir(wd)) fprintf(stderr, "[nxlaunch] chdir %s: %s\n", wd, strerror(errno)); free(wd);
    g_run.argc = (*env)->GetArrayLength(env, args);
    g_run.argv = calloc((size_t)g_run.argc + 1, sizeof *g_run.argv);
    for (int i = 0; i < g_run.argc; i++) { g_run.argv[i] = jstr(env, (jstring)(*env)->GetObjectArrayElement(env, args, i)); fprintf(stderr, "[nxlaunch] arg %d: %s\n", i, g_run.argv[i]); }
    fprintf(stderr, "[nxlaunch] hooks: window %s, input %s, lifecycle %s\n", nxhost_set_window ? "yes" : "not in this build", nxhost_input_key ? "yes" : "not in this build",
            nxhost_lifecycle ? "yes" : "not in this build");
    text_input_setup(env);
    user_select_setup(env);
    ctrl_setup(env);
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, HOST_STACK);
    pthread_t t; int r = pthread_create(&t, &a, host_thread, NULL); pthread_attr_destroy(&a);
    if (r) { fprintf(stderr, "[nxlaunch] cannot start the host thread: %s\n", strerror(r)); return -3; }
    pthread_detach(t);
    return 0;
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_note(JNIEnv *env, jclass cls, jstring line) {   // a launcher line into the same log
    (void)cls; char *s = jstr(env, line); fprintf(stderr, "[nxlaunch] %s\n", s); free(s);
}

// ---- Surface, input and lifecycle, forwarded when the host has the entry points ----
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_setSurface(JNIEnv *env, jclass cls, jobject surface) {
    (void)cls;
    ANativeWindow *w = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    pthread_mutex_lock(&g_win_mu);
    if (g_win_ready && nxhost_set_window) nxhost_set_window(w);
    if (g_window) ANativeWindow_release(g_window);   // the host takes its own reference when it keeps the window
    g_window = w;
    pthread_mutex_unlock(&g_win_mu);
}
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_hasInput(JNIEnv *env, jclass cls) { (void)env; (void)cls; return nxhost_input_key != NULL; }
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_deviceAdded(JNIEnv *env, jclass cls, jint device, jstring name, jboolean labelled) {
    (void)cls; if (!nxhost_input_device_added) return -1;
    char *n = name ? jstr(env, name) : NULL; int p = nxhost_input_device_added(device, n, labelled); free(n); return p;
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_deviceRemoved(JNIEnv *env, jclass cls, jint device) { (void)env; (void)cls; if (nxhost_input_device_removed) nxhost_input_device_removed(device); }
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_key(JNIEnv *env, jclass cls, jint device, jint keycode, jboolean down) {
    (void)env; (void)cls; return nxhost_input_key ? nxhost_input_key(device, keycode, down) : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_axes(JNIEnv *env, jclass cls, jint device, jintArray axes, jfloatArray values) {
    (void)cls; if (!nxhost_input_axes) return JNI_FALSE;
    jsize n = (*env)->GetArrayLength(env, axes), m = (*env)->GetArrayLength(env, values); if (m < n) n = m; if (n > 64) n = 64;
    jint a[64]; jfloat v[64];
    (*env)->GetIntArrayRegion(env, axes, 0, n, a); (*env)->GetFloatArrayRegion(env, values, 0, n, v);
    return nxhost_input_axes(device, (const int *)a, v, n);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_touch(JNIEnv *env, jclass cls, jint action, jint pointer, jfloat x, jfloat y) {
    (void)env; (void)cls; if (nxhost_input_touch) nxhost_input_touch(action, pointer, x, y);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_touchLayout(JNIEnv *env, jclass cls, jfloat vw, jfloat vh, jfloat px, jfloat py, jfloat pw, jfloat ph) {
    (void)env; (void)cls; if (nxhost_touch_layout) nxhost_touch_layout(vw, vh, px, py, pw, ph);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_picturePlace(JNIEnv *env, jclass cls, jfloat x, jfloat y) {
    (void)env; (void)cls; if (nxhost_picture_place) nxhost_picture_place(x, y);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_touchControlsEnable(JNIEnv *env, jclass cls, jboolean on) {
    (void)env; (void)cls; if (nxhost_touch_controls_enable) nxhost_touch_controls_enable(on);
}
// The launcher's layout (TouchControlsView): six floats per control, kind, buttons, stick, x, y, r (input_android.h). The number the host kept; -1 = this host draws none
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_touchControlsSet(JNIEnv *env, jclass cls, jfloatArray a) {
    (void)cls; if (!nxhost_touch_controls_set || !nxhost_touch_controls_state) return -1;
    int n = a ? (*env)->GetArrayLength(env, a) / 6 : 0; if (n > NXT_MAX) n = NXT_MAX;
    jfloat f[NXT_MAX * 6]; nxhost_touch_control t[NXT_MAX]; memset(t, 0, sizeof t);
    if (n > 0) (*env)->GetFloatArrayRegion(env, a, 0, n * 6, f);
    for (int i = 0; i < n; i++) { const jfloat *o = f + 6 * i; t[i].kind = (int)o[0]; t[i].buttons = (uint64_t)o[1]; t[i].stick = (int)o[2]; t[i].x = o[3]; t[i].y = o[4]; t[i].r = o[5]; }
    return nxhost_touch_controls_set(n > 0 ? t : NULL, n);
}
// What each control holds now (pressed[i]) and the sticks' deflection (lx, ly, rx, ry; -1..1, y up), for drawing and the haptic tick
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_touchControlsState(JNIEnv *env, jclass cls, jlongArray pressed, jfloatArray stick) {
    (void)cls; if (!nxhost_touch_controls_state) return;
    uint64_t p[NXT_MAX] = {0}; float s[4] = {0};
    nxhost_touch_controls_state(p, NXT_MAX, s);
    if (pressed) { int n = (*env)->GetArrayLength(env, pressed); if (n > NXT_MAX) n = NXT_MAX; (*env)->SetLongArrayRegion(env, pressed, 0, n, (const jlong *)p); }
    if (stick && (*env)->GetArrayLength(env, stick) >= 4) (*env)->SetFloatArrayRegion(env, stick, 0, 4, s);
}
// A gamepad's own accelerometer (m/s²) and gyroscope (rad/s), PadMotion.java. False: the host takes no controller motion (switched off, or an older host): the launcher stops reading
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_padMotion(JNIEnv *env, jclass cls, jint device, jfloat ax, jfloat ay, jfloat az, jfloat gx, jfloat gy, jfloat gz) {
    (void)env; (void)cls; if (!nxhost_input_motion) return JNI_FALSE;
    const float a[3] = {ax, ay, az}, g[3] = {gx, gy, gz};
    return nxhost_input_motion(device, a, g);
}
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_motionStart(JNIEnv *env, jclass cls) { (void)env; (void)cls; return nxhost_motion_start ? nxhost_motion_start() : JNI_FALSE; }
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_motionStop(JNIEnv *env, jclass cls) { (void)env; (void)cls; if (nxhost_motion_stop) nxhost_motion_stop(); }
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_motionSens(JNIEnv *env, jclass cls, jfloat f) { (void)env; (void)cls; if (nxhost_motion_sens) nxhost_motion_sens(f); }
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_motionRotation(JNIEnv *env, jclass cls, jint r) { (void)env; (void)cls; if (nxhost_motion_rotation) nxhost_motion_rotation(r); }
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_lifecycle(JNIEnv *env, jclass cls, jint ev) { (void)env; (void)cls; if (nxhost_lifecycle) nxhost_lifecycle(ev); }
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_paused(JNIEnv *env, jclass cls) { (void)env; (void)cls; return nxhost_paused ? nxhost_paused() : -1; }
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_audioInterrupt(JNIEnv *env, jclass cls, jboolean on) { (void)env; (void)cls; if (nxhost_audio_interrupt) nxhost_audio_interrupt(on); }
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_audioRouteChanged(JNIEnv *env, jclass cls) { (void)env; (void)cls; if (nxhost_audio_route_changed) nxhost_audio_route_changed(); }

// The overlay's frame rate (nxhost_fps): fills out (base fps, output fps, frame time ms, frame generation state, images per game frame, GPU ms a frame or -1); false = stale or not in this host
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_fps(JNIEnv *env, jclass cls, jfloatArray out) {
    (void)cls; if (!nxhost_fps || !out) return JNI_FALSE;
    float v[6] = {0, 0, 0, 0, 0, -1}; int n = (*env)->GetArrayLength(env, out); if (n > 6) n = 6;
    int r = nxhost_fps(v, n);
    (*env)->SetFloatArrayRegion(env, out, 0, n, v);
    return r ? JNI_TRUE : JNI_FALSE;
}

// The overlay's blocks for the present to draw into the game's images (nxhost_overlay_set): px a direct ByteBuffer of stride-byte rows (an ARGB_8888 bitmap's pixels), null
// empties the slot; false = the present does not draw it (or a host without it): the launcher's views show it. The state: 1 drawn, 0 not yet, -1 not drawn by the present
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_overlaySet(JNIEnv *env, jclass cls, jint slot, jobject px, jint w, jint h, jint stride) {
    (void)cls; if (!nxhost_overlay_set) return JNI_FALSE;
    const void *p = px ? (*env)->GetDirectBufferAddress(env, px) : NULL;
    if (p && (w <= 0 || h <= 0 || stride < w * 4 || (jlong)stride * h > (*env)->GetDirectBufferCapacity(env, px))) p = NULL;
    return nxhost_overlay_set(slot, p, p ? w : 0, p ? h : 0, stride) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_overlayState(JNIEnv *env, jclass cls) { (void)env; (void)cls; return nxhost_overlay_state ? nxhost_overlay_state() : -1; }

// Frame generation (nxhost_framegen_set / _status): the in-game settings, and the state with its reason as "<state> <reason>" (state 0 off, 1 generating, 2 on and not
// generating, -1 unavailable; "-2 ..." when this host has no frame generation)
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_frameGenSet(JNIEnv *env, jclass cls, jboolean on, jint mult, jint target, jint flow) {
    (void)env; (void)cls; if (nxhost_framegen_set) nxhost_framegen_set(on, mult, target, flow);
}
JNIEXPORT jstring JNICALL Java_dev_nxnative_android_Native_frameGenStatus(JNIEnv *env, jclass cls) {
    (void)cls; char buf[300], out[320];
    if (!nxhost_framegen_status) return (*env)->NewStringUTF(env, "-2 not in this host");
    int st = nxhost_framegen_status(buf, sizeof buf);
    snprintf(out, sizeof out, "%d %s", st, buf);
    return (*env)->NewStringUTF(env, out);
}

// The frame rate cap (nxhost_fps_cap_set / _status): "<cap> <rates> <game fps> <limit held>" (input_android.h), "-1 0 0" when this host has no cap
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_fpsCapSet(JNIEnv *env, jclass cls, jint fps) { (void)env; (void)cls; if (nxhost_fps_cap_set) nxhost_fps_cap_set(fps); }
JNIEXPORT jstring JNICALL Java_dev_nxnative_android_Native_fpsCapStatus(JNIEnv *env, jclass cls) {
    (void)cls; char buf[64] = "-1 0 0";
    if (nxhost_fps_cap_status) nxhost_fps_cap_status(buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}

// ---- The readiness check (Readiness.java): the Vulkan facts of the driver the game would run on (nxhost_vk_readiness), before the host starts. env is the game's
// environment as start will set it (Readiness.gameEnv: KEY=VALUE, the last of each winning as in start, without the paths start sets): all of it is set here, since the
// check makes the process's first Vulkan device and a driver reads some variables only then (Mesa's FD_DEV_FEATURES, GitHub #40). Null when this host has no such entry point ----
#pragma weak nxhost_vk_readiness
JNIEXPORT jstring JNICALL Java_dev_nxnative_android_Native_readiness(JNIEnv *env, jclass cls, jobjectArray envs) {
    (void)cls; if (!nxhost_vk_readiness) return NULL;
    for (jsize i = 0, n = envs ? (*env)->GetArrayLength(env, envs) : 0; i < n; i++) {
        char *kv = jstr(env, (jstring)(*env)->GetObjectArrayElement(env, envs, i)); char *eq = strchr(kv, '=');
        if (eq && eq > kv) { *eq = 0; setenv(kv, eq + 1, 1); }
        free(kv);
    }
    size_t cap = 16384; char *buf = calloc(1, cap);
    if (!buf) return NULL;
    nxhost_vk_readiness(buf, (int)cap);
    jstring s = (*env)->NewStringUTF(env, buf); free(buf);
    return s;
}

// ---- The graphics selftest (SelftestActivity, in a process of its own): no host start, only the log and nxhost_vk_selftest ----
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_openLog(JNIEnv *env, jclass cls, jstring log) {
    (void)cls; char *lp = jstr(env, log); int r = log_open(lp); free(lp); return r;
}
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_hasSelftest(JNIEnv *env, jclass cls) { (void)env; (void)cls; return nxhost_vk_selftest != NULL; }
// The selftest's environment (the picked GPU driver: DM_VK_DRIVER), set before its Vulkan device is made and written to its log, as start does for a game
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_selftestEnv(JNIEnv *env, jclass cls, jobjectArray envs) {
    (void)cls;
    for (jsize i = 0, n = envs ? (*env)->GetArrayLength(env, envs) : 0; i < n; i++) {
        jstring s = (jstring)(*env)->GetObjectArrayElement(env, envs, i);
        char *kv = jstr(env, s); char *eq = strchr(kv, '=');
        if (eq && eq > kv) { *eq = 0; setenv(kv, eq + 1, 1); fprintf(stderr, "[nxlaunch] env %s=%s\n", kv, eq + 1); }
        free(kv); (*env)->DeleteLocalRef(env, s);
    }
}
// Blocks for about frames / 60 s: call it on a thread of its own. 0 = every check passed; -1 = this host has no selftest
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_selftest(JNIEnv *env, jclass cls, jobject surface, jint frames) {
    (void)cls; if (!nxhost_vk_selftest) return -1;
    ANativeWindow *w = surface ? ANativeWindow_fromSurface(env, surface) : NULL;
    // The selftest never calls Native.start: let setSurface forward its resizes and the null on leaving to the host, as start does for a game
    pthread_mutex_lock(&g_win_mu); g_win_ready = 1; pthread_mutex_unlock(&g_win_mu);
    fprintf(stderr, "[nxlaunch] graphics selftest: nxhost_vk_selftest(%p, %d)\n", (void *)w, frames);
    int r = nxhost_vk_selftest(w, frames);
    fprintf(stderr, "[nxlaunch] graphics selftest returned %d: %s\n", r, r ? "FAIL" : "PASS");
    if (w) ANativeWindow_release(w);   // the replay holds its own reference
    return r;
}

JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_devicePlayer(JNIEnv *env, jclass cls, jint device) {
    (void)env; (void)cls; return nxhost_input_device_player ? nxhost_input_device_player(device) : -1;
}
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_deviceFirst(JNIEnv *env, jclass cls, jint device, jstring name) {   // PadOrder: this device is player 1
    (void)cls; if (!nxhost_input_device_first) return -1;
    char *n = name ? jstr(env, name) : NULL; int p = nxhost_input_device_first(device, n); free(n); return p;
}

// ---- Rumble: the host calls rumble() on its rumble thread for each change of a player's vibration; it goes to listener.onRumble(player, intensity, sharpness) (Rumble.java),
// which drives the controller's or the phone's vibrator. The thread is attached to the VM on its first call and stays attached for the process's life ----
static JavaVM *g_vm;
static jobject g_rumble;   // a global reference to the listener
static jmethodID g_on_rumble;
static void rumble(void *ctx, int player, float intensity, float sharpness) {
    (void)ctx;
    static __thread JNIEnv *env;
    if (!env && (*g_vm)->AttachCurrentThread(g_vm, &env, NULL) != JNI_OK) { env = NULL; return; }
    (*env)->CallVoidMethod(env, g_rumble, g_on_rumble, (jint)player, (jfloat)intensity, (jfloat)sharpness);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
}
// Once, before Native.start: the host starts its rumble thread when the callback is set. false when this host has no rumble
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_setRumbleListener(JNIEnv *env, jclass cls, jobject listener) {
    (void)cls; if (!nxhost_rumble_callback || !listener || g_rumble) return JNI_FALSE;
    jmethodID m = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, listener), "onRumble", "(IFF)V");
    if (!m) { (*env)->ExceptionClear(env); return JNI_FALSE; }
    (*env)->GetJavaVM(env, &g_vm);
    g_on_rumble = m;
    g_rumble = (*env)->NewGlobalRef(env, listener);
    nxhost_rumble_callback(rumble, NULL);
    return JNI_TRUE;
}
// Whether a player has a vibrator: the host sends that player's vibration only while it has one
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_rumbleRoute(JNIEnv *env, jclass cls, jint player, jboolean on) {
    (void)env; (void)cls; if (nxhost_rumble_route) nxhost_rumble_route(player, on);
}

// ---- Thread placement (Native.pinThreads, every few seconds while the game runs): the replay thread (vk-replay, the most work a frame: 9-18 ms in DKB) gets the
// fastest cores to itself, and the command encoder (vk-enc: 5-8 ms of work, the rest spinning for the next call, which only heats the core it is on) and the game's own
// threads (named "0x<id> ...") go to the cores at 75 % of the top clock or more, so none of them runs on the small cores; without such cores they share the fastest. The clusters are the cores' top clocks (cpuinfo_max_freq). Android may reset a thread to all cores,
// and each call places the ones not where they belong. Returns the number placed by this call ----
static long cpu_max_khz(int c) {
    char path[96]; snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
    FILE *f = fopen(path, "r"); long v = 0; if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}
// DM_VK_PRIME (experimental; default DM_PERF_EXP, 0; read at each placement, so a live change takes effect within 5 s): the single prime core leased to the replay. Only
// with at most 2 cores at the top clock and a middle cluster (else the placement above, unchanged). 1: vk-replay on the prime core(s); the frame's other threads (vk-enc,
// vk-complete, vk-tlsig, vk-present, vk-upload, vk-upasync and the game's "0x" threads, the -8 present thread among them) on the middle cluster; the background ones
// (vk-psoasync, vk-prewarm, vk-psopt, vk-pcache, vk-rss) on the middle and small cores. The replay widens to prime plus middle until the next placement when it waited
// for a core more than 30 ms a second since the last one (/proc schedstat; about 1 ms a frame at 30 fps), or when the prime core's clock cap (scaling_max_freq) is below
// the middle cluster's (thermal). 2: the replay keeps its cores and gets uclamp_min 1024 (sched_setattr, SCHED_FLAG_UTIL_CLAMP_MIN | KEEP_ALL; refused: logged once), the
// others as with 1. 0: the placement above (GameActivity runs it only with Use fast cores on or DM_VK_PRIME / DM_PERF_EXP set at start)
static int env_int(const char *k, int def) { const char *e = getenv(k); return e && *e ? atoi(e) : def; }
static long cpu_khz_of(int c, const char *file) {
    char path[112]; snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/%s", c, file);
    FILE *f = fopen(path, "r"); long v = 0; if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}
static int first_cpu(const cpu_set_t *s) { for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, s)) return c; return -1; }
struct nx_sched_attr { uint32_t size, sched_policy; uint64_t sched_flags; int32_t sched_nice; uint32_t sched_priority; uint64_t sched_runtime, sched_deadline, sched_period; uint32_t sched_util_min, sched_util_max; };
#define NX_SCHED_FLAG_KEEP_ALL 0x18ull         // SCHED_FLAG_KEEP_POLICY | SCHED_FLAG_KEEP_PARAMS: the policy and nice stay
#define NX_SCHED_FLAG_UTIL_CLAMP_MIN 0x20ull
static int uclamp_min_set(int tid, uint32_t v) {   // 0, or the errno
#ifdef __NR_sched_setattr
    struct nx_sched_attr a; memset(&a, 0, sizeof a);
    a.size = (uint32_t)sizeof a; a.sched_flags = NX_SCHED_FLAG_KEEP_ALL | NX_SCHED_FLAG_UTIL_CLAMP_MIN; a.sched_util_min = v;
    return syscall(__NR_sched_setattr, tid, &a, 0) ? errno : 0;
#else
    (void)tid; (void)v; return ENOSYS;
#endif
}
static int g_uc_tid;   // the replay thread given uclamp_min by DM_VK_PRIME=2 (cleared again when the mode changes)
// The sets and tables both placements share (DM_VK_PRIME above, and DM_VK_PIN_BG below): wide = fast | middle (the replay widened), back = middle | small (the background
// threads, never the fast cores); fg the frame's helper threads (the middle cluster), bg the background ones
static cpu_set_t g_pl_wide, g_pl_back; static int g_pl_ready;
static const char *const g_pl_fg[] = {"vk-enc", "vk-complete", "vk-tlsig", "vk-present", "vk-upload", "vk-upasync", NULL};
static const char *const g_pl_bg[] = {"vk-psoasync", "vk-prewarm", "vk-psopt", "vk-pcache", "vk-imgspare", "vk-rss", "vk-maps", NULL};
// A background thread's cores: middle and small; in the boot hold the prewarm threads have the fast and the middle ones, as they place themselves (vka_pso.c pw_place): the game waits
static const cpu_set_t *pl_bg_to(const char *name) { return nxhost_pso_holding && !strcmp(name, "vk-prewarm") && nxhost_pso_holding() ? &g_pl_wide : &g_pl_back; }
static void pl_sets(const cpu_set_t *fast, const cpu_set_t *mid) {
    if (g_pl_ready) return;
    int n = (int)sysconf(_SC_NPROCESSORS_CONF); if (n > CPU_SETSIZE) n = CPU_SETSIZE;
    cpu_set_t little; CPU_ZERO(&little);
    for (int c = 0; c < n; c++) if (!CPU_ISSET(c, fast) && !CPU_ISSET(c, mid)) CPU_SET(c, &little);
    CPU_OR(&g_pl_wide, fast, mid); CPU_OR(&g_pl_back, mid, &little);
    g_pl_ready = 1;
}
// The replay thread's wait for a core (/proc/self/task/<tid>/schedstat, the second field: run_delay in ns) since the last placement: 1 when it grew more than 30 ms a second
// (about 1 ms a frame at 30 fps). g_pl_rtid is the replay thread the last placement saw (0: none yet)
static int g_pl_rtid; static unsigned long long g_pl_rwait; static uint64_t g_pl_rt_ns;
static uint64_t pl_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static int replay_widen(uint64_t now) {
    int widen = 0;
    if (g_pl_rtid > 0) {
        char path[64]; snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", g_pl_rtid);
        FILE *f = fopen(path, "r"); unsigned long long run = 0, wait = 0; int ok = 0;
        if (f) { ok = fscanf(f, "%llu %llu", &run, &wait) == 2; fclose(f); }
        if (ok && g_pl_rt_ns && now > g_pl_rt_ns && wait >= g_pl_rwait && (wait - g_pl_rwait) * 1000ull > (unsigned long long)(now - g_pl_rt_ns) * 30ull) widen = 1;
        if (ok) { g_pl_rwait = wait; g_pl_rt_ns = now; } else g_pl_rt_ns = 0;
    }
    return widen;
}
// DM_GUEST_BG (hle_thread.c): the game's threads that work in the background now go to the middle and small cores; the host gets both sets, so that a thread the frame
// waits for is back on the middle cluster at once, not at the next placement
static int g_pl_gb[64], g_pl_ngb, g_pl_main;
static uint64_t pl_mask(const cpu_set_t *s) { uint64_t m = 0; for (int c = 0; c < 64 && c < CPU_SETSIZE; c++) if (CPU_ISSET(c, s)) m |= 1ull << c; return m; }
static void pl_guest_back(const cpu_set_t *mid) {
    g_pl_ngb = nxhost_threads_back ? nxhost_threads_back(g_pl_gb, (int)(sizeof g_pl_gb / sizeof *g_pl_gb), pl_mask(mid), pl_mask(&g_pl_back)) : 0;
    g_pl_main = nxhost_main_tid ? nxhost_main_tid() : 0;
}
// After the placement: a thread the frame turned out to need meanwhile goes back to the middle cluster
static void pl_guest_recheck(const cpu_set_t *mid) {
    int now[64], n; if (!g_pl_ngb) return;
    n = nxhost_threads_back(now, (int)(sizeof now / sizeof *now), pl_mask(mid), pl_mask(&g_pl_back));
    for (int i = 0; i < g_pl_ngb; i++) { int k = 0; while (k < n && now[k] != g_pl_gb[i]) k++; if (k == n) sched_setaffinity(g_pl_gb[i], sizeof *mid, mid); }
}
static int pl_held(void) { return nxhost_replay_held && nxhost_replay_held(); }   // (a core is taken from the replay thread now)
static int pl_is_back(int tid) { for (int i = 0; i < g_pl_ngb; i++) if (g_pl_gb[i] == tid) return 1; return 0; }
static void pl_seen_replay(int rt) { if (rt != g_pl_rtid) { g_pl_rtid = rt; g_pl_rt_ns = 0; } }   // a new replay thread: its wait from the next placement
// DM_VK_PRIME_AUTO=1 (experimental, live; default DM_PERF_EXP, 0; with DM_VK_PRIME=1): the prime core goes to whichever of the replay thread and the game's main thread
// needs it now, decided twice a second by a thread of its own (vk-place; vka_prime.h has the rules) instead of being the replay's for good; the other one is on the middle
// cluster. In Mario Kart World's races on an AYN Thor most long frames wait for the game's main thread or its workers while the replay is done after half of the frame, and
// the prime core is 1.68 times a middle core there (cpu_capacity; 1.17 on a Snapdragon 855). It also ends the widening that keeps itself going: DM_VK_PRIME alone lets the
// replay onto the middle cluster while it waits for a core, and there it waits for the game's threads. Not used without a middle cluster; off for the run when the
// threads' times cannot be read or giving the main thread the core did not make its frames cheaper three times in a row. Every 30 s one line with both threads' time a
// frame on and off the prime core. While it is on, the host's own watchers (g_pl_bgx) also stay off the prime core
static const char *const g_pl_bgx[] = {"vk-place", "dm-lfthreads", "nxlog", NULL};
static pthread_mutex_t g_pa_mu = PTHREAD_MUTEX_INITIALIZER;   // everything g_pa_* below
static vka_prime g_pa; static cpu_set_t g_pa_fast, g_pa_mid;
static int g_pa_started, g_pa_dead, g_pa_on, g_pa_capped, g_pa_rt, g_pa_mt;   // the thread runs, off for the run, in use by the last placement, prime core capped, tids
static int pa_wanted(void) { int x = env_int("DM_PERF_EXP", 0); return env_int("DM_VK_PRIME", x) == 1 && env_int("DM_VK_PRIME_AUTO", x) != 0; }
static long pa_capacity(int c) {
    char path[96]; snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpu_capacity", c);
    FILE *f = fopen(path, "r"); long v = 0; if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}
static int g_pa_held;   // the watch over the recording has the replay on the middle cores (DM_VK_REPLAY_GUARD): the last look
static const cpu_set_t *pa_set(int who) {   // g_pa_mu held: a thread's cores
    if (g_pa_held && who == VKP_MAIN) return &g_pl_wide;   // (the replay's core is nobody's meanwhile: the main thread uses it while the system does not)
    return who != g_pa.owner ? &g_pa_mid : g_pa.wide || g_pa_capped ? &g_pl_wide : &g_pa_fast;
}
static int pa_times(int tid, unsigned long long *run, unsigned long long *wait) {
    char path[64]; snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", tid);
    FILE *f = fopen(path, "r"); if (!f) return 0;
    int ok = fscanf(f, "%llu %llu", run, wait) == 2; fclose(f);
    return ok;
}
static int pa_share(unsigned long long ns, uint64_t dt) { uint64_t v = ns * 1000 / dt; return v > 1000 ? 1000 : (int)v; }
typedef struct { double run, wait, frames; } pa_acc;
static void pa_cost(char *b, size_t n, const pa_acc *a) { if (a->frames >= 10) snprintf(b, n, "%.1f + %.1f ms", a->run / a->frames, a->wait / a->frames); else snprintf(b, n, "not seen"); }
static void *pa_main(void *arg) {
    (void)arg; prctl(PR_SET_NAME, "vk-place");
    unsigned long long last[2][2] = {{0}}; int tid0[2] = {0}, miss = 0, changes = 0; unsigned tick = 0;
    uint64_t t0 = 0, tlog = pl_now(); double had[2] = {0}, away = 0;   // seconds each had the prime core, and those with the replay moved off it
    pa_acc acc[2][2]; memset(acc, 0, sizeof acc);   // [thread][0 on the middle cluster, 1 on the prime core]
    for (;;) {
        struct timespec ts = {0, 500000000}; if (!t0) ts.tv_sec = 1;
        nanosleep(&ts, NULL);
        pthread_mutex_lock(&g_pa_mu);
        int on = g_pa_on && !g_pa_dead && pa_wanted(), tid[2] = {g_pa_rt, g_pa_mt};
        pthread_mutex_unlock(&g_pa_mu);
        float fps[3] = {0};
        if (!on || tid[0] <= 0 || tid[1] <= 0 || !nxhost_fps || !nxhost_fps(fps, 3) || fps[0] < 1) { t0 = 0; continue; }   // (no frames: a loading screen, the app away)
        unsigned long long v[2][2]; uint64_t now = pl_now();
        if (!pa_times(tid[0], &v[0][0], &v[0][1]) || !pa_times(tid[1], &v[1][0], &v[1][1])) {   // (a thread that ended: the next placement finds the new one)
            t0 = 0; if (++miss < 20) continue;
            pthread_mutex_lock(&g_pa_mu); g_pa_dead = 1; pthread_mutex_unlock(&g_pa_mu);
            fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: off, the threads' times cannot be read (/proc schedstat): DM_VK_PRIME's own placement\n");
            continue;
        }
        miss = 0;
        int fresh = !t0 || tid[0] != tid0[0] || tid[1] != tid0[1] || now <= t0;
        for (int i = 0; i < 2; i++) for (int k = 0; k < 2; k++) if (v[i][k] < last[i][k]) fresh = 1;
        uint64_t dt = fresh ? 1 : now - t0; unsigned long long d[2][2];
        for (int i = 0; i < 2; i++) { for (int k = 0; k < 2; k++) { d[i][k] = v[i][k] - last[i][k]; last[i][k] = v[i][k]; } tid0[i] = tid[i]; }
        t0 = now;
        if (fresh || dt > 3000000000ull) continue;
        double frames = fps[0] * (double)dt / 1e9;
        int run[2], wait[2]; for (int i = 0; i < 2; i++) { run[i] = pa_share(d[i][0], dt); wait[i] = pa_share(d[i][1], dt); }
        int capped = -1;
        if (tick++ % 10 == 0) {   // the prime core's clock cap below the middle cluster's (heat): its owner may use both
            int pc = first_cpu(&g_pa_fast), mc = first_cpu(&g_pa_mid);   // (the two sets are written once, before this thread starts)
            long pmax = pc >= 0 ? cpu_khz_of(pc, "scaling_max_freq") : 0, mmax = mc >= 0 ? cpu_khz_of(mc, "scaling_max_freq") : 0;
            capped = pmax > 0 && mmax > 0 && pmax < mmax;
        }
        pthread_mutex_lock(&g_pa_mu);
        int owner = g_pa.owner, wide = g_pa.wide, c0 = g_pa_capped, held0 = g_pa_held, held = pl_held(), moved = 0; g_pa_held = held;
        if (capped >= 0) g_pa_capped = capped;
        if (held || held0) away += (double)dt / 1e9;   // the watch has the replay off its core, or had it: this time says nothing about who should have the prime core
        else {
            if (!wide && !c0) for (int i = 0; i < 2; i++) { pa_acc *a = &acc[i][owner == i]; a->run += (double)d[i][0] / 1e6; a->wait += (double)d[i][1] / 1e6; a->frames += frames; }
            had[owner] += (double)dt / 1e9;
            moved = vka_prime_step(&g_pa, run, wait, (int)((double)(d[1][0] + d[1][1]) / 1e3 / frames));
        }
        int now_owner = g_pa.owner, now_wide = g_pa.wide, off = g_pa.off;
        if ((moved || g_pa_capped != c0 || held != held0) && g_pa_on) for (int i = 0; i < 2; i++) if (!(held && i == VKP_REPLAY)) { const cpu_set_t *to = pa_set(i); sched_setaffinity(tid[i], sizeof *to, to); }   // (refused while a core is parked: the next placement does it)
        if (off) g_pa_dead = 1;
        pthread_mutex_unlock(&g_pa_mu);
        if (now_owner != owner && ++changes <= 4)
            fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: the prime core to the %s (of the time: main thread %.0f %% running, %.0f %% waiting for a core; replay %.0f %%, %.0f %%)%s\n",
                    now_owner == VKP_MAIN ? "game's main thread" : "replay thread", run[1] / 10.0, wait[1] / 10.0, run[0] / 10.0, wait[0] / 10.0, changes == 4 ? "; further changes only in the 30 s line" : "");
        if (now_wide != wide) { static int nw; if (nw++ < 4) fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: the prime core's thread %s\n", now_wide ? "may use the middle cluster too (it waited for the prime core)" : "on the prime core alone again"); }
        if (off || now - tlog >= 30000000000ull) {
            char m1[48], m0[48], r1[48], r0[48]; pa_cost(m1, sizeof m1, &acc[1][1]); pa_cost(m0, sizeof m0, &acc[1][0]); pa_cost(r1, sizeof r1, &acc[0][1]); pa_cost(r0, sizeof r0, &acc[0][0]);
            fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO over %.0f s: the prime core with the main thread %.0f s, with the replay %.0f s, taken from it %.0f s (DM_VK_REPLAY_GUARD), %d changes so far; a frame, running + waiting for a core: "
                            "main thread on the prime core %s, on the middle ones %s; replay on the prime core %s, on the middle ones %s\n", had[0] + had[1] + away, had[1], had[0], away, changes, m1, m0, r1, r0);
            if (off) fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: off, the prime core did not make the main thread's frames cheaper %d times in a row: DM_VK_PRIME's own placement for the rest of the run\n", (int)VKP_BAD);
            tlog = now; had[0] = had[1] = away = 0; memset(acc, 0, sizeof acc);
        }
    }
    return NULL;
}
// At each placement with DM_VK_PRIME=1, g_pa_mu held: whether the sampler decides (it starts here, once)
static int pa_use(const cpu_set_t *fast, const cpu_set_t *mid) {
    g_pa_on = 0;
    if (g_pa_dead || !pa_wanted()) return 0;
    if (CPU_COUNT(fast) != 1) { g_pa_dead = 1; fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: off, this phone has %d cores at the top clock and the rules are for one\n", CPU_COUNT(fast)); return 0; }
    if (!g_pa_started) {
        int pc = first_cpu(fast), mc = first_cpu(mid);
        long p = pc >= 0 ? pa_capacity(pc) : 0, m = mc >= 0 ? pa_capacity(mc) : 0; const char *by = "cpu_capacity";
        if (p <= 0 || m <= 0) { p = pc >= 0 ? cpu_max_khz(pc) : 0; m = mc >= 0 ? cpu_max_khz(mc) : 0; by = "top clocks"; }
        int ratio = p > 0 && m > 0 ? (int)(p * 1000 / m) : 1000;
        g_pa_fast = *fast; g_pa_mid = *mid; vka_prime_init(&g_pa, ratio, CPU_COUNT(mid));
        g_pa_started = 1; pthread_t t;
        if (!nxhost_fps || pthread_create(&t, NULL, pa_main, NULL)) { g_pa_dead = 1; fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: off, %s\n", nxhost_fps ? "its thread did not start" : "this host tells no frame rate"); return 0; }
        pthread_detach(t);
        fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO=1: the prime core to the replay or the game's main thread, by their load (the prime core is %.2f times a middle one by its %s)\n", g_pa.ratio / 1000.0, by);
    }
    return g_pa_on = 1;
}
static int prime_place(int mode, const cpu_set_t *fast, const cpu_set_t *mid) {
    static int uc_logged, wlog;
    pl_sets(fast, mid); pl_guest_back(mid);
    pthread_mutex_lock(&g_pa_mu); g_pa_held = pl_held();
    int au = mode == 1 && pa_use(fast, mid);   // DM_VK_PRIME_AUTO: the sampler decides for the replay and the main thread
    if (!au) g_pa_on = 0;
    // Widen: the replay waited for its core(s), or the prime core is capped below the middle cluster
    int widen = replay_widen(pl_now());
    int pc = first_cpu(fast), mc = first_cpu(mid);
    long pmax = pc >= 0 ? cpu_khz_of(pc, "scaling_max_freq") : 0, mmax = mc >= 0 ? cpu_khz_of(mc, "scaling_max_freq") : 0;
    if (pmax > 0 && mmax > 0 && pmax < mmax) widen |= 2;
    if (au) widen = wlog = 0;
    if (mode == 1 && widen != wlog) { wlog = widen; fprintf(stderr, "[nxlaunch] DM_VK_PRIME: the replay thread %s\n", !widen ? "on the prime core(s) again" : widen & 2 ? "widened to prime plus middle (the prime core's clock is capped below the middle cluster's)" : "widened to prime plus middle (it waited for a core)"); }
    DIR *d = opendir("/proc/self/task"); if (!d) { pthread_mutex_unlock(&g_pa_mu); return 0; }
    int placed = 0, rt = 0, mt = 0; struct dirent *e;
    while ((e = readdir(d))) {
        int tid = atoi(e->d_name); if (tid <= 0) continue;
        char path[64], name[32] = ""; snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
        FILE *f = fopen(path, "r"); if (!f) continue;
        if (!fgets(name, sizeof name, f)) name[0] = 0; fclose(f);
        name[strcspn(name, "\n")] = 0;
        const cpu_set_t *to = NULL;
        if (!strcmp(name, "vk-replay")) {
            rt = tid; if (mode == 1 && pl_held()) continue;
            if (mode == 2) {   // its cores stay; the clamp once per thread
                if (tid != g_uc_tid) {
                    int r = uclamp_min_set(tid, 1024);
                    if (!r) { g_uc_tid = tid; placed++; fprintf(stderr, "[nxlaunch] DM_VK_PRIME=2: the replay thread %d has uclamp_min 1024\n", tid); }
                    else if (!uc_logged) { uc_logged = 1; fprintf(stderr, "[nxlaunch] DM_VK_PRIME=2: uclamp_min refused (%s): the replay thread keeps the scheduler's clamp\n", strerror(r)); }
                }
                continue;
            }
            to = au ? pa_set(VKP_REPLAY) : widen ? &g_pl_wide : fast;
        } else if (!strncmp(name, "0x1001 ", 7) && tid == g_pl_main) { mt = tid; to = au ? pa_set(VKP_MAIN) : mid; }   // (the game's main thread; unnamed host threads it made have its name too)
        else if (!strncmp(name, "0x", 2)) to = pl_is_back(tid) ? &g_pl_back : mid;
        else {
            for (int k = 0; au && g_pl_bgx[k] && !to; k++) if (!strcmp(name, g_pl_bgx[k])) to = &g_pl_back;
            for (int k = 0; g_pl_fg[k] && !to; k++) if (!strcmp(name, g_pl_fg[k])) to = mid;
            for (int k = 0; g_pl_bg[k] && !to; k++) if (!strcmp(name, g_pl_bg[k])) to = pl_bg_to(name);
        }
        if (!to) continue;
        cpu_set_t cur;
        if (!sched_getaffinity(tid, sizeof cur, &cur) && CPU_EQUAL(&cur, to)) continue;
        if (!sched_setaffinity(tid, sizeof *to, to)) placed++;
    }
    closedir(d);
    pl_seen_replay(rt); g_pa_rt = rt; g_pa_mt = mt;
    pthread_mutex_unlock(&g_pa_mu);
    pl_guest_recheck(mid);
    return placed;
}
// DM_VK_PIN_BG (default 1; read at each placement; 0: the Use fast cores placement below as it was): with a middle cluster, Use fast cores also places the threads it left on
// every core, so none of them takes the replay's fast core: the frame's helper threads (g_pl_fg) on the middle cluster, the background ones (g_pl_bg: pipeline builds, prewarm,
// the cache saver, the memory counters) on the middle and small cores, and the replay widens to fast plus middle until the next placement when it waited for a core more than
// 30 ms a second (replay_widen; the pace line's 'replay ... waited for a core' was 5-17 ms a frame in MKW with the background builds on the prime core). Without a middle
// cluster: as with 0. A thread keeps its cores after a live change to 0 until the next start
static void pl_note(char *buf, size_t cap, const char *name) {   // a name once into the first placement's log line
    size_t l = strlen(name), bl = strlen(buf);
    for (const char *p = buf; (p = strstr(p, name)); p += l) if ((p == buf || p[-1] == ' ') && (p[l] == ' ' || !p[l])) return;
    if (bl + l + 2 < cap) { if (bl) buf[bl++] = ' '; memcpy(buf + bl, name, l + 1); }
}
static int pin_bg_place(const cpu_set_t *fast, const cpu_set_t *mid) {
    static int wlog, logged;
    pl_sets(fast, mid); pl_guest_back(mid);
    int widen = replay_widen(pl_now());
    if (widen != wlog) { wlog = widen; fprintf(stderr, "[nxlaunch] DM_VK_PIN_BG: the replay thread %s\n", widen ? "widened to fast plus middle (it waited for a core)" : "on the fast core(s) again"); }
    DIR *d = opendir("/proc/self/task"); if (!d) return 0;
    char lf[160] = "", lm[256] = "", lb[256] = ""; int games = 0;
    int placed = 0, rt = 0; struct dirent *e;
    while ((e = readdir(d))) {
        int tid = atoi(e->d_name); if (tid <= 0) continue;
        char path[64], name[32] = ""; snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
        FILE *f = fopen(path, "r"); if (!f) continue;
        if (!fgets(name, sizeof name, f)) name[0] = 0; fclose(f);
        name[strcspn(name, "\n")] = 0;
        const cpu_set_t *to = NULL;
        if (!strcmp(name, "vk-replay")) { rt = tid; to = widen ? &g_pl_wide : fast; pl_note(lf, sizeof lf, name); if (pl_held()) continue; }
        else if (!strcmp(name, "vk-enc")) { to = mid; pl_note(lm, sizeof lm, name); }
        else if (!strncmp(name, "0x", 2)) { to = pl_is_back(tid) ? &g_pl_back : mid; games++; }
        else {
            for (int k = 0; g_pl_fg[k] && !to; k++) if (!strcmp(name, g_pl_fg[k])) { to = mid; pl_note(lm, sizeof lm, name); }
            for (int k = 0; g_pl_bg[k] && !to; k++) if (!strcmp(name, g_pl_bg[k])) { to = pl_bg_to(name); pl_note(lb, sizeof lb, name); }
        }
        if (!to) continue;
        cpu_set_t cur;
        if (!sched_getaffinity(tid, sizeof cur, &cur) && CPU_EQUAL(&cur, to)) continue;
        if (!sched_setaffinity(tid, sizeof *to, to)) placed++;   // fails while a core is parked: the next call places it
    }
    closedir(d);
    pl_guest_recheck(mid);
    pl_seen_replay(rt);
    if (!logged && rt) {
        logged = 1;
        fprintf(stderr, "[nxlaunch] DM_VK_PIN_BG: fast (%d core(s)): %s; middle (%d): %s and %d game thread(s); middle and small (%d, never the fast cores): %s\n",
                CPU_COUNT(fast), lf, CPU_COUNT(mid), lm[0] ? lm : "-", games, CPU_COUNT(&g_pl_back), lb[0] ? lb : "- (none running yet)");
    }
    return placed;
}
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_pinThreads(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
    static cpu_set_t fast, mid; static int ready;
    if (!ready) {
        int n = (int)sysconf(_SC_NPROCESSORS_CONF); if (n > CPU_SETSIZE) n = CPU_SETSIZE;
        long top = 0;
        for (int c = 0; c < n; c++) { long k = cpu_max_khz(c); if (k > top) top = k; }
        if (!top) return -1;   // no cpufreq: leave the scheduler alone
        // Fast: the cores at the top clock. Middle: the others at 75 % of it or more (a mid cluster: 2.8 of 3.19 GHz on a Snapdragon 8 Gen 2, 3.53 of 4.32 on an
        // 8 Elite), never the small cores (1.8 of 2.8 on an older big.LITTLE). Without a middle group the encoder and the game share the fast cores
        CPU_ZERO(&fast); CPU_ZERO(&mid);
        for (int c = 0; c < n; c++) { long k = cpu_max_khz(c); if (k == top) CPU_SET(c, &fast); else if (k * 4 >= top * 3) CPU_SET(c, &mid); }
        if (!CPU_COUNT(&mid)) mid = fast;
        ready = 1;
        fprintf(stderr, "[nxlaunch] thread placement: the replay thread on %d core(s) at %ld MHz, the encoder and the game on %d%s\n",
                CPU_COUNT(&fast), top / 1000, CPU_COUNT(&mid), CPU_EQUAL(&mid, &fast) ? " (the same: no middle cluster)" : "");
    }
    {   // DM_VK_PRIME (above): 0 is the placement below, unchanged
        static int last = -1;
        int mode = env_int("DM_VK_PRIME", env_int("DM_PERF_EXP", 0)), want = mode;
        if (mode < 0 || mode > 2) mode = 0;
        if (mode && (CPU_COUNT(&fast) > 2 || CPU_EQUAL(&mid, &fast))) mode = 0;
        if (mode != last && (last >= 0 || mode)) fprintf(stderr, "[nxlaunch] DM_VK_PRIME=%d: %s\n", want, mode == 1 ? "the replay thread on the prime core(s), the frame's other threads on the middle cluster, background threads on the middle and small cores"
                                                                        : mode == 2 ? "the replay thread with uclamp_min 1024, the frame's other threads on the middle cluster, background threads on the middle and small cores"
                                                                        : want ? "not used (more than 2 cores at the top clock, no middle cluster or an unknown mode): the placement of Use fast cores" : "the placement of Use fast cores");
        last = mode;
        if (g_uc_tid && mode != 2) { uclamp_min_set(g_uc_tid, 0); g_uc_tid = 0; }   // (left mode 2: the clamp back to none)
        if (!mode && (pa_wanted() || env_int("DM_VK_PRIME_AUTO", 0))) { static int n; if (!n++) fprintf(stderr, "[nxlaunch] DM_VK_PRIME_AUTO: not used, DM_VK_PRIME is 0 (it needs 1) or this phone has no prime core beside a middle cluster\n"); }
        if (mode != 1) { pthread_mutex_lock(&g_pa_mu); g_pa_on = 0; pthread_mutex_unlock(&g_pa_mu); }   // (the sampler rests)
        if (mode) return prime_place(mode, &fast, &mid);
    }
    {   // DM_VK_PIN_BG (above): 0, or no middle cluster, is the placement below, unchanged
        static int lastbg = -1;
        int bg = env_int("DM_VK_PIN_BG", 1) ? 1 : 0;
        if (bg && CPU_EQUAL(&mid, &fast)) bg = 0;
        if (bg != lastbg) { if (lastbg >= 0 || bg) fprintf(stderr, "[nxlaunch] DM_VK_PIN_BG=%d: %s\n", bg, bg ? "the frame's helper threads on the middle cluster, background threads on the middle and small cores, the replay widened when it waits"
                                                                                                    : "only the replay, the encoder and the game's threads placed"); lastbg = bg; }
        if (bg) return pin_bg_place(&fast, &mid);
    }
    DIR *d = opendir("/proc/self/task"); if (!d) return 0;
    int placed = 0; struct dirent *e;
    while ((e = readdir(d))) {
        int tid = atoi(e->d_name); if (tid <= 0) continue;
        char path[64], name[32] = ""; snprintf(path, sizeof path, "/proc/self/task/%d/comm", tid);
        FILE *f = fopen(path, "r"); if (!f) continue;
        if (!fgets(name, sizeof name, f)) name[0] = 0; fclose(f);
        name[strcspn(name, "\n")] = 0;
        int g = !strcmp(name, "vk-replay") ? 1 : !strcmp(name, "vk-enc") || !strncmp(name, "0x", 2) ? 2 : 0;
        if (!g || (g == 1 && pl_held())) continue;   // not a placed thread; looked at again next time (a thread may be renamed after it starts)
        // Checked every call, not once: the replay thread starts under the name of the game thread that made it, and Android resets every thread to all cores
        // when it moves the app between foreground and background
        const cpu_set_t *to = g == 1 ? &fast : &mid; cpu_set_t cur;
        if (!sched_getaffinity(tid, sizeof cur, &cur) && CPU_EQUAL(&cur, to)) continue;
        if (!sched_setaffinity(tid, sizeof *to, to)) placed++;   // fails while a core is parked (core control at low load): the next call places it
    }
    closedir(d);
    return placed;
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_fpsLimitSet(JNIEnv *env, jclass cls, jint fps) { (void)env; (void)cls; if (nxhost_fps_limit_set) nxhost_fps_limit_set(fps); }
// Full game speed at low frame rates, live from the in-game panel (Native.decoupleSet)
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_decoupleSet(JNIEnv *env, jclass cls, jboolean on) { (void)env; (void)cls; if (nxhost_fps_decouple_set) nxhost_fps_decouple_set(on ? 1 : 0); }
// Hold 60 fps, live from the in-game panel (Native.hold60Set)
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_hold60Set(JNIEnv *env, jclass cls, jboolean on) { (void)env; (void)cls; if (nxhost_fps_hold60_set) nxhost_fps_hold60_set(on ? 1 : 0); }
// A cheat on or off by its key, live from the in-game panel's Cheats section (Native.cheatSet): 1 now in that state, 0 no plain cheat, -1 no such key, -2 not in this host
#pragma weak nxhost_cheat_set
int nxhost_cheat_set(const char *key, int on);   // hle_cheats.c dm_cheat_set
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_cheatSet(JNIEnv *env, jclass cls, jstring key, jboolean on) {
    (void)cls; if (!nxhost_cheat_set) return -2;
    char *k = jstr(env, key); int r = k ? nxhost_cheat_set(k, on ? 1 : 0) : -1; free(k); return r;
}
// Game resolution of a game that sizes its scenes by the graphics scale, live from the in-game panel (Native.graphicsModeSet): the host changes the scale and operation mode
// and posts the console's notifications (300, 30 / 31), which the game answers by querying them again
#pragma weak nxhost_graphics_mode_set
void nxhost_graphics_mode_set(int scale, int opmode);   // hle_oe.c: -1 = the game's own
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_graphicsModeSet(JNIEnv *env, jclass cls, jint scale, jint opmode) {
    (void)env; (void)cls; if (!nxhost_graphics_mode_set) return JNI_FALSE;
    nxhost_graphics_mode_set(scale, opmode); return JNI_TRUE;
}
// The same with the graphics size of a game whose size gate draws below its scales (Native.graphicsStateSet): scale, mode and size together, one round of notifications
#pragma weak nxhost_graphics_set
void nxhost_graphics_set(int scale, int opmode, int w, int h);   // hle_oe.c: 0x0 = the game's own size
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_graphicsStateSet(JNIEnv *env, jclass cls, jint scale, jint opmode, jint w, jint h) {
    (void)env; (void)cls; if (!nxhost_graphics_set) return JNI_FALSE;
    nxhost_graphics_set(scale, opmode, w, h); return JNI_TRUE;
}
// Resolution and Upscaling quality of a game with a render_cfg row, live from the in-game panel (Native.renderSet): the host keeps the setting pending and posts notification 31
#pragma weak nxhost_render_set
void nxhost_render_set(int outh, int pct, int quality);   // hle_render.c: -1 keeps one
JNIEXPORT jboolean JNICALL Java_dev_nxnative_android_Native_renderSet(JNIEnv *env, jclass cls, jint outh, jint pct, jint quality) {
    (void)env; (void)cls; if (!nxhost_render_set) return JNI_FALSE;
    nxhost_render_set(outh, pct, quality); return JNI_TRUE;
}
// Dynamic resolution, live from the in-game panel (Native.drsSet)
#pragma weak nxhost_drs_set
void nxhost_drs_set(int min_pct, int max_pct);   // probe.c: Donkey Kong Bananza's dynamic resolution range, % of the window (0 = the game's own)
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_drsSet(JNIEnv *env, jclass cls, jint lo, jint hi) { (void)env; (void)cls; if (nxhost_drs_set) nxhost_drs_set(lo, hi); }
// The in-game panel's Upscaler rows (SidePanel, GameUpscaler.shown): whether the running game dispatched a network DM_VK_NDSR can replace; -1 when this host cannot say
#pragma weak nxhost_ndsr_status
int nxhost_ndsr_status(void);   // vka_draw.c
JNIEXPORT jint JNICALL Java_dev_nxnative_android_Native_ndsrStatus(JNIEnv *env, jclass cls) { (void)env; (void)cls; return nxhost_ndsr_status ? nxhost_ndsr_status() : -1; }
// The boot hold's screen (PrepareScreen): "<done> <total> <seconds left, -1 not known yet>" while the first submission waits for the game's pipelines (DM_VK_PREPARE), "" before, "-" once
// it is over (or with a host that has none); its Skip button ends the wait
#pragma weak nxhost_pso_prepare_status
#pragma weak nxhost_pso_prepare_skip
void nxhost_pso_prepare_status(char *buf, size_t n);   // vka_pso.c
void nxhost_pso_prepare_skip(void);
JNIEXPORT jstring JNICALL Java_dev_nxnative_android_Native_prepareStatus(JNIEnv *env, jclass cls) {
    (void)cls; char buf[96] = "-";
    if (nxhost_pso_prepare_status) nxhost_pso_prepare_status(buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}
JNIEXPORT void JNICALL Java_dev_nxnative_android_Native_prepareSkip(JNIEnv *env, jclass cls) { (void)env; (void)cls; if (nxhost_pso_prepare_skip) nxhost_pso_prepare_skip(); }
// The skipped-work notice (SkipNotice): "<percent> <causes>" once the replay's warning fired (DM_VK_SKIP_WARN), else ""
#pragma weak nxhost_skip_status
void nxhost_skip_status(char *buf, size_t n);   // vka_exec.c
JNIEXPORT jstring JNICALL Java_dev_nxnative_android_Native_skipStatus(JNIEnv *env, jclass cls) {
    (void)cls; char buf[256] = "";
    if (nxhost_skip_status) nxhost_skip_status(buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}
