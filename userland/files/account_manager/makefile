#
# keshOS — Cookie
# ──────────────────────────────────────────────
# Author: Danila_Dev13
# Email: dansensey13@gmail.com
# Contact: daniladev13@gmail.com
#
# Copyright (c) 2026 SneakDeak Technologies
# ──────────────────────────────────────────────
#

APP = account-manager
OBJS = account_manager.o
LDLIBS = -lbearssl
CXX := clang++
INSTALL_HOOK = $(FATMAN) $(VHD) import session-manager.elf /bin/session-manager && \
	$(FATMAN) $(VHD) mkdir /etc/keshos && \
	$(FATMAN) $(VHD) import ../../../assets/login/avatar.png /etc/keshos/default-avatar.png

include ../../mlibc_app.mk

all: session-manager.elf
install: session-manager.elf

account_manager.o: account_manager.cpp store.hpp
	$(CXX) $(COMMON_CPPFLAGS) $(COMMON_CFLAGS) -std=c++17 -c $< -o $@

session_manager.o: session_manager.cpp store.hpp ../../userlib.h ../../include/account_greeter.h
	$(CXX) $(COMMON_CPPFLAGS) $(COMMON_CFLAGS) -std=c++17 -c $< -o $@

session-manager.elf: session_manager.o
	ld.lld $(COMMON_LDFLAGS) $(MLIBC_USR)/lib/crti.o $(MLIBC_USR)/lib/crt0.o \
		$< $(LDLIBS) -l:libc.so -l:libm.so $(MLIBC_USR)/lib/crtn.o -o $@

.PHONY: clean-session
clean: clean-session
clean-session:
	rm -f session_manager.o session-manager.elf

#
# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
#
