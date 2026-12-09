/* bc.exe's operating-system header: <windows.h> on Windows; elsewhere (the Android build) the few
 * Windows types and calls src/live uses for timing, as small POSIX stand-ins.  Anything bigger
 * (file dialogs, processes, the console) is under #ifdef _WIN32 where it is used. */
#ifndef LIVE_OS_H
#define LIVE_OS_H

#ifdef _WIN32
#include <windows.h>
#define LIVE_SEP "\\"   /* the path separator bc.exe writes */
#else
#define LIVE_SEP "/"
#include <stdint.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

typedef uint32_t DWORD;
typedef unsigned int UINT;
typedef long long LONGLONG;
typedef void *HWND;
typedef void *HANDLE;
typedef union {
    struct {
        uint32_t LowPart;
        int32_t HighPart;
    } u;
    long long QuadPart;
} LARGE_INTEGER;
#ifndef MAX_PATH
#define MAX_PATH 4096
#endif

/* QueryPerformanceCounter in nanoseconds (CLOCK_MONOTONIC) */
static inline int QueryPerformanceFrequency(LARGE_INTEGER *f) {
    f->QuadPart = 1000000000LL;
    return 1;
}
static inline int QueryPerformanceCounter(LARGE_INTEGER *t) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    t->QuadPart = (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
    return 1;
}
static inline void Sleep(DWORD ms) {
    usleep((useconds_t) ms * 1000u);
}
static inline int _stricmp(const char *a, const char *b) {
    return strcasecmp(a, b);
}
static inline int _strnicmp(const char *a, const char *b, size_t n) {
    return strncasecmp(a, b, n);
}

/* DXGI (Direct3D 12's swap chain statistics, live_frametimes.cpp): never there outside Windows (the
 * pointers stay null), so the calls only need to compile */
typedef long HRESULT;
#define SUCCEEDED(hr) ((HRESULT) (hr) >= 0)
typedef struct {
    UINT PresentCount, PresentRefreshCount, SyncRefreshCount;
    LARGE_INTEGER SyncQPCTime, SyncGPUTime;
} DXGI_FRAME_STATISTICS;
struct IDXGISwapChain {
    HRESULT GetLastPresentCount(UINT *) { return -1; }
    HRESULT GetFrameStatistics(DXGI_FRAME_STATISTICS *) { return -1; }
};
#endif

#endif
