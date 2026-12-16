/* Host services for POSIX (the Android build, port/android/): plat_host.c's counterpart.  Fibers on
 * aarch64 (fiber_a64.S), logging (stderr, which the Android loader tees into bc.log and logcat),
 * files, the low memory RT64 reads, the FPU mode.
 *
 * Everything the game can be given a host address of must be below 4 GB (N64 memory holds 4-byte
 * pointers).  The game library is loaded at a fixed address just above N64 memory (0x80800000,
 * android/loader), so its own code and data are; the fiber stacks and the low memory are therefore
 * static arrays of the library (in its .bss: no file space).  The C heap is above 4 GB on Android:
 * only host code keeps heap blocks (the game is never given one), as in the AddressSanitizer build. */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
/* (BC_NO_LOGCAT: the static test build, android.mk headless-a64, run under qemu: no liblog, no tee) */
#if defined(__ANDROID__) && !defined(BC_NO_LOGCAT)
#define BC_LOGCAT 1
#include <android/log.h>
#endif
#include "plat_host.h"
#include "audio/port_audio.h"

#if !defined(__aarch64__)
#error "plat_host_posix.c: fibers are written for aarch64 (fiber_a64.S)"
#endif

/* the symbol of the library the N64 data symbols are written relative to (gensyms.py linkelf,
 * android/android.mk): a shared library's PC-relative references can't reach absolute symbols */
const unsigned char bc_n64_anchor[16];

int host_verbose;
int host_gui;
void *host_gui_window;
const char *host_log_path;
HostProf host_prof;
/* (host_message's box: the Android loader's, through SDL; NULL elsewhere) */
void (*host_message_box)(const char *text, int error);

static FILE *g_trace;
static char g_trace_buf[1 << 16];
static unsigned g_trace_len;

void *host_fopen(const char *path, const char *mode) {
    return fopen(path, mode);
}

double host_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double) t.tv_sec * 1000.0 + (double) t.tv_nsec / 1e6;
}

void host_message(const char *text, int error) {
    fprintf(stderr, "message box (%s)%s: %s\n", error ? "error" : "warning",
            host_no_msgbox ? ", not shown (--no-msgbox)" : "", text);
    fflush(stderr);
    if (host_no_msgbox || host_message_box == NULL) return;
    host_message_box(text, error);
}

/* ---- fibers ---------------------------------------------------------------------------------------- */
typedef struct HostCtx {
    uint64_t x19_x28[10], fp, lr, sp, d8_d15[8];
} HostCtx;
/* (the offsets fiber_a64.S uses) */
_Static_assert(__builtin_offsetof(HostCtx, fp) == 80 && __builtin_offsetof(HostCtx, sp) == 96 &&
               __builtin_offsetof(HostCtx, d8_d15) == 104 && sizeof(HostCtx) == 168, "HostCtx layout");
void host_ctx_switch(HostCtx *from, const HostCtx *to);   /* fiber_a64.S */
void host_ctx_start(void);

typedef struct Fiber {
    HostCtx ctx;
    void (*fn)(void *);
    void *arg;
    int stack;   /* index in g_stacks, -1: the thread's own */
} Fiber;

/* 1 MB per fiber (as plat_host.c's reservation), below 4 GB with the library */
#define FIBER_STACK 0x100000
#define FIBER_STACKS 24
/* the game's stacks, all below 4 GB in the library's .bss, in one block in this order (host_run_low):
 *   boot   the stack of the thread the whole game runs on (BOOT_STACK, plus BOOT_ART_PAD at its
 *          bottom for what Android's runtime takes of a thread's stack: its guard and protected pages
 *          and its overflow reserve); the thread's stack as pthread and ART know it
 *   fibers the game threads' fiber stacks, ABOVE the boot thread's stack.
 * Why: Android's runtime refuses a Java call (JNI Call*Method, which SDL's video, cursor, message box
 * and audio use) made with the stack pointer below the calling thread's stack end (ART
 * art_method.cc ArtMethod::Invoke: frame address < GetStackEnd -> StackOverflowError, and the call
 * returns 0/NULL).  The game used to run on a stack of its own switched to on SDL's thread, whose
 * real stack is far above 4 GB: every Java call from the game failed (a test on a Retroid Pocket Duo:
 * SDL_CreateWindow failed, and SDL's message box aborted in GetObjectClass(NULL)).  Now the game runs
 * on a thread of its own whose stack is the boot block; the fiber stacks lie above that stack's end,
 * so calls from a fiber pass the check too (it checks the lower bound only).  64 KB-aligned: ART
 * mprotects the lowest pages (any page size up to 64 KB). */
#define BOOT_STACK 0x800000
#define BOOT_ART_PAD 0x40000
static struct {
    unsigned char boot[BOOT_ART_PAD + BOOT_STACK];
    unsigned char fibers[FIBER_STACKS][FIBER_STACK];
} g_low_stacks __attribute__((aligned(0x10000)));
#define g_stacks g_low_stacks.fibers
static unsigned char g_stack_used[FIBER_STACKS];
static Fiber g_main;
static Fiber *g_cur;
/* a fiber deleted while it ran (a thread that destroys itself, as the front end's pak thread does
 * before it is created again): its stack is released once another fiber runs; the Fiber itself stays
 * until it is deleted again (os_thread.c deletes a re-created thread's old fiber), as the Windows
 * build's DeleteFiber, which refuses the running fiber, leaves it */
static Fiber *g_zombie;

static void release_stack(Fiber *f) {
    if (f->stack >= 0) g_stack_used[f->stack] = 0;
    f->stack = -1;
}

static void reap(void) {
    Fiber *z = g_zombie;
    if (z == NULL || z == g_cur) return;
    g_zombie = NULL;
    release_stack(z);
}

static void fiber_entry(void *p) {
    Fiber *f = (Fiber *) p;
    int local;
    reap();
    if ((uintptr_t) &local >> 32) host_fatal("a fiber stack is above 4 GB (%p)", (void *) &local);
    host_set_fpu_mode();
    f->fn(f->arg);
    host_fatal("fiber function returned");
}

HostFiber host_fiber_init(void) {
    g_main.stack = -1;
    g_cur = &g_main;
    return &g_main;
}

HostFiber host_fiber_create(void (*fn)(void *), void *arg) {
    Fiber *f = (Fiber *) calloc(1, sizeof *f);
    int i;
    if (f == NULL) host_fatal("out of memory (fiber)");
    for (i = 0; i < FIBER_STACKS && g_stack_used[i]; i++) {}
    if (i == FIBER_STACKS) host_fatal("more than %d fibers", FIBER_STACKS);
    g_stack_used[i] = 1;
    f->stack = i;
    f->fn = fn;
    f->arg = arg;
    f->ctx.x19_x28[0] = (uint64_t) (uintptr_t) f;              /* x19: the argument */
    f->ctx.x19_x28[1] = (uint64_t) (uintptr_t) fiber_entry;    /* x20: the function */
    f->ctx.lr = (uint64_t) (uintptr_t) host_ctx_start;
    f->ctx.sp = (uint64_t) (uintptr_t) (g_stacks[i] + FIBER_STACK);
    return f;
}

void host_fiber_switch(HostFiber p) {
    Fiber *f = (Fiber *) p, *from = g_cur;
    if (f == from) return;
    g_cur = f;
    host_ctx_switch(&from->ctx, &f->ctx);
    reap();   /* (back on FROM: a fiber that deleted itself has stopped running) */
}

void host_fiber_delete(HostFiber p) {
    Fiber *f = (Fiber *) p;
    if (f == NULL || f == &g_main) return;
    if (f == g_cur) {
        reap();
        g_zombie = f;
        return;
    }
    if (f == g_zombie) g_zombie = NULL;
    release_stack(f);
    free(f);
}

/* the whole game on a thread whose stack is below 4 GB (plat_host.h host_run_low; g_low_stacks above):
 * the calling thread's own stack is above 4 GB.  FN runs on the new thread; this one waits for it.  On
 * Android FN must attach the thread to Java first thing, while nothing lies on the fiber stacks (ART
 * discards the pages of the stack below the attaching frame: Thread::InstallImplicitProtection). */
static int (*g_boot_fn)(void *);
static void *g_boot_arg;
static int g_boot_ret;
static unsigned char g_boot_altstack[0x10000] __attribute__((aligned(16)));

static void *boot_thread(void *p) {
    stack_t ss;
    (void) p;
    /* (crash_posix.c's handler runs on an alternate stack, which is per thread) */
    ss.ss_sp = g_boot_altstack;
    ss.ss_size = sizeof g_boot_altstack;
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);
    host_set_fpu_mode();
    g_boot_ret = g_boot_fn(g_boot_arg);
    return NULL;
}

int host_run_low(int (*fn)(void *), void *arg) {
    pthread_attr_t a;
    pthread_t t;
    int e;
    g_boot_fn = fn;
    g_boot_arg = arg;
    pthread_attr_init(&a);
    e = pthread_attr_setstack(&a, g_low_stacks.boot, sizeof g_low_stacks.boot);
    if (e == 0) e = pthread_create(&t, &a, boot_thread, NULL);
    pthread_attr_destroy(&a);
    host_log("host: the game thread's stack 0x%08llX-0x%08llX, fiber stacks 0x%08llX-0x%08llX%s%s\n",
             (unsigned long long) (uintptr_t) g_low_stacks.boot,
             (unsigned long long) (uintptr_t) (g_low_stacks.boot + sizeof g_low_stacks.boot),
             (unsigned long long) (uintptr_t) g_low_stacks.fibers,
             (unsigned long long) (uintptr_t) (g_low_stacks.fibers + FIBER_STACKS),
             e ? "; can't start the thread: " : "", e ? strerror(e) : "");
    if (e != 0) host_fatal("Can't start the game's thread (stack below 4 GB): %s", strerror(e));
    pthread_join(t, NULL);
    return g_boot_ret;
}

/* ---- logging, files -------------------------------------------------------------------------------- */
void host_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

int host_env(const char *name) {
    return getenv(name) != NULL;
}

/* before the process ends: stdout and stderr go through a pipe that the Android loader's thread copies
 * into bc.log and logcat; give it time to take the last lines (an exit right away would lose the
 * message that says why) */
void host_log_drain(void) {
    fflush(stdout);
    fflush(stderr);
#ifdef BC_LOGCAT
    usleep(300000);
#endif
}

static void trace_flush(void) {
    if (g_trace != NULL && g_trace_len) {
        fwrite(g_trace_buf, 1, g_trace_len, g_trace);
        fflush(g_trace);
    }
    g_trace_len = 0;
}

void host_fatal(const char *fmt, ...) {
    va_list ap;
    static char msg[4096];
    fflush(stdout);
    trace_flush();
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "FATAL: %s\n", msg);
    fflush(stderr);
#ifdef BC_LOGCAT
    __android_log_print(ANDROID_LOG_FATAL, "BlastDecorps", "FATAL: %s", msg);
#endif
    host_log_drain();
    if (host_gui) host_message(msg, 1);
    _exit(2);
}

int host_trace_open(const char *path) {
    g_trace = fopen(path, "wb");
    return g_trace != NULL ? 0 : -1;
}

/* the same bytes as the Windows builds' (text as stdio's "w" mode writes it there: \n -> \r\n) */
void host_trace(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    int n, i;
    if (g_trace == NULL) return;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int) sizeof line) n = sizeof line - 1;
    if (g_trace_len + 2 * (unsigned) n > sizeof g_trace_buf) trace_flush();
    for (i = 0; i < n; i++) {
        if (line[i] == '\n') g_trace_buf[g_trace_len++] = '\r';
        g_trace_buf[g_trace_len++] = line[i];
    }
}

void *host_read_file(const char *path, unsigned *size) {
    FILE *f = fopen(path, "rb");
    long n;
    void *p;
    if (f == NULL) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    p = malloc(n > 0 ? (size_t) n : 1);
    if (p == NULL || (n > 0 && fread(p, 1, (size_t) n, f) != (size_t) n)) {
        fclose(f);
        free(p);
        return NULL;
    }
    fclose(f);
    if (size) *size = (unsigned) n;
    return p;
}

int host_write_file(const char *path, const void *data, unsigned size) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return -1;
    if (fwrite(data, 1, size, f) != size) {
        fclose(f);
        return -1;
    }
    return fclose(f);
}

void *host_realloc(void *p, unsigned size) {
    void *q = realloc(p, size);
    if (q == NULL) host_fatal("out of memory");
    return q;
}

/* --sync's and --calls's function-entry hooks: MSVC x64 only */
int host_entry_hook(unsigned fn) {
    (void) fn;
    return -1;
}

/* ---- host memory RT64 reads through its extended RDRAM addresses (plat_host.h) ----
 * Between RDRAM's end and 4 GB: a static array of the library, which is loaded there. */
#define LOW_SIZE 0x100000u
unsigned host_low_test;
static unsigned char g_low[LOW_SIZE] __attribute__((aligned(16)));
static unsigned g_low_used, g_low_fails;

int host_low_reserve(void) {
    uintptr_t a = (uintptr_t) g_low;
    return a >= 0x80800000u && a + LOW_SIZE <= ((uintptr_t) 1 << 32) ? 0 : -1;
}

void *host_low_alloc(unsigned size, const char *who) {
    unsigned char *p;
    size = (size + 15) & ~15u;
    if (host_low_reserve() != 0 || size > LOW_SIZE - g_low_used) {
        if (g_low_fails++ == 0)
            host_log("live: no host memory below 4 GB for %s (%u bytes; %s): logged once\n", who, size,
                     host_low_reserve() != 0 ? "the library is not where it belongs" : "the reservation is full");
        return NULL;
    }
    p = g_low + g_low_used;
    g_low_used += size;
    return p;
}

void host_low_summary(void) {
    host_log("live: low memory: %u KB at 0x%08llX (the library's own), %u KB used, %u requests refused\n",
             LOW_SIZE / 1024, (unsigned long long) (uintptr_t) g_low, g_low_used / 1024, g_low_fails);
}

void host_set_fpu_mode(void) {
    /* FPCR.FZ (bit 24): denormal results (and inputs) flushed to zero, like the VR4300's FPCSR FS (and
     * MXCSR FTZ on x64; aarch64 has no output-only flush).  Rounding: nearest (default), as FPCSR RM_RN. */
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (uint64_t) 1 << 24;
    __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
}

void (*host_exit_hook)(void);

void host_exit(int code) {
    void (*hook)(void) = host_exit_hook;
    host_exit_hook = NULL;
    if (hook != NULL) hook();
    port_audio_close();
    trace_flush();
    if (g_trace != NULL) fclose(g_trace);
    g_trace = NULL;
    host_log_drain();
    _exit(code);
}

/* --watch: Windows only (it single-steps through a vectored exception handler) */
int host_watch_set(const char *s) {
    fprintf(stderr, "watch: --watch %s is not supported in this build\n", s);
    return -1;
}

void host_watch_frame(unsigned frame) {
    (void) frame;
}

void host_trace_flush_raw(void) {
    trace_flush();
}
