# KOS build & run.
#
#   make            build build/kos.bin (kernel embedded in the bootloader)
#   make run        boot with serial console in this terminal, no display
#   make run-gui    boot with a display window + serial in this terminal
#                   (DISPLAY_DEV=ramfb for the plain framebuffer instead of virtio-gpu)
#   make qemu       build KOS's own QEMU (tools/qemu, with the kos-gl device
#                   gl.h draws with) and kos-hlslc (HLSL for it) into
#                   build/qemu; run-gui and debug use it once it's there
#   make debug      run-gui, with QEMU's debug server on DEBUG_PORT (1234) for
#                   lldb; WAIT=1 holds every core at the first instruction
#   make lldb       attach lldb to `make debug` (in another terminal), with the
#                   kernel's symbols and tools/lldb/kos.py (`kos help`)
#   make test       build with the in-kernel test suite, boot it, and exit 0
#                   if every test passed (the log is in build/test.log)
#   make user       build the userspace example programs into build/user/
#   make libc       build the C library into a static library, build/libc.a
#   make syslibs    build libc.dylib, libz.dylib, libcapstone.dylib and the
#                   dynamic linker (ld.so)
#   make cxx        build C++'s runtime: libc++, libc++abi, libunwind (.dylib)
#   make games      build every game in games/ into build/user/games/
#   make tcc-libs   build the libraries programs compiled by tcc link with
#                   (build/tcc-libs/libkos.a and libtcc1.a)
#   make tcc-progs  build userspace/tcc/*.c with tcc into build/tcc-libs/prog/
#   make tcc-kos    build tcc itself for KOS: build/tcc-libs/bin/tcc.elf
#   make tcc-disk   lay out tcc's files for the disk (/bin/tcc, /.kos/include,
#                   /.kos/lib/tcc) in build/tcc-libs/disk; `make disk` does this
#   make packages   build everything for the disk into signed packages, in
#                   the repository build/repo (tools/pkg/packages.spec)
#   make disk       (re)build disk.img by installing every package into an
#                   empty image: disk/, the libraries, the userspace programs
#                   (/programs), the system commands (/bin), the games
#                   (/games), tcc, and Erlang and Java if they're built, discarding
#                   anything written to it from inside KOS
#   make update     upgrade the packages on disk.img in place, keeping
#                   everything else on it (files, accounts, settings)
#   make repo-serve serve build/repo over HTTP for pkg update / upgrade in
#                   KOS (REPO_PORT, REPO_BIND)
#   make openjdk    cross-build OpenJDK 27 (Zero, java.base) for KOS and lay
#                   out /jdk and /bin/java, which make disk then includes (see
#                   ports/openjdk/KOS.md); make clean-openjdk removes it
#   make otp        cross-build Erlang/OTP's runtime for KOS and lay out /otp
#                   and /bin/erl for the disk (heavy the first time: see
#                   ports/otp/KOS.md); make clean-otp removes it
#   make pi         build KOS for a Raspberry Pi 5: build/kos-pi5.img
#                   (PI_UART=debug for the debug connector's UART instead
#                   of GPIO 14/15's)
#   make sdcard     build build/kos-sd.img, a whole SD card for the Pi 5
#                   (boot files + a fresh KOS disk), to flash with
#                   Raspberry Pi Imager
#   make kai-setup  create K-AI's Python venv with PyTorch (once)
#   make kai-train  regenerate K-AI's data, train and export the model, and
#                   check KOS's Rust copy gives the same results as PyTorch
#   make kai-upload put the exported model on disk.img, keeping its other files
#   make kai        kai-train, then kai-upload
#   make digit-setup create the digit recogniser's Python venv (once)
#   make digit-train make its training data, train it and export the model
#   make digit-upload put the exported recogniser on disk.img
#   make package    build build/KOS.app: KOS, a fresh disk and KOS's QEMU
#                   (with its libraries) in one double-clickable Mac app
#   make doc        build the kernel's API docs (rustdoc, private items too) into
#                   target/aarch64-unknown-none/doc/; OPEN=1 opens them in a browser
#   make clean
#
# Kernel cargo features go in FEATURES (e.g. FEATURES=test); log levels go in
# LOG, e.g. `make run-gui LOG="net=trace,console=debug"`. ACCEL=hvf runs KOS
# on the Mac's CPU instead of emulating it: `make run-gui ACCEL=hvf`.

BUILD    := build
comma    := ,
TARGET   := target/aarch64-unknown-none/release
FEATURES ?=
# The clock chip runs in UTC; this is how far this computer's time zone is
# from it ("+0100"), so KOS can show local time.
UTC_OFFSET ?= $(shell date +%z)
# Log filters, e.g. LOG="debug" or LOG="net=trace,console=debug" (see klog.rs).
LOG      ?=
DISK     ?= disk.img
# Core 0 boots; cores 1-2 run the thread queue, cores 3-4 the async executor.
SMP      ?= 5
# RAM: 2 GiB, the least a Raspberry Pi 5 has (KOS reads what it got from
# the device tree; QEMU's virt board, as KOS runs it, takes up to 3G).
MEM      ?= 2G
# QEMU display backend for run-gui: cocoa on macOS, gtk or sdl on Linux.
# zoom-to-fit scales KOS's screen (its size is display.resolution in
# Settings) to the window: resize it, or go full screen, and KOS grows
# with it (the mouse still lines up).
GUI      ?= $(if $(filter Darwin,$(shell uname -s)),cocoa,gtk)$(comma)zoom-to-fit=on
# The display device for run-gui: virtio-gpu or ramfb. KOS uses whichever
# it finds.
DISPLAY_DEV ?= virtio-gpu
DISPLAY_DEVICE := $(if $(filter ramfb,$(DISPLAY_DEV)),ramfb,virtio-gpu-device)
# How QEMU runs KOS's code: tcg emulates every instruction (works anywhere,
# slowly); hvf runs it directly on an Apple silicon Mac's CPU, through
# macOS's Hypervisor framework, many times faster.
ACCEL    ?= tcg
CPU      := $(if $(filter hvf,$(ACCEL)),host,max)
# Where KOS's sound goes: coreaudio on macOS, pa (PulseAudio) on Linux;
# AUDIO=none for silence, or AUDIO="wav,path=out.wav" to record it.
AUDIO    ?= $(if $(filter Darwin,$(shell uname -s)),coreaudio,pa)

# Ports on this computer passed through to KOS, as QEMU hostfwd rules
# separated by spaces: FWD="tcp::8080-:80" lets this computer's browser
# reach a server on KOS's port 80 at localhost:8080.
FWD      ?=
# USB=1 adds a USB controller with a keyboard and mouse on it (make test
# always does, to test the USB driver).
USB      ?=
# make test listens on TEST_PORT inside KOS and reaches it from KOS
# itself through this computer's TEST_HOST_PORT (see test/net.rs).
TEST_PORT      := 7321
TEST_HOST_PORT := 47321

KERNEL_BIN := $(BUILD)/kernel.bin
KOS_BIN    := $(BUILD)/kos.bin
# Bootloader cargo features (make pi sets them).
BOOT_FEATURES ?=

# Raspberry Pi 5 (make pi, make sdcard). PI_UART=gpio is the UART on
# GPIO 14/15 (header pins 8 and 10); PI_UART=debug the 3-pin connector.
PI_UART     ?= gpio
PI_FEATURES := pi5$(if $(filter debug,$(PI_UART)), pi5-debug-uart)
PI_BIN      := $(BUILD)/kos-pi5.img
PI_DIR      := $(BUILD)/pi5
SD_IMG      := $(BUILD)/kos-sd.img
# The Pi 5's device tree, which its firmware wants on the boot partition,
# from this release of Raspberry Pi's firmware (checked against the hash).
PI_FIRMWARE   := 1.20260824
PI_DTB        := $(PI_DIR)/bcm2712-rpi-5-b.dtb
PI_DTB_SHA256 := b703e435087883cf2f332d4e49754bc3a4874a1aa1927128059595d1b89d5579

# KOS's own QEMU (make qemu), if it's been built, else the one on the PATH.
# Only KOS's has the kos-gl device, which gl.h needs: run-gui and debug
# add it when they run that one.
KOS_QEMU   := $(BUILD)/qemu/qemu-system-aarch64
HLSLC      := $(BUILD)/qemu/kos-hlslc
QEMU_BIN   ?= $(if $(wildcard $(KOS_QEMU)),$(KOS_QEMU),$(shell command -v qemu-system-aarch64))
GL_DEVICE  := $(if $(filter $(KOS_QEMU),$(QEMU_BIN)),-device kos-gl-device)

# Recursive (=), so a target can add to FWD.
QEMU = $(QEMU_BIN) \
	-machine virt,secure=off,highmem=off -accel $(ACCEL) -cpu $(CPU) -smp $(SMP) -m $(MEM) \
	-bios $(KOS_BIN) \
	-global virtio-mmio.force-legacy=false \
	-drive file=$(DISK),if=none,format=raw,id=hd0 -device virtio-blk-device,drive=hd0 \
	-device virtio-keyboard-device -device virtio-tablet-device \
	-netdev user,id=net0$(foreach f,$(FWD),$(comma)hostfwd=$(f)) -device virtio-net-device,netdev=net0 \
	-audiodev $(AUDIO),id=snd0 -device virtio-sound-device,audiodev=snd0,streams=1 \
	-device virtio-rng-device \
	$(if $(USB),-device qemu-xhci$(comma)id=xhci -device usb-kbd$(comma)bus=xhci.0 -device usb-mouse$(comma)bus=xhci.0) \
	-rtc base=utc -fw_cfg name=opt/kos/utc_offset,string=$(UTC_OFFSET) \
	$(if $(LOG),-fw_cfg name=opt/kos/log$(comma)string=$(subst $(comma),$(comma)$(comma),$(LOG)))

.PHONY: all kernel kos pi sdcard run run-gui debug lldb test doc package qemu qemu-web web web-serve user libc syslibs cxx packages update repo-serve otp clean-otp openjdk clean-openjdk games tcc-libs tcc-progs tcc-kos tcc-disk disk kai kai-setup kai-train kai-upload digit-setup digit-train digit-upload swift swift-lsp clean FORCE

all: kos

kernel: $(KERNEL_BIN)
kos: $(KOS_BIN)

# The same kernel and bootloader, built for the Pi 5. They share
# build/kernel.bin with the QEMU build, so the next `make kos` rebuilds it.
pi:
	$(MAKE) kos FEATURES="$(strip $(FEATURES) $(PI_FEATURES))" BOOT_FEATURES="$(PI_FEATURES)" KOS_BIN=$(PI_BIN)

# A whole SD card for the Pi 5: a boot partition (tools/pi5/config.txt,
# KOS, the device tree) and a fresh KOS disk as partition 2. Flash it with
# Raspberry Pi Imager (Use custom) or dd.
sdcard: pi $(PI_DTB)
	$(MAKE) disk DISK=$(PI_DIR)/disk.img
	rm -rf $(PI_DIR)/boot && mkdir -p $(PI_DIR)/boot
	cp tools/pi5/config.txt $(PI_BIN) $(PI_DTB) $(PI_DIR)/boot/
	cargo run -q --release -p kos-mkdisk -- --sdcard $(SD_IMG) $(PI_DIR)/boot $(PI_DIR)/disk.img

$(PI_DTB):
	@mkdir -p $(PI_DIR)
	curl -sfL -o $@.tmp https://raw.githubusercontent.com/raspberrypi/firmware/$(PI_FIRMWARE)/boot/bcm2712-rpi-5-b.dtb
	echo "$(PI_DTB_SHA256)  $@.tmp" | shasum -a 256 -c -
	mv $@.tmp $@

# Cargo tracks its own dependencies, so always ask it; it's a no-op when
# nothing changed.
$(KERNEL_BIN): FORCE | $(BUILD)
	cd kernel && cargo build --release --features "$(FEATURES)"
	rust-objcopy $(TARGET)/kos-kernel -O binary $@

$(KOS_BIN): $(KERNEL_BIN) FORCE
	cd bootloader && cargo build --release --features "$(BOOT_FEATURES)"
	rust-objcopy $(TARGET)/kos-bootloader -O binary $@

run: kos | $(DISK)
	$(QEMU) -nographic

run-gui: kos | $(DISK)
	$(QEMU) -device $(DISPLAY_DEVICE) $(GL_DEVICE) -serial mon:stdio -display $(GUI)

DEBUG_PORT ?= 1234

debug: kos | $(DISK)
	$(QEMU) -device $(DISPLAY_DEVICE) $(GL_DEVICE) -serial mon:stdio -display $(GUI) -gdb tcp::$(DEBUG_PORT) $(if $(WAIT),-S)

lldb:
	lldb $(TARGET)/kos-kernel -o "command script import tools/lldb/kos.py" -o "kos attach $(DEBUG_PORT)"

# The kernel powers off after the last test, printing "test result: ok"
# or "test result: FAILED"; anything else (a hang you quit) also fails.
# Sound goes to build/test.wav instead of the speakers.
test: USB := 1
test: FWD += tcp:127.0.0.1:$(TEST_HOST_PORT)-:$(TEST_PORT)
test: | $(DISK)
	$(MAKE) kos FEATURES="$(FEATURES) test"
	@rm -f $(BUILD)/test.wav
	$(subst -audiodev $(AUDIO)$(comma),-audiodev wav$(comma)path=$(BUILD)/test.wav$(comma),$(QEMU)) -nographic | tee $(BUILD)/test.log
	@if grep -q "test result: ok" $(BUILD)/test.log; then \
		echo "make test: all tests passed"; \
	else \
		echo "make test: FAILED (see $(BUILD)/test.log)"; exit 1; \
	fi

# KOS.app: build/kos.bin, a fresh disk (not $(DISK), which may be in use)
# and KOS's QEMU (or QEMU_BIN, if given) with every library it needs, and
# kos-hlslc, by tools/package_app.py. The app's launcher repeats the QEMU
# flags above: keep the two in step.
PACKAGE_DIR  := $(BUILD)/package
# The app's version, in its Info.plist (CI sets it from a release tag).
APP_VERSION  ?= 0.1.0
PACKAGE_QEMU := $(if $(filter command line,$(origin QEMU_BIN)),$(QEMU_BIN),$(KOS_QEMU))

package:
	$(MAKE) kos FEATURES=
	$(if $(filter $(KOS_QEMU),$(PACKAGE_QEMU)),$(MAKE) qemu)
	@mkdir -p $(PACKAGE_DIR)
	rm -f $(PACKAGE_DIR)/disk.img
	$(MAKE) disk DISK=$(PACKAGE_DIR)/disk.img
	cargo build -q --release -p kos-pkg
	python3 tools/package_app.py --qemu "$(PACKAGE_QEMU)" $(if $(filter $(KOS_QEMU),$(PACKAGE_QEMU)),--hlslc $(HLSLC)) \
		--kos $(KOS_BIN) --disk $(PACKAGE_DIR)/disk.img --repo $(REPO) --kos-pkg target/release/kos-pkg \
		--out $(BUILD)/KOS.app --version $(APP_VERSION)
	@echo "make package: open $(BUILD)/KOS.app, or copy it to /Applications"

# ---- KOS's QEMU -----------------------------------------------------------------
# tools/qemu is QEMU 11.1.1 with KOS's kos-gl device (hw/display/kos-gl.c),
# which draws for gl.h with the Mac's OpenGL. It's built for aarch64 only;
# --disable-pvg leaves out the Apple paravirtualized graphics device, which
# doesn't build with the macOS 27 SDK. kos-hlslc (tools/kos-hlslc, with
# glslang and SPIRV-Cross from tools/) compiles programs' HLSL for it, and
# goes next to QEMU, where the device looks for it.
QEMU_BUILD := $(BUILD)/qemu
HLSLC_BUILD := $(BUILD)/kos-hlslc

qemu: $(KOS_QEMU) $(HLSLC)

$(QEMU_BUILD)/build.ninja:
	@mkdir -p $(QEMU_BUILD)
	cd $(QEMU_BUILD) && ../../tools/qemu/configure --target-list=aarch64-softmmu --enable-cocoa --disable-docs --disable-pvg

# Ninja knows what changed.
$(KOS_QEMU): $(QEMU_BUILD)/build.ninja FORCE
	ninja -C $(QEMU_BUILD) qemu-system-aarch64

$(HLSLC_BUILD)/build.ninja:
	cmake -S tools/kos-hlslc -B $(HLSLC_BUILD) -G Ninja -DCMAKE_BUILD_TYPE=Release -Wno-deprecated

$(HLSLC): $(HLSLC_BUILD)/build.ninja FORCE
	ninja -C $(HLSLC_BUILD) kos-hlslc
	@mkdir -p $(QEMU_BUILD)
	cp $(HLSLC_BUILD)/kos-hlslc $@

# ---- KOS in a web browser ---------------------------------------------------
# `make qemu-web` builds tools/qemu as WebAssembly (tools/web/build-qemu.sh:
# Emscripten, its libraries, then QEMU with the wasm64 TCG backend and the
# canvas display, -display web), into build/qemu-web. It's a long build;
# its log is build/qemu-web/build.log. `make web` puts the demo page
# together in build/web: QEMU, kos.bin and a disk without OTP or Java (64 MiB).
# `make web-serve` serves it on http://127.0.0.1:8080/ with the headers
# QEMU's threads need.
QEMU_WEB      := $(BUILD)/qemu-web/qemu
WEB_DIR       := $(BUILD)/web
QEMU_WEB_JOBS ?= 6
# The demo disk's accounts, made by tools/web/provision.py: guest/guest,
# and root with this password.
WEB_ROOT_PASSWORD ?= kos

qemu-web:
	@mkdir -p $(BUILD)/qemu-web
	@echo "make qemu-web: log in $(BUILD)/qemu-web/build.log"
	JOBS=$(QEMU_WEB_JOBS) taskpolicy -c utility nice -n 10 tools/web/build-qemu.sh > $(BUILD)/qemu-web/build.log 2>&1 \
		|| { tail -30 $(BUILD)/qemu-web/build.log; exit 1; }

# The kernel is built with the `web` feature (cheap password hashing:
# Argon2id's usual cost takes minutes in WebAssembly), so afterwards
# build/kos.bin is the web kernel: run `make kos` before `make run`.
web:
	@test -e $(QEMU_WEB)/qemu-system-aarch64.wasm || { echo "make web: run make qemu-web first"; exit 1; }
	$(MAKE) kos FEATURES="$(FEATURES) web"
	@mkdir -p $(WEB_DIR)
	$(MAKE) disk DISK=$(WEB_DIR)/disk.img OTP_DISK= JDK_DISK= REPO=$(BUILD)/web-repo
	python3 tools/web/provision.py $(QEMU_BIN) $(KOS_BIN) $(WEB_DIR)/disk.img $(WEB_ROOT_PASSWORD) guest guest
	cp $(KOS_BIN) $(WEB_DIR)/kos.bin
	cp $(QEMU_WEB)/qemu-system-aarch64.js $(QEMU_WEB)/qemu-system-aarch64.wasm $(WEB_DIR)/
	cp tools/web/index.html tools/web/kos-web.js tools/web/sw.js $(WEB_DIR)/

web-serve: web
	python3 tools/web/serve.py $(WEB_DIR) 8080

# The kernel is a binary crate, so its docs include private items; only
# its own crates are documented, not the dependencies.
doc:
	cd kernel && cargo doc --no-deps --document-private-items $(if $(OPEN),--open)
	@echo "make doc: open target/aarch64-unknown-none/doc/kos_kernel/index.html"

# ---- userspace ----------------------------------------------------------
# Programs are loaded by `run <file>` in the shell, which expects the ELF
# base64-encoded on disk, so each program also gets a <name>.elf.b64 in
# build/user/disk/programs/, which is what goes on the disk (in /programs,
# where the Programs window lists them).

USER_CC     := clang -target aarch64-none-elf -fuse-ld=lld -nostdlib \
	-fPIE -static -Wl,-pie -Wl,--image-base=0 -Wl,--gc-sections
# -g for lldb (`kos prog`): build/user keeps the debug info, the copies on
# the disk are stripped of it.
# -ffunction-sections and -fdata-sections let the linker's --gc-sections
# drop what a program doesn't use, inside the libc objects too.
USER_CFLAGS := -ffreestanding -Wall -g -ffunction-sections -fdata-sections -I userspace/libc
# Dynamically linked programs: PIEs whose interpreter is KOS's dynamic
# linker, /.kos/lib/ld.so (userspace/ld), linked with crt1.o (their _start)
# and libc.dylib, the C library as a shared library, instead of libc.a. They
# share one copy of the library on the disk, so fixing it fixes them all.
# (clang's bare-metal driver passes -Bstatic and drops -shared: hence -Wl.)
# USER_LINK is what a program links with: $(USER_LIBC) after its sources.
DYN_CC      := clang -target aarch64-none-elf -fuse-ld=lld -nostdlib \
	-fPIE -Wl,-pie -Wl,--image-base=0 -Wl,--gc-sections \
	-Wl,--dynamic-linker=/.kos/lib/ld.so -Wl,--hash-style=both -Wl,-Bdynamic -Wl,--eh-frame-hdr
DYLIB_CC    := clang -target aarch64-none-elf -fuse-ld=lld -nostdlib -fPIC \
	-Wl,-shared -Wl,--hash-style=both -Wl,-Bdynamic -Wl,--gc-sections -Wl,--eh-frame-hdr
# The C library: every .c, .s and .h in userspace/libc and its subfolders,
# except crti/crtn (empty start files only /bin/tcc links). crt1.c is in:
# its weak _start calls main() for a program that has no _start of its own.
LIBC_SRC    := $(filter-out userspace/libc/crt/crti.c userspace/libc/crt/crtn.c,$(wildcard userspace/libc/*.c userspace/libc/*/*.c userspace/libc/*.s))
LIBC_H      := $(wildcard userspace/libc/*.h userspace/libc/*/*.h)
LIBC_A      := $(BUILD)/libc.a
USER_OUT    := $(BUILD)/user
# libc.dylib, ld.so and what dynamically linked programs link (see
# "libc.dylib and the dynamic linker" below; defined here, before the
# rules that depend on them).
LIBC_OUT      := $(BUILD)/libc
LIBC_PIC_OUT  := $(BUILD)/libc-pic
LIBC_PIC_OBJS := $(patsubst userspace/libc/%,$(LIBC_PIC_OUT)/%.o,$(basename $(filter-out userspace/libc/crt/%,$(LIBC_SRC))))
LIBC_DYLIB    := $(BUILD)/libc.dylib
CRT1          := $(LIBC_OUT)/crt/crt1.o
LD_SO         := $(BUILD)/ld.so
LD_SRC        := $(wildcard userspace/ld/*.c userspace/ld/*.s)
# What a dynamically linked program links, after its own files.
USER_LIBC     := $(CRT1) $(LIBC_DYLIB)
# zlib (ports/zlib), unchanged, as a library too: /.kos/lib/libz.dylib,
# with its headers in /.kos/include. pkg uses it.
ZLIB_DYLIB    := $(BUILD)/libz.dylib
# libffi (ports/libffi): calling C functions whose types are only known at
# run time, and closures. /.kos/lib/libffi.dylib, ffi.h in /.kos/include.
FFI_DYLIB     := $(BUILD)/libffi.dylib
# Capstone (ports/capstone): disassembling AArch64, for /bin/disasm.
# /.kos/lib/libcapstone.dylib, its headers in /.kos/include/capstone.
CAPSTONE_DYLIB := $(BUILD)/libcapstone.dylib
CAPSTONE_H    := $(wildcard ports/capstone/src/include/capstone/*.h)
# C++'s runtime (ports/libcxx, LLVM's): libc++, libc++abi and libunwind,
# each a library in /.kos/lib. See "C++" below.
CXX_DYLIBS    := $(BUILD)/libc++.dylib $(BUILD)/libc++abi.dylib $(BUILD)/libunwind.dylib
# Laid out as on the disk (stripped).
SYSLIB_DISK   := $(USER_OUT)/disk/.kos/lib
SYSLIBS       := $(SYSLIB_DISK)/libc.dylib $(SYSLIB_DISK)/ld.so $(SYSLIB_DISK)/libz.dylib \
	$(USER_OUT)/disk/.kos/include/zlib.h $(USER_OUT)/disk/.kos/include/zconf.h \
	$(patsubst $(BUILD)/%,$(SYSLIB_DISK)/%,$(CXX_DYLIBS)) $(SYSLIB_DISK)/libffi.dylib \
	$(USER_OUT)/disk/.kos/include/ffi.h $(USER_OUT)/disk/.kos/include/ffitarget.h \
	$(SYSLIB_DISK)/libcapstone.dylib $(patsubst ports/capstone/src/include/%,$(USER_OUT)/disk/.kos/include/%,$(CAPSTONE_H))
# How C++ programs are compiled and what they link (see "C++" below).
CXX_INC       := $(BUILD)/cxx/include
CLANG_RES     := $(shell clang -print-resource-dir 2>/dev/null)
CXX_SYS       := -nostdinc -isystem $(CXX_INC)/c++/v1 -isystem $(CXX_INC) -isystem userspace/libc -isystem $(CLANG_RES)/include
CXX_HEADERS   := $(CXX_INC)/c++/v1/__config_site
USER_CXX      := clang++ -target aarch64-none-elf -fuse-ld=lld -nostdlib -nostdinc++ $(CXX_SYS) -std=c++23 \
	-fPIE -Wl,-pie -Wl,--image-base=0 -Wl,--gc-sections -funwind-tables \
	-Wl,--dynamic-linker=/.kos/lib/ld.so -Wl,--hash-style=both -Wl,-Bdynamic -Wl,--eh-frame-hdr
USER_CXXLIBS  := $(CRT1) $(CXX_DYLIBS) $(LIBC_DYLIB)
# Every .c / .s file in userspace/prog is a program. C programs link the libc,
# build/libc.a (made further down), so they only get the parts they use.
USER_SRC    := $(wildcard userspace/prog/*.c userspace/prog/*.s userspace/prog/*.cpp)
USER_PROGS  := $(patsubst userspace/prog/%,$(USER_OUT)/%.elf,$(basename $(USER_SRC)))
USER_B64    := $(patsubst $(USER_OUT)/%,$(USER_OUT)/disk/programs/%.b64,$(USER_PROGS))
# The system commands in userspace/cmd (/bin on the disk) are built further
# down, after Swift, since they can be written in it: see "system commands".
CMD_OUT     := $(USER_OUT)/cmd

$(USER_OUT)/%.elf: userspace/prog/%.c $(USER_LIBC) $(LIBC_H) | $(USER_OUT)
	$(DYN_CC) $(USER_CFLAGS) -o $@ $< $(USER_LIBC)

# Libraries for the programs: userspace/prog/lib/<name>.c becomes
# /programs/lib/lib<name>.dylib. dl_demo links libdemotls and finds it
# through its DT_RUNPATH, $ORIGIN/lib; it dlopens libdemoplugin, which calls
# back into it (hence --export-dynamic).
PROG_LIB_SRC := $(wildcard userspace/prog/lib/*.c)
PROG_LIBS    := $(patsubst userspace/prog/lib/%.c,$(USER_OUT)/lib/lib%.dylib,$(PROG_LIB_SRC))
PROG_LIBS_DISK := $(patsubst $(USER_OUT)/lib/%,$(USER_OUT)/disk/programs/lib/%,$(PROG_LIBS))

$(USER_OUT)/lib/lib%.dylib: userspace/prog/lib/%.c $(LIBC_DYLIB) $(LIBC_H)
	@mkdir -p $(@D)
	$(DYLIB_CC) $(USER_CFLAGS) -Wl,-soname,lib$*.dylib -o $@ $< $(LIBC_DYLIB)

$(USER_OUT)/disk/programs/lib/%.dylib: $(USER_OUT)/lib/%.dylib
	@mkdir -p $(@D)
	rust-objcopy --strip-debug $< $@

# ffi_demo links libffi.
$(USER_OUT)/ffi_demo.elf: userspace/prog/ffi_demo.c $(FFI_DYLIB) $(USER_LIBC) $(LIBC_H) | $(USER_OUT)
	$(DYN_CC) $(USER_CFLAGS) -I ports/libffi/kos -I ports/libffi/src/aarch64 -o $@ $< $(FFI_DYLIB) $(USER_LIBC)

$(USER_OUT)/dl_demo.elf: userspace/prog/dl_demo.c $(USER_OUT)/lib/libdemotls.dylib $(USER_LIBC) $(LIBC_H) | $(USER_OUT)
	$(DYN_CC) $(USER_CFLAGS) -Wl,--export-dynamic -Wl,-rpath,'$$ORIGIN/lib' -o $@ $< $(USER_OUT)/lib/libdemotls.dylib $(USER_LIBC)

$(USER_OUT)/%.elf: userspace/prog/%.cpp $(USER_CXXLIBS) $(CXX_HEADERS) $(LIBC_H) | $(USER_OUT)
	$(USER_CXX) -Wall -g -O2 -o $@ $< $(USER_CXXLIBS)

$(USER_OUT)/%.elf: userspace/prog/%.s | $(USER_OUT)
	$(USER_CC) -o $@ $<

$(USER_OUT)/disk/programs/%.elf.b64: $(USER_OUT)/%.elf | $(USER_OUT)/disk/programs
	rust-objcopy --strip-debug $< $@.tmp
	base64 < $@.tmp | tr -d '\n' > $@
	rm $@.tmp

$(CMD_OUT)/disk/bin/%.elf.b64: $(CMD_OUT)/%.elf | $(CMD_OUT)/disk/bin
	rust-objcopy --strip-debug $< $@.tmp
	base64 < $@.tmp | tr -d '\n' > $@
	rm $@.tmp

# ---- libc.a -------------------------------------------------------------
# The C library as a static library, which every program links (and
# programs built outside this Makefile can: link with build/libc.a and
# -I userspace/libc). crt1.o's _start comes out of it only for a program
# without its own, as the linker's entry symbol. Built like the
# programs (PIE, debug info), with rust-ar (llvm-ar), which writes the
# archive format lld expects; macOS's ar writes another.

LIBC_OBJS := $(patsubst userspace/libc/%,$(LIBC_OUT)/%.o,$(basename $(LIBC_SRC)))
# USER_CC without its link flags, which -c would only warn about.
LIBC_CC   := clang -target aarch64-none-elf -fPIE

libc: $(LIBC_A)

$(LIBC_OUT)/%.o: userspace/libc/%.c $(LIBC_H)
	@mkdir -p $(@D)
	$(LIBC_CC) $(USER_CFLAGS) -c $< -o $@

$(LIBC_OUT)/%.o: userspace/libc/%.s
	@mkdir -p $(@D)
	$(LIBC_CC) -c $< -o $@

$(LIBC_A): $(LIBC_OBJS)
	rm -f $@
	rust-ar rcs $@ $^

# ---- libc.dylib and the dynamic linker ------------------------------------
# The same library built position-independent (-fPIC) into a shared
# library, /.kos/lib/libc.dylib, which dynamically linked programs use
# (all of userspace/prog, userspace/cmd's C, the C games, Lua and dash).
# Without crt1, which goes into each program (USER_LIBC). -z defs: it may
# not need anything from elsewhere.
#
# /.kos/lib/ld.so, the dynamic linker (userspace/ld): a static PIE that
# loads a dynamically linked program's libraries, relocates it and them,
# and implements dlopen. It uses nothing from libc.a but string functions.


$(LIBC_PIC_OUT)/%.o: userspace/libc/%.c $(LIBC_H)
	@mkdir -p $(@D)
	clang -target aarch64-none-elf -fPIC $(USER_CFLAGS) -c $< -o $@

$(LIBC_PIC_OUT)/%.o: userspace/libc/%.s
	@mkdir -p $(@D)
	clang -target aarch64-none-elf -fPIC -c $< -o $@

$(LIBC_DYLIB): $(LIBC_PIC_OBJS)
	$(DYLIB_CC) -Wl,-soname,libc.dylib -Wl,-z,defs -o $@ $^

$(LD_SO): $(LD_SRC) $(LIBC_A) $(LIBC_H)
	$(USER_CC) $(USER_CFLAGS) -O2 -fvisibility=hidden -Wl,-e,_dl_start -o $@ $(LD_SRC) $(LIBC_A)

$(SYSLIB_DISK)/%: $(BUILD)/%
	@mkdir -p $(@D)
	rust-objcopy --strip-debug $< $@

ZLIB_OBJS := $(patsubst ports/zlib/src/%.c,$(BUILD)/zlib/%.o,$(wildcard ports/zlib/src/*.c))

$(BUILD)/zlib/%.o: ports/zlib/src/%.c $(wildcard ports/zlib/src/*.h) $(LIBC_H)
	@mkdir -p $(@D)
	clang -target aarch64-none-elf -fPIC $(USER_CFLAGS) -O2 -DHAVE_UNISTD_H -DHAVE_STDARG_H -c $< -o $@

$(ZLIB_DYLIB): $(ZLIB_OBJS) $(LIBC_DYLIB)
	$(DYLIB_CC) -Wl,-soname,libz.dylib -Wl,-z,defs -o $@ $^

$(USER_OUT)/disk/.kos/include/%.h: ports/zlib/src/%.h
	@mkdir -p $(@D)
	cp $< $@

# libffi, built like zlib (see ports/libffi/KOS.md): AArch64's backend,
# with KOS's generated headers in ports/libffi/kos.
FFI_SRC   := $(addprefix ports/libffi/src/,closures.c prep_cif.c types.c raw_api.c java_raw_api.c debug.c tramp.c aarch64/ffi.c aarch64/sysv.S)
FFI_OBJS  := $(patsubst ports/libffi/src/%,$(BUILD)/libffi/%.o,$(FFI_SRC))
FFI_FLAGS := -target aarch64-none-elf -fPIC -O2 -g -ffunction-sections -fdata-sections -ffreestanding -D__KOS__ -Wno-deprecated-declarations \
	-I ports/libffi/kos -I ports/libffi/include -I ports/libffi/src/aarch64 -I ports/libffi/src -I userspace/libc

$(BUILD)/libffi/%.o: ports/libffi/src/% $(wildcard ports/libffi/kos/*.h ports/libffi/include/*.h ports/libffi/src/aarch64/*.h) $(LIBC_H)
	@mkdir -p $(@D)
	clang $(FFI_FLAGS) -c $< -o $@

$(FFI_DYLIB): $(FFI_OBJS) $(LIBC_DYLIB)
	$(DYLIB_CC) -Wl,-soname,libffi.dylib -Wl,-z,defs -o $@ $^

$(USER_OUT)/disk/.kos/include/ffi.h: ports/libffi/kos/ffi.h
	@mkdir -p $(@D)
	cp $< $@

$(USER_OUT)/disk/.kos/include/ffitarget.h: ports/libffi/src/aarch64/ffitarget.h
	@mkdir -p $(@D)
	cp $< $@

# Capstone, built like zlib (see ports/capstone/KOS.md): its core and the
# AArch64 disassembler, nothing else.
CAPSTONE_SRC   := $(wildcard ports/capstone/src/*.c ports/capstone/src/arch/AArch64/*.c)
CAPSTONE_OBJS  := $(patsubst ports/capstone/src/%.c,$(BUILD)/capstone/%.o,$(CAPSTONE_SRC))
CAPSTONE_FLAGS := -DCAPSTONE_HAS_ARM64 -DCAPSTONE_USE_SYS_DYN_MEM -I ports/capstone/src/include -I ports/capstone/src

$(BUILD)/capstone/%.o: ports/capstone/src/%.c $(wildcard ports/capstone/src/*.h ports/capstone/src/arch/AArch64/*.h ports/capstone/src/arch/AArch64/*.inc) $(CAPSTONE_H) $(LIBC_H)
	@mkdir -p $(@D)
	clang -target aarch64-none-elf -fPIC $(USER_CFLAGS) -O2 $(CAPSTONE_FLAGS) -c $< -o $@

$(CAPSTONE_DYLIB): $(CAPSTONE_OBJS) $(LIBC_DYLIB)
	$(DYLIB_CC) -Wl,-soname,libcapstone.dylib -Wl,-z,defs -o $@ $^

$(USER_OUT)/disk/.kos/include/capstone/%.h: ports/capstone/src/include/capstone/%.h
	@mkdir -p $(@D)
	cp $< $@

# ---- C++ ------------------------------------------------------------------
# LLVM 21's C++ runtime (ports/libcxx, unchanged but for "KOS patch"
# lines; see ports/libcxx/KOS.md), built against KOS's C library:
#   libunwind.dylib   walks the stack for exceptions (finding each object's
#                     unwind tables with dl_iterate_phdr)
#   libc++abi.dylib   exceptions, RTTI, operator new/delete, thread-safe statics
#   libc++.dylib      the standard library (iostreams, containers, threads,
#                     <filesystem>, <regex>, <random>...)
# libc++'s headers, with KOS's __config_site, are laid out in
# build/cxx/include; programs compile against them (USER_CXX) and link
# USER_CXXLIBS.

CXX_SRC       := ports/libcxx
CXX_OBJ       := $(BUILD)/cxx/obj
CXX_HDR_SRC   := $(shell find $(CXX_SRC)/libcxx/include $(CXX_SRC)/libcxxabi/include $(CXX_SRC)/libunwind/include $(CXX_SRC)/kos -type f 2>/dev/null)
CXX_LIB_CC    = -target aarch64-none-elf -fPIC -O2 -g -ffunction-sections -fdata-sections -funwind-tables $(CXX_SYS)

UNWIND_SRC    := libunwind.cpp Unwind-EHABI.cpp Unwind-seh.cpp UnwindLevel1.c UnwindLevel1-gcc-ext.c Unwind-sjlj.c Unwind-wasm.c UnwindRegistersRestore.S UnwindRegistersSave.S
UNWIND_OBJS   := $(patsubst %,$(CXX_OBJ)/unwind/%.o,$(UNWIND_SRC))
UNWIND_FLAGS  := -D_LIBUNWIND_IS_NATIVE_ONLY -I $(CXX_SRC)/libunwind/include
CXXABI_SRC    := cxa_aux_runtime cxa_default_handlers cxa_demangle cxa_exception_storage cxa_guard cxa_handlers \
	cxa_vector cxa_virtual stdlib_exception stdlib_stdexcept stdlib_typeinfo abort_message fallback_malloc \
	private_typeinfo stdlib_new_delete cxa_exception cxa_personality cxa_thread_atexit
CXXABI_OBJS   := $(patsubst %,$(CXX_OBJ)/abi/%.o,$(CXXABI_SRC))
CXXABI_FLAGS  := -D_LIBCXXABI_BUILDING_LIBRARY -D_LIBCPP_BUILDING_LIBRARY -I $(CXX_SRC)/libcxxabi/include \
	-I $(CXX_SRC)/libcxx/src -nostdinc++ -std=c++23 -fvisibility-inlines-hidden -fstrict-aliasing
LIBCXX_SRC    := algorithm any bind call_once charconv chrono error_category exception expected \
	filesystem/filesystem_clock filesystem/filesystem_error filesystem/path functional hash memory \
	memory_resource new_handler new_helpers optional print random_shuffle ryu/d2fixed ryu/d2s ryu/f2s \
	stdexcept string system_error typeinfo valarray variant vector verbose_abort atomic barrier \
	condition_variable_destructor condition_variable future mutex_destructor mutex shared_mutex thread \
	random fstream ios ios.instantiations iostream locale ostream regex strstream \
	filesystem/directory_entry filesystem/directory_iterator filesystem/operations filesystem/int128_builtins
LIBCXX_OBJS   := $(patsubst %,$(CXX_OBJ)/cxx/%.o,$(LIBCXX_SRC))
# LIBCXX_BUILDING_LIBCXXABI: libc++abi has std::exception and new/delete.
LIBCXX_FLAGS  := -D_LIBCPP_BUILDING_LIBRARY -DLIBCXX_BUILDING_LIBCXXABI -D_LIBCPP_DISABLE_NEW_DELETE_DEFINITIONS \
	-I $(CXX_SRC)/libcxx/src -I $(CXX_SRC)/libcxxabi/include -I $(CXX_SRC)/llvm-libc -nostdinc++ -std=c++23 \
	-fvisibility-inlines-hidden -fvisibility=hidden -Wno-user-defined-literals
CXX_LINK       = $(DYLIB_CC) -Wl,-soname,$(@F) -Wl,-z,defs -o $@

# The headers, laid out for programs: libc++'s, with KOS's __config_site
# and __assertion_handler, libc++abi's, and libunwind's (unwind.h).
$(CXX_HEADERS): $(CXX_HDR_SRC)
	rm -rf $(CXX_INC)
	mkdir -p $(CXX_INC)/c++/v1
	rsync -a --exclude='*.in' $(CXX_SRC)/libcxx/include/ $(CXX_INC)/c++/v1/
	cp $(CXX_SRC)/kos/__config_site $(CXX_SRC)/kos/__assertion_handler $(CXX_SRC)/libcxxabi/include/*.h $(CXX_INC)/c++/v1/
	rsync -a $(CXX_SRC)/libunwind/include/ $(CXX_INC)/

$(CXX_OBJ)/unwind/%.cpp.o: $(CXX_SRC)/libunwind/src/%.cpp $(CXX_HEADERS) $(LIBC_H)
	@mkdir -p $(@D)
	clang++ $(CXX_LIB_CC) $(UNWIND_FLAGS) -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -c $< -o $@
$(CXX_OBJ)/unwind/%.c.o: $(CXX_SRC)/libunwind/src/%.c $(CXX_HEADERS) $(LIBC_H)
	@mkdir -p $(@D)
	clang $(CXX_LIB_CC) $(UNWIND_FLAGS) -std=c99 -fexceptions -c $< -o $@
$(CXX_OBJ)/unwind/%.S.o: $(CXX_SRC)/libunwind/src/%.S $(CXX_HEADERS)
	@mkdir -p $(@D)
	clang $(CXX_LIB_CC) $(UNWIND_FLAGS) -c $< -o $@
$(CXX_OBJ)/abi/%.o: $(CXX_SRC)/libcxxabi/src/%.cpp $(CXX_HEADERS) $(LIBC_H)
	@mkdir -p $(@D)
	clang++ $(CXX_LIB_CC) $(CXXABI_FLAGS) -c $< -o $@
$(CXX_OBJ)/cxx/%.o: $(CXX_SRC)/libcxx/src/%.cpp $(CXX_HEADERS) $(LIBC_H)
	@mkdir -p $(@D)
	clang++ $(CXX_LIB_CC) $(LIBCXX_FLAGS) -c $< -o $@

$(BUILD)/libunwind.dylib: $(UNWIND_OBJS) $(LIBC_DYLIB)
	$(CXX_LINK) $^
$(BUILD)/libc++abi.dylib: $(CXXABI_OBJS) $(BUILD)/libunwind.dylib $(LIBC_DYLIB)
	$(CXX_LINK) $^
$(BUILD)/libc++.dylib: $(LIBCXX_OBJS) $(BUILD)/libc++abi.dylib $(BUILD)/libunwind.dylib $(LIBC_DYLIB)
	$(CXX_LINK) $^

# The same three in one static archive, for static programs written in
# C++ (Erlang's JIT, BeamAsm, links it into beam.smp).
$(BUILD)/libc++.a: $(UNWIND_OBJS) $(CXXABI_OBJS) $(LIBCXX_OBJS)
	rm -f $@
	rust-ar rcs $@ $^

cxx: $(CXX_DYLIBS) $(BUILD)/libc++.a

syslibs: $(SYSLIBS)

# ---- games --------------------------------------------------------------
# Every folder in games/ is a game: its .c and .s files are built into one
# program named after the folder, which goes on the disk as a plain ELF,
# games/<name>/ -> /games/<name>.elf (`run /games/<name>.elf` in the shell).
# build/user/games/debug keeps the debug info; the disk's copies are stripped.
# A folder with a Cargo.toml is a Rust game instead: a workspace member whose
# package is named after the folder, built by cargo, linked with build/libc.a.

GAME_DIRS := $(patsubst %/,%,$(wildcard games/*/))
GAME_OUT  := $(USER_OUT)/games
GAME_DEBUG := $(patsubst games/%,$(GAME_OUT)/debug/%.elf,$(GAME_DIRS))
GAME_ELFS  := $(patsubst games/%,$(GAME_OUT)/disk/games/%.elf,$(GAME_DIRS))
RUST_GAME_DEBUG := $(patsubst games/%/Cargo.toml,$(GAME_OUT)/debug/%.elf,$(wildcard games/*/Cargo.toml))

games: $(GAME_DEBUG) $(GAME_ELFS)

# cargo knows when a Rust game is out of date, so it always gets asked.
$(RUST_GAME_DEBUG): $(GAME_OUT)/debug/%.elf: $(LIBC_A) FORCE | $(GAME_OUT)/debug
	cargo build -p $* --release
	cp $(TARGET)/$* $@

.SECONDEXPANSION:
$(GAME_OUT)/debug/%.elf: $$(wildcard games/$$*/*.c games/$$*/*.s) $(USER_LIBC) $(LIBC_H) | $(GAME_OUT)/debug
	$(DYN_CC) $(USER_CFLAGS) -o $@ $(filter %.c %.s %.S,$^) $(USER_LIBC)

$(GAME_OUT)/disk/games/%.elf: $(GAME_OUT)/debug/%.elf | $(GAME_OUT)/disk/games
	rust-objcopy --strip-debug $< $@

# ---- tcc ----------------------------------------------------------------
# TinyCC (vendored in tools/tinycc) compiles programs on KOS itself. They
# link with the same C library as everything else, userspace/libc, built by
# tcc into its own libc.a so nothing it links was made by clang. libtcc1.a is tcc's own helpers
# (128-bit long double, atomics...). Both archives are made by tcc's
# archiver, `tcc -ar`, whose format tcc reads (macOS's ar writes another).
# crt1.o, crti.o and crtn.o (userspace/libc/crt) are the start files tcc links
# into every program it builds on KOS.

TCC_DIR   := tools/tinycc
# The cross compiler: runs on this computer, makes arm64 ELF code.
TCC_X     := $(TCC_DIR)/arm64-tcc
TCC_OUT   := $(BUILD)/tcc-libs
# KOS's headers, then tcc's (stdarg.h, stddef.h...), none of this computer's.
TCC_INC   := -nostdinc -I userspace/libc -I $(TCC_DIR)/include
TCC_LIBC_SRC := $(filter-out userspace/libc/crt/%,$(wildcard userspace/libc/*.c userspace/libc/*/*.c userspace/libc/*.s))
TCC_LIBC_H   := $(wildcard userspace/libc/*.h userspace/libc/*/*.h)
TCC_LIBC_OBJS := $(patsubst userspace/libc/%,$(TCC_OUT)/obj/%.o,$(basename $(TCC_LIBC_SRC)))
TCC_CRT    := $(TCC_OUT)/crt1.o $(TCC_OUT)/crti.o $(TCC_OUT)/crtn.o
TCC_LIBS   := $(TCC_OUT)/libc.a $(TCC_OUT)/libtcc1.a

tcc-libs: $(TCC_LIBS) $(TCC_CRT)

# tcc's own Makefile knows when the compiler or its libtcc1 is out of date;
# `cross-arm64` brings both up to date.
# configure writes config.mak, which tcc's own .gitignore keeps out of git,
# so a fresh clone runs it once.
$(TCC_DIR)/config.mak:
	cd $(TCC_DIR) && ./configure

$(TCC_X): $(TCC_DIR)/config.mak FORCE
	$(MAKE) -C $(TCC_DIR) cross-arm64
$(TCC_DIR)/arm64-libtcc1.a: $(TCC_X) ;

$(TCC_OUT)/obj/%.o: userspace/libc/%.c $(TCC_LIBC_H) $(TCC_X)
	@mkdir -p $(@D)
	$(TCC_X) $(TCC_INC) -Wall -c $< -o $@

$(TCC_OUT)/obj/%.o: userspace/libc/%.s $(TCC_X)
	@mkdir -p $(@D)
	$(TCC_X) -c $< -o $@

$(TCC_OUT)/crt%.o: userspace/libc/crt/crt%.c $(TCC_LIBC_H) $(TCC_X)
	@mkdir -p $(@D)
	$(TCC_X) $(TCC_INC) -Wall -c $< -o $@

$(TCC_OUT)/libc.a: $(TCC_LIBC_OBJS) $(TCC_X)
	rm -f $@
	$(TCC_X) -ar rcs $@ $(TCC_LIBC_OBJS)

$(TCC_OUT)/libtcc1.a: $(TCC_DIR)/arm64-libtcc1.a
	@mkdir -p $(@D)
	cp $< $@

# Every .c file in userspace/tcc is a program built by the cross compiler,
# the way /bin/tcc will build them on KOS: no start files, and linked to run
# at USER_BASE (0x5000_0000) rather than position-independent. Run one with
# `run <name>.elf`.
TCC_CFLAGS := $(TCC_INC) -nostdlib -static -Wl,-Ttext=0x50000000
TCC_PROGS  := $(patsubst userspace/tcc/%.c,$(TCC_OUT)/prog/%.elf,$(wildcard userspace/tcc/*.c))

tcc-progs: $(TCC_PROGS)

$(TCC_OUT)/prog/%.elf: userspace/tcc/%.c $(TCC_LIBC_H) $(TCC_LIBS)
	@mkdir -p $(@D)
	$(TCC_X) $(TCC_CFLAGS) -o $@ $< $(TCC_LIBS)

# tcc itself, for KOS: built by the cross compiler against the libc, with
# CONFIG_TCC_KOS for the "KOS patch" changes in tools/tinycc (no -run,
# programs linked at USER_BASE, libraries named lib<name>.dylib). On KOS it
# finds its own headers and libraries in /.kos/lib/tcc ({B}) and the libc's
# headers in /.kos/include. Programs it builds are dynamically linked with
# /.kos/lib/libc.dylib (interpreter /.kos/lib/ld.so) unless -static, which
# links {B}/libc.a; tcc -shared makes libraries.
TCC_KOS_DEFS := -DONE_SOURCE=1 -DTCC_TARGET_ARM64=1 -DCONFIG_TCC_KOS -DCONFIG_TCC_STATIC \
	-DCONFIG_TCC_BACKTRACE=0 -DCONFIG_TCC_BCHECK=0 -DCONFIG_TCC_SEMLOCK=0 \
	-DCONFIG_TCCDIR='"/.kos/lib/tcc"' -DCONFIG_TCC_SYSINCLUDEPATHS='"/.kos/include:{B}/include"' \
	-DCONFIG_TCC_LIBPATHS='"/.kos/lib:{B}"' -DCONFIG_TCC_CRTPREFIX='"{B}"' -DCONFIG_TCC_ELFINTERP='"/.kos/lib/ld.so"'
TCC_KOS    := $(TCC_OUT)/bin/tcc.elf

tcc-kos: $(TCC_KOS)

$(TCC_KOS): $(wildcard $(TCC_DIR)/*.c $(TCC_DIR)/*.h) $(TCC_LIBC_H) $(TCC_LIBS) $(TCC_CRT)
	@mkdir -p $(@D)
	$(TCC_X) $(TCC_CFLAGS) -I $(TCC_DIR) $(TCC_KOS_DEFS) -o $@ \
		$(TCC_OUT)/crt1.o $(TCC_DIR)/tcc.c $(TCC_LIBS)

# What goes on the disk for tcc, laid out as it is there: /bin/tcc
# (base64, like every /bin command), the libc's headers in /.kos/include, and
# tcc's own headers, libraries and start files in /.kos/lib/tcc (/.kos is
# where KOS keeps its system files). Made afresh each time, so a deleted
# header doesn't linger.
TCC_DISK := $(TCC_OUT)/disk

tcc-disk: $(TCC_KOS) $(TCC_LIBS) $(TCC_CRT)
	rm -rf $(TCC_DISK)
	mkdir -p $(TCC_DISK)/bin $(TCC_DISK)/.kos/lib/tcc/include
	base64 < $(TCC_KOS) | tr -d '\n' > $(TCC_DISK)/bin/tcc.elf.b64
	rsync -a --prune-empty-dirs --include='*/' --include='*.h' --exclude='*' userspace/libc/ $(TCC_DISK)/.kos/include/
	cp $(TCC_DIR)/include/*.h $(TCC_DISK)/.kos/lib/tcc/include/
	cp $(TCC_LIBS) $(TCC_CRT) $(TCC_DISK)/.kos/lib/tcc/

FORCE:

# ---- Swift ----------------------------------------------------------------
# KOS programs can be written in Swift, with Embedded Swift (Swift without
# its runtime, for machines with no OS underneath). That needs the swift.org
# toolchain: Xcode's has no Embedded standard library for KOS's target. If
# it isn't installed, Swift programs are left out of the disk.
#
# Frameworks, after macOS's: each folder in userspace/frameworks with a
# Sources/ is one, built into
#   build/frameworks/<Name>.framework/Modules/<Name>.swiftmodule  (its API)
#   build/frameworks/<Name>.framework/lib<Name>.a                 (its code)
# Programs link a framework's code in, and the C library dynamically.
# userspace/frameworks/KOSC (no Sources/) is the C library as a module.
#
# Programs: each folder in userspace/swift is one, named after the folder;
# its .swift files are built together (one with @main is where it starts)
# and it goes in /bin like the system commands.

SWIFT_TOOLCHAIN ?= $(firstword $(wildcard $(HOME)/Library/Developer/Toolchains/swift-latest.xctoolchain /Library/Developer/Toolchains/swift-latest.xctoolchain))
SWIFTC          := $(SWIFT_TOOLCHAIN)/usr/bin/swiftc
# The Embedded Swift libraries for KOS's target (Unicode tables for String).
SWIFT_RT        := $(SWIFT_TOOLCHAIN)/usr/lib/swift/embedded/aarch64-none-none-elf/libswiftUnicodeDataTables.a
# In build order: a framework may import the ones before it.
FRAMEWORKS      := KOSFoundation
FW_OUT          := $(BUILD)/frameworks
FW_LIBS         := $(foreach f,$(FRAMEWORKS),$(FW_OUT)/$(f).framework/lib$(f).a)
KOSC_FILES      := $(wildcard userspace/frameworks/KOSC/*)
# -Xcc flags go to the clang that reads the C headers. No stack protector:
# the libc has no __stack_chk_guard. -g for lldb, as for C programs.
SWIFT_FLAGS     := -target aarch64-none-none-elf -enable-experimental-feature Embedded \
	-wmo -Osize -g -parse-as-library -Xfrontend -disable-stack-protector \
	-I userspace/frameworks/KOSC -I userspace/libc $(foreach f,$(FRAMEWORKS),-I $(FW_OUT)/$(f).framework/Modules) \
	-Xcc -ffreestanding -Xcc -fPIE

SWIFT_OUT       := $(USER_OUT)/swift
SWIFT_DIRS      := $(patsubst %/,%,$(wildcard userspace/swift/*/))
SWIFT_PROGS     := $(patsubst userspace/swift/%,$(SWIFT_OUT)/%.elf,$(SWIFT_DIRS))
SWIFT_B64       := $(patsubst userspace/swift/%,$(SWIFT_OUT)/disk/bin/%.elf.b64,$(SWIFT_DIRS))

ifeq ($(SWIFT_TOOLCHAIN),)
swift:
	@echo "No swift.org toolchain (swift-latest.xctoolchain): Swift programs and commands left out."
else
swift: $(SWIFT_PROGS) $(SWIFT_B64)
endif

# One rule per framework, depending on its sources and the frameworks
# before it.
define FRAMEWORK_RULE
$(FW_OUT)/$(1).framework/lib$(1).a: $(wildcard userspace/frameworks/$(1)/Sources/*.swift) $(KOSC_FILES) $(LIBC_H) $(2)
	@mkdir -p $$(@D)/Modules
	$$(SWIFTC) $$(SWIFT_FLAGS) -module-name $(1) \
		-emit-module -emit-module-path $$(@D)/Modules/$(1).swiftmodule \
		-c $$(filter %.swift,$$^) -o $$(@D)/$(1).o
	rm -f $$@
	rust-ar rcs $$@ $$(@D)/$(1).o
endef
FW_BEFORE :=
$(foreach f,$(FRAMEWORKS),$(eval $(call FRAMEWORK_RULE,$(f),$(FW_BEFORE)))$(eval FW_BEFORE += $(FW_OUT)/$(f).framework/lib$(f).a))

$(SWIFT_OUT)/%.elf: $$(wildcard userspace/swift/$$*/*.swift) $(FW_LIBS) $(USER_LIBC)
	@mkdir -p $(@D)
	$(SWIFTC) $(SWIFT_FLAGS) -module-name $* -c $(filter %.swift,$^) -o $@.o
	$(DYN_CC) -o $@ $@.o $(FW_LIBS) $(SWIFT_RT) $(USER_LIBC)

$(SWIFT_OUT)/disk/bin/%.elf.b64: $(SWIFT_OUT)/%.elf
	@mkdir -p $(@D)
	rust-objcopy --strip-debug $< $@.tmp
	base64 < $@.tmp | tr -d '\n' > $@
	rm $@.tmp

# ---- system commands ----------------------------------------------------
# Everything in userspace/cmd is a system command (grep, ...): it goes in
# /bin on the disk instead of /programs, so it isn't in the Programs window,
# and the shell runs it when you type its name. A command is one file,
# userspace/cmd/<name>.<ext>, or a folder, userspace/cmd/<name>/, whose
# files are built together into one program. Its files' extensions say
# what language it's in:
#   .c .s .S  C and assembly, linked with the libc, like userspace/prog.
#   .swift    Embedded Swift, with the frameworks, like userspace/swift (a
#             folder's files are one module). Left out without the
#             swift.org toolchain.
#   .rs       Rust: #![no_std] and #![no_main], with a panic handler and
#             either `#[unsafe(no_mangle)] extern "C" fn main(argc: i32,
#             argv: *const *const u8) -> i32`, which the libc's _start
#             calls, or a _start of its own. Linked with build/libc.a at
#             USER_BASE, like games/voxel (Rust's prebuilt core isn't
#             position-independent). A folder's crate root is main.rs; it
#             can't have dependencies (a game folder with a Cargo.toml can).
#   .v        V, with its standard library (os, strings, ...): v makes C,
#             which is built against the libc, plus userspace/v (what V's C
#             wants that the libc hasn't got: one-thread pthreads, poll).
#             No garbage collector (-gc none): memory is freed at exit. A
#             folder's files are one module, main. Left out without `v` on
#             the PATH (or V=).
#   .ex       Elixir: one module has main(args) (args: a list of strings;
#             an integer result is the exit status). Compiled on this
#             computer to BEAM bytecode, /bin/<name>.beams (every module,
#             packed by ports/otp/elixir_cmd.exs), which KOS runs on Erlang
#             (make otp, with Elixir installed). Left out without `elixir`
#             on the PATH (or ELIXIR=).
#   .gleam    Gleam: one module has `pub fn main(args: List(String))` (an
#             Int result is the exit status), with Gleam's stdlib. Built by
#             ports/otp/gleam_cmd.sh in the project ports/otp/gleam (which
#             pins the stdlib's version) to a /bin/<name>.beams like
#             Elixir's: the command's modules and the stdlib ones it uses.
#             KOS runs it the same way (make otp). Left out without `gleam`
#             on the PATH (or GLEAM=).
#   .java     Java: one class has `public static void main(String[])`.
#             Compiled with this computer's JDK 27 (JDK_HOME, Homebrew's
#             openjdk by default) into /bin/<name>.jar, which KOS runs as
#             `/bin/java -jar` (make openjdk). Left out without that JDK.
#   .kt       Kotlin: a file has a top-level `fun main` (or
#             `fun main(args: Array<String>)`). Built by this computer's
#             kotlinc into /bin/<name>.jar like Java's, run on Kotlin's
#             runtime, which goes in /.kos/lib/kotlin once for them all.
#             Left out without `kotlinc` on the PATH (or KOTLINC=) or the JDK.
#   .scala    Scala 3: an `@main def` (or an object with `def main(args:
#             Array[String])`). Built by this computer's scalac into
#             /bin/<name>.jar likewise, run with Scala's library, which goes
#             in /.kos/lib/scala once. A class can't differ from the command
#             only in case (KOS's disk ignores case). Left out without
#             `scalac` on the PATH (or SCALAC=) or the JDK.
#             (All three by ports/openjdk/jvm_cmd.sh.)
# One language per command. Another language is three lines: its
# extensions in CMD_EXTS, a CMD_LANG_.<ext> for each, and its CMD_DEPS_<lang>
# and CMD_BUILD_<lang> (the recipe, making $@ from $^).

CMD_EXTS     := c s S cpp swift rs v ex gleam java kt scala
CMD_LANG_.c  := c
CMD_LANG_.s  := c
CMD_LANG_.S  := c
CMD_LANG_.swift := swift
CMD_LANG_.rs := rust
CMD_LANG_.v  := v
CMD_LANG_.ex := elixir
CMD_LANG_.gleam := gleam
CMD_LANG_.cpp := cxx
CMD_LANG_.java := java
CMD_LANG_.kt := kotlin
CMD_LANG_.scala := scala

CMD_DEPS_c   := $(USER_LIBC) $(LIBC_H)
CMD_BUILD_c   = $(DYN_CC) $(USER_CFLAGS) $(CMD_CFLAGS_$(basename $(@F))) -o $@ $(filter %.c %.s %.S,$^) $(CMD_LIBS_$(basename $(@F))) $(USER_LIBC)
# A C command that links libraries besides the C library names them in
# CMD_LIBS_<name> (and the flags their headers need in CMD_CFLAGS_<name>).
CMD_LIBS_pkg   := $(ZLIB_DYLIB)
CMD_CFLAGS_pkg := -I ports/zlib/src
CMD_LIBS_disasm   := $(CAPSTONE_DYLIB)
CMD_CFLAGS_disasm := -I ports/capstone/src/include

# C++: linked with libc++ (and libc++abi, libunwind) and the C library.
CMD_DEPS_cxx := $(USER_CXXLIBS) $(CXX_HEADERS) $(LIBC_H)
CMD_BUILD_cxx = $(USER_CXX) -Wall -g -O2 -o $@ $(filter %.cpp,$^) $(USER_CXXLIBS)

CMD_DEPS_swift := $(FW_LIBS) $(USER_LIBC)
define CMD_BUILD_swift
$(SWIFTC) $(SWIFT_FLAGS) -module-name $(basename $(@F)) -c $(filter %.swift,$^) -o $@.o
$(DYN_CC) -o $@ $@.o $(FW_LIBS) $(SWIFT_RT) $(USER_LIBC)
endef

# The crate root: a folder's main.rs, or the one file.
CMD_DEPS_rust := $(LIBC_A)
CMD_BUILD_rust = rustc --edition 2024 --target aarch64-unknown-none -C opt-level=2 -g \
	--crate-type bin --crate-name $(subst -,_,$(basename $(@F))) \
	-L native=$(BUILD) -l static=c -C link-arg=--image-base=0x50000000 -C link-arg=-e_start \
	-o $@ $(or $(filter %/main.rs,$^),$(filter %.rs,$^))

# -target-libc-headers: V's C includes the libc's headers instead of
# restating Linux's structs. -os linux picks V's Unix code paths.
V            ?= $(shell command -v v 2>/dev/null)
V_FLAGS      := -gc none -os linux -target-libc-headers -d no_segfault_handler -d no_backtrace
V_RT_SRC     := userspace/v/kos_v.c
V_RT_H       := $(wildcard userspace/v/include/*.h userspace/v/include/*/*.h)
CMD_DEPS_v   := $(USER_LIBC) $(V_RT_SRC) $(V_RT_H)
# A folder is given to v as the folder, one file as the file. V's C is
# full of unused things, so no warnings.
define CMD_BUILD_v
$(V) $(V_FLAGS) -o $@.c $(if $(word 2,$(filter %.v,$^)),$(dir $(firstword $(filter %.v,$^))),$(filter %.v,$^))
$(DYN_CC) -ffreestanding -g -O2 -w -include userspace/v/include/kos_v.h -I userspace/v/include -I userspace/libc \
	-o $@ $@.c $(V_RT_SRC) $(USER_LIBC)
endef

# A command's sources (its file, or its folder's files), and its language.
# Sources come from directory listings (real names), not by asking for
# each <name>.<ext>: macOS ignores case, so asking for poweroff.S would
# also find poweroff.s and list the file twice.
# Stripped: make 3.81 (macOS's) lists files for userspace/cmd/*/ too, so
# names like audio.c come up and must find no sources, and two empty
# halves joined by a space would still count as something.
CMD_SRCS_OF   = $(strip $(filter $(foreach e,$(CMD_EXTS),userspace/cmd/$(1).$(e)),$(wildcard userspace/cmd/*.*)) \
	$(wildcard $(foreach e,$(CMD_EXTS),userspace/cmd/$(1)/*.$(e))))
CMD_LANG_OF   = $(sort $(foreach f,$(call CMD_SRCS_OF,$(1)),$(CMD_LANG_$(suffix $(f)))))
CMD_NAMES    := $(sort $(basename $(notdir $(wildcard $(foreach e,$(CMD_EXTS),userspace/cmd/*.$(e))))) \
	$(notdir $(patsubst %/,%,$(wildcard userspace/cmd/*/))))
# (A folder with nothing to build in it isn't a command.)
CMD_NAMES    := $(foreach n,$(CMD_NAMES),$(if $(call CMD_SRCS_OF,$(n)),$(n)))
$(foreach n,$(CMD_NAMES),$(if $(word 2,$(call CMD_LANG_OF,$(n))),\
	$(error userspace/cmd: $(n) mixes languages ($(call CMD_LANG_OF,$(n))): one language per command)))
# The Swift ones, for make swift-lsp (built or not).
CMD_SWIFT    := $(foreach n,$(CMD_NAMES),$(if $(filter swift,$(call CMD_LANG_OF,$(n))),$(n)))
ifeq ($(SWIFT_TOOLCHAIN),)
CMD_NAMES    := $(foreach n,$(CMD_NAMES),$(if $(filter swift,$(call CMD_LANG_OF,$(n))),,$(n)))
endif
ifeq ($(V),)
CMD_NAMES    := $(foreach n,$(CMD_NAMES),$(if $(filter v,$(call CMD_LANG_OF,$(n))),,$(n)))
endif
# Elixir commands aren't ELFs: they become /bin/<name>.beams.
ELIXIR       ?= $(shell command -v elixir 2>/dev/null)
CMD_EX       := $(if $(ELIXIR),$(foreach n,$(CMD_NAMES),$(if $(filter elixir,$(call CMD_LANG_OF,$(n))),$(n))))
CMD_NAMES    := $(foreach n,$(CMD_NAMES),$(if $(filter elixir,$(call CMD_LANG_OF,$(n))),,$(n)))
# Gleam ones too.
GLEAM        ?= $(shell command -v gleam 2>/dev/null)
CMD_GLEAM    := $(if $(GLEAM),$(foreach n,$(CMD_NAMES),$(if $(filter gleam,$(call CMD_LANG_OF,$(n))),$(n))))
CMD_NAMES    := $(foreach n,$(CMD_NAMES),$(if $(filter gleam,$(call CMD_LANG_OF,$(n))),,$(n)))
CMD_BEAMS    := $(patsubst %,$(CMD_OUT)/disk/bin/%.beams,$(CMD_EX) $(CMD_GLEAM))
# Java and Kotlin ones become /bin/<name>.jar, built with this computer's
# JDK, which must be KOS's release (27), and kotlinc.
JDK_HOME     ?= /opt/homebrew/opt/openjdk/libexec/openjdk.jdk/Contents/Home
HOST_JDK_OK  := $(shell grep -qs '^JAVA_VERSION="27' $(JDK_HOME)/release && echo yes)
KOTLINC      ?= $(shell command -v kotlinc 2>/dev/null)
# Kotlin's runtime, next to kotlinc (Homebrew's is in libexec/lib).
KOTLIN_STDLIB ?= $(firstword $(wildcard $(foreach d,lib libexec/lib,$(dir $(realpath $(KOTLINC)))../$(d)/kotlin-stdlib.jar)))
CMD_JAVA     := $(if $(HOST_JDK_OK),$(foreach n,$(CMD_NAMES),$(if $(filter java,$(call CMD_LANG_OF,$(n))),$(n))))
CMD_KOTLIN   := $(if $(HOST_JDK_OK),$(if $(KOTLIN_STDLIB),$(foreach n,$(CMD_NAMES),$(if $(filter kotlin,$(call CMD_LANG_OF,$(n))),$(n)))))
SCALAC       ?= $(shell command -v scalac 2>/dev/null)
# Scala's library (Scala 3.8 on: all of it), in Homebrew's Maven folder.
SCALA_LIBRARY ?= $(lastword $(filter-out %-sources.jar,$(wildcard $(dir $(realpath $(SCALAC)))../libexec/maven2/org/scala-lang/scala-library/*/scala-library-*.jar)))
CMD_SCALA    := $(if $(HOST_JDK_OK),$(if $(SCALA_LIBRARY),$(foreach n,$(CMD_NAMES),$(if $(filter scala,$(call CMD_LANG_OF,$(n))),$(n)))))
CMD_NAMES    := $(foreach n,$(CMD_NAMES),$(if $(filter java kotlin scala,$(call CMD_LANG_OF,$(n))),,$(n)))
CMD_JARS     := $(patsubst %,$(CMD_OUT)/disk/bin/%.jar,$(CMD_JAVA) $(CMD_KOTLIN) $(CMD_SCALA)) \
	$(if $(CMD_KOTLIN),$(CMD_OUT)/disk/.kos/lib/kotlin/kotlin-stdlib.jar) \
	$(if $(CMD_SCALA),$(CMD_OUT)/disk/.kos/lib/scala/scala-library.jar)

CMD_PROGS    := $(patsubst %,$(CMD_OUT)/%.elf,$(CMD_NAMES))
# Laid out as the disk will be: build/user/cmd/disk/bin/<name>.elf.b64.
CMD_B64      := $(patsubst $(CMD_OUT)/%,$(CMD_OUT)/disk/bin/%.b64,$(CMD_PROGS))

define CMD_RULE
$(CMD_OUT)/$(1).elf: $(call CMD_SRCS_OF,$(1)) $$(CMD_DEPS_$(2)) $$(CMD_LIBS_$(1)) | $(CMD_OUT)
	$$(CMD_BUILD_$(2))
endef
$(foreach n,$(CMD_NAMES),$(eval $(call CMD_RULE,$(n),$(call CMD_LANG_OF,$(n)))))

define CMD_EX_RULE
$(CMD_OUT)/disk/bin/$(1).beams: $(call CMD_SRCS_OF,$(1)) ports/otp/elixir_cmd.exs | $(CMD_OUT)/disk/bin
	$(ELIXIR) ports/otp/elixir_cmd.exs $$@ $$(filter %.ex,$$^)
endef
$(foreach n,$(CMD_EX),$(eval $(call CMD_EX_RULE,$(n))))

GLEAM_CMD_DEPS := ports/otp/gleam_cmd.sh ports/otp/pack_beams.escript ports/otp/gleam/gleam.toml ports/otp/gleam/manifest.toml
define CMD_GLEAM_RULE
$(CMD_OUT)/disk/bin/$(1).beams: $(call CMD_SRCS_OF,$(1)) $(GLEAM_CMD_DEPS) | $(CMD_OUT)/disk/bin
	GLEAM=$(GLEAM) ports/otp/gleam_cmd.sh $$@ $$(filter %.gleam,$$^)
endef
$(foreach n,$(CMD_GLEAM),$(eval $(call CMD_GLEAM_RULE,$(n))))

define CMD_JVM_RULE
$(CMD_OUT)/disk/bin/$(1).jar: $(call CMD_SRCS_OF,$(1)) ports/openjdk/jvm_cmd.sh | $(CMD_OUT)/disk/bin
	JDK_HOME=$(JDK_HOME) KOTLINC=$(KOTLINC) SCALAC=$(SCALAC) ports/openjdk/jvm_cmd.sh $$@ $(2) $$(filter %.java %.kt %.scala,$$^)
endef
$(foreach n,$(CMD_JAVA),$(eval $(call CMD_JVM_RULE,$(n),java)))
$(foreach n,$(CMD_KOTLIN),$(eval $(call CMD_JVM_RULE,$(n),kotlin)))
$(foreach n,$(CMD_SCALA),$(eval $(call CMD_JVM_RULE,$(n),scala)))

$(CMD_OUT)/disk/.kos/lib/kotlin/kotlin-stdlib.jar: $(KOTLIN_STDLIB)
	@mkdir -p $(@D)
	cp $< $@

$(CMD_OUT)/disk/.kos/lib/scala/scala-library.jar: $(SCALA_LIBRARY)
	@mkdir -p $(@D)
	cp $< $@

# Ports: software from elsewhere, built unchanged against the libc (see
# each folder's KOS.md). They go in /bin like the system commands.
LUA_SRC     := $(filter-out ports/lua/src/luac.c,$(wildcard ports/lua/src/*.c))
CMD_PROGS   += $(CMD_OUT)/lua.elf
CMD_B64     += $(CMD_OUT)/disk/bin/lua.elf.b64

$(CMD_OUT)/lua.elf: $(LUA_SRC) $(wildcard ports/lua/src/*.h) $(USER_LIBC) $(LIBC_H) | $(CMD_OUT)
	$(DYN_CC) $(USER_CFLAGS) -O2 -o $@ $(LUA_SRC) $(USER_LIBC)

# dash, as /bin/sh: its sources unchanged, with kos/config.h and the C
# files its build generates (ports/dash/generate.sh made kos/gen).
DASH_SRC    := $(wildcard ports/dash/src/*.c ports/dash/src/bltin/*.c ports/dash/kos/gen/*.c)
DASH_SRC    := $(filter-out $(addprefix ports/dash/src/,mkinit.c mknodes.c mksyntax.c mksignames.c),$(DASH_SRC))
CMD_PROGS   += $(CMD_OUT)/sh.elf
CMD_B64     += $(CMD_OUT)/disk/bin/sh.elf.b64

$(CMD_OUT)/sh.elf: $(DASH_SRC) $(wildcard ports/dash/src/*.h ports/dash/kos/*.h ports/dash/kos/gen/*.h) $(USER_LIBC) $(LIBC_H) | $(CMD_OUT)
	$(DYN_CC) $(USER_CFLAGS) -O2 -DBSD=1 -DSHELL -include ports/dash/kos/config.h -I ports/dash/kos/gen -I ports/dash/src -Wno-unused -Wno-deprecated-non-prototype -o $@ $(DASH_SRC) $(USER_LIBC)

user: $(SYSLIBS) $(PROG_LIBS_DISK) $(USER_PROGS) $(USER_B64) $(CMD_PROGS) $(CMD_B64) $(CMD_BEAMS) $(CMD_JARS)

# ---- Swift editor support ------------------------------------------------
# make swift-lsp writes compile_commands.json, which sourcekit-lsp (Zed,
# VS Code...) reads to know how each Swift file is built: one entry per
# file of each framework, each program in userspace/swift and each Swift
# command in userspace/cmd, with every
# file of its module listed so completion sees the whole module. Run it
# again after adding or removing a Swift file.
#
# With the swift.org toolchain, the entries use the real build's flags (so
# the editor flags what Embedded Swift forbids too), the frameworks are
# built first (programs' completion reads their .swiftmodule), and the
# editor must run that toolchain's sourcekit-lsp: swiftly's, on the PATH.
# Without it, files are checked as Mac Swift by Xcode's sourcekit-lsp,
# which needs -sdk (it doesn't add it the way xcrun swiftc does), and
# programs can't see the frameworks.

ifeq ($(SWIFT_TOOLCHAIN),)
SWIFT_LSP_FLAGS := -sdk $(shell xcrun --show-sdk-path 2>/dev/null) -parse-as-library -I userspace/frameworks/KOSC -I userspace/libc -Xcc -ffreestanding
SWIFT_LSP_DEPS  :=
else
SWIFT_LSP_FLAGS := $(SWIFT_FLAGS)
SWIFT_LSP_DEPS  := $(FW_LIBS)
endif

# The entries for module $(1), whose files are $(2).
define LSP_ENTRIES
	for f in $(2); do \
		printf '%s\n  {"directory": "%s", "file": "%s", "arguments": ["swiftc", "-module-name", "%s"' "$$sep" "$(CURDIR)" "$$f" "$(1)"; \
		for a in $(SWIFT_LSP_FLAGS) $(2); do printf ', "%s"' "$$a"; done; \
		printf ']}'; sep=,; \
	done;
endef

swift-lsp: $(SWIFT_LSP_DEPS)
	@{ sep=; printf '['; \
	$(foreach d,$(wildcard userspace/frameworks/*/Sources),$(call LSP_ENTRIES,$(notdir $(patsubst %/Sources,%,$(d))),$(wildcard $(d)/*.swift))) \
	$(foreach d,$(SWIFT_DIRS),$(call LSP_ENTRIES,$(notdir $(d)),$(wildcard $(d)/*.swift))) \
	$(foreach n,$(CMD_SWIFT),$(call LSP_ENTRIES,$(n),$(call CMD_SRCS_OF,$(n)))) \
	printf '\n]\n'; } > compile_commands.json
	@echo "wrote compile_commands.json"

# ---- disk ---------------------------------------------------------------
# disk.img is only created when missing, so `make run` never wipes what you
# wrote to it. `make disk` rebuilds it from scratch.

# Erlang (make otp) and Java (make openjdk), once they're built, go on
# the disk too: /otp and /bin/erl, /jdk and /bin/java. Erlang makes the
# disk 64 MiB bigger, Java 96 MiB.
OTP_DISK := $(BUILD)/otp/disk
JDK_DISK := $(BUILD)/openjdk/disk
DISK_MIB := $(shell expr 64 $(if $(wildcard $(OTP_DISK)),+ 64) $(if $(wildcard $(JDK_DISK)),+ 96))

$(DISK):
	$(MAKE) disk

# ---- packages -------------------------------------------------------------
# Everything on the disk comes in packages (tools/pkg/packages.spec says
# which file goes in which), which /bin/pkg installs, removes and upgrades
# on a running KOS (see "Packages" in the README). make packages builds
# them into a repository, build/repo, signed with PKG_KEY (made the first
# time; keep it: KOS disks built with it only trust packages it signed).
# make disk installs every package into a fresh image; make update
# upgrades the packages on the one you have, in place, leaving everything
# else on it (your files, accounts, settings) alone. make repo-serve
# serves build/repo over HTTP for pkg update / pkg upgrade inside KOS,
# which reaches this computer at 10.0.2.2 under QEMU (on a Pi, put this
# computer's address in /.kos/pkg/sources and REPO_BIND=0.0.0.0).

PKG_KEY   ?= $(HOME)/.config/kos/repo.key
# Where the disk's pkg gets packages (/.kos/pkg/sources), space-separated.
# CI builds use the repository it publishes on GitHub Pages.
PKG_SOURCES ?= http://10.0.2.2:$(REPO_PORT)
REPO      := $(BUILD)/repo
PKG_STAGE := $(BUILD)/pkg-stage
REPO_PORT ?= 8090
REPO_BIND ?= 127.0.0.1
KOS_PKG   := cargo run -q --release -p kos-pkg --
# What goes on the disk, laid out as it is there; later folders win.
DISK_DIRS  = disk $(USER_OUT)/disk $(CMD_OUT)/disk $(GAME_OUT)/disk $(SWIFT_OUT)/disk $(TCC_DISK) $(wildcard $(OTP_DISK)) $(wildcard $(JDK_DISK)) $(PKG_STAGE)

packages: user games swift tcc-disk
	@# Leave out programs whose sources were deleted.
	rm -f $(filter-out $(USER_B64) $(CMD_B64) $(CMD_BEAMS) $(CMD_JARS) $(GAME_ELFS) $(SWIFT_B64) $(PROG_LIBS_DISK) $(USER_OUT)/disk/programs/lib,$(wildcard $(USER_OUT)/disk/programs/* $(USER_OUT)/disk/programs/lib/* $(CMD_OUT)/disk/bin/* $(GAME_OUT)/disk/games/* $(SWIFT_OUT)/disk/bin/*))
	@mkdir -p $(SWIFT_OUT)/disk
	$(KOS_PKG) keygen $(PKG_KEY)
	rm -rf $(PKG_STAGE)
	mkdir -p $(PKG_STAGE)/.kos/pkg/keys
	$(KOS_PKG) pubkey $(PKG_KEY) > $(PKG_STAGE)/.kos/pkg/keys/kos.pub
	@# Keys every disk trusts besides its builder's: GitHub's CI (packages on Pages).
	cp tools/pkg/keys/*.pub $(PKG_STAGE)/.kos/pkg/keys/
	cp tools/pkg/sources $(PKG_STAGE)/.kos/pkg/sources
	printf '%s\n' $(PKG_SOURCES) >> $(PKG_STAGE)/.kos/pkg/sources
	$(KOS_PKG) build --spec tools/pkg/packages.spec --key $(PKG_KEY) --out $(REPO) $(DISK_DIRS)

disk: packages
	cargo run -q --release -p kos-mkdisk -- $(DISK) $(DISK_MIB)
	$(KOS_PKG) install --image $(DISK) --repo $(REPO) --all

update: packages | $(DISK)
	$(KOS_PKG) upgrade --image $(DISK) --repo $(REPO)

repo-serve: packages
	@echo "serving $(REPO) on http://$(REPO_BIND):$(REPO_PORT) (KOS under QEMU: http://10.0.2.2:$(REPO_PORT))"
	python3 -m http.server $(REPO_PORT) --bind $(REPO_BIND) --directory $(REPO)

# ---- Erlang/OTP -----------------------------------------------------------
# Cross-builds BEAM, Erlang's runtime, for KOS and lays out /otp and
# /bin/erl in build/otp/disk, which `make disk` then includes. Needs
# Erlang/OTP 29.2 and GNU make 4 on this computer (see ports/otp/KOS.md).
# Not part of any other target: the first build compiles about 500 C files,
# at low priority (OTP_JOBS, default 4, sets how many at once).

otp:
	ports/otp/build.sh

clean-otp:
	rm -rf $(BUILD)/otp

# ---- OpenJDK -------------------------------------------------------------------
# Cross-builds OpenJDK 27 for KOS (HotSpot's Zero interpreter and
# java.base) and lays out /jdk and /bin/java in build/openjdk/disk, which
# `make disk` then includes. Needs JDK 27.0.1.1 and GNU make 4 on this
# computer (see ports/openjdk/KOS.md). An hour or so the first time, at
# low priority (JDK_JOBS, default 6, sets how many at once).
openjdk:
	ports/openjdk/build.sh

clean-openjdk:
	rm -rf $(BUILD)/openjdk/out-* $(BUILD)/openjdk/disk

# ---- K-AI ---------------------------------------------------------------
# Training runs on this computer (see tools/assistant/README.md); the model
# goes to disk/kai/kai.kosm, and from there onto KOS's disk.

KAI_DIR := tools/assistant
KAI_PY  := .venv/bin/python

kai-setup:
	cd $(KAI_DIR) && python3 -m venv .venv && .venv/bin/pip install -q torch numpy

kai-train:
	@test -x $(KAI_DIR)/$(KAI_PY) || { echo "No venv yet: run 'make kai-setup' first."; exit 1; }
	cd $(KAI_DIR) && $(KAI_PY) check_tests.py >/dev/null && $(KAI_PY) gen_data.py && $(KAI_PY) train.py && $(KAI_PY) export.py
	@# The Rust copy KOS runs must give the same answers as PyTorch.
	cd kernel/crates/kai && cargo test -q --release

kai-upload: | $(DISK)
	cargo run -q --release -p kos-mkdisk -- --put $(DISK) disk/kai kai

kai: kai-train kai-upload

# Paint's digit recogniser, trained like K-AI (see tools/digitclass/README.md).
DIGIT_DIR := tools/digitclass

digit-setup:
	cd $(DIGIT_DIR) && python3 -m venv .venv && .venv/bin/pip install -q torch numpy pillow pandas pyarrow huggingface_hub scikit-image

digit-train:
	@test -x $(DIGIT_DIR)/$(KAI_PY) || { echo "No venv yet: run 'make digit-setup' first."; exit 1; }
	cd $(DIGIT_DIR) && $(KAI_PY) data.py && $(KAI_PY) train.py && $(KAI_PY) export.py
	@# The Rust copy KOS runs must give the same answers as PyTorch.
	cd kernel/crates/kai && cargo test -q --release --test digits

digit-upload: | $(DISK)
	cargo run -q --release -p kos-mkdisk -- --put $(DISK) disk/digits digits

# ---- misc ---------------------------------------------------------------

$(BUILD) $(USER_OUT) $(USER_OUT)/disk/programs $(CMD_OUT) $(CMD_OUT)/disk/bin $(GAME_OUT)/debug $(GAME_OUT)/disk/games:
	mkdir -p $@

clean:
	cargo clean
	rm -rf $(BUILD)

qemu-args:
	@echo $(QEMU)
