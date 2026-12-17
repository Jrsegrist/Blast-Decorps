# The Android build's native libraries (android.mk configures this with the NDK's toolchain file):
#   libSDL2.so    SDL2 from its source release (zlib licence)
#   libbcgame.so  the game: the pinned game objects, the platform and load layers and the tables
#                 (made by android.mk, listed in BC_OBJ_LIST), src/live (SDL2 window and input, the
#                 RT64 renderer), RT64 (Vulkan) statically; linked at 0x80800000 (BC_IMAGE_BASE)
#   libmain.so    the loader (android/loader/bc_loader.c): SDLActivity's SDL_main; it loads
#                 libbcgame.so at its link address (android/README.md)
cmake_minimum_required(VERSION 3.22)
project(BlastDecorpsAndroid C CXX ASM)

foreach(v BC_PORT BC_RT64 BC_SDL2 BC_FILE_TO_C BC_GEN BC_OBJ_LIST BC_N64SYMS)
    if(NOT DEFINED ${v})
        message(FATAL_ERROR "${v} is not set (android.mk sets it)")
    endif()
endforeach()
set(BC_IMAGE_BASE 0x80800000)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ---- SDL2 ------------------------------------------------------------------------------------------
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_SDL2MAIN ON CACHE BOOL "" FORCE)
add_subdirectory(${BC_SDL2} sdl2)

# ---- RT64 (Vulkan only, static), with the port's patches ----------------------------------------------
set(RT64_STATIC ON CACHE BOOL "" FORCE)
set(RT64_NATIVE_HOST_LAYOUT ON CACHE BOOL "" FORCE)
set(RT64_FILE_TO_C ${BC_FILE_TO_C})
set(SDL2_INCLUDE_DIRS ${BC_SDL2}/include)
set(SDL2_LIBRARIES SDL2)
add_subdirectory(${BC_RT64} rt64 EXCLUDE_FROM_ALL)
set(rt64c ${BC_RT64}/src/contrib)
# zstd without its dictionary builder (RT64 only decompresses; the builder needs qsort_r, which
# bionic has only from API 36)
get_target_property(_zs libzstd_static SOURCES)
list(FILTER _zs EXCLUDE REGEX "dictBuilder")
set_property(TARGET libzstd_static PROPERTY SOURCES ${_zs})

# ---- src/live --------------------------------------------------------------------------------------
set(L ${BC_PORT}/src/live)
add_library(bc_live OBJECT ${L}/live_rt64.cpp ${L}/live_frametimes.cpp ${L}/live_shots.cpp ${L}/live_start.cpp
    ${L}/live_setup.cpp ${L}/live_menu.cpp ${L}/live_input.cpp ${L}/live_interp.cpp ${L}/live_orbit.cpp
    ${L}/orbit_math.cpp ${L}/live_wide.cpp ${L}/live_texdump.cpp ${L}/tmem_decode.cpp ${L}/live_throttle.cpp
    ${L}/live_viewer.cpp ${L}/viewer_edit.cpp ${L}/viewer_terrain.cpp ${L}/viewer_panels.cpp ${L}/viewer_input.cpp
    ${L}/viewer_script.cpp ${L}/viewer_records.cpp ${L}/level_edit.cpp ${L}/terrain.cpp ${L}/live_map.cpp
    ${L}/live_android.cpp)
add_dependencies(bc_live rt64)
target_compile_features(bc_live PRIVATE cxx_std_17)
target_compile_definitions(bc_live PRIVATE RT64_NATIVE_HOST_LAYOUT SDL_MAIN_HANDLED HLSL_CPU FFX_GCC
    IMGUI_IMPL_VULKAN_NO_PROTOTYPES)
target_compile_options(bc_live PRIVATE -fsigned-char -ffp-contract=off -Wall -Wno-unused-parameter
    -Wno-sign-compare -Wno-missing-field-initializers -include ${BC_GEN}/version.h)
target_include_directories(bc_live PRIVATE ${BC_PORT}/src ${BC_PORT}/src/platform)
target_include_directories(bc_live SYSTEM PRIVATE ${BC_SDL2}/include ${BC_RT64}/src ${rt64c} ${rt64c}/plume
    ${rt64c}/imgui ${rt64c}/hlslpp/include ${CMAKE_BINARY_DIR}/src ${rt64c}/plume/contrib/volk
    ${rt64c}/plume/contrib/Vulkan-Headers/include ${rt64c}/plume/contrib/VulkanMemoryAllocator/include)

# ---- libbcgame.so ------------------------------------------------------------------------------------
file(STRINGS ${BC_OBJ_LIST} BC_OBJS)
set_source_files_properties(${BC_OBJS} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
add_library(bcgame SHARED ${BC_OBJS} $<TARGET_OBJECTS:bc_live>)
target_link_libraries(bcgame PRIVATE rt64 SDL2 android log m dl)
# a fixed link address just above N64 memory (0x80000000 + 8 MB), loaded there by libmain.so; the N64
# data symbols at their addresses (BC_N64SYMS, gensyms.py linkelf); nothing exported but the entry;
# no text relocations; 16 KB pages (Android 15+ devices may use them)
target_link_options(bcgame PRIVATE -Wl,--image-base=${BC_IMAGE_BASE} ${BC_N64SYMS}
    -Wl,--version-script=${BC_PORT}/android/native/bcgame.map -Wl,-z,max-page-size=16384 -Wl,-z,text
    -Wl,--no-undefined -Wl,-z,now -Wl,--build-id=sha1 -Wl,-Map=${CMAKE_BINARY_DIR}/bcgame.map)
set_property(TARGET bcgame APPEND PROPERTY LINK_DEPENDS ${BC_N64SYMS} ${BC_PORT}/android/native/bcgame.map
    ${BC_OBJ_LIST})

# ---- libmain.so: the loader --------------------------------------------------------------------------
add_library(main SHARED ${BC_PORT}/android/loader/bc_loader.c)
target_include_directories(main PRIVATE ${BC_SDL2}/include)
target_compile_options(main PRIVATE -Wall -Wextra)
target_compile_definitions(main PRIVATE BC_IMAGE_BASE=${BC_IMAGE_BASE})
target_link_libraries(main PRIVATE SDL2 android log dl)
target_link_options(main PRIVATE -Wl,-z,max-page-size=16384 -Wl,-z,text -Wl,--no-undefined)
