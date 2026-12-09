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
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <SDL.h>

#include "plume_vulkan.h"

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
    if (!c.descriptorIndexing || !c.scalarBlockLayout || !c.samplerMirrorClampToEdge)
        host_log("live: NOTE: the device lacks a feature RT64 uses when it can (descriptor indexing, scalar block "
                 "layout or sampler mirror clamp to edge): RT64 takes its slower or simpler path\n");
}

}  // namespace bcexe

namespace {

std::string prop(const char *name) {
    char v[PROP_VALUE_MAX] = {};
    __system_property_get(name, v);
    return v;
}

void messageBox(const char *text, int error) {
    SDL_ShowSimpleMessageBox(error ? SDL_MESSAGEBOX_ERROR : SDL_MESSAGEBOX_WARNING, "Blast Corps", text, nullptr);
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

struct Boot {
    std::vector<std::string> args;
    std::string dir;
};

int bootLow(void *p) {
    Boot *b = static_cast<Boot *>(p);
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
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    static Boot boot;
    boot.dir = dir;
    boot.args = {"bc", rom, "--fullscreen", "--api", "vulkan"};
    return host_run_low(bootLow, &boot);
}
