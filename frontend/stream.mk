# rsos-stream: games streamed from Steam on a PC (Remote Play). Included by the
# Makefile; not part of "all": it needs ihslib as a shared library (LGPLv3, so
# it stays a file of its own that can be replaced), FFmpeg and Opus. In the
# image the packages ihslib and rsos-stream build and install them.
#
#   make rsos-stream [IHSLIB=DIR]   DIR has its include/ and lib/libihslib.so;
#                                   without it the compiler finds them
STREAM      = $(BUILDDIR)/rsos-stream
STREAM_SRCS = src/stream/stream.c src/stream/steam.c src/stream/picture.c src/stream/sound.c src/stream/pads.c \
	src/stream/one_stick.c
STREAM_OBJS = $(STREAM_SRCS:src/%.c=$(BUILDDIR)/%.o)
STREAM_PKGS = libavcodec libavutil opus
STREAM_LIBS = $(if $(IHSLIB),-L$(IHSLIB)/lib) -lihslib $(shell $(PKG_CONFIG) --libs $(STREAM_PKGS))

$(STREAM_OBJS): RSOS_CFLAGS += $(if $(IHSLIB),-isystem $(IHSLIB)/include) $(shell $(PKG_CONFIG) --cflags $(STREAM_PKGS)) $(ALSA_CFLAGS)

$(STREAM): $(STREAM_OBJS) $(BUILDDIR)/audio/audio.o $(BUILDDIR)/host/hutil.o $(BUILDDIR)/board.o $(HOST_INPUT_EXTRA_OBJS) \
		$(HOST_DISPLAY_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(STREAM_LIBS) $(DRM_LIBS) $(HOST_LIBS)

rsos-stream: $(STREAM)

.PHONY: rsos-stream

-include $(STREAM_OBJS:.o=.d) $(BUILDDIR)/tests/test_stream.d

#   check-stream  0. the console's one stick as two (tests/test_stream.c);
#                 1. the menu (preview tool, tests/fake-rsos-stream.sh in
#                    place of rsos-stream): the section comes after Movies,
#                    only with the program installed; the PCs, pairing with
#                    the code, cancelled, failed, forgetting; the search
#                    ends with the screen, and there is never a second one;
#                 2. streams from the real menu (headless): what rsos-steam
#                    is given, and what the player reads when one ends badly.
#
# Every run has a folder of its own under $(BUILDDIR)/stream-check.
STREAM_CHECK_DIR := $(abspath $(BUILDDIR))/stream-check/$(shell date +%s%N)
STREAM_FAKE      = $(CURDIR)/tests/fake-rsos-stream.sh
STREAM_FE_DIR    = $(STREAM_CHECK_DIR)/fe
STREAM_FE_LOG    = $(STREAM_FE_DIR)/run/rsos/frontend.log
STREAM_FE        = $(FRONTEND) --headless --root $(STREAM_FE_DIR) --res $(abspath third_party) --themes $(abspath themes) \
	--locale $(abspath $(BUILDDIR)/locale) --splash-file $(SPLASH) --run-ms 20000

STREAM_TEST = $(BUILDDIR)/test_stream
$(STREAM_TEST): $(BUILDDIR)/tests/test_stream.o $(BUILDDIR)/stream/one_stick.o
	$(CC) $(LDFLAGS) -o $@ $^

check-stream: $(STREAM_TEST) $(UIPREVIEW) $(FRONTEND) $(SPLASH)
	$(STREAM_TEST)
	sh tests/stream-menu.sh $(UIPREVIEW) $(STREAM_FAKE) $(STREAM_CHECK_DIR)/menu
	mkdir -p $(STREAM_FE_DIR)/usr/bin $(STREAM_FE_DIR)/data/roms/movies $(STREAM_FE_DIR)/data/rsos $(STREAM_FE_DIR)/run/rsos \
		$(STREAM_FE_DIR)/dev/input $(STREAM_FE_DIR)/tmp $(STREAM_FE_DIR)/usr/share/rsos/cores $(STREAM_FE_DIR)/etc/rsos
	cp $(BOARD_INI_RS2) $(STREAM_FE_DIR)/etc/rsos/board.ini
	cp $(STREAM_FAKE) $(STREAM_FE_DIR)/usr/bin/rsos-stream
	cp $(STREAM_FAKE) $(STREAM_FE_DIR)/usr/bin/rsos-steam
	printf 'language = en\naudio_bluetooth = 0\nlast_system = steam\n' > $(STREAM_FE_DIR)/data/rsos/settings.ini
	printf x > "$(STREAM_FE_DIR)/data/roms/movies/A Film.mkv"
	cp tests/fake-rsos-video.sh $(STREAM_FE_DIR)/usr/bin/rsos-video
	@echo "check-stream: a stream from the PC list that ends well: back in the list, which searches again"
	$(STREAM_FE) --script "wait:900 a wait:900 expect:Living_Room a wait:300 expect:dialog:Living_Room a wait:1500 \
		expect:menu:Steam wait:600 expect:Living_Room term"
	@! grep 'EXPECT FAILED' $(STREAM_FE_LOG)
	grep -qx 'stream 192.168.1.20 steam 640x480 en no_bt=1' $(STREAM_FE_DIR)/calls.log
	grep -q '^hint Steam is starting on Living Room' $(STREAM_FE_DIR)/calls.log
	@echo "check-stream: the desktop; the connection breaks off: a sentence says so"
	printf 24 > $(STREAM_FE_DIR)/steam-end
	$(STREAM_FE) --script "wait:900 a wait:900 a wait:300 right a wait:1500 expect:The_connection_to_the_PC_was_lost term"
	@! grep 'EXPECT FAILED' $(STREAM_FE_LOG)
	grep -qx 'stream 192.168.1.20 desktop 640x480 en no_bt=1' $(STREAM_FE_DIR)/calls.log

.PHONY: check-stream
