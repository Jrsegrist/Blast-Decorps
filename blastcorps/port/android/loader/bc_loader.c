/* libmain.so: the Android build's loader (SDLActivity calls its SDL_main).
 *
 * The game library (libbcgame.so) keeps 4-byte pointers in N64 memory, so everything the game can be
 * given the address of must be below 4 GB, and the N64 data symbols are linked at their N64 addresses
 * (gensyms.py linkelf), so the library must be loaded at exactly the address it was linked at
 * (BC_IMAGE_BASE, 0x80800000: right above N64 memory, 0x80000000 + 8 MB).  Android loads app
 * libraries wherever it likes (high addresses); android_dlopen_ext with ANDROID_DLEXT_RESERVED_ADDRESS
 * loads one into a range the caller reserved.  So this loader:
 *   1. sends stdout and stderr to <files>/bc.log and to logcat (tag BlastDecorps),
 *   2. reserves [0x80000000, 0x80800000 + the library's size) with MAP_FIXED_NOREPLACE: the kernel
 *      refuses if anything is mapped there, and the loader stops with a message saying so,
 *   3. loads libbcgame.so into the reservation above N64 memory and checks it landed at its link
 *      address (bias 0),
 *   4. gives N64 memory's 8 MB back (the game maps it itself, rdram.c, MAP_FIXED_NOREPLACE) and
 *      calls the game's entry, bc_android_main(files folder).
 * <files> is the app's own folder on the shared storage, /sdcard/Android/data/<package>/files: the ROM,
 * the settings, the saves and the log go there (no storage permission needed). */
#include <android/dlext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "SDL.h"

#define TAG "BlastDecorps"
#define RDRAM_BASE 0x80000000u
#define RDRAM_SIZE 0x800000u
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

static int g_log_fd = -1;

/* the pipe that stdout and stderr write into: each line to bc.log and logcat */
static void *tee_thread(void *arg) {
    int fd = (int) (intptr_t) arg;
    char buf[4096], line[1024];
    size_t used = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        ssize_t i;
        if (g_log_fd >= 0 && write(g_log_fd, buf, (size_t) n) < 0) {}
        for (i = 0; i < n; i++) {
            if (buf[i] == '\n' || used == sizeof line - 1) {
                line[used] = 0;
                __android_log_write(ANDROID_LOG_INFO, TAG, line);
                used = 0;
                if (buf[i] == '\n') continue;
            }
            line[used++] = buf[i];
        }
    }
    return NULL;
}

static void log_setup(const char *dir) {
    char path[1024];
    int p[2];
    pthread_t t;
    snprintf(path, sizeof path, "%s/bc.log", dir);
    g_log_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (g_log_fd < 0) __android_log_print(ANDROID_LOG_ERROR, TAG, "can't write %s: %s", path, strerror(errno));
    if (pipe(p) != 0) return;
    dup2(p[1], 1);
    dup2(p[1], 2);
    close(p[1]);
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    pthread_create(&t, NULL, tee_thread, (void *) (intptr_t) p[0]);
    pthread_detach(t);
}

/* stop with a message on screen (the log has it too) */
static int fail(const char *fmt, ...) {
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "loader: FATAL: %s\n", msg);
    __android_log_print(ANDROID_LOG_FATAL, TAG, "%s", msg);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Blast Corps", msg, NULL);
    return 1;
}

/* the mappings below 4 GB (/proc/self/maps), for the log when the reservation fails */
static void log_low_maps(void) {
    FILE *f = fopen("/proc/self/maps", "r");
    char line[512];
    if (f == NULL) return;
    fprintf(stderr, "loader: mappings below 4 GB:\n");
    while (fgets(line, sizeof line, f)) {
        unsigned long long lo = strtoull(line, NULL, 16);
        if (lo < 0x100000000ull) fprintf(stderr, "  %s", line);
    }
    fclose(f);
}

/* the span of the library's PT_LOAD segments (lowest vaddr, end), from its ELF headers */
static int image_span(const char *path, uint64_t *lo, uint64_t *hi) {
    Elf64_Ehdr eh;
    Elf64_Phdr ph;
    int fd = open(path, O_RDONLY | O_CLOEXEC), i;
    *lo = ~0ull, *hi = 0;
    if (fd < 0) return -1;
    if (pread(fd, &eh, sizeof eh, 0) != (ssize_t) sizeof eh || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0) {
        close(fd);
        return -1;
    }
    for (i = 0; i < eh.e_phnum; i++) {
        if (pread(fd, &ph, sizeof ph, (off_t) (eh.e_phoff + (uint64_t) i * eh.e_phentsize)) != (ssize_t) sizeof ph)
            break;
        if (ph.p_type != PT_LOAD) continue;
        if (ph.p_vaddr < *lo) *lo = ph.p_vaddr;
        if (ph.p_vaddr + ph.p_memsz > *hi) *hi = ph.p_vaddr + ph.p_memsz;
    }
    close(fd);
    return *hi > *lo ? 0 : -1;
}

int SDL_main(int argc, char **argv) {
    const char *dir = SDL_AndroidGetExternalStoragePath();
    char lib[1024];
    Dl_info self;
    uint64_t lo, hi, size;
    void *res, *h;
    int (*entry)(const char *dir);
    android_dlextinfo ext;
    (void) argc, (void) argv;
    if (dir == NULL) {
        __android_log_print(ANDROID_LOG_WARN, TAG, "no external files folder (%s); using the internal one",
                            SDL_GetError());
        dir = SDL_AndroidGetInternalStoragePath();
    }
    if (dir == NULL) return fail("The app has no files folder (%s).", SDL_GetError());
    log_setup(dir);
    fprintf(stderr, "loader: Blast Decorps for Android; files folder %s\n", dir);

    /* libbcgame.so is next to this library (the APK's native libraries, extracted) */
    if (!dladdr((void *) SDL_main, &self) || self.dli_fname == NULL) return fail("Can't find the app's libraries.");
    snprintf(lib, sizeof lib, "%s", self.dli_fname);
    if (strrchr(lib, '/') == NULL) return fail("Can't find the app's libraries (%s).", lib);
    snprintf(strrchr(lib, '/') + 1, sizeof lib - (size_t) (strrchr(lib, '/') + 1 - lib), "libbcgame.so");
    if (image_span(lib, &lo, &hi) != 0) return fail("Can't read %s.", lib);
    if (lo != BC_IMAGE_BASE)
        return fail("%s is linked at 0x%llx, not 0x%x.", lib, (unsigned long long) lo, (unsigned) BC_IMAGE_BASE);
    size = (hi - lo + 0xFFFF) & ~0xFFFFull;
    fprintf(stderr, "loader: %s: 0x%llx bytes at 0x%llx\n", lib, (unsigned long long) size, (unsigned long long) lo);

    /* N64 memory and the library's range, in one reservation the kernel only grants if all of it is free */
    res = mmap((void *) (uintptr_t) RDRAM_BASE, RDRAM_SIZE + size, PROT_NONE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (res != (void *) (uintptr_t) RDRAM_BASE) {
        int err = res == MAP_FAILED ? errno : 0;
        if (res != MAP_FAILED) munmap(res, RDRAM_SIZE + size);
        log_low_maps();
        return fail("The game needs the memory at 0x%08X-0x%08llX (N64 memory and the game's code), and this "
                    "device has something else there (%s). The game can't run on this device as built; please "
                    "send bc.log from %s.", RDRAM_BASE, (unsigned long long) (RDRAM_BASE + RDRAM_SIZE + size),
                    res == MAP_FAILED ? strerror(err) : "the kernel offered another address", dir);
    }
    fprintf(stderr, "loader: reserved 0x%08X-0x%08llX (N64 memory, the game library)\n", RDRAM_BASE,
            (unsigned long long) (RDRAM_BASE + RDRAM_SIZE + size));

    memset(&ext, 0, sizeof ext);
    ext.flags = ANDROID_DLEXT_RESERVED_ADDRESS;
    ext.reserved_addr = (void *) (uintptr_t) BC_IMAGE_BASE;
    ext.reserved_size = (size_t) size;
    h = android_dlopen_ext(lib, RTLD_NOW | RTLD_LOCAL, &ext);
    if (h == NULL) return fail("Can't load the game library: %s", dlerror());
    entry = (int (*)(const char *)) dlsym(h, "bc_android_main");
    if (entry == NULL) return fail("The game library has no entry point: %s", dlerror());
    {
        Dl_info di = {0};
        if (!dladdr((void *) entry, &di) || (uintptr_t) di.dli_fbase != BC_IMAGE_BASE)
            return fail("The game library was loaded at %p, not 0x%x: it can't run there.",
                        di.dli_fbase, (unsigned) BC_IMAGE_BASE);
    }
    fprintf(stderr, "loader: libbcgame.so loaded at 0x%x\n", (unsigned) BC_IMAGE_BASE);
    log_low_maps();   /* (what else this device keeps below 4 GB: for choosing addresses later) */
    /* N64 memory's range back to the game (rdram_map maps it, MAP_FIXED_NOREPLACE) */
    munmap((void *) (uintptr_t) RDRAM_BASE, RDRAM_SIZE);
    return entry(dir);
}
