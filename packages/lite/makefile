# keshOS — Cookie
# ──────────────────────────────────────────────
# Author: Danila_Dev13
# Email: dansensey13@gmail.com
# Contact: daniladev13@gmail.com
#
# Copyright (c) 2026 SneakDeak Technologies
# ──────────────────────────────────────────────


ROOT := $(abspath ../..)
SYSROOT ?= $(ROOT)/userland/sysroot
USR := $(SYSROOT)/usr
LUA := $(ROOT)/userland/files/lua
CC := clang
CFLAGS := --sysroot=$(SYSROOT) -isystem $(USR)/include -I$(ROOT)/userland/include -I$(LUA) -Isrc \
    -std=gnu11 -O2 -fPIE -fno-stack-protector -mno-red-zone
SRCS := src/main.c src/renderer.c src/rencache.c src/api/api.c src/api/system.c \
    src/api/renderer.c src/api/renderer_font.c src/lib/stb/stb_truetype.c
OBJS := $(SRCS:.c=.o) lua-runtime.o

all: lite.elf

lua-runtime.o: $(LUA)/onelua.c $(wildcard $(LUA)/l*.c) $(wildcard $(LUA)/*.h)
	$(CC) $(CFLAGS) -DMAKE_LIB -c $< -o $@

lite.elf: $(OBJS)
	ld.lld -m elf_x86_64 -pie -e _start -z max-page-size=0x1000 -dynamic-linker /usr/lib/ld.so \
	    -rpath /usr/lib -L$(USR)/lib $(USR)/lib/crti.o $(USR)/lib/crt0.o $(OBJS) \
	    -l:libm.so -l:libc.so \
	    $(USR)/lib/crtn.o -o $@

clean:
	rm -f $(OBJS) lite.elf

.PHONY: all clean

# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────

