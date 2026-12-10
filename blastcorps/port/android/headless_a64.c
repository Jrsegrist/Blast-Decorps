/* bc_headless for aarch64: a static executable of the Android build's game objects and host layer (the
 * same pinned objects as libbcgame.so, without src/live), for comparing its per-frame traces with the
 * Windows build's on this machine under qemu-aarch64 (android.mk headless-a64, trace-a64).  Nobody
 * plays it.  headless_main.c is compiled with PORT_LIVE (no main of its own); this is its main, run on a
 * stack below 4 GB (host_run_low), as on Android. */
#include <dlfcn.h>
#include <stddef.h>
#include "plat_host.h"

/* (a static executable has no dynamic linker: crash_posix.c's frame names are module offsets only) */
int dladdr(const void *addr, Dl_info *info) {
    (void) addr, (void) info;
    return 0;
}

int host_run_low(int (*fn)(void *), void *arg);   /* plat_host_posix.c */

static int g_argc;
static char **g_argv;

static int run(void *arg) {
    (void) arg;
    return host_main(g_argc, g_argv, NULL, NULL);
}

int main(int argc, char **argv) {
    host_crash_init(argc, argv, "bc_headless", NULL);
    g_argc = argc;
    g_argv = argv;
    return host_run_low(run, NULL);
}
