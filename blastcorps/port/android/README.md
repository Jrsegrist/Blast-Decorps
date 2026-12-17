# port/android: the Android build (arm64)

An APK of the port for Android 10+ (minSdk 29, targetSdk 36) on 64-bit ARM
(arm64-v8a), first for the Retroid Pocket Duo (Qualcomm Q-7790, Adreno 722,
Android 16). The game logic, platform layer and renderer are the Windows
build's (bc.exe): the same game C, `src/platform`, `src/load`, `src/audio`
and `src/live` with RT64, here with Vulkan only. It is played on the Duo
(what isn't covered: Open, below).
Players: `docs/android.md`.

```
make -C port -f android/android.mk apk       # BlastDecorps-<hash>-debug.apk -> APK_OUT
make -C port -f android/android.mk apk RELEASE=0.2.0 RELEASE_KS=... RELEASE_KS_PASS=...  # the public APK
make -C port -f android/android.mk checks    # + ptrcheck-a64 and libcheck.py (no device needed)
make -C port -f android/android.mk game-objs # only the pinned game objects
make -C port -f android/android.mk trace-a64 # the aarch64 game vs the Windows build (qemu, below)
```

Needs, in WSL (no root): the Android SDK at `ANDROID_HOME` (default
`~/android-sdk`) with NDK r30 (30.0.16248370), build-tools 37.0.0,
`platforms;android-36` and a JDK 17 at `$ANDROID_HOME/jdk` (or `JAVA_HOME`);
CMake, Ninja, Python 3, git, curl, g++ (for RT64's `file_to_c`). Every build
product and the third-party sources go to `AB` (default `~/bcandroid`, outside
the repository); the APK is copied to `APK_OUT` (default `AB/out`). Not
Gradle: javac, d8, aapt2, zipalign and apksigner from the SDK. The build takes the decomp's facts from `port/inputs` (as the MSVC
build): no NON_MATCHING build, IDO or ROM is needed.

Third-party code (fetched into `AB`, none in the repository or the APK
beyond the compiled libraries): SDL2 2.32.10 (zlib licence; source release,
SHA-256 in android.mk; its Java glue `org.libsdl.app` goes into the APK),
RT64 at the Windows build's pin with patches 0003-0008 and the Android ones,
0009 to 0011 (`cmake/rt64_pin.cmake`, `BC_RT64_ANDROID_PATCH_NAMES`), and RT64's
submodules (its `dxc-bin` too: `dxc-linux` compiles RT64's shaders to SPIR-V
on the build machine; nothing of DXC is in the APK). zstd's dictionary
builder is left out of the Android build (it needs `qsort_r`, which bionic has
from API 36; RT64 only decompresses).

## Test builds and releases

Without `RELEASE` the APK is a test build: `BlastDecorps-<hash>-debug.apk`,
signed with a debug key made with keytool in `AB`. `RELEASE=x.y.z` makes the
public one, `BlastDecorps-x.y.z-android.apk`: the version is x.y.z, the
version code x*10000 + y*100 + z, and the key is the release key
(`RELEASE_KS`, a key store; `RELEASE_KS_PASS`, a file with its password). Both
stay outside the repository. Android updates an installed app only from an APK
signed with the same key: a lost release key means everybody has to uninstall
(and lose their saves) to get the next version. A test build and a release
can't replace each other for the same reason.

## What the APK holds

| file | what |
|---|---|
| `classes.dex` | SDL2's `SDLActivity`, `BlastActivity` (`app/java`), which names the libraries and asks for the display's highest refresh rate, and `StartActivity` (`app/java`), the launcher's: finds or picks the ROM (On the device) |
| `lib/arm64-v8a/libSDL2.so` | SDL2 |
| `lib/arm64-v8a/libmain.so` | the loader (`loader/bc_loader.c`): SDLActivity's `SDL_main` |
| `lib/arm64-v8a/libbcgame.so` | the game: pinned game objects, the host layers, `src/live`, RT64 (static) |
| `assets/LICENSE.txt`, `assets/THIRD_PARTY_LICENSES.txt` | the project's licence and the third-party components' (`tools/licences.py`) |

The libraries are extracted at install (`extractNativeLibs`) and stored
uncompressed, 16 KB-aligned (`zipalign -P 16`); every PT_LOAD is 16 KB-aligned
(`-z max-page-size=16384`), for devices with 16 KB pages.  They go in without
debug information; the full `libbcgame.so` is copied next to the APK
(`BlastDecorps-<hash or version>-libbcgame.so`): a crash report's `libbcgame.so+0x...`
addresses (the library is always at 0x80800000) are named with it
(`llvm-symbolizer --obj=... 0x80800000+offset`).

## The game's memory: N64 memory at 0x80000000, the library just above it

The 64-bit Windows build keeps N64 memory at 0x80000000 with 4-byte pointer
fields (`__ptr32 __uptr`, `port_n64ptr.h`) and needs every host address the
game is given (code, statics, stacks) below 4 GB; its exe is linked at a
fixed base. On Android the game is a shared library the app loads, which
Android puts wherever it likes (high). The fix, as narrow as it could be:

- **The library is linked at 0x80800000** (`--image-base`, right above N64
  memory, `native/CMakeLists.txt`) and **loaded exactly there**: the loader
  (`libmain.so`) reads the library's program headers, reserves
  [0x80000000, 0x80800000 + its size) with `mmap(MAP_FIXED_NOREPLACE)` (the
  kernel refuses if anything is mapped there: the loader then stops with a
  message on screen and logs the mappings below 4 GB), and loads it with
  `android_dlopen_ext(ANDROID_DLEXT_RESERVED_ADDRESS)` at the start of the
  reservation above N64 memory. It checks the library landed at its link
  address (bias 0), gives N64 memory's 8 MB back, and calls
  `bc_android_main`; `rdram.c` then maps N64 memory with
  `MAP_FIXED_NOREPLACE`.
- **N64 data symbols.** The objects are pinned as the Windows build's
  (`tools/elfpin.py`, coffpin.py for ELF: the same records), and the symbols
  defined at their N64 addresses by a linker script (`gensyms.py linkelf`).
  A shared library can't reach an absolute symbol PC-relatively, so each is
  written relative to a symbol of the library (`bc_n64_anchor`):
  section-relative, at the right address when the library is at its link
  address (which the loader guarantees). The version script exports only
  `bc_android_main`, so no symbol can be preempted; there are no text
  relocations (`-z text`).
- **Below 4 GB**: the library's own code and data are; the fiber stacks
  (24 x 1 MB) and the low memory RT64 reads through extended addresses are
  static arrays of the library (`.bss`: no file space); the whole game runs on
  a thread of its own whose stack is an 8 MB block of the library
  (`host_run_low`), not on SDL's thread's (high) stack. It must be the
  thread's real stack (`pthread_attr_setstack`), not a stack switched to:
  Android's runtime refuses a Java call (which SDL makes for the window, the
  cursor, message boxes, audio) when the stack pointer is below the thread's
  stack end, and the first device test failed that way. The fiber stacks lie
  above that stack (the check is a lower bound only), and the thread attaches
  to Java before any fiber runs (`live_android.cpp`). The C heap is above
  4 GB, as in the Windows AddressSanitizer build: only host code keeps heap
  blocks (`rdram.c` allows it).

## aarch64 and Android differences, and what handles them

| assumption of the x64 build | on aarch64 Android | handled by |
|---|---|---|
| `__ptr32 __uptr` on x86_64 only | NDK r30's clang supports it on aarch64 | `port_n64ptr.h` (clang only) |
| `long` is 32 bits (LLP64) | LP64: 64 bits | `tools/long32.py` on the build's copies of ultralib's headers and sources |
| `char` is signed | unsigned | `-fsigned-char` |
| `long double` is `double` (`-mlong-double-64`) | 128 bits, the driver refuses the flag | `-Xclang -mlong-double-64` |
| no FMA contraction | clang fuses by default | `-ffp-contract=off` |
| MXCSR FTZ | FPCR.FZ (also flushes denormal inputs) | `plat_host_posix.c host_set_fpu_mode` |
| Windows fibers | bionic has no ucontext | `fiber_a64.S` + `plat_host_posix.c` |
| VirtualAlloc, fixed-base exe | mmap, a library | `rdram.c`, the loader |
| COFF pinning | ELF | `elfpin.py`, `gensyms.py linkelf` |
| clang assumes 16-byte alignment of N64 arrays (x86 `movaps` faults) | aarch64 loads/stores of any width work unaligned | nothing (no `llalign64.py` pass) |
| a byte or halfword store through an N64P is one | NDK r30's back end makes a store of an `int` value through a `__ptr32 __uptr` pointer 32 bits wide (the IR is right): `*gContactsEnd++ = value` cleared the next byte | `tools/llptr32a64.py` on the optimised IR: such loads and stores get a plain 64-bit address |
| out-of-range float-to-int conversions wrap (`cvttsd2si`, then the low bits; the N64 too) | `fcvtzs` saturates, and an `(s16)` result isn't sign-extended: `cont_stick_to_steer`'s stick angle stayed 41421 instead of -24115 | `tools/llcvta64.py` on the front end's IR: x86-64's results |
| `--sync`/`--calls` entry hooks (x64 code patching), `--watch`, minidumps | | not on Android (`crash_posix.c`: signal handler, frame-pointer backtrace) |
| `src/live`: windows.h, QPC, DXGI, file dialogs, PrintWindow | | `live_os.h` stand-ins, `#ifdef _WIN32` |

`make -C port -f android/android.mk ptrcheck-a64` runs the pointer-width
audit and the record-layout comparison (`ptrcheck64.py`, `layout64.py`) with
the NDK's clang for aarch64, and `tools/test_lla64.py` (the two IR passes on a
small module; it also says whether the compiler alone still needs them);
`layout_check.c` and the game's `STATIC_ASSERT_SIZE`s check the records at
compile time.

## The aarch64 game against the Windows build: trace-a64

`make -C port -f android/android.mk trace-a64` links the pinned game objects
and the POSIX host layer (no `src/live`, no logcat: `BC_NO_LOGCAT`) into a
static `bc_headless` for aarch64 (`$AB/build/headless`, `headless_a64.c`:
`main` on the low stack), builds the Windows `bc_headless.exe` (`make msvc`)
and runs `tools/tracecmp.py` on the two: the clang check's 61 runs (the
attract demos, 4000 frames, and every level, 1900 frames), per-frame traces
compared. The aarch64 one runs under `qemu-aarch64-static`
(`android/tools/a64run.sh`; `QEMU=` its path, default
`~/bcandroid/qemu/usr/bin/qemu-aarch64-static`), a local test tool from
Ubuntu's `qemu-user-static` package, unpacked without installing
(`dpkg-deb -x`), never in the repository or the APK. `TRACE_A64_ARGS`: e.g.
`--levels 0-9 --attract 2000`. ultralib's `sprintf` overrides libc.a's
(`--allow-multiple-definition`), as in `libbcgame.so`.

## On the device

The launcher starts `StartActivity` (`app/java`, plain Java, before SDL):
it looks in the files folder below for a `.z64`/`.v64`/`.n64` file that is
Blast Corps (USA) (Rev 1) (put into .z64 order as `rdram.c rom_normalise`
does, then romCheck's SHA-1) and, if there is one, starts `BlastActivity`
(SDL and the game) and closes. Without one it opens the system file picker
(Storage Access Framework, `ACTION_OPEN_DOCUMENT`, any type: no storage
permission) once; the chosen file is checked the same way and written to the
folder as `blastcorps.z64` (.z64 order), and the game starts. A wrong file
or a cancelled picker leaves a screen saying so with a button to pick again
(the D-pad and A work on it); if the folder has ROM-named files the check
doesn't accept, a "Start anyway" button hands them to the game's own check
(romCheck also takes ROMs from the shiftable build, which the Java check
doesn't). Later starts find the copy and go straight to the game. Copying
the ROM into the folder by hand works as before (most file managers on the
device can't open it on Android 11+, hence the picker).

`/sdcard/Android/data/io.github.jrsegrist.blastdecorps/files` holds the ROM
(the first `.z64`/`.v64`/`.n64` file there that is Blast Corps (USA)
(Rev 1); without one, a message says where to put it), `bc.ini`, `saves/`,
`bc.log` (stdout and stderr, which the loader also sends to logcat, tag
`BlastDecorps`) and `bc-crash-*.txt`. The log has the device (model,
Android version, SoC, page size), the reservation, and once RT64 is up the
Vulkan device, driver and API version and the features RT64 uses that the
device lacks.

### Reading bc.log: the picture and the speed

Patch 0010 logs the presentation: `Vulkan surface ...` (what the window offers:
formats, colour spaces, present modes, composite alpha, transform; then
`chosen`), `Vulkan swap chain N made` (the first ten, then every 100th: one per
picture means presenting fails), `Vulkan acquire` / `Vulkan present` (the first
five results and every change; 0 is success, 1000001003 suboptimal, i.e. the
system turns the picture, negative an error). `RT64 time:` splits the time of
the game thread (per display list), the render thread (per workload) and the
present thread (per picture) into waits and the thread's own work, the first
six one by one and then every 10 s. Android's Vulkan loader offers no BGRA
format, which RT64 asks for on the other systems: the second device test was
black for that reason.

### The app in the background and back

Android stops the app (Home, the app switcher, the screen off) and destroys
the window's surface; the app gets a new one when it is back. SDL queues
`SDL_APP_DIDENTERBACKGROUND` for the game thread and then keeps that thread
inside `SDL_PollEvent` until the app is back with a surface, so the game
stands still. In between (`live_rt64.cpp appToBackground`,
`appToForeground`): the menu's changes are saved, the controller thread
sleeps, and RT64 lets go of the swap chain and the Vulkan surface
(`PresentQueue::suspendWindow`, patch 0011) and later makes a surface for the
new window (`resumeWindow`); device, pipelines and textures stay. The log has
`the app goes to the background` with the time it took (SDL's Java side waits
at most half a second for the game thread before Android takes the surface)
and `the app is back after N s`, then a `Vulkan swap chain N made`. If the
game thread is later than that (a long load), presenting fails with an error
and the swap chain is made again once there is a window.

### The refresh rate

Android leaves an app at 60 Hz on a faster panel unless it asks.
`BlastActivity` asks for the fastest mode at the present resolution
(`preferredDisplayModeId`, `Surface.setFrameRate`) and passes every change of
the display's rate on to SDL; the game follows it (`live_rt64.cpp
displayRatePoll`). Five seconds after the start the log gets an `android:
display:` line with the panel's modes, the one in use and the rate the app
gets; `the display now runs at N Hz` marks a change.

### The settings menu

`live_menu.cpp` lays the menu out for a handheld on Android (`g_mobile`): the
whole screen, larger rows and font (Android's Roboto), no PC-only settings.
SDL turns the first finger into a mouse; `touchEvent` tells taps, scrolling
and sliding apart before ImGui hears a press, and always gives it the
position first (before, a tap's press arrived at the previous tap's place: a
list closed instead of taking the choice). Back reaches the game as
`SDL_SCANCODE_AC_BACK` (`BlastActivity`; a callback on Android 16) and opens
or closes the menu. To see it on a PC: bc.exe with the environment variable
`BC_MENU_TOUCH=1`; `--menu-set pad=`, `tap=` and `drag=` play inputs for a
`--menu-shot` picture.

## Open (stage 1)

- On the Retroid Pocket Duo the game runs and plays well with patch 0010.
  Patch 0011 (the background), the 120 Hz request, and the menu's touch
  layout and Back are not yet tested on a device.
- trace-a64 covers the game code under qemu, not the device's CPU (the same
  architecture, so the same results unless qemu is wrong), nor RT64, SDL or
  the device's timing. Still different from x86-64: FPCR.FZ also flushes
  denormal inputs (no run shows it: level 58 is the same with FZ off); the
  host C (`src/platform`, `src/load`, `src/audio`) has no conversion pass;
  `fptoui` to 64 bits is left as it is.
- No touch controls (the target has built-in controls); the second screen of
  dual-screen devices is unused.

## The second screen

`SecondScreen.java` puts a window (`Presentation`, never focusable: the
controller's keys must stay with the game) on the display the game isn't on and
polls `BlastActivity`'s `map*` natives, which `live_android.cpp` registers.
`src/live/live_map.cpp` makes what they return: a picture of the level's drawn
triangles from above, the objects' outlines, and a snapshot of the game's
memory at every second retrace (read only; nothing runs while no second screen
shows it). `MapDraw.java` draws it with `android.graphics` alone.
Testing without a device: `bc.exe --map-test F,F,..|levels --shot-dir DIR`.
