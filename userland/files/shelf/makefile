APP = shelf
OBJS = shelf.o shelf_image.o
LDLIBS = -l:libnuklear.so ../../sysroot/usr/lib/libfont.a ../../sysroot/usr/lib/libfreetype.a
CPPFLAGS = -I ../../include

INSTALL_HOOK = \
	$(FATMAN) $(VHD) mkdir /usr || true; \
	$(FATMAN) $(VHD) mkdir /usr/include || true; \
	$(FATMAN) $(VHD) mkdir /usr/include/shelf || true; \
	$(FATMAN) $(VHD) import ../../include/shelf_dialog.h usr/include/shelf/shelf_dialog.h

include ../../mlibc_app.mk

shelf_image.o: ../harp/harp_stb_image_impl.c ../harp/stb_image.h
	$(CC) $(COMMON_CPPFLAGS) $(COMMON_CFLAGS) -DSTBI_ONLY_PNG -DSTBI_MAX_DIMENSIONS=4096 -c $< -o $@
