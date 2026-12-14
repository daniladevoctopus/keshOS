# keshOS — Cookie
# ──────────────────────────────────────────────
# Author: Danila_Dev13
# Email: dansensey13@gmail.com
# Contact: daniladev13@gmail.com
#
# Copyright (c) 2026 SneakDeak Technologies
# ──────────────────────────────────────────────
#

ROOT := ../..
OUT ?= build
KERNEL ?= $(ROOT)/build/kernel.bin
EFI_HEADERS ?= /usr/include/efi
PYTHON ?= python3
CLANG ?= clang
CLANGXX ?= clang++
LLD_LINK ?= lld-link
NASM ?= nasm

FLAGS := --target=x86_64-pc-windows-msvc -ffreestanding -fno-builtin -fshort-wchar \
    -fno-stack-protector -mno-stack-arg-probe -mno-red-zone -O2 \
    -isystem $(EFI_HEADERS) -isystem $(EFI_HEADERS)/x86_64 -I$(OUT)
OBJECTS := $(addprefix $(OUT)/,main.obj boot.obj menu.obj entry.obj font.obj)

all: $(OUT)/go-go-uefi.raw

$(OUT):
	mkdir -p $@

$(OUT)/logo.hpp: assets.py $(ROOT)/assets/logo/keshOS-logo-color.png | $(OUT)
	$(PYTHON) assets.py $(ROOT)/assets/logo/keshOS-logo-color.png $@

$(OUT)/menu.obj: $(OUT)/logo.hpp
$(OUT)/menu.obj: $(ROOT)/userland/include/cookie_theme.h $(ROOT)/userland/include/keshos_version.h

$(OUT)/%.obj: %.cpp loader.hpp $(ROOT)/src/libk/limine.h | $(OUT)
	$(CLANGXX) $(FLAGS) -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -c $< -o $@

$(OUT)/ap.bin: ap.asm | $(OUT)
	$(NASM) -f bin $< -o $@

$(OUT)/entry.obj: entry.asm $(OUT)/ap.bin | $(OUT)
	$(NASM) -I$(OUT)/ -f win64 $< -o $@

$(OUT)/font.obj: $(ROOT)/src/libk/gfx/font_8x16.c | $(OUT)
	$(CLANG) $(FLAGS) -c $< -o $@

$(OUT)/BOOTX64.EFI: $(OBJECTS)
	$(LLD_LINK) /machine:x64 /subsystem:efi_application /entry:efi_main /nodefaultlib "/out:$@" $(OBJECTS)

$(OUT)/go-go.conf: go-go.conf $(KERNEL) | $(OUT)
	$(PYTHON) -c 'import pathlib, sys, zlib; c, k, o = map(pathlib.Path, sys.argv[1:]); o.write_text(c.read_text().rstrip() + "\nkernel_crc32=" + format(zlib.crc32(k.read_bytes()), "08x") + "\n", encoding="ascii")' $^ $@

$(OUT)/go-go-uefi.raw: $(OUT)/BOOTX64.EFI $(KERNEL) $(OUT)/go-go.conf
	truncate -s 64M $@.new
	sgdisk --clear --new=1:2048:129023 --typecode=1:ef00 --change-name=1:GO-GO $@.new
	mformat -i $@.new@@1048576 -F -T 126976 -v GOGO ::
	mmd -i $@.new@@1048576 ::/EFI ::/EFI/BOOT ::/boot
	mcopy -i $@.new@@1048576 $(OUT)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $@.new@@1048576 $(KERNEL) ::/boot/kernel.bin
	mcopy -i $@.new@@1048576 $(OUT)/go-go.conf ::/go-go.conf
	mv $@.new $@

.PHONY: all

# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
#
