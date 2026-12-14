APP      = sysinfo
SYSROOT  ?= ../../sysroot
MLIBC_SYSROOT := $(abspath $(SYSROOT))
MLIBC_USR := $(MLIBC_SYSROOT)/usr
FATMAN   ?= ../../../fat_man
VHD      ?= ../../../keshOS.vhd
INSTALL_PATH ?= /bin/$(APP)

CC  := clang
LD  := ld.lld

SRCS = sysinfo.c
OBJS = sysinfo.o

COMMON_CPPFLAGS := \
	--sysroot=$(MLIBC_SYSROOT) \
	-isystem $(MLIBC_USR)/include \
	-I ../.. -I . -I ../../include

COMMON_CFLAGS := \
	-m64 -O3 -fPIE -fomit-frame-pointer -flto -ffast-math \
	-fno-stack-protector -mno-red-zone -nostdlib \
	-fvisibility=hidden -g0 \
	-fmerge-all-constants \
	-fno-unwind-tables \
	-fno-asynchronous-unwind-tables

COMMON_LDFLAGS := \
	-m elf_x86_64 -pie -e _start \
	-z max-page-size=0x1000 \
	-dynamic-linker /usr/lib/ld.so \
	-rpath /usr/lib \
	-L$(MLIBC_USR)/lib

all: $(APP)

$(OBJS): ../../userlib.h ../../include/keshos_version.h ../../include/nk_harp.h ../../include/cookie_theme.h ../../include/cookie_audio.h ../../include/harp_session.h

%.o: %.c
	$(CC) $(COMMON_CPPFLAGS) $(COMMON_CFLAGS) -c $< -o $@

$(APP): $(OBJS)
	$(LD) $(COMMON_LDFLAGS) \
		$(MLIBC_USR)/lib/crti.o $(MLIBC_USR)/lib/crt0.o \
		$(OBJS) -l:libnuklear.so -l:libc.so -l:libm.so \
		$(MLIBC_USR)/lib/libfont.a \
		$(MLIBC_USR)/lib/libfreetype.a \
		$(MLIBC_USR)/lib/crtn.o -o $(APP).elf

install: $(APP)
	$(FATMAN) $(VHD) mkdir /bin || true
	$(FATMAN) $(VHD) delete $(INSTALL_PATH) || true
	$(FATMAN) $(VHD) import $(APP).elf $(INSTALL_PATH)
	for app in task_manager notification_center audio_player; do \
		$(FATMAN) $(VHD) delete /bin/$$app || true; \
		$(FATMAN) $(VHD) import $(APP).elf /bin/$$app || exit 1; \
	done

clean:
	rm -f $(OBJS) $(APP).elf
