# 
# @file : /makefile
# @brief : ZenOS build system - compiles kernel, userspace, mlibc, and creates bootable ISO.
# 
# This file is a part of the Zen (ZenOS)
# Operating System build process, and is
# released under the terms of the MIT
# Licensing : Read LICENSE at the root of
# the repository.
# 
# @copyright (c) 2026
# @author : Rishies2010
# 

ifeq ($(origin CC), default)
CC := clang
endif
ifeq ($(origin LD), undefined)
LD := ld.lld
endif
KERNEL_OPT ?= -O3

CFLAGS = -Isrc/cpu/uACPI/include -Isrc/drv/net/lwip/include -mcmodel=kernel -m64 \
         -march=x86-64 -mtune=generic \
         -ffreestanding -fno-stack-protector \
         -fno-pie -fno-pic \
         -mno-red-zone \
         -mno-sse -mno-sse2 -mno-mmx -mno-avx \
         -fno-vectorize -fno-slp-vectorize -fno-tree-vectorize \
         -fomit-frame-pointer \
         -DFLANTERM_FB_DISABLE_BUMP_ALLOC \
         -fno-unwind-tables -fno-asynchronous-unwind-tables \
         -Wall -Wextra -Wno-missing-braces \
         $(KERNEL_OPT) -MMD -MP

LDFLAGS = -Wl,-T,linker.ld -fuse-ld=lld \
          -nostdlib -static -Wl,--gc-sections

ASFLAGS = -f elf64

SRC_DIR = src
BUILD_DIR = build
ISO_DIR = iso
USER_DIR = userland
DISK_TOOL = qemu-img

LIMINE_DIR = limine
LIMINE_BINARIES = $(LIMINE_DIR)/limine-bios.sys $(LIMINE_DIR)/limine-bios-cd.bin $(LIMINE_DIR)/limine-bios-hdd.bin $(LIMINE_DIR)/limine-uefi-cd.bin
LIMINE_EFI = $(LIMINE_DIR)/BOOTX64.EFI
OVMF ?= $(firstword $(wildcard /usr/share/OVMF/OVMF.fd /usr/share/ovmf/OVMF.fd /usr/share/qemu/OVMF.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/edk2/ovmf/OVMF_CODE.fd /usr/share/edk2/x64/OVMF_CODE.4m.fd))
QEMU_FW ?=

C_SOURCES = $(shell find $(SRC_DIR) -name "*.c")
ASM_SOURCES = $(shell find $(SRC_DIR) -name "*.asm")

OBJ = $(C_SOURCES:.c=.o) $(ASM_SOURCES:.asm=.o)
DEPS = $(C_SOURCES:.c=.d)

KERNEL = $(BUILD_DIR)/kernel.bin

ISO_IMAGE = keshOS.iso
SYSTEM_DISK = keshOS.vhd
VERSION_HEADER = $(USER_DIR)/include/keshos_version.h
brand_value = $(shell sed -n 's/^\#define $(1) "\([^"]*\)"[[:space:]]*$$/\1/p' $(VERSION_HEADER))
SYSTEM_NAME := $(call brand_value,KESHOS_PRODUCT) $(call brand_value,KESHOS_EDITION)
RELEASE := $(call brand_value,KESHOS_RELEASE)
BUILD_VERSION := $(RELEASE)-$(call brand_value,KESHOS_BUILD_STAGE)
PUBLIC_NAME := $(SYSTEM_NAME) v$(RELEASE)
VOLUME_LABEL := $(call brand_value,KESHOS_VOLUME_LABEL)

all: deps userland/apps.conf fat disks $(ISO_IMAGE) mlibc init user

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.asm
	nasm $(ASFLAGS) $< -o $@

$(KERNEL): $(OBJ)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(LDFLAGS) $(OBJ) -o $@

$(ISO_IMAGE): $(KERNEL) $(LIMINE_BINARIES) $(LIMINE_EFI) $(SRC_DIR)/boot/limine.conf $(VERSION_HEADER)
	@mkdir -p $(ISO_DIR)/boot $(ISO_DIR)/EFI/BOOT
	cp $(LIMINE_EFI) $(ISO_DIR)/EFI/BOOT/
	cp $(KERNEL) $(ISO_DIR)/boot/
	sed 's/@KESHOS_PUBLIC_NAME@/$(PUBLIC_NAME)/g' $(SRC_DIR)/boot/limine.conf > $(ISO_DIR)/boot/limine.conf
	cp $(LIMINE_BINARIES) $(ISO_DIR)/boot/
	xorriso -as mkisofs \
		-b boot/limine-bios-cd.bin \
		-R -no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/limine-uefi-cd.bin -efi-boot-part --efi-boot-image \
		--protective-msdos-label \
		-V $(VOLUME_LABEL) -o $(ISO_IMAGE) $(ISO_DIR)
	$(LIMINE_DIR)/limine bios-install $(ISO_IMAGE)

.PHONY: go-go
go-go: $(KERNEL)
	$(MAKE) -C boot/go-go KERNEL="$(abspath $(KERNEL))"
	cp boot/go-go/build/go-go-uefi.raw go-go-uefi.raw

$(LIMINE_DIR)/limine-bios-hdd.bin: $(LIMINE_DIR)/limine tools/limine_hdd.py
	python3 tools/limine_hdd.py $< $@

userland/apps.conf:
	@bash $(USER_DIR)/gen_apps.sh

apps:
	@bash $(USER_DIR)/gen_apps.sh

user:
	bash $(USER_DIR)/build_elf.sh
	@echo "Syncing files to VHD..."
	$(MAKE) sync_vhd

init:
	@printf '%s\n' '/bin/harp --local-login' > init.run
	./fat_man $(SYSTEM_DISK) mkdir /sys
	./fat_man $(SYSTEM_DISK) import init.run /sys/init.run
	@rm init.run
	@echo "init.run imported successfully."

sync_vhd:
	@bash $(USER_DIR)/sync_vhd.sh

version:
	@printf '%s (%s)\n' '$(PUBLIC_NAME)' '$(BUILD_VERSION)'

help:
	@echo "$(PUBLIC_NAME) build commands"
	@echo "Available commands:"
	@echo "  make all       : Build the entire OS, userspace and initialize."
	@echo "  make $(ISO_IMAGE) : Build the Limine ISO."
	@echo "  make go-go     : Build the separate Go-Go! UEFI boot disk."
	@echo "  make user      : Build userspace and import to disk."
	@echo "  make sync_vhd  : Sync the local sysroot to keshOS.vhd."
	@echo "  make qemu      : Run the OS in QEMU (BIOS)."
	@echo "  make qemu-uefi : Run the OS in QEMU with OVMF (UEFI)."
	@echo "  make vbox      : Run the VirtualBox VM named $(SYSTEM_NAME)."
	@echo "  make version   : Show the public name and internal build version."
	@echo "  make clean     : Clean all build files (Doesn't affect $(ISO_IMAGE) / keshOS.vhd)."
	@echo "  make funcs     : List the functions defined in the kernel."
	@echo "  make deps      : Check build dependencies."
	@echo "  make mlibc     : Build mlibc and install into sysroot + VHD."

funcs:
	@ctags -R --languages=C --c-kinds=f src && \
	sed -n 's@^[^\t]*\t[^\t]*\t/\^\(.*\)\$$/;".*@\1;@p' tags | \
	grep -v '^static ' | \
	sed -E 's/\s*\{\s*;$$/;/; s/\s*\{$$/;/; s/^\s*([^;]+)\($$/\1;/;' | \
	sort -u > funcs.txt
	rm tags
	@echo "✓ Generated funcs.txt"

fat:
	$(CC) -O2 fat_man.c \
	src/drv/disk/fatfs/ff.c \
	src/drv/disk/fatfs/ffunicode.c \
	-Isrc/drv/disk/fatfs \
	-DFF_FS_REENTRANT=0 \
	-DFF_USE_LFN=2 \
	-DFF_MAX_LFN=255 \
	-o fat_man 2>&1

disks:
	@set -e; \
	create_disk() { \
		file="$$1"; size="$$2"; label="$$3"; \
		if [ -f "$$file" ]; then \
			echo "$$file already exists. Skipping."; \
			return; \
		fi; \
		echo "Creating $$file ($$size)..."; \
		stage=$$(mktemp -d "$$file.build.XXXXXX"); \
		raw="$$stage/disk.raw"; tmp="$$stage/disk.vhd"; \
		trap 'rm -f "$$raw" "$$tmp"; rmdir "$$stage"' EXIT; \
		truncate -s "$$size" "$$raw"; \
		mkfs.fat -F 32 -I -n "$$label" "$$raw"; \
		$(DISK_TOOL) convert -f raw -O vpc "$$raw" "$$tmp"; \
		mv -n "$$tmp" "$$file"; \
		rm -f "$$raw" "$$tmp"; rmdir "$$stage"; \
		trap - EXIT; \
		echo "$$file created successfully."; \
	}; \
	create_disk $(SYSTEM_DISK) 512M $(VOLUME_LABEL); \
	create_disk Storage.vhd 4G STORAGE

clean:
	rm -rf $(OBJ) $(DEPS) $(KERNEL) $(ISO_IMAGE) $(ISO_DIR) $(BUILD_DIR) src/cpu/ap.bin

deps:
	@echo "Checking $(SYSTEM_NAME) build dependencies..."
	@missing=0; \
	check() { \
		if command -v $$1 >/dev/null 2>&1; then \
			printf "  [OK]      %s\n" $$1; \
		else \
			printf "  [NO] %s\n" $$1; \
			missing=1; \
		fi; \
	}; \
	check clang; \
	check ld.lld; \
	check nasm; \
	check xorriso; \
	check qemu-system-x86_64; \
	check $(DISK_TOOL); \
	check mkfs.fat; \
	check gdb; \
	check socat; \
	check basename; \
	check ninja; \
	check meson; \
	check rm; \
	if grep -qx 'nqm=y' $(USER_DIR)/apps.conf; then check cargo; fi; \
	check python3; \
	if python3 -c 'import PIL' >/dev/null 2>&1; then \
		printf "  [OK]      python3 Pillow\n"; \
	else \
		printf "  [NO] python3 Pillow\n"; \
		missing=1; \
	fi; \
	check bison; \
	check flex; \
	check gperf; \
	check make; \
	check cc; \
	check git; \
	check curl; \
	check perl; \
	check patch; \
	check strip; \
	check objcopy; \
	check llvm-ar; \
	check pkg-config; \
	checklib() { \
		if pkg-config --exists $$1 >/dev/null 2>&1; then \
			printf "  [OK]      %s (dev headers)\n" $$1; \
		else \
			printf "  [NO] %s (dev headers)\n" $$1; \
			missing=1; \
		fi; \
	}; \
	checklib libpng; \
	checklib zlib; \
	if [ $$missing -ne 0 ]; then \
		echo ""; \
		echo "Some dependencies are missing."; \
		echo "Install the missing tools before building $(SYSTEM_NAME)."; \
		exit 1; \
	else \
		echo ""; \
		echo "All dependencies satisfied."; \
	fi

qemu:
	qemu-system-x86_64 \
	$(QEMU_FW) \
	-name '$(SYSTEM_NAME)' -cdrom $(ISO_IMAGE) \
	-audiodev pa,id=snd0 \
	-machine pcspk-audiodev=snd0 \
	-m 512M \
	-drive file=$(SYSTEM_DISK),if=ide,index=0 \
	-drive file=Storage.vhd,if=ide,index=1 \
	-boot d \
	-smp 2 \
	-serial stdio \
	-netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 \
	-display sdl \
	-device e1000,netdev=net0 \
	-enable-kvm \
	-cpu host \
	-device qemu-xhci,id=xhci \
	-device sb16,audiodev=snd0 \
	-device usb-kbd,bus=xhci.0 \
	-device usb-mouse,bus=xhci.0

qemu-uefi:
	@test -n "$(OVMF)" || { echo "OVMF firmware not found, set OVMF=pathtoOVMF.fd"; exit 1; }
	$(MAKE) qemu QEMU_FW="-bios $(OVMF)"

qemuExtended:
	qemu-system-x86_64 \
	-name '$(SYSTEM_NAME)' -cdrom $(ISO_IMAGE) \
	-audiodev pa,id=snd0 \
	-machine pcspk-audiodev=snd0 \
	-m 2048M \
	-drive file=$(SYSTEM_DISK),if=ide,index=0 \
	-drive file=Storage.vhd,if=ide,index=1 \
	-boot d \
	-smp 4 \
	-serial stdio \
	-netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 \
	-display sdl \
	-device e1000,netdev=net0 \
	-enable-kvm \
	-cpu host \
	-device qemu-xhci,id=xhci \
	-device sb16,audiodev=snd0 \
	-device ac97,audiodev=snd0 \
	-device usb-kbd,bus=xhci.0 \
	-device usb-mouse,bus=xhci.0

stop:
	VBoxManage controlvm "$(SYSTEM_NAME)" poweroff

vbox:
	virtualboxvm --startvm "$(SYSTEM_NAME)" & sleep 3 && socat - UNIX-CONNECT:/tmp/zenos

gdb:
	gdb build/kernel.bin

mlibc:
	@echo "Building mlibc (shared)..."
	@if [ ! -d mlibc-build-zenos-shared ]; then \
		meson setup mlibc-build-zenos-shared mlibc \
			--cross-file mlibc/cross-zenos-x86_64.ini \
			-Ddefault_library=shared \
			-Dno_headers=false \
			-Dlinux_kernel_headers=true \
			-Dlinux_option=disabled \
			-Dposix_option=enabled \
			-Dglibc_option=enabled \
			-Dbsd_option=enabled \
			"-Ddefault_library_paths=['/lib','/usr/lib']"; \
	fi
	meson configure mlibc-build-zenos-shared -Dglibc_option=enabled -Dbsd_option=enabled >/dev/null
	ninja -C mlibc-build-zenos-shared
	@echo "Building mlibc (static)..."
	@if [ ! -d mlibc-build-zenos-static ]; then \
		meson setup mlibc-build-zenos-static mlibc \
			--cross-file mlibc/cross-zenos-x86_64.ini \
			-Ddefault_library=static \
			-Dno_headers=false \
			-Dlinux_kernel_headers=true \
			-Dlinux_option=disabled \
			-Dposix_option=enabled \
			-Dglibc_option=enabled \
			-Dbsd_option=enabled \
			"-Ddefault_library_paths=['/lib','/usr/lib']"; \
	fi
	meson configure mlibc-build-zenos-static -Dglibc_option=enabled -Dbsd_option=enabled >/dev/null
	ninja -C mlibc-build-zenos-static
	bash $(USER_DIR)/install_mlibc.sh

.PHONY: apps all clean run qemu qemu-uefi out stop gdb fat funcs mlibc disks vbox qemuExtended help deps init sync_vhd version

src/libk/string.o: CFLAGS += -fno-builtin-memcpy -fno-builtin-memmove -fno-builtin-memset -fno-builtin-memcmp -fno-builtin-memchr

-include $(DEPS)
