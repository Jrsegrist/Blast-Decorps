/* The Android build's start: bc_android_main, which the loader (android/loader/bc_loader.c, libmain.so)
 * calls once it has loaded this library at its link address.  DIR is the app's own folder on the shared
 * storage (/sdcard/Android/data/<package>/files): the ROM, bc.ini, the saves, bc.log and crash reports.
 *   - the device (model, Android version, SoC, page size) into the log;
 *   - the ROM: the first .z64/.v64/.n64 file in DIR that is Blast Corps (USA) (Rev 1); without one, a
 *     message saying exactly where to put it;
 *   - then bc.exe's start (live_start.cpp liveMain) with the ROM, fullscreen, Vulkan, on a stack below
 *     4 GB (plat_host_posix.c host_run_low: game locals' addresses go into N64 memory).
 * logDevice: the GPU, its driver and Vulkan version and RT64's view of what the device can do, into the
 * log once RT64 is up (what an Android user sends back). */
#include <dirent.h>
#include <jni.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <SDL.h>

#include "plume_vulkan.h"

#include "live_map.h"
#include "live_rt64.h"
#include "live_setup.h"

extern "C" {
#include "plat_host.h"
extern void (*host_message_box)(const char *text, int error);   /* plat_host_posix.c */
int host_run_low(int (*fn)(void *), void *arg);                  /* plat_host_posix.c */
}

int liveMain(const std::vector<std::string> &given, const std::string &appDir);   /* live_start.cpp */

/* live_menu.cpp names the D3D12 backend's per-frame call next to Vulkan's; RT64 has no D3D12 here and the
 * menu takes the Vulkan path, so this is never called */
void ImGui_ImplDX12_NewFrame() {}

namespace bcexe {

static unsigned vkMajor(uint32_t v) { return v >> 22; }
static unsigned vkMinor(uint32_t v) { return (v >> 12) & 0x3FF; }
static unsigned vkPatch(uint32_t v) { return v & 0xFFF; }

void logDevice() {
    if (g_app == nullptr || !g_app->device) return;
    auto *vd = static_cast<plume::VulkanDevice *>(g_app->device.get());
    const VkPhysicalDeviceProperties &p = vd->physicalDeviceProperties;
    host_log("live: Vulkan device: %s (vendor 0x%04X, device 0x%08X, type %d)\n", p.deviceName, p.vendorID,
             p.deviceID, int(p.deviceType));
    host_log("live: Vulkan driver version 0x%08X (%u.%u.%u as a Vulkan version), API version %u.%u.%u\n",
             p.driverVersion, vkMajor(p.driverVersion), vkMinor(p.driverVersion), vkPatch(p.driverVersion),
             vkMajor(p.apiVersion), vkMinor(p.apiVersion), vkPatch(p.apiVersion));
    const plume::RenderDeviceCapabilities &c = g_app->device->getCapabilities();
    host_log("live: device features RT64 uses (1 = has it): geometry shader %d, descriptor indexing %d, scalar block "
             "layout %d, buffer device address %d, sampler mirror clamp to edge %d, sample locations %d, resolve "
             "modes %d, present wait %d, display timing %d, raytracing %d; max texture %llu\n",
             c.geometryShader, c.descriptorIndexing, c.scalarBlockLayout, c.bufferDeviceAddress,
             c.samplerMirrorClampToEdge, c.sampleLocations, c.resolveModes, c.presentWait, c.displayTiming,
             c.raytracing, (unsigned long long) c.maxTextureSize);
    /* (plume makes the swap chain itself at the first picture; without a format it never can) */
    const auto *sc = static_cast<plume::VulkanSwapChain *>(g_app->swapChain.get());
    if (sc == nullptr || sc->pickedSurfaceFormat.format == VK_FORMAT_UNDEFINED)
        host_fatal("The game's window can't be drawn to with Vulkan: the device offers no picture format that the "
                   "renderer (RT64) can use. bc.log lists what it offers.");
    if (!c.descriptorIndexing || !c.scalarBlockLayout || !c.samplerMirrorClampToEdge)
        host_log("live: NOTE: the device lacks a feature RT64 uses when it can (descriptor indexing, scalar block "
                 "layout or sampler mirror clamp to edge): RT64 takes its slower or simpler path\n");
}

/* A Java exception left pending by SDL's last Java call (SDL doesn't check them: a failed call just
 * returns 0 or NULL), into the log with WHERE, and cleared.  Returns whether there was one. */
bool androidJniCheck(const char *where) {
    JNIEnv *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
    if (env == nullptr) {
        host_log("android: %s: no JNI environment on this thread\n", where);
        return true;
    }
    if (!env->ExceptionCheck()) return false;
    jthrowable ex = env->ExceptionOccurred();
    env->ExceptionClear();
    std::string text = "(can't get its text)";
    if (ex != nullptr) {
        jclass c = env->GetObjectClass(ex);
        jmethodID m = c != nullptr ? env->GetMethodID(c, "toString", "()Ljava/lang/String;") : nullptr;
        jstring s = m != nullptr ? static_cast<jstring>(env->CallObjectMethod(ex, m)) : nullptr;
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (s != nullptr) {
            if (const char *u = env->GetStringUTFChars(s, nullptr)) {
                text = u;
                env->ReleaseStringUTFChars(s, u);
            }
            env->DeleteLocalRef(s);
        }
        if (c != nullptr) env->DeleteLocalRef(c);
        env->DeleteLocalRef(ex);
    }
    host_log("android: %s: a Java call failed: %s\n", where, text.c_str());
    return true;
}

}  // namespace bcexe

namespace {

std::string prop(const char *name) {
    char v[PROP_VALUE_MAX] = {};
    __system_property_get(name, v);
    return v;
}

/* SDL's message box on Android is a Java dialog: SDL_ShowSimpleMessageBox calls SDLActivity.getContext()
 * and then GetObjectClass on the result, which aborts the process (ART JniAbort, "java_object == null")
 * when the Java call failed.  So the box is shown only when Java can be reached from this thread;
 * otherwise the text is in bc.log and logcat (host_message logged it) and nothing aborts. */
void messageBox(const char *text, int error) {
    bcexe::androidJniCheck("before the message box");
    jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
    if (bcexe::androidJniCheck("message box: SDLActivity.getContext") || act == nullptr) {
        host_log("android: the message box can't be shown (no Java activity from this thread); its text is above\n");
        return;
    }
    static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv())->DeleteLocalRef(act);
    if (SDL_ShowSimpleMessageBox(error ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_WARNING, "Blast Corps", text,
                                 nullptr) != 0)
        host_log("android: the message box failed: %s\n", SDL_GetError());
    bcexe::androidJniCheck("message box");
}

bool romName(const std::string &n) {
    if (n.size() < 5) return false;
    std::string e = n.substr(n.size() - 4);
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return char(tolower(c)); });
    return e == ".z64" || e == ".v64" || e == ".n64";
}

/* the ROM in DIR: the first file (by name) with a ROM's extension that is the right game; WHY gets the
 * reasons the others were not */
std::string findRom(const std::string &dir, std::string &why) {
    std::vector<std::string> names;
    if (DIR *d = opendir(dir.c_str())) {
        while (struct dirent *e = readdir(d))
            if (e->d_type != DT_DIR && romName(e->d_name)) names.push_back(e->d_name);
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    for (const std::string &n : names) {
        const std::string path = dir + "/" + n;
        const std::string bad = live::romCheck(path);
        host_log("android: ROM candidate %s: %s\n", path.c_str(), bad.empty() ? "Blast Corps (USA) (Rev 1)" : bad.c_str());
        if (bad.empty()) return path;
        why += bad + "\n\n";
    }
    return std::string();
}

/* ---- the second screen's map: BlastActivity's native methods (live_map.h; SecondScreen.java calls them on
 * Java's main thread).  Registered by hand: Java knows libmain.so, not this library. */
jintArray toJava(JNIEnv *env, const std::vector<int32_t> &v) {
    jintArray a = v.empty() ? nullptr : env->NewIntArray(jsize(v.size()));
    if (a != nullptr) env->SetIntArrayRegion(a, 0, jsize(v.size()), v.data());
    return a;
}
jboolean jniMapWanted(JNIEnv *, jclass) {
    return live::mapEnabled();
}
void jniMapWatch(JNIEnv *, jclass, jboolean on) {
    live::mapWatch(on);
}
jintArray jniMapState(JNIEnv *env, jclass, jint serial) {
    std::vector<int32_t> v;
    return live::mapState(serial, v) ? toJava(env, v) : nullptr;
}
jintArray jniMapShapes(JNIEnv *env, jclass) {
    return toJava(env, live::mapShapes());
}
jintArray jniMapImage(JNIEnv *env, jclass) {
    return toJava(env, live::mapImage());
}
jstring jniMapName(JNIEnv *env, jclass, jint level) {
    return env->NewStringUTF(live::mapLevelName(level).c_str());
}

void registerMap() {
    JNIEnv *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
    jobject act = env != nullptr ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
    if (bcexe::androidJniCheck("second screen: SDLActivity.getContext") || act == nullptr) return;
    static const JNINativeMethod m[] = {
        {const_cast<char *>("mapWanted"), const_cast<char *>("()Z"), reinterpret_cast<void *>(jniMapWanted)},
        {const_cast<char *>("mapWatch"), const_cast<char *>("(Z)V"), reinterpret_cast<void *>(jniMapWatch)},
        {const_cast<char *>("mapState"), const_cast<char *>("(I)[I"), reinterpret_cast<void *>(jniMapState)},
        {const_cast<char *>("mapShapes"), const_cast<char *>("()[I"), reinterpret_cast<void *>(jniMapShapes)},
        {const_cast<char *>("mapImage"), const_cast<char *>("()[I"), reinterpret_cast<void *>(jniMapImage)},
        {const_cast<char *>("mapName"), const_cast<char *>("(I)Ljava/lang/String;"), reinterpret_cast<void *>(jniMapName)},
    };
    jclass c = env->GetObjectClass(act);
    const bool ok = env->RegisterNatives(c, m, sizeof m / sizeof m[0]) == JNI_OK;
    if (bcexe::androidJniCheck("second screen: RegisterNatives") || !ok)
        host_log("android: the second screen's map can't reach the game\n");
    env->DeleteLocalRef(c);
    env->DeleteLocalRef(act);
}

struct Boot {
    std::vector<std::string> args;
    std::string dir;
};

/* the game's thread (host_run_low): attached to Java first thing (SDL attaches a thread on its first
 * JNI use; here while nothing is on the fiber stacks, plat_host_posix.c), then a Java call to show
 * that Java can be reached from the game's stack */
int bootLow(void *p) {
    Boot *b = static_cast<Boot *>(p);
    int local;
    JNIEnv *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
    jobject act = env != nullptr ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
    const bool failed = bcexe::androidJniCheck("game thread: SDLActivity.getContext");
    host_log("android: game thread (stack at 0x%08llX): JNI %s, Java call %s\n",
             (unsigned long long) (uintptr_t) &local, env != nullptr ? "attached" : "NOT attached",
             act != nullptr && !failed ? "works" : "FAILED (the window and message boxes will fail too)");
    if (act != nullptr) env->DeleteLocalRef(act);
    return liveMain(b->args, b->dir);
}

}  // namespace

extern "C" __attribute__((visibility("default"))) int bc_android_main(const char *dir) {
    host_message_box = messageBox;
    host_log("android: %s %s (%s), Android %s (API %s), SoC %s %s, %ld-byte pages; game %s\n",
             prop("ro.product.manufacturer").c_str(), prop("ro.product.model").c_str(),
             prop("ro.product.device").c_str(), prop("ro.build.version.release").c_str(),
             prop("ro.build.version.sdk").c_str(), prop("ro.soc.manufacturer").c_str(), prop("ro.soc.model").c_str(),
             sysconf(_SC_PAGESIZE), BC_VERSION);
    std::string why;
    const std::string rom = findRom(dir, why);
    if (rom.empty()) {
        const std::string msg =
            "Blast Corps needs your own copy of the game: a ROM image of Blast Corps (USA) (Rev 1) as a .z64, .v64 "
            "or .n64 file.\n\nCopy it into this folder on the device (USB file transfer works):\n\n" +
            std::string(dir) + "\n\n(on the device's storage: Android/data/io.github.jrsegrist.blastdecorps/files), "
            "then start the game again." + (why.empty() ? std::string() : "\n\nFiles found there:\n\n" + why);
        host_log("android: no ROM: %s\n", msg.c_str());
        messageBox(msg.c_str(), 1);
        return 1;
    }
    registerMap();
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    static Boot boot;
    boot.dir = dir;
    boot.args = {"bc", rom, "--fullscreen", "--api", "vulkan"};
    return host_run_low(bootLow, &boot);
}
