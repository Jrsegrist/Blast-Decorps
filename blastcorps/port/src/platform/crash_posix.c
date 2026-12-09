/* Crash reports for POSIX (the Android build): crash.c's counterpart, smaller.  A fatal signal
 * (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP) or host_crash_now writes a report (the signal,
 * the faulting address, the registers, a frame-pointer backtrace with symbol names from dladdr, the
 * game state) to stderr (bc.log and logcat on Android) and bc-crash-YYYYMMDD-HHMMSS.txt in the crash
 * folder, then exits with code 4.  No minidump. */
#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include "plat_host.h"

void host_log_drain(void);   /* plat_host_posix.c */
int host_no_msgbox;
static char g_dir[1024];
static const char *g_kind = "bc", *g_version = "";
static void (*g_describe)(char *buf, unsigned size);
static void (*g_after)(void);
static volatile int g_crashing;
static int g_fd = -1;
static char g_altstack[64 * 1024];
void (*host_crash_test_cxx)(void);

int host_snprintf(char *buf, unsigned size, const char *fmt, ...) {
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

/* a line to stderr and the report file */
static void out(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int) sizeof line) n = sizeof line - 1;
    if (write(2, line, (size_t) n) < 0) {}
    if (g_fd >= 0 && write(g_fd, line, (size_t) n) < 0) {}
}

static void name_of(uintptr_t a, char *buf, unsigned size) {
    Dl_info di;
    if (dladdr((void *) a, &di) && di.dli_fname != NULL) {
        const char *f = strrchr(di.dli_fname, '/');
        f = f ? f + 1 : di.dli_fname;
        /* (module + offset always: libbcgame.so exports one symbol, so dladdr's nearest name says little;
         * the offset is named with the full library, android/README.md) */
        if (di.dli_sname != NULL)
            snprintf(buf, size, "%s+0x%lx (%s+0x%lx)", f, (unsigned long) (a - (uintptr_t) di.dli_fbase), di.dli_sname,
                     (unsigned long) (a - (uintptr_t) di.dli_saddr));
        else
            snprintf(buf, size, "%s+0x%lx", f, (unsigned long) (a - (uintptr_t) di.dli_fbase));
    } else {
        snprintf(buf, size, "?");
    }
}

static void open_report(void) {
    char path[1200];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(path, sizeof path, "%s%sbc-crash-%04d%02d%02d-%02d%02d%02d.txt", g_dir,
             g_dir[0] && g_dir[strlen(g_dir) - 1] != '/' ? "/" : "", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    g_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    out("CRASH: %s %s; report %s\n", g_kind, g_version, g_fd >= 0 ? path : "(not written)");
}

static void report(const char *why, const ucontext_t *uc) {
    char name[512], state[512];
    uintptr_t fp = 0, pc = 0, lr = 0;
    int i;
    open_report();
    out("CRASH: %s\n", why);
#if defined(__aarch64__)
    if (uc != NULL) {
        const mcontext_t *m = &uc->uc_mcontext;
        pc = (uintptr_t) m->pc, lr = (uintptr_t) m->regs[30], fp = (uintptr_t) m->regs[29];
        name_of(pc, name, sizeof name);
        out("  pc %016lx %s\n", (unsigned long) pc, name);
        name_of(lr, name, sizeof name);
        out("  lr %016lx %s\n", (unsigned long) lr, name);
        out("  sp %016lx fault address %016lx\n", (unsigned long) m->sp, (unsigned long) m->fault_address);
        for (i = 0; i < 29; i += 4)
            out("  x%-2d %016lx %016lx %016lx %016lx\n", i, (unsigned long) m->regs[i], (unsigned long) m->regs[i + 1],
                (unsigned long) (i + 2 < 31 ? m->regs[i + 2] : 0), (unsigned long) (i + 3 < 31 ? m->regs[i + 3] : 0));
    } else {
        fp = (uintptr_t) __builtin_frame_address(0);
    }
#endif
    out("  backtrace (frame pointers):\n");
    for (i = 0; i < 32 && fp != 0 && (fp & 7) == 0; i++) {
        uintptr_t next = ((uintptr_t *) fp)[0], ret = ((uintptr_t *) fp)[1];
        if (ret == 0) break;
        name_of(ret, name, sizeof name);
        out("    #%-2d %016lx %s\n", i, (unsigned long) ret, name);
        if (next <= fp) break;
        fp = next;
    }
    if (g_describe != NULL) {
        state[0] = 0;
        g_describe(state, sizeof state);
        out("  game: %s\n", state);
    }
    host_trace_flush_raw();
    if (g_fd >= 0) close(g_fd);
    g_fd = -1;
    if (g_after != NULL) g_after();
}

static void on_signal(int sig, siginfo_t *si, void *ctx) {
    char why[256];
    if (g_crashing++) _exit(4);
    snprintf(why, sizeof why, "signal %d (%s) at address %p", sig, strsignal(sig), si ? si->si_addr : NULL);
    report(why, (const ucontext_t *) ctx);
    host_log_drain();
    if (host_gui && !host_no_msgbox) host_message("Blast Corps stopped with an error. The crash report is in bc.log.", 1);
    _exit(4);
}

void host_crash_now(const char *why) {
    if (g_crashing++) _exit(4);
    report(why, NULL);
    host_log_drain();
    if (host_gui && !host_no_msgbox) host_message(why, 1);
    _exit(4);
}

void host_crash_set_describe(void (*describe)(char *buf, unsigned size), void (*after)(void)) {
    g_describe = describe;
    g_after = after;
}

void host_crash_set_dir(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir ? dir : "");
}

void host_crash_rearm(void) {
    static const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
    struct sigaction sa;
    unsigned i;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
}

void host_crash_init(int argc, char **argv, const char *exe_kind, const char *version) {
    stack_t ss;
    int i;
    g_kind = exe_kind;
    g_version = version;
    if (getenv("BC_NO_MSGBOX") != NULL) host_no_msgbox = 1;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-msgbox")) host_no_msgbox = 1;
        else if (!strcmp(argv[i], "--crash-dir") && i + 1 < argc) host_crash_set_dir(argv[++i]);
    }
    ss.ss_sp = g_altstack;
    ss.ss_size = sizeof g_altstack;
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);
    host_crash_rearm();
}

/* --crash-test KIND[:FRAME]: av, abort, fatal, cxx (the Windows-only kinds are refused) */
static char g_test[16];
static unsigned g_test_frame;

int host_crash_test_set(const char *spec) {
    const char *c = strchr(spec, ':');
    size_t n = c ? (size_t) (c - spec) : strlen(spec);
    if (n >= sizeof g_test) return -1;
    memcpy(g_test, spec, n);
    g_test[n] = 0;
    g_test_frame = c ? (unsigned) strtoul(c + 1, NULL, 0) : 1;
    if (strcmp(g_test, "av") && strcmp(g_test, "abort") && strcmp(g_test, "fatal") && strcmp(g_test, "cxx")) return -1;
    return 0;
}

void host_crash_test_frame(unsigned frame) {
    if (!g_test[0] || frame != g_test_frame) return;
    fprintf(stderr, "crash test: %s at frame %u\n", g_test, frame);
    if (!strcmp(g_test, "av")) *(volatile int *) (uintptr_t) 16 = 1;
    else if (!strcmp(g_test, "abort")) abort();
    else if (!strcmp(g_test, "fatal")) host_fatal("crash test (--crash-test fatal)");
    else if (!strcmp(g_test, "cxx") && host_crash_test_cxx != NULL) host_crash_test_cxx();
}
