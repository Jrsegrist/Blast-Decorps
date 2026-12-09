# ---------------------------------------------------------------------------
# The Android build (arm64-v8a): an APK for Android 10+ (minSdk 29, target 36).
# See android/README.md.  Run from port/ (it reads the lists in Makefile):
#
#   make -C port -f android/android.mk apk        the APK (BlastDecorps-<hash>-debug.apk)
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
APK_OUT ?= /mnt/c/Users/jrseg/BlastCorpsBuild/android

# SDL2 (zlib licence): the source release, SHA-256 checked
SDL2_VER := 2.32.10
SDL2_SHA256 := 5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
SDL2_SRC := $(AB)/SDL2-$(SDL2_VER)
RT64_SRC := $(AB)/rt64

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

AG_DEPS := include/port_ultratypes.h include/port_n64ptr.h $(A)/ulinc.stamp android/android.mk
$(A)/game/hd/%.o: $(GAME_SRC)/%.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_CFLAGS) -c -o $@ $<
$(HL_CLOCK_CALLERS:%=$(A)/game/hd/%.o): AG_CFLAGS += -fno-inline
$(A)/game/fe/%.o: $(FE_SRC)/%.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_CFLAGS) -c -o $@ $<
$(A)/game/ul/%.o: $(A)/ulsrc/%.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_UL_CFLAGS) -c -o $@ $<
$(A)/game/ul/ul_sinf.o: $(A)/le/sinf.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_UL_CFLAGS) -I$(UL_DIR)/src/gu -c -o $@ $<
$(A)/game/ul/ul_cosf.o: $(A)/le/cosf.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_UL_CFLAGS) -I$(UL_DIR)/src/gu -c -o $@ $<
$(A)/game/ul/ul_xldtob.o: $(A)/le/xldtob.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_UL_CFLAGS) -c -o $@ $<
$(A)/game/ul/ul_xprintf.o: $(A)/le/xprintf.c $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_UL_CFLAGS) -c -o $@ $<
$(A)/game/ulfe/%.o: $(A)/ulsrc/%.c $(A)/le/PRinternal/controller.h $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) -I$(A)/le $(AG_UL_CFLAGS) -c -o $@ $<
$(A)/game/ulfe/ul_pfsallocatefile.o: $(A)/le/pfsallocatefile.c $(A)/le/PRinternal/controller.h $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) -I$(A)/le $(AG_UL_CFLAGS) -c -o $@ $<
$(A)/game/plat/%.o: src/platform/%.c src/platform/plat.h src/platform/plat_host.h src/platform/port_dma.h \
		src/audio/port_audio.h $(AG_DEPS)
	@mkdir -p $(@D)
	$(CCA) $(AG_PLAT_CFLAGS) -c -o $@ $<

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

.PHONY: apk game game-objs checks ptrcheck-a64
