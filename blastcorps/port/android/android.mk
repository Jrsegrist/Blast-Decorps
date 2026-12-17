# ---------------------------------------------------------------------------
# The Android build (arm64-v8a): an APK for Android 10+ (minSdk 29, target 36).
# See android/README.md.  Run from port/ (it reads the lists in Makefile):
#
#   make -C port -f android/android.mk apk        the APK (BlastDecorps-<hash>-debug.apk)
#   make -C port -f android/android.mk apk RELEASE=0.2.0 RELEASE_KS=... RELEASE_KS_PASS=...
#                                                 the public APK, signed with the release key
#   make -C port -f android/android.mk game       libbcgame.so only
#   make -C port -f android/android.mk checks     ptrcheck/layout for aarch64, the library checks
#
# Needs the Android SDK and NDK (ANDROID_HOME, default ~/android-sdk: NDK r30
# 30.0.16248370, build-tools 37.0.0, platforms;android-36, a JDK 17 in
# $ANDROID_HOME/jdk or JAVA_HOME), CMake and Ninja, Python 3, git and curl.
# Third-party sources (RT64 at the pin with port/rt64/patches, SDL2) are
# fetched into AB (default ~/bcandroid), which also holds every build product.
include Makefile
.DEFAULT_GOAL := apk

ANDROID_HOME ?= $(HOME)/android-sdk
NDK ?= $(ANDROID_HOME)/ndk/30.0.16248370
BT ?= $(ANDROID_HOME)/build-tools/37.0.0
JAVA_HOME ?= $(ANDROID_HOME)/jdk
ANDROID_JAR := $(ANDROID_HOME)/platforms/android-36/android.jar
TC := $(NDK)/toolchains/llvm/prebuilt/linux-x86_64
API := 29
CCA := $(TC)/bin/clang --target=aarch64-linux-android$(API)
CXXA := $(TC)/bin/clang++ --target=aarch64-linux-android$(API)
READELF := $(TC)/bin/llvm-readelf
OBJDUMP := $(TC)/bin/llvm-objdump
STRIP := $(TC)/bin/llvm-strip
AB ?= $(HOME)/bcandroid
A := $(AB)/build
PKG := io.github.jrsegrist.blastdecorps
GIT_HASH := $(shell git rev-parse --short=7 HEAD 2>/dev/null || echo dev)
APK_OUT ?= $(AB)/out

# SDL2 (zlib licence): the source release, SHA-256 checked
SDL2_VER := 2.32.10
SDL2_SHA256 := 5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
SDL2_SRC := $(AB)/SDL2-$(SDL2_VER)
RT64_SRC := $(AB)/rt64
EMPTY :=
SPACE := $(EMPTY) $(EMPTY)

# ---- compiler flags ----------------------------------------------------------
# As the clang check's (port64.mk), for aarch64:
#   -fms-extensions: __ptr32 __uptr (N64P; NDK r30's clang lays it out on aarch64)
#   -fsigned-char: char is signed on the N64 (IDO -signed), x86 and MSVC; aarch64's is unsigned
#   -Xclang -mlong-double-64: ultralib's printf takes long double as double (as -mlong-double-64
#     on x86, which the driver refuses for aarch64); aarch64's is 128 bits
#   -ffp-contract=off: no fused multiply-add (aarch64 fuses by default)
#   -fPIC: the game is a shared library (loaded at its link address, android/loader)
#   -fdata-sections: one section per object (elfpin.py)
# No IR alignment pass (port64.mk's llalign64.py): aarch64 loads and stores of any width work on
# unaligned addresses of normal memory, so clang's assumed 16-byte alignment of N64 arrays is harmless.
A64_COMMON := -fms-extensions -fsigned-char -Xclang -mlong-double-64 -ffp-contract=off -fPIC -fdata-sections \
	-fno-addrsig -Werror=incompatible-pointer-types -Werror=int-conversion -Wno-pointer-to-int-cast \
	-Wno-void-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-int-to-void-pointer-cast
AG_CFLAGS := -std=gnu89 -nostdinc -I$(ROOT) -I$(ROOT)/include -I$(A)/ulinc/include \
	-I$(A)/ulinc/include/PR -I$(A)/ulinc/include/compiler/modern_gcc -include include/port_ultratypes.h \
	-D_LANGUAGE_C -D_FINALROM -DNON_MATCHING -DPORT_HOST -D_MIPS_SZLONG=32 -D_MIPS_SIM=1 \
	-DBUILD_VERSION=VERSION_I -DBUILD_VERSION_STRING=\"2.0I\" \
	-O2 -fno-strict-aliasing -fwrapv -fno-common \
	-fno-builtin-sinf -fno-builtin-cosf -fno-builtin-sin -fno-builtin-cos \
	-Wno-unknown-pragmas $(A64_COMMON) -g -fno-optimize-sibling-calls -fno-inline-functions \
	-Wno-incompatible-library-redeclaration
AG_UL_CFLAGS := -I$(A)/ulinc -std=gnu89 -nostdinc -I$(UL_DIR) -I$(A)/ulinc/include \
	-I$(A)/ulinc/include/compiler/modern_gcc -I$(A)/ulinc/include/PR -I$(A)/ulinc/src/libc \
	-D_MIPS_SZLONG=32 -DBUILD_VERSION=VERSION_I -DBUILD_VERSION_STRING=\"2.0I\" -DNDEBUG -D_FINALROM \
	-DF3DEX_GBI -D_LANGUAGE_C -O2 -fno-strict-aliasing -fwrapv -fno-common -fno-builtin -g -w \
	$(A64_COMMON) -include include/port_n64ptr.h
AG_PLAT_CFLAGS := $(AG_CFLAGS) -Isrc/platform -Wall -Wno-unknown-pragmas
# the port's host C (platform host side, load layer, audio, the loader)
AH_CFLAGS := -O2 -g -fPIC -fsigned-char -ffp-contract=off -Wall -Isrc -Isrc/platform -fno-addrsig \
	-Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -D_GNU_SOURCE

# ---- what goes in --------------------------------------------------------------
AG_HD := $(HL_HD:%=$(A)/game/hd/%.o)
AG_FE := $(HL_FE:%=$(A)/game/fe/%.o)
AG_UL := $(HL_UL:%=$(A)/game/ul/%.o) $(HL_UL_LE:%=$(A)/game/ul/%.o)
AG_ULFE := $(HL_ULFE:%=$(A)/game/ulfe/%.o)
AG_PLAT := $(HL_PLAT:%=$(A)/game/plat/%.o)
AG_RAW := $(AG_HD) $(AG_FE) $(AG_UL) $(AG_ULFE) $(AG_PLAT)
AG_PINNED := $(AG_RAW:$(A)/game/%.o=$(A)/pin/%.o)
AG_RECS := $(AG_PINNED:.o=.rec)

# ultralib's headers with the N64 pointer marks, its sources with N64FN (as port64.mk)
$(A)/ulinc.stamp: data/ultralib_n64ptr.txt tools/ulhdr64.py tools/ulsrc64.py tools/long32.py $(UL64_SRCS)
	rm -rf $(A)/ulinc $(A)/ulsrc
	@mkdir -p $(A)/ulinc
	$(PYTHON) tools/ulhdr64.py $(UL_DIR) data/ultralib_n64ptr.txt $(A)/ulinc
	$(PYTHON) tools/ulsrc64.py $(UL_DIR) $(A)/ulinc $(A)/ulsrc $(UL64_SRCS)
	cp -r --update=none $(UL_DIR)/src $(A)/ulinc/
	$(PYTHON) tools/long32.py $(A)/ulinc $(A)/ulsrc
	touch $@
$(A)/ulsrc/%.c: $(A)/ulinc.stamp
	@test -f $@
# the little-endian SDK edits (Makefile's $(GEN)/le), with long32.py too
$(A)/le/%: $(GEN)/le/% tools/long32.py
	@mkdir -p $(@D)
	cp $< $@
	$(PYTHON) tools/long32.py $@

AG_DEPS := include/port_ultratypes.h include/port_n64ptr.h $(A)/ulinc.stamp android/android.mk \
	tools/llcvta64.py tools/llptr32a64.py
# The game C (everything with N64 pointers) goes through two IR passes (tools/test_lla64.py tests them):
#   tools/llcvta64.py on the front end's IR: float-to-integer conversions get x86-64's results (an
#     out-of-range (s16) wraps, as on the N64 and Windows, instead of aarch64's unextended value)
#   tools/llptr32a64.py on the optimised IR: each load and store through an N64P gets an explicit
#     64-bit address (NDK r30's aarch64 back end turns a narrow store through a `__ptr32 __uptr`
#     pointer into a 32-bit one)
# then code is generated without further IR optimisation.  $(call cca_ir,FLAGS): $< -> $@
cca_ir = $(CCA) $(1) -Xclang -disable-llvm-passes -S -emit-llvm -o $@.0.ll $< && \
	$(PYTHON) tools/llcvta64.py $@.0.ll $@.1.ll && \
	$(CCA) $(1) -Wno-unused-command-line-argument -S -emit-llvm -o $@.2.ll $@.1.ll && \
	$(PYTHON) tools/llptr32a64.py $@.2.ll $@.3.ll && \
	$(CCA) $(1) -Wno-unused-command-line-argument -Xclang -disable-llvm-optzns -c -o $@ $@.3.ll && \
	rm -f $@.0.ll $@.1.ll $@.2.ll $@.3.ll
$(A)/game/hd/%.o: $(GAME_SRC)/%.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_CFLAGS))
$(HL_CLOCK_CALLERS:%=$(A)/game/hd/%.o): AG_CFLAGS += -fno-inline
$(A)/game/fe/%.o: $(FE_SRC)/%.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_CFLAGS))
$(A)/game/ul/%.o: $(A)/ulsrc/%.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_UL_CFLAGS))
$(A)/game/ul/ul_sinf.o: $(A)/le/sinf.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_UL_CFLAGS) -I$(UL_DIR)/src/gu)
$(A)/game/ul/ul_cosf.o: $(A)/le/cosf.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_UL_CFLAGS) -I$(UL_DIR)/src/gu)
$(A)/game/ul/ul_xldtob.o: $(A)/le/xldtob.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_UL_CFLAGS))
$(A)/game/ul/ul_xprintf.o: $(A)/le/xprintf.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_UL_CFLAGS))
$(A)/game/ulfe/%.o: $(A)/ulsrc/%.c $(A)/le/PRinternal/controller.h $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,-I$(A)/le $(AG_UL_CFLAGS))
$(A)/game/ulfe/ul_pfsallocatefile.o: $(A)/le/pfsallocatefile.c $(A)/le/PRinternal/controller.h $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,-I$(A)/le $(AG_UL_CFLAGS))
$(A)/game/plat/%.o: src/platform/%.c src/platform/plat.h src/platform/plat_host.h src/platform/port_dma.h \
		src/audio/port_audio.h $(AG_DEPS)
	@mkdir -p $(@D)
	$(call cca_ir,$(AG_PLAT_CFLAGS))

# pinning (tools/elfpin.py: coffpin.py for ELF), from port/inputs (no NM build needed)
$(A)/pin/%.o $(A)/pin/%.rec: $(A)/game/%.o inputs/addrs.txt tools/elfpin.py
	@mkdir -p $(@D)
	$(PYTHON) tools/elfpin.py inputs/addrs.txt $< $(A)/pin/$*.o $(A)/pin/$*.rec

game-objs: $(AG_PINNED)

# ---- the pointer-width audit and record layouts, for aarch64 (port64.mk's ptrcheck64) ----
AP_GAME := $(HL_HD:%=$(GAME_SRC)/%.c) $(HL_FE:%=$(FE_SRC)/%.c)
AP_PLAT := $(HL_PLAT:%=src/platform/%.c)
AP_UL := $(HL_UL:%=$(A)/ulsrc/%.c) $(HL_ULFE:%=$(A)/ulsrc/%.c)
AP_LE := $(A)/le/xprintf.c $(A)/le/xldtob.c $(A)/le/sinf.c $(A)/le/cosf.c
ptrcheck-a64: $(A)/ulinc.stamp $(A)/le/PRinternal/controller.h $(AP_LE)
	@mkdir -p $(A)/checks
	@rc=0; \
	$(PYTHON) tools/test_ptrcheck64.py $(CCA) -fms-extensions -std=gnu89 || rc=1; \
	$(PYTHON) tools/test_lla64.py $(CCA) || rc=1; \
	$(PYTHON) tools/ptrcheck64.py inputs/addrs.txt $(P64_ALLOW) $(A)/checks/ptrcheck_le.txt -- \
		$(CCA) $(AG_UL_CFLAGS) -I$(UL_DIR)/src/gu -w -- $(AP_LE) || rc=1; \
	$(PYTHON) tools/ptrcheck64.py inputs/addrs.txt $(P64_ALLOW) $(A)/checks/ptrcheck_game.txt -- \
		$(CCA) $(AG_CFLAGS) -w -- $(AP_GAME) || rc=1; \
	$(PYTHON) tools/ptrcheck64.py inputs/addrs.txt $(P64_ALLOW) $(A)/checks/ptrcheck_plat.txt -- \
		$(CCA) $(AG_PLAT_CFLAGS) -w -- $(AP_PLAT) || rc=1; \
	$(PYTHON) tools/ptrcheck64.py inputs/addrs.txt $(P64_ALLOW) $(A)/checks/ptrcheck_ul.txt -- \
		$(CCA) -I$(A)/le $(AG_UL_CFLAGS) -w -- $(AP_UL) || rc=1; \
	$(PYTHON) tools/layout64.py $(P64_ALLOW) $(A)/checks/layout_game.txt -- $(CCA) $(AG_CFLAGS) -- $(AP_GAME) \
		|| rc=1; \
	$(PYTHON) tools/layout64.py $(P64_ALLOW) $(A)/checks/layout_plat.txt -- $(CCA) $(AG_PLAT_CFLAGS) -- \
		$(AP_PLAT) || rc=1; \
	$(PYTHON) tools/layout64.py $(P64_ALLOW) $(A)/checks/layout_ul.txt -- $(CCA) -I$(A)/le $(AG_UL_CFLAGS) -- \
		$(AP_UL) || rc=1; \
	exit $$rc

# ---- the host side (C): platform host layer, load layer, audio, tables -----------------------------
AH_PLAT := plat_host_posix headless_main crash_posix
AH_OBJS := $(AH_PLAT:%=$(A)/host/plat/%.o) $(A)/host/plat/fiber_a64.o $(A)/host/rdram.o $(A)/host/inflate.o \
	$(HL_LOAD:%=$(A)/host/load/%.o) $(A)/host/swaptab.o $(HL_AUDIO:%=$(A)/host/audio/%.o)
AH_DEPS := src/platform/plat_host.h src/platform/port_dma.h src/rdram.h src/audio/port_audio.h $(wildcard src/load/*.h) \
	android/android.mk
# (headless_main.c with the live hooks: as CMakeLists.txt's bc_game_main)
$(A)/host/plat/headless_main.o: AH_CFLAGS += -DPORT_LIVE
$(A)/host/plat/%.o: src/platform/%.c $(AH_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AH_CFLAGS) -c -o $@ $<
$(A)/host/plat/fiber_a64.o: src/platform/fiber_a64.S
	@mkdir -p $(@D)
	$(CCA) -c -o $@ $<
$(A)/host/%.o: src/%.c $(AH_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AH_CFLAGS) -Isrc/load -c -o $@ $<
$(A)/gen/swaptab.c: tools/swaptab.py inputs/typemap.txt data/image_widths.txt data/image_static.txt \
		data/image_overrides.txt inputs/addrs.txt
	@mkdir -p $(@D)
	$(PYTHON) tools/swaptab.py inputs/typemap.txt data/image_widths.txt $@ $(A)/gen/swaptab_report.txt \
		--static data/image_static.txt inputs/addrs.txt --maps inputs/hd_code.us.v11.map inputs/hd_front_end.us.v11.map \
		> $(A)/gen/swaptab_coverage.txt
$(A)/host/swaptab.o: $(A)/gen/swaptab.c src/load/port_load.h
	@mkdir -p $(@D)
	$(CCA) $(AH_CFLAGS) -Isrc/load -c -o $@ $<
$(A)/gen/version.h: FORCE
	@mkdir -p $(@D)
	@echo '#define BC_VERSION "$(GIT_HASH)-android"' > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp

# the link tables: the N64 data symbols (a linker script) and the stubs (gensyms.py linkelf), the copy
# table of the native initialisers (copytab64), the pointer table (ptrtab-in, from inputs/nmptrs.txt)
$(A)/link/game.txt: $(AG_PINNED)
	@mkdir -p $(@D)
	@printf '%s\n' $(AG_PINNED) > $@
$(A)/link/host.txt: $(AH_OBJS)
	@mkdir -p $(@D)
	@printf '%s\n' $(AH_OBJS) > $@
$(A)/link/n64syms.ld $(A)/link/stubs.c &: $(A)/link/game.txt $(A)/link/host.txt tools/gensyms.py tools/elfpin.py \
		inputs/elfsyms.txt
	cd $(ROOT) && $(PYTHON) port/tools/gensyms.py linkelf $(A)/link port/inputs/elfsyms.txt bc_n64_anchor \
		--game $(A)/link/game.txt --host $(A)/link/host.txt
$(A)/link/copytab.c: $(AG_RECS) inputs/addrs.txt tools/gensyms.py
	@printf '%s\n' $(AG_RECS) > $(A)/link/recs.txt
	$(PYTHON) tools/gensyms.py copytab64 $@ inputs/addrs.txt @$(A)/link/recs.txt
$(A)/link/ptrtab.c: $(AG_RECS) inputs/nmptrs.txt tools/gensyms.py
	@printf '%s\n' $(AG_RECS) > $(A)/link/recs.txt
	$(PYTHON) tools/gensyms.py ptrtab-in $@ inputs/nmptrs.txt @$(A)/link/recs.txt
$(A)/link/%.o: $(A)/link/%.c src/rdram.h
	$(CCA) $(AH_CFLAGS) -w -Isrc -c -o $@ $<
AT_OBJS := $(A)/link/stubs.o $(A)/link/copytab.o $(A)/link/ptrtab.o
$(A)/objs.txt: $(AG_PINNED) $(AH_OBJS) $(AT_OBJS)
	@printf '%s\n' $(AG_PINNED) $(AH_OBJS) $(AT_OBJS) > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@; rm -f $@.tmp

# ---- the native libraries (android/native/CMakeLists.txt: SDL2, RT64, src/live, the link) ----------
$(SDL2_SRC)/.ok:
	@mkdir -p $(AB)/dl
	[ -f $(AB)/dl/SDL2-$(SDL2_VER).tar.gz ] || curl -fL -o $(AB)/dl/SDL2-$(SDL2_VER).tar.gz \
		https://github.com/libsdl-org/SDL/releases/download/release-$(SDL2_VER)/SDL2-$(SDL2_VER).tar.gz
	echo "$(SDL2_SHA256)  $(AB)/dl/SDL2-$(SDL2_VER).tar.gz" | sha256sum -c
	rm -rf $(SDL2_SRC) && tar xzf $(AB)/dl/SDL2-$(SDL2_VER).tar.gz -C $(AB)
	touch $@
# RT64 at the pin with the Windows build's patches and the Android ones (cmake/rt64_pin.cmake), plus
# its DXC binaries (the dxc-bin submodule: dxc-linux compiles the shaders to SPIR-V on this machine)
RT64_PATCHES = $(shell grep -o '[0-9]\{4\}-[a-z0-9-]*\.patch' cmake/rt64_pin.cmake)
RT64_COMMIT = $(shell grep -o '[0-9a-f]\{40\}' cmake/rt64_pin.cmake)
$(RT64_SRC)/.android_ok: cmake/rt64_pin.cmake $(wildcard rt64/patches/*.patch) cmake/fetch_rt64.cmake
	cmake -DDEST=$(RT64_SRC) -DCOMMIT=$(RT64_COMMIT) "-DPATCHES=$(subst $(SPACE),;,$(abspath $(RT64_PATCHES:%=rt64/patches/%)))" \
		-P cmake/fetch_rt64.cmake
	git -C $(RT64_SRC) -c core.longpaths=true submodule update -q --init src/contrib/dxc
	touch $@
$(A)/host/file_to_c: $(RT64_SRC)/.android_ok
	@mkdir -p $(@D)
	g++ -O2 -std=c++17 -o $@ $(RT64_SRC)/src/tools/file_to_c/file_to_c.cpp
NATIVE := $(A)/cmake
$(NATIVE)/build.ninja: android/native/CMakeLists.txt $(SDL2_SRC)/.ok $(RT64_SRC)/.android_ok $(A)/host/file_to_c
	cmake -S android/native -B $(NATIVE) -G Ninja -DCMAKE_TOOLCHAIN_FILE=$(NDK)/build/cmake/android.toolchain.cmake \
		-DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$(API) -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release \
		-DBC_PORT=$(CURDIR) -DBC_RT64=$(RT64_SRC) -DBC_SDL2=$(SDL2_SRC) -DBC_FILE_TO_C=$(A)/host/file_to_c \
		-DBC_GEN=$(A)/gen -DBC_OBJ_LIST=$(A)/objs.txt -DBC_N64SYMS=$(A)/link/n64syms.ld
native: $(NATIVE)/build.ninja $(A)/objs.txt $(A)/link/n64syms.ld $(A)/gen/version.h
	ninja -C $(NATIVE) bcgame main SDL2
game: native

# ---- the APK (no Gradle: javac, d8, aapt2, zipalign, apksigner) ----------------------------------
APKD := $(A)/apk
# A test build: a debug key made here, the commit as the version.  RELEASE=x.y.z: the public APK, signed with
# the key store RELEASE_KS (RELEASE_KS_PASS: a file with its password on one line; both stay outside the
# repository).  Android only updates an installed app with an APK signed by the same key, so every release
# needs that one key, and a version code (x*10000 + y*100 + z) no lower than the last one's.
DEBUG_KS := $(AB)/debug.keystore
ifdef RELEASE
ifeq ($(and $(wildcard $(RELEASE_KS)),$(wildcard $(RELEASE_KS_PASS))),)
$(error RELEASE needs RELEASE_KS (the release key store) and RELEASE_KS_PASS (a file with its password))
endif
KEYSTORE := $(RELEASE_KS)
KS_PASS := file:$(RELEASE_KS_PASS)
VERSION_NAME := $(RELEASE)
VERSION_CODE := $(shell echo $(RELEASE) | awk -F. 'NF == 3 { print $$1 * 10000 + $$2 * 100 + $$3 }')
ifeq ($(VERSION_CODE),)
$(error RELEASE is x.y.z, not $(RELEASE))
endif
APK_BASE := BlastDecorps-$(RELEASE)-android
APK_NAME := $(APK_BASE).apk
else
KEYSTORE := $(DEBUG_KS)
KS_PASS := pass:android
VERSION_NAME := $(GIT_HASH)
VERSION_CODE := 1
APK_BASE := BlastDecorps-$(GIT_HASH)
APK_NAME := $(APK_BASE)-debug.apk
endif
SDL2_JAVA := $(SDL2_SRC)/android-project/app/src/main/java
JAVA_SRCS := $(shell find $(SDL2_JAVA) android/app/java -name '*.java' 2>/dev/null)
$(DEBUG_KS):
	$(JAVA_HOME)/bin/keytool -genkeypair -keystore $@ -storepass android -alias androiddebugkey -keypass android \
		-keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
$(APKD)/classes.dex: $(JAVA_SRCS) $(SDL2_SRC)/.ok
	rm -rf $(APKD)/classes $(APKD)/dex && mkdir -p $(APKD)/classes $(APKD)/dex
	$(JAVA_HOME)/bin/javac -nowarn -source 8 -target 8 -Xlint:-options -encoding UTF-8 -classpath $(ANDROID_JAR) \
		-d $(APKD)/classes $(shell find $(SDL2_JAVA) android/app/java -name '*.java')
	PATH=$(JAVA_HOME)/bin:$$PATH $(BT)/d8 --release --min-api $(API) --lib $(ANDROID_JAR) --output $(APKD)/dex \
		$$(find $(APKD)/classes -name '*.class')
	cp $(APKD)/dex/classes.dex $@
apk: native $(APKD)/classes.dex $(KEYSTORE) android/app/AndroidManifest.xml android/tools/apkzip.py \
		android/tools/licences.py
	@mkdir -p $(APKD)
	$(BT)/aapt2 link -o $(APKD)/base.apk --manifest android/app/AndroidManifest.xml -I $(ANDROID_JAR) \
		--min-sdk-version $(API) --target-sdk-version 36 --version-code $(VERSION_CODE) --version-name $(VERSION_NAME)
	@# (without debug information in the APK; the full library stays in the build tree and goes next to the
	@# APK as $(APK_BASE)-libbcgame.so, for naming the addresses of a crash report)
	@mkdir -p $(APKD)/lib
	$(STRIP) --strip-debug -o $(APKD)/lib/libbcgame.so $(NATIVE)/libbcgame.so
	$(STRIP) --strip-debug -o $(APKD)/lib/libmain.so $(NATIVE)/libmain.so
	$(STRIP) --strip-debug -o $(APKD)/lib/libSDL2.so $(NATIVE)/sdl2/libSDL2.so
	@# the licences: the project's (LICENSE.txt) and the third-party components' (android/tools/licences.py)
	@mkdir -p $(APKD)/assets
	$(PYTHON) android/tools/licences.py $(APKD)/assets/THIRD_PARTY_LICENSES.txt $(RT64_SRC) $(SDL2_SRC) $(SDL2_VER)
	cp $(ROOT)/../LICENSE $(APKD)/assets/LICENSE.txt
	$(PYTHON) android/tools/apkzip.py $(APKD)/base.apk $(APKD)/unaligned.apk $(APKD)/classes.dex \
		lib/arm64-v8a=$(APKD)/lib/libbcgame.so lib/arm64-v8a=$(APKD)/lib/libmain.so lib/arm64-v8a=$(APKD)/lib/libSDL2.so \
		assets=$(APKD)/assets/LICENSE.txt assets=$(APKD)/assets/THIRD_PARTY_LICENSES.txt
	$(BT)/zipalign -f -P 16 4 $(APKD)/unaligned.apk $(APKD)/aligned.apk
	PATH=$(JAVA_HOME)/bin:$$PATH $(BT)/apksigner sign --ks $(KEYSTORE) --ks-pass $(KS_PASS) \
		--out $(APKD)/$(APK_NAME) $(APKD)/aligned.apk
	PATH=$(JAVA_HOME)/bin:$$PATH $(BT)/apksigner verify $(APKD)/$(APK_NAME)
	@mkdir -p $(APK_OUT)
	cp $(APKD)/$(APK_NAME) $(APK_OUT)/
	cp $(NATIVE)/libbcgame.so $(APK_OUT)/$(APK_BASE)-libbcgame.so
	@echo "APK: $(APK_OUT)/$(APK_NAME)"

# ---- checks without the device --------------------------------------------------------------------
checks: ptrcheck-a64 apk
	$(PYTHON) android/tools/libcheck.py --n64 $(A)/link/abs_syms.txt $(TC)/bin/llvm-nm $(NATIVE)/libbcgame.so \
		$(READELF) $(APKD)/lib/libbcgame.so $(APKD)/lib/libmain.so \
		$(APKD)/lib/libSDL2.so -- $(APKD)/$(APK_NAME)

# ---- the aarch64 game on this machine: a static bc_headless under qemu-aarch64 --------------------
# The same pinned game objects and host layer as libbcgame.so (no src/live), a static executable
# (bionic's libc.a); tools/tracecmp.py runs it (android/tools/a64run.sh: qemu-aarch64-static, a local test
# tool, QEMU=...) against the Windows bc_headless.exe over the attract demos and every level, as the
# clang check does.  TRACE_A64_ARGS: e.g. --levels 0-9 --attract 2000
AHL := $(A)/headless
AHL_OBJS := $(AG_PINNED) $(filter-out $(A)/host/plat/plat_host_posix.o,$(AH_OBJS)) $(AHL)/plat_host_posix.o \
	$(AHL)/headless_a64.o $(AT_OBJS)
$(AHL)/plat_host_posix.o: src/platform/plat_host_posix.c $(AH_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AH_CFLAGS) -DBC_NO_LOGCAT -c -o $@ $<
$(AHL)/headless_a64.o: android/headless_a64.c src/platform/plat_host.h
	@mkdir -p $(@D)
	$(CCA) $(AH_CFLAGS) -c -o $@ $<
$(AHL)/bc_headless: $(AHL_OBJS) $(A)/link/n64syms.ld
	@# (ultralib's sprintf, as in libbcgame.so and the Windows exes, over libc.a's, which comes with its stdio)
	$(CCA) -static -o $@ $(AHL_OBJS) $(A)/link/n64syms.ld -lm -Wl,--allow-multiple-definition -Wl,-Map=$@.map
headless-a64: $(AHL)/bc_headless
trace-a64: headless-a64
	$(MAKE) msvc MSVC_TARGETS=bc_headless
	A64_EXE=$(AHL)/bc_headless $(PYTHON) tools/tracecmp.py android/tools/a64run.sh '$(MSVC_B)/bc_headless.exe' \
		'$(ROM_ARG)' data/levels_input.txt $(A)/trace-a64 --jobs $(LEVEL_JOBS) $(TRACE_A64_ARGS)

FORCE:
.PHONY: apk game native game-objs checks ptrcheck-a64 headless-a64 trace-a64 FORCE
