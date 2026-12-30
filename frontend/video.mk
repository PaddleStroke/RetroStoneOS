# The Movies section (docs/movies.md). Included by the Makefile.
#
#   check-video   1. tests/test_video.c: which files the console plays, the
#                    saved place, the buttons as the player gets them;
#                 2. the menu: the section comes right after Ports, only with
#                    the player installed, a film has no emulator options;
#                 3. the list looks like the other ones; posters and
#                    descriptions from the menu (tests/films-menu.sh, a
#                    stand-in for Wikipedia);
#                 4. films from start to end in the real menu (headless),
#                    tests/fake-rsos-video.sh in place of the player.
#
# Every run has a folder of its own under $(BUILDDIR)/video-check.
VIDEO_TEST      = $(BUILDDIR)/test_video
VIDEO_CHECK_DIR := $(abspath $(BUILDDIR))/video-check/$(shell date +%s%N)
VIDEO_ROMS      = $(VIDEO_CHECK_DIR)/data/roms
VIDEO_SETTINGS  = $(VIDEO_CHECK_DIR)/data/rsos/settings.ini
VIDEO_PREVIEW   = $(UIPREVIEW) --root $(VIDEO_CHECK_DIR) --quiet --out $(VIDEO_CHECK_DIR)/last.png
VIDEO_FE_DIR    = $(VIDEO_CHECK_DIR)/fe
VIDEO_FE_LOG    = $(VIDEO_FE_DIR)/run/rsos/frontend.log
VIDEO_FE_PLAYER = $(VIDEO_FE_DIR)/usr/bin/rsos-video.log
VIDEO_FE        = $(FRONTEND) --headless --root $(VIDEO_FE_DIR) --res $(abspath third_party) --themes $(abspath themes) \
	--locale $(abspath $(BUILDDIR)/locale) --splash-file $(SPLASH) --run-ms 25000

$(VIDEO_TEST): $(BUILDDIR)/tests/test_video.o $(BUILDDIR)/video.o $(UI_OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(UI_LDLIBS)

check-video: $(VIDEO_TEST) $(UIPREVIEW) $(FRONTEND) $(SPLASH) $(COVERS_BIN)
	mkdir -p $(VIDEO_CHECK_DIR)/t $(VIDEO_CHECK_DIR)/data/rsos $(VIDEO_ROMS)/movies/Shows $(VIDEO_ROMS)/native $(VIDEO_ROMS)/nes
	$(VIDEO_TEST) $(VIDEO_CHECK_DIR)/t
	printf x > "$(VIDEO_ROMS)/movies/A Film.mkv"
	printf x > "$(VIDEO_ROMS)/movies/A Film.srt"
	printf x > $(VIDEO_ROMS)/movies/Shows/E1.MP4
	printf x > $(VIDEO_ROMS)/native/Game.sh
	printf x > $(VIDEO_ROMS)/nes/a.nes
	printf 'language = en\nlast_system = ports\n' > $(VIDEO_SETTINGS)
	$(VIDEO_PREVIEW) --movies --keys "wait:800 expect:carousel right wait:600 a wait:600 expect:list:movies \
		expect:game=A_Film select wait:400 expect:menu:A_Film down down expect:|Launch"
	printf 'language = en\nlast_system = ports\n' > $(VIDEO_SETTINGS)
	@echo "check-video: without the player there is no Movies section: NES comes after Ports"
	$(VIDEO_PREVIEW) --keys "wait:800 expect:carousel right wait:600 a wait:600 expect:list:nes"
	@echo "check-video: posters and descriptions for all, another film chosen by hand, removed again"
	sh tests/films-menu.sh $(UIPREVIEW) $(COVERS_BIN) $(VIDEO_CHECK_DIR)/info
	mkdir -p $(VIDEO_FE_DIR)/usr/bin $(VIDEO_FE_DIR)/data/roms/movies $(VIDEO_FE_DIR)/data/rsos $(VIDEO_FE_DIR)/run/rsos \
		$(VIDEO_FE_DIR)/dev/input $(VIDEO_FE_DIR)/tmp $(VIDEO_FE_DIR)/usr/share/rsos/cores $(VIDEO_FE_DIR)/etc/rsos
	cp $(BOARD_INI_RS2) $(VIDEO_FE_DIR)/etc/rsos/board.ini
	cp tests/fake-rsos-video.sh $(VIDEO_FE_DIR)/usr/bin/rsos-video
	printf 'language = en\n' > $(VIDEO_FE_DIR)/data/rsos/settings.ini
	for f in "A Film.mkv" "B 4K.mkv" "C Broken.avi" "D Short.mp4" "E TV.mp4"; do \
		printf x > "$(VIDEO_FE_DIR)/data/roms/movies/$$f" || exit 1; done
	@echo "check-video: started, paused, subtitles, left with B; the menu then offers to go on from there;"
	@echo "check-video: started over and seen to the end, the old place is gone: it starts at once"
	$(VIDEO_FE) --script "wait:600 a wait:400 expect:list:movies a game:wait:900 game:film:a game:film:x game:film:b wait:600 \
		expect:list:movies a wait:300 expect:dialog:Resume_where a game:wait:900 game:film:b wait:600 expect:list:movies \
		a wait:300 expect:dialog:Resume_where right a game:wait:900 game:film:up wait:600 expect:list:movies \
		a game:wait:900 game:film:b wait:600 expect:list:movies term"
	@! grep 'EXPECT FAILED' $(VIDEO_FE_LOG)
	test "$$(grep -c '^start A Film.mkv resume=0' $(VIDEO_FE_PLAYER))" = 3
	test "$$(grep -c '^start A Film.mkv resume=1' $(VIDEO_FE_PLAYER))" = 1
	grep -q '"cycle","pause"' $(VIDEO_FE_PLAYER)
	grep -q 'Subtitles: ' $(VIDEO_FE_PLAYER)
	test "$$(grep -c '^quit' $(VIDEO_FE_PLAYER))" = 3
	@echo "check-video: 4K is refused with the reason; a broken file gives a message; a film paused, then seen to its end starts again at once"
	$(VIDEO_FE) --script "wait:600 a wait:400 down a wait:500 expect:too_much_for_the_console_(H.265,_3840x2160) a wait:200 \
		down a wait:900 expect:could_not_be_played_(2) a wait:200 down a game:wait:900 game:film:a game:film:a game:film:up wait:600 \
		expect:list:movies a game:wait:900 game:film:up wait:600 expect:list:movies term"
	@! grep 'EXPECT FAILED' $(VIDEO_FE_LOG)
	@! grep '^start B 4K' $(VIDEO_FE_PLAYER)
	test "$$(grep -c '^start D Short.mp4 resume=0' $(VIDEO_FE_PLAYER))" = 2
	@echo "check-video: a TV plugged in during the film: it goes on there, from the same place"
	$(VIDEO_FE) --script "wait:600 a wait:400 up a game:wait:4500 game:film:b wait:600 expect:list:movies term"
	@! grep 'EXPECT FAILED' $(VIDEO_FE_LOG)
	grep -q '^start E TV.mp4 resume=0' $(VIDEO_FE_PLAYER)
	grep -q '^start E TV.mp4 resume=1' $(VIDEO_FE_PLAYER)
	@echo "check-video: OK"

.PHONY: check-video

-include $(BUILDDIR)/tests/test_video.d $(BUILDDIR)/video.d
