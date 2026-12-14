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

APP = kpm
OBJS = kpm.o transport.o
LDLIBS = -lbearssl
CXX := clang++
INSTALL_HOOK = test -s repo.pub && $(FATMAN) $(VHD) mkdir /etc && $(FATMAN) $(VHD) mkdir /etc/kpm && \
	$(FATMAN) $(VHD) import repo.pub /etc/kpm/repo.pub

include ../../mlibc_app.mk

kpm.o: kpm.cpp format.hpp
	$(CXX) $(COMMON_CPPFLAGS) $(COMMON_CFLAGS) -std=c++17 -c $< -o $@

transport.o: ../../include/zhttp.h ../../include/TrustAnchors.h

#
# ──────────────────────────────────────────────
# End of file
#
# Developed by Danila_Dev13
# SneakDeak Technologies, 2026
# ──────────────────────────────────────────────
#
