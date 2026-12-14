APP      = netsurf
HERE    := $(abspath .)
ROOT    := $(abspath ../../..)
SYSROOT ?= $(ROOT)/userland/sysroot
NS_PREFIX ?= $(ROOT)/userland/temp/nsprefix
NS_WORK ?= $(ROOT)/userland/temp/nswork
FATMAN  ?= $(ROOT)/fat_man
VHD     ?= $(ROOT)/keshOS.vhd
NS_SRC  := $(NS_WORK)/netsurf
STAGE   := $(NS_WORK)/stage
NETSURF_REV ?= dccab3d3ac9ab76e3b8c12aec0f9923687401551
NS_FONT_PATH ?= /netsurf/share/fonts
NS_RES_PATH ?= /netsurf/share/netsurf/
CABUNDLE := $(NS_WORK)/ca-bundle.pem
DEPS_STAMP := $(NS_WORK)/.deps-stamp
ZLIB_STAMP := $(NS_PREFIX)/lib/libz.a
CURL_STAMP := $(NS_PREFIX)/lib/libcurl.a
FT_STAMP := $(NS_PREFIX)/lib/pkgconfig/freetype2.pc
NSGB_STAMP := $(NS_WORK)/hosttools/bin/nsgenbind
NS_JS ?= YES
NS_SVG ?= YES
export NS_SVG
export NS_DEPS_STAMP := $(DEPS_STAMP)
export PATH := $(NS_WORK)/hosttools/bin:$(PATH)
FONT_SANS := $(ROOT)/userland/files/harp/assets/fonts/default.ttf
FONT_MONO := $(ROOT)/userland/files/console/monospace.ttf

export SYSROOT NS_PREFIX NS_WORK
export ZEN_USR := $(SYSROOT)/usr
export ZEN_SYSROOT := $(SYSROOT)
export ZEN_PREFIX := $(NS_PREFIX)
export PKG_CONFIG_PATH := $(NS_PREFIX)/lib/pkgconfig
export PKG_CONFIG_LIBDIR := $(NS_PREFIX)/lib/pkgconfig

NS_OPTS := TARGET=framebuffer HOST=linux PREFIX=/netsurf DESTDIR=$(STAGE) \
	CC=$(HERE)/zcc BUILD_CC=cc \
	NETSURF_FB_FONTLIB=freetype NETSURF_FB_FONTPATH=$(NS_FONT_PATH) \
	NETSURF_FB_FONT_SANS_SERIF=sans.ttf NETSURF_FB_FONT_SANS_SERIF_BOLD=sans.ttf \
	NETSURF_FB_FONT_SANS_SERIF_ITALIC=sans.ttf NETSURF_FB_FONT_SANS_SERIF_ITALIC_BOLD=sans.ttf \
	NETSURF_FB_FONT_SERIF=sans.ttf NETSURF_FB_FONT_SERIF_BOLD=sans.ttf \
	NETSURF_FB_FONT_MONOSPACE=mono.ttf NETSURF_FB_FONT_MONOSPACE_BOLD=mono.ttf \
	NETSURF_FB_FONT_CURSIVE=sans.ttf NETSURF_FB_FONT_FANTASY=sans.ttf NETSURF_FB_RESPATH=$(NS_RES_PATH) \
	NETSURF_USE_CURL=YES NETSURF_USE_OPENSSL=NO NETSURF_USE_JPEG=NO NETSURF_USE_JPEGXL=NO \
	NETSURF_USE_PNG=NO NETSURF_USE_WEBP=NO NETSURF_USE_DUKTAPE=$(NS_JS) NETSURF_USE_VIDEO=NO \
	NETSURF_USE_HARU_PDF=NO NETSURF_USE_NSSVG=$(NS_SVG) NETSURF_USE_ROSPRITE=NO \
	NETSURF_USE_BMP=YES NETSURF_USE_GIF=YES NETSURF_USE_NSPSL=YES NETSURF_USE_NSLOG=YES \
	NETSURF_USE_LIBICONV_PLUG=YES NETSURF_USE_UTF8PROC=NO NETSURF_LOG_LEVEL=WARNING \
	NETSURF_FS_BACKING_STORE=YES

all: $(APP)

$(ZLIB_STAMP):
	$(HERE)/build-zlib.sh

$(FT_STAMP):
	$(HERE)/build-freetype.sh

$(DEPS_STAMP): $(ZLIB_STAMP) $(FT_STAMP)
	$(HERE)/build-deps.sh

$(CURL_STAMP): $(DEPS_STAMP)
	$(HERE)/build-curl.sh

$(NSGB_STAMP): $(CURL_STAMP)
	$(HERE)/build-nsgenbind.sh

$(NS_SRC)/Makefile:
	mkdir -p $(NS_WORK)
	if [ ! -d $(NS_SRC)/.git ]; then \
		git init -q $(NS_SRC) && \
		git -C $(NS_SRC) fetch -q --depth 1 https://github.com/netsurf-browser/netsurf $(NETSURF_REV) && \
		git -C $(NS_SRC) checkout -q --detach FETCH_HEAD; \
	fi

$(CABUNDLE):
	mkdir -p $(NS_WORK)
	[ -f $@ ] || curl -fsSL -o $@ https://curl.se/ca/cacert.pem

$(APP): $(CURL_STAMP) $(if $(filter YES,$(NS_JS)),$(NSGB_STAMP)) $(NS_SRC)/Makefile $(CABUNDLE)
	$(HERE)/apply-ns.sh $(NS_SRC)
	printf '%s\n%s\n' "$(NS_FONT_PATH)" "$(NS_RES_PATH)" > $(NS_WORK)/resource-paths.new
	if ! cmp -s $(NS_WORK)/resource-paths.new $(NS_WORK)/resource-paths; then \
		cp $(NS_WORK)/resource-paths.new $(NS_WORK)/resource-paths && \
		touch $(NS_SRC)/frontends/framebuffer/gui.c $(NS_SRC)/frontends/framebuffer/font_freetype.c; \
	fi
	rm -rf $(STAGE)
	$(MAKE) -C $(NS_SRC) $(NS_OPTS) -j$$(nproc)
	$(MAKE) -C $(NS_SRC) $(NS_OPTS) install

install: $(APP)
	$(FATMAN) $(VHD) mkdir /bin || true
	$(FATMAN) $(VHD) mkdir /certs || true
	$(FATMAN) $(VHD) mkdir /netsurf || true
	cd $(STAGE)/netsurf && find . -type d ! -name . | sort | while read d; do \
		$(FATMAN) $(VHD) mkdir "/netsurf/$${d#./}" || true; done
	cd $(STAGE)/netsurf && find share -type f | while read f; do \
		$(FATMAN) $(VHD) delete "/netsurf/$$f" || true; \
		$(FATMAN) $(VHD) import "$$f" "/netsurf/$$f"; done
	$(FATMAN) $(VHD) delete /netsurf/share/netsurf/welcome.html || true
	$(FATMAN) $(VHD) import ZenOS_welcome.html /netsurf/share/netsurf/welcome.html || true
	$(FATMAN) $(VHD) mkdir /netsurf/data || true
	$(FATMAN) $(VHD) mkdir /netsurf/cache || true
	$(FATMAN) $(VHD) mkdir /netsurf/share/fonts || true
	$(FATMAN) $(VHD) delete /netsurf/share/fonts/sans.ttf || true
	$(FATMAN) $(VHD) import $(FONT_SANS) /netsurf/share/fonts/sans.ttf
	$(FATMAN) $(VHD) delete /netsurf/share/fonts/mono.ttf || true
	$(FATMAN) $(VHD) import $(FONT_MONO) /netsurf/share/fonts/mono.ttf
	$(FATMAN) $(VHD) delete /netsurf/share/netsurf/Choices || true
	$(FATMAN) $(VHD) import $(HERE)/Choices /netsurf/share/netsurf/Choices
	$(FATMAN) $(VHD) delete /bin/netsurf || true
	$(FATMAN) $(VHD) import $(STAGE)/netsurf/bin/netsurf-fb /bin/netsurf
	$(FATMAN) $(VHD) delete /certs/ca-bundle.pem || true
	$(FATMAN) $(VHD) import $(CABUNDLE) /certs/ca-bundle.pem

clean:
	rm -rf $(STAGE) $(NS_SRC)/build $(DEPS_STAMP) $(NSGB_STAMP)

.PHONY: all install clean $(APP)