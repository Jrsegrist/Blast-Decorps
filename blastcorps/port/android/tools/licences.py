#!/usr/bin/env python3
"""THIRD_PARTY_LICENSES.txt for the APK (android.mk; it goes in as assets/, with the project's LICENSE).

The Windows package's list (dist/make_dist.py) less what the Android build doesn't contain (D3D12
Memory Allocator, Native File Dialog Extended, utf8conv, DXC: the shaders are compiled at build time and
nothing of DXC ships), with SDL2 at the Android build's version (its Java glue is in the APK too).

usage: licences.py OUT RT64_SOURCE SDL2_SOURCE SDL2_VERSION
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "dist"))
from make_dist import MIT, component, first, read  # noqa: E402

HEADER = """Third-party software in this app
================================

Blast Decorps for Android is built from Blast Decorps, the Blast Corps decompilation project (the
game's decompiled C code, the decompiled N64 SDK libraries it uses, and the code written for the
port; MIT licence: LICENSE.txt). It contains no game data: the game's data, graphics and sounds are
read from the player's own ROM at run time.

The following third-party components are compiled into the app's libraries (lib/arm64-v8a) or its
code (classes.dex). Their licences follow, each in full.

  Component                       Licence                      Where
  RT64 (N64 renderer)             MIT                          libbcgame.so
  plume (render hardware layer)   MIT                          libbcgame.so
  re-spirv                        MIT                          libbcgame.so
  SPIRV-Headers                   MIT-style (Khronos)          libbcgame.so
  Vulkan Memory Allocator         MIT                          libbcgame.so
  volk                            MIT                          libbcgame.so
  Vulkan-Headers                  Apache-2.0 or MIT            libbcgame.so
  Dear ImGui                      MIT                          libbcgame.so
  ImPlot                          MIT                          libbcgame.so
  im3d                            MIT                          libbcgame.so
  HLSL++                          MIT                          libbcgame.so
  ddspp                           MIT                          libbcgame.so
  stb                             MIT or public domain         libbcgame.so
  xxHash                          BSD 2-Clause                 libbcgame.so
  Zstandard                       BSD 3-Clause                 libbcgame.so
  miniz                           MIT                          libbcgame.so
  JSON for Modern C++             MIT                          libbcgame.so
  SDL2 {sdl}                     zlib                         libSDL2.so, classes.dex

libbcgame.so also contains the LLVM project's C++ standard library (libc++, linked statically by
the Android NDK; Apache-2.0 with LLVM exceptions, which permit distributing programs built with it).
"""


def main():
    out, rt64, sdl2, sdlver = sys.argv[1:5]
    c = os.path.join(rt64, "src", "contrib")
    p = os.path.join(c, "plume", "contrib")
    import re
    head = read(os.path.join(c, "miniz", "miniz.c")).split("*/", 1)[0]
    m = head[head.index("Copyright"):] if "Copyright" in head else head
    miniz = "\n".join(re.sub(r"^ \* ?", "", l).rstrip() for l in m.split("\n")).strip() + "\n"
    t = HEADER.replace("{sdl}", sdlver.ljust(6))
    t += component("RT64", "https://github.com/rt64/rt64 (commit 43373749, with the port's patches)",
                   read(os.path.join(rt64, "LICENSE")))
    t += component("plume", "https://github.com/renderbag/plume", read(os.path.join(c, "plume", "LICENSE")))
    t += component("re-spirv", "https://github.com/renderbag/re-spirv", read(os.path.join(c, "re-spirv", "LICENSE")))
    t += component("SPIRV-Headers", "https://github.com/KhronosGroup/SPIRV-Headers",
                   read(os.path.join(c, "re-spirv", "external", "SPIRV-Headers", "LICENSE")))
    t += component("Vulkan Memory Allocator", "https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator",
                   read(os.path.join(p, "VulkanMemoryAllocator", "LICENSE.txt")))
    t += component("volk", "https://github.com/zeux/volk", read(os.path.join(p, "volk", "LICENSE.md")))
    t += component("Vulkan-Headers", "https://github.com/KhronosGroup/Vulkan-Headers (used under the MIT licence)",
                   read(os.path.join(p, "Vulkan-Headers", "LICENSE.md")),
                   read(os.path.join(p, "Vulkan-Headers", "LICENSES", "MIT.txt")))
    t += component("Dear ImGui", "https://github.com/ocornut/imgui", read(os.path.join(c, "imgui", "LICENSE.txt")))
    t += component("ImPlot", "https://github.com/epezent/implot", read(os.path.join(c, "implot", "LICENSE")))
    t += component("im3d", "https://github.com/john-chapman/im3d", read(os.path.join(c, "im3d", "LICENSE")))
    t += component("HLSL++", "https://github.com/redorav/hlslpp", read(os.path.join(c, "hlslpp", "LICENSE")))
    t += component("ddspp", "https://github.com/redorav/ddspp", read(os.path.join(c, "ddspp", "LICENSE")))
    t += component("stb", "https://github.com/nothings/stb", read(os.path.join(c, "stb", "LICENSE")))
    t += component("xxHash", "https://github.com/Cyan4973/xxHash", read(os.path.join(c, "xxHash", "LICENSE")))
    t += component("Zstandard", "https://github.com/facebook/zstd (used under the BSD licence)",
                   read(os.path.join(c, "zstd", "LICENSE")))
    t += component("miniz", "https://github.com/richgel999/miniz", miniz)
    t += component("JSON for Modern C++", "https://github.com/nlohmann/json (version 3.12.0)",
                   MIT.format("Copyright (c) 2013-2025 Niels Lohmann <https://nlohmann.me>"))
    t += component("SDL2 %s (libSDL2.so, org.libsdl.app in classes.dex)" % sdlver, "https://www.libsdl.org",
                   first(os.path.join(sdl2, "LICENSE.txt"), os.path.join(sdl2, "COPYING.txt")))
    open(out, "w", encoding="utf-8", newline="\n").write(t)
    print("licences: %s" % out)


if __name__ == "__main__":
    main()
