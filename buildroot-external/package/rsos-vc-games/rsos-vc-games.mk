################################################################################
#
# rsos-vc-games
#
################################################################################

# The RetroStone VC games (docs/vc-games.md): each game is a libretro core
# built from the RetroStone VC source (https://github.com/PaddleStroke/RetroStoneVC):
# the SDK and tools (MIT) plus the game (games/<game>/: code MIT, art, music,
# sound, levels and design CC BY-NC-SA 4.0). The package syncs a local
# checkout (BR2_PACKAGE_RSOS_VC_GAMES_SOURCE_DIR, by default ../RetroStoneVC
# next to the RetroStoneOS checkout; CI checks out the public repository,
# docs/ci.md). A developer can also point RSOS_VC_GAMES_OVERRIDE_SRCDIR at
# another tree in local.mk.
RSOS_VC_GAMES_VERSION = local
RSOS_VC_GAMES_SITE = $(call qstrip,$(BR2_PACKAGE_RSOS_VC_GAMES_SOURCE_DIR))
RSOS_VC_GAMES_SITE_METHOD = local
RSOS_VC_GAMES_LICENSE = \
	MIT (RetroStone VC SDK, tools and game code), \
	CC-BY-NC-SA-4.0 (RetroStone VC games: art, music, sound, levels, design), \
	MIT (libxmp-lite), MIT or Public Domain (stb), MIT (libretro.h), \
	OFL-1.1 (GNU Unifont glyphs)
RSOS_VC_GAMES_LICENSE_FILES = LICENSE-MIT LICENSE-CC-BY-NC-SA-4.0.txt THIRD_PARTY.md \
	games/common/fonts/LICENSE-unifont-OFL.txt \
	games/bombermole/LICENSE games/leadysquid/LICENSE \
	games/duckparade/LICENSE \
	games/blueberrytumble/LICENSE \
	games/beaverrush/LICENSE \
	games/pancaketower/LICENSE \
	games/pogomamie/LICENSE \
	games/biscuitbandit/LICENSE \
	games/crabcoconut/LICENSE \
	games/frogreach/LICENSE \
	games/hedgehoghills/LICENSE \
	games/molemarbles/LICENSE \
	games/motharound/LICENSE \
	games/mouseespresso/LICENSE \
	games/nuttybranch/LICENSE \
	games/otterrapids/LICENSE \
	games/penguinslalom/LICENSE \
	games/radishrascals/LICENSE \
	games/raccoonrecycler/LICENSE \
	games/snailswitch/LICENSE \
	games/spiderswing/LICENSE \
	games/unicornhop/LICENSE \
	games/cosmocorgi/LICENSE \
	games/fishyfeast/LICENSE \
	games/hamsterhavoc/LICENSE \
	games/caterpillarcrawl/LICENSE \
	games/geckogolf/LICENSE \
	games/gopherdig/LICENSE \
	games/jellyjam/LICENSE \
	games/kittykibble/LICENSE \
	games/ladybuglaps/LICENSE \
	games/llamadrama/LICENSE \
	games/sealshove/LICENSE \
	games/snowballsiege/LICENSE \
	games/goatgorge/LICENSE \
	games/lemurleap/LICENSE \
	games/pricklepatch/LICENSE \
	games/puffinplunge/LICENSE \
	games/sheepdogdash/LICENSE \
	games/walrusvolley/LICENSE \
	games/toucantempo/LICENSE \
	games/fireflylasso/LICENSE \
	games/pandaplates/LICENSE \
	games/meerkatfreeze/LICENSE \
	games/tortoiseshells/LICENSE \
	games/storkexpress/LICENSE \
	games/weaselagain/LICENSE \
	games/moosecurling/LICENSE \
	games/capybaraferry/LICENSE \
	games/magpieheist/LICENSE \
	games/moonlitsqueak/LICENSE \
	games/kangaroorounds/LICENSE \
	games/hippohose/LICENSE \
	games/pinballpond/LICENSE \
	games/antparade/LICENSE \
	games/elephantbreeze/LICENSE \
	games/ibexjump/LICENSE \
	games/hermitswap/LICENSE \
	games/tapirtrail/LICENSE \
	games/wingcase/LICENSE \
	games/mazeherd/LICENSE \
	games/towertoss/LICENSE \
	games/badgerjunction/LICENSE
# Not copied into the build directory: the developer's own builds, the
# deliverables, the image agent's art inbox (tens of MB, not used by the
# build: the games build with their committed art sets, e.g. Bomber Mole's
# games/bombermole/art-ai/) and the art previews.
RSOS_VC_GAMES_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS = \
	--exclude /build --exclude /dist --exclude /docs/art-preview \
	--exclude '/games/*/art/incoming' --exclude __pycache__ --exclude '*.srm'

# "make legal-info" saves the source. Buildroot's own archive of a local
# package copies the whole checkout, a developer's build/ and dist/ (host
# binaries, the SDL2 package) included: it is replaced by one made with the
# exclusions above, i.e. exactly what the build used.
RSOS_VC_GAMES_LEGAL_TMP = $(BUILD_DIR)/rsos-vc-games-legal-info
define RSOS_VC_GAMES_SAVE_SOURCE
	rm -rf $(RSOS_VC_GAMES_LEGAL_TMP)
	mkdir -p $(RSOS_VC_GAMES_LEGAL_TMP)/$(RSOS_VC_GAMES_BASENAME_RAW)
	rsync -a --chmod=u=rwX,go=rX $(RSOS_VC_GAMES_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS) $(RSYNC_VCS_EXCLUSIONS) \
		$(call qstrip,$(RSOS_VC_GAMES_OVERRIDE_SRCDIR))/ \
		$(RSOS_VC_GAMES_LEGAL_TMP)/$(RSOS_VC_GAMES_BASENAME_RAW)/
	tar -C $(RSOS_VC_GAMES_LEGAL_TMP) --sort=name --owner=0 --group=0 --numeric-owner \
		-cf - $(RSOS_VC_GAMES_BASENAME_RAW) | gzip -9n \
		> $(RSOS_VC_GAMES_REDIST_SOURCES_DIR)/$(RSOS_VC_GAMES_BASENAME_RAW).tar.gz
	rm -rf $(RSOS_VC_GAMES_LEGAL_TMP)
endef
RSOS_VC_GAMES_POST_LEGAL_INFO_HOOKS += RSOS_VC_GAMES_SAVE_SOURCE

RSOS_VC_GAMES_LIST = \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_BOMBERMOLE),bombermole) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_LEADYSQUID),leadysquid) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_DUCKPARADE),duckparade) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_BLUEBERRYTUMBLE),blueberrytumble) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_BEAVERRUSH),beaverrush) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_PANCAKETOWER),pancaketower) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_POGOMAMIE),pogomamie) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_BISCUITBANDIT),biscuitbandit) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_CRABCOCONUT),crabcoconut) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_FROGREACH),frogreach) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_HEDGEHOGHILLS),hedgehoghills) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MOLEMARBLES),molemarbles) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MOTHAROUND),motharound) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MOUSEESPRESSO),mouseespresso) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_NUTTYBRANCH),nuttybranch) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_OTTERRAPIDS),otterrapids) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_PENGUINSLALOM),penguinslalom) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_RADISHRASCALS),radishrascals) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_RACCOONRECYCLER),raccoonrecycler) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_SNAILSWITCH),snailswitch) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_SPIDERSWING),spiderswing) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_UNICORNHOP),unicornhop) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_COSMOCORGI),cosmocorgi) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_FISHYFEAST),fishyfeast) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_HAMSTERHAVOC),hamsterhavoc) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_CATERPILLARCRAWL),caterpillarcrawl) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_GECKOGOLF),geckogolf) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_GOPHERDIG),gopherdig) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_JELLYJAM),jellyjam) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_KITTYKIBBLE),kittykibble) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_LADYBUGLAPS),ladybuglaps) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_LLAMADRAMA),llamadrama) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_SEALSHOVE),sealshove) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_SNOWBALLSIEGE),snowballsiege) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_GOATGORGE),goatgorge) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_LEMURLEAP),lemurleap) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_PRICKLEPATCH),pricklepatch) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_PUFFINPLUNGE),puffinplunge) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_SHEEPDOGDASH),sheepdogdash) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_WALRUSVOLLEY),walrusvolley) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_TOUCANTEMPO),toucantempo) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_FIREFLYLASSO),fireflylasso) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_PANDAPLATES),pandaplates) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MEERKATFREEZE),meerkatfreeze) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_TORTOISESHELLS),tortoiseshells) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_STORKEXPRESS),storkexpress) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_WEASELAGAIN),weaselagain) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MOOSECURLING),moosecurling) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_CAPYBARAFERRY),capybaraferry) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MAGPIEHEIST),magpieheist) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MOONLITSQUEAK),moonlitsqueak) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_KANGAROOROUNDS),kangaroorounds) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_HIPPOHOSE),hippohose) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_PINBALLPOND),pinballpond) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_ANTPARADE),antparade) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_ELEPHANTBREEZE),elephantbreeze) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_IBEXJUMP),ibexjump) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_HERMITSWAP),hermitswap) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_TAPIRTRAIL),tapirtrail) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_WINGCASE),wingcase) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_MAZEHERD),mazeherd) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_TOWERTOSS),towertoss) \
	$(if $(BR2_PACKAGE_RSOS_VC_GAMES_BADGERJUNCTION),badgerjunction)
# The menu entry name (the game's name: the saves are named after it) and
# the picture of the game list (the title screen, 640x480).
RSOS_VC_GAMES_NAME_bombermole = Bomber Mole
RSOS_VC_GAMES_SHOT_bombermole = docs/screenshots/title.png
RSOS_VC_GAMES_NAME_leadysquid = Leady Squid
RSOS_VC_GAMES_SHOT_leadysquid = games/leadysquid/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_duckparade = Duck Parade
RSOS_VC_GAMES_SHOT_duckparade = games/duckparade/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_blueberrytumble = Blueberry Tumble
RSOS_VC_GAMES_SHOT_blueberrytumble = games/blueberrytumble/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_beaverrush = Beaver Rush
RSOS_VC_GAMES_SHOT_beaverrush = games/beaverrush/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_pancaketower = Pancake Tower
RSOS_VC_GAMES_SHOT_pancaketower = games/pancaketower/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_pogomamie = Pogo Mamie
RSOS_VC_GAMES_SHOT_pogomamie = games/pogomamie/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_biscuitbandit = Biscuit Bandit
RSOS_VC_GAMES_SHOT_biscuitbandit = games/biscuitbandit/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_crabcoconut = Crab Coconut
RSOS_VC_GAMES_SHOT_crabcoconut = games/crabcoconut/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_frogreach = Frog Reach
RSOS_VC_GAMES_SHOT_frogreach = games/frogreach/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_hedgehoghills = Hedgehog Hills
RSOS_VC_GAMES_SHOT_hedgehoghills = games/hedgehoghills/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_molemarbles = Mole Marbles
RSOS_VC_GAMES_SHOT_molemarbles = games/molemarbles/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_motharound = Moth Around
RSOS_VC_GAMES_SHOT_motharound = games/motharound/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_mouseespresso = Mouse Espresso
RSOS_VC_GAMES_SHOT_mouseespresso = games/mouseespresso/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_nuttybranch = Nutty Branch
RSOS_VC_GAMES_SHOT_nuttybranch = games/nuttybranch/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_otterrapids = Otter Rapids
RSOS_VC_GAMES_SHOT_otterrapids = games/otterrapids/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_penguinslalom = Penguin Slalom
RSOS_VC_GAMES_SHOT_penguinslalom = games/penguinslalom/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_radishrascals = Radish Rascals
RSOS_VC_GAMES_SHOT_radishrascals = games/radishrascals/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_raccoonrecycler = Raccoon Recycler
RSOS_VC_GAMES_SHOT_raccoonrecycler = games/raccoonrecycler/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_snailswitch = Snail Switch
RSOS_VC_GAMES_SHOT_snailswitch = games/snailswitch/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_spiderswing = Spider Swing
RSOS_VC_GAMES_SHOT_spiderswing = games/spiderswing/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_unicornhop = Unicorn Hop
RSOS_VC_GAMES_SHOT_unicornhop = games/unicornhop/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_cosmocorgi = Cosmo Corgi
RSOS_VC_GAMES_SHOT_cosmocorgi = games/cosmocorgi/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_fishyfeast = Fishy Feast
RSOS_VC_GAMES_SHOT_fishyfeast = games/fishyfeast/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_hamsterhavoc = Hamster Havoc
RSOS_VC_GAMES_SHOT_hamsterhavoc = games/hamsterhavoc/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_caterpillarcrawl = Caterpillar Crawl
RSOS_VC_GAMES_SHOT_caterpillarcrawl = games/caterpillarcrawl/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_geckogolf = Gecko Golf
RSOS_VC_GAMES_SHOT_geckogolf = games/geckogolf/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_gopherdig = Gopher Dig
RSOS_VC_GAMES_SHOT_gopherdig = games/gopherdig/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_jellyjam = Jelly Jam
RSOS_VC_GAMES_SHOT_jellyjam = games/jellyjam/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_kittykibble = Kitty Kibble
RSOS_VC_GAMES_SHOT_kittykibble = games/kittykibble/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_ladybuglaps = Ladybug Laps
RSOS_VC_GAMES_SHOT_ladybuglaps = games/ladybuglaps/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_llamadrama = Llama Drama
RSOS_VC_GAMES_SHOT_llamadrama = games/llamadrama/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_sealshove = Seal Shove
RSOS_VC_GAMES_SHOT_sealshove = games/sealshove/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_snowballsiege = Snowball Siege
RSOS_VC_GAMES_SHOT_snowballsiege = games/snowballsiege/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_goatgorge = Goat Gorge
RSOS_VC_GAMES_SHOT_goatgorge = games/goatgorge/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_lemurleap = Lemur Leap
RSOS_VC_GAMES_SHOT_lemurleap = games/lemurleap/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_pricklepatch = Prickle Patch
RSOS_VC_GAMES_SHOT_pricklepatch = games/pricklepatch/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_puffinplunge = Puffin Plunge
RSOS_VC_GAMES_SHOT_puffinplunge = games/puffinplunge/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_sheepdogdash = Sheepdog Dash
RSOS_VC_GAMES_SHOT_sheepdogdash = games/sheepdogdash/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_walrusvolley = Walrus Volley
RSOS_VC_GAMES_SHOT_walrusvolley = games/walrusvolley/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_toucantempo = Toucan Tempo
RSOS_VC_GAMES_SHOT_toucantempo = games/toucantempo/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_fireflylasso = Firefly Lasso
RSOS_VC_GAMES_SHOT_fireflylasso = games/fireflylasso/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_pandaplates = Panda Plates
RSOS_VC_GAMES_SHOT_pandaplates = games/pandaplates/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_meerkatfreeze = Meerkat Freeze
RSOS_VC_GAMES_SHOT_meerkatfreeze = games/meerkatfreeze/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_tortoiseshells = Tortoise Shells
RSOS_VC_GAMES_SHOT_tortoiseshells = games/tortoiseshells/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_storkexpress = Stork Softly
RSOS_VC_GAMES_SHOT_storkexpress = games/storkexpress/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_weaselagain = Weasel, Again
RSOS_VC_GAMES_SHOT_weaselagain = games/weaselagain/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_moosecurling = Moose Curling
RSOS_VC_GAMES_SHOT_moosecurling = games/moosecurling/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_capybaraferry = Capybara Ferry
RSOS_VC_GAMES_SHOT_capybaraferry = games/capybaraferry/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_magpieheist = Magpie Heist
RSOS_VC_GAMES_SHOT_magpieheist = games/magpieheist/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_moonlitsqueak = Moonlit Squeak
RSOS_VC_GAMES_SHOT_moonlitsqueak = games/moonlitsqueak/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_kangaroorounds = Kangaroo Rounds
RSOS_VC_GAMES_SHOT_kangaroorounds = games/kangaroorounds/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_hippohose = Hippo Hose
RSOS_VC_GAMES_SHOT_hippohose = games/hippohose/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_pinballpond = Pinball Pond
RSOS_VC_GAMES_SHOT_pinballpond = games/pinballpond/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_antparade = Crumb Parade
RSOS_VC_GAMES_SHOT_antparade = games/antparade/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_elephantbreeze = Elephant Breeze
RSOS_VC_GAMES_SHOT_elephantbreeze = games/elephantbreeze/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_ibexjump = Ibex Ski Jump
RSOS_VC_GAMES_SHOT_ibexjump = games/ibexjump/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_hermitswap = Hermit Swap
RSOS_VC_GAMES_SHOT_hermitswap = games/hermitswap/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_tapirtrail = Tapir Trail
RSOS_VC_GAMES_SHOT_tapirtrail = games/tapirtrail/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_wingcase = Wingcase
RSOS_VC_GAMES_SHOT_wingcase = games/wingcase/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_mazeherd = Bunny Bedlam
RSOS_VC_GAMES_SHOT_mazeherd = games/mazeherd/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_towertoss = Gibbon Gongs
RSOS_VC_GAMES_SHOT_towertoss = games/towertoss/docs/screenshots/title.png
RSOS_VC_GAMES_NAME_badgerjunction = Badger Junction
RSOS_VC_GAMES_SHOT_badgerjunction = games/badgerjunction/docs/screenshots/title.png

# The asset step (games/<game>/tools/build_assets.py) needs Pillow and NumPy,
# which Buildroot has no host package for: the build host's own python3
# (python3-pil, python3-numpy; install-deps.sh installs them for CI). Not the
# python3 of $(HOST_DIR), which the toolchain PATH would find first.
RSOS_VC_GAMES_PYTHON ?= /usr/bin/python3

# The source's commit, for the .ini files and the licence folder ("-dirty":
# local changes), taken from the original tree (the copy has no .git) by
# rsos-vc-commit: git, else the HEAD ref files (a worktree made on Windows,
# which WSL git cannot open), or RSOS_VC_COMMIT (make RSOS_VC_COMMIT=<sha>).
define RSOS_VC_GAMES_RECORD_COMMIT
	RSOS_VC_COMMIT='$(RSOS_VC_COMMIT)' sh $(RSOS_VC_GAMES_PKGDIR)/rsos-vc-commit \
		'$(call qstrip,$(SRCDIR))' > $(@D)/.rsos-vc-commit
	@echo "rsos-vc-games: RetroStone VC $$(cat $(@D)/.rsos-vc-commit) from $(call qstrip,$(SRCDIR))"
endef
RSOS_VC_GAMES_POST_RSYNC_HOOKS += RSOS_VC_GAMES_RECORD_COMMIT

# The RetroStone VC Makefile's "armhf" target is its cross build: the core
# for any target here, with Buildroot's compiler and flags (the wrapper adds
# the CPU flags: Cortex-A7 NEON on the RetroStone2, the right ARMv8 CPU on the
# 64-bit boards). ARM_FLAGS replaces its own Cortex-A7 default; the output is
# build/armhf/<game>_libretro.so whatever the architecture.
# No ART or CHAR_SIZE: the RetroStone VC defaults (Bomber Mole: the AI art of
# games/bombermole/art-ai/, 24-px characters, like the owner's Windows build).
RSOS_VC_GAMES_MAKE_OPTS = \
	ARM_CC="$(TARGET_CC)" \
	ARM_AR="$(TARGET_AR)" \
	ARM_FLAGS="$(TARGET_CFLAGS)" \
	PYTHON=$(RSOS_VC_GAMES_PYTHON)

define RSOS_VC_GAMES_BUILD_CMDS
	@$(RSOS_VC_GAMES_PYTHON) -c 'import PIL, numpy' 2>/dev/null || { \
		echo "rsos-vc-games: $(RSOS_VC_GAMES_PYTHON) with Pillow and NumPy is needed (apt install python3-pil python3-numpy)" >&2; \
		exit 1; }
	$(foreach g,$(RSOS_VC_GAMES_LIST),\
		$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) GAME=$(g) $(RSOS_VC_GAMES_MAKE_OPTS) \
			build/armhf/$(g)_libretro.so$(sep))
endef

RSOS_VC_GAMES_TARGET_GAMES = $(TARGET_DIR)/usr/share/rsos/games/retrostone
RSOS_VC_GAMES_TARGET_LICENSES = $(TARGET_DIR)/usr/share/rsos/licenses/retrostone-vc

# One game: the core, its .ini (with the commit), the menu entry (a stub:
# its extension picks the core, its name is the save name), the title screen.
define RSOS_VC_GAMES_INSTALL_GAME
	$(INSTALL) -D -m 0755 $(@D)/build/armhf/$(1)_libretro.so \
		$(TARGET_DIR)/usr/lib/libretro/$(1)_libretro.so
	mkdir -p $(TARGET_DIR)/usr/share/rsos/cores
	sed "s/^commit = .*/commit = $$(cat $(@D)/.rsos-vc-commit)/" $(RSOS_VC_GAMES_PKGDIR)/$(1).ini \
		> $(TARGET_DIR)/usr/share/rsos/cores/$(1).ini
	printf '%s\n' "RetroStone VC: $(RSOS_VC_GAMES_NAME_$(1)). The game is inside" \
		"/usr/lib/libretro/$(1)_libretro.so; this file is only its menu entry." \
		> "$(RSOS_VC_GAMES_TARGET_GAMES)/$(RSOS_VC_GAMES_NAME_$(1)).$(1)"
	$(INSTALL) -m 0644 $(@D)/$(RSOS_VC_GAMES_SHOT_$(1)) \
		"$(RSOS_VC_GAMES_TARGET_GAMES)/media/images/$(RSOS_VC_GAMES_NAME_$(1)).png"
	$(INSTALL) -D -m 0644 $(@D)/games/$(1)/LICENSE $(RSOS_VC_GAMES_TARGET_LICENSES)/$(1)/LICENSE
endef

# gamelist.xml lists every game; the menu drops an entry without its file
# (a game turned off in menuconfig).
define RSOS_VC_GAMES_INSTALL_TARGET_CMDS
	rm -rf $(RSOS_VC_GAMES_TARGET_GAMES) $(RSOS_VC_GAMES_TARGET_LICENSES)
	mkdir -p $(RSOS_VC_GAMES_TARGET_GAMES)/media/images $(RSOS_VC_GAMES_TARGET_LICENSES)
	$(INSTALL) -m 0644 $(RSOS_VC_GAMES_PKGDIR)/gamelist.xml $(RSOS_VC_GAMES_TARGET_GAMES)/gamelist.xml
	$(foreach g,$(RSOS_VC_GAMES_LIST),$(call RSOS_VC_GAMES_INSTALL_GAME,$(g))$(sep))
	$(INSTALL) -m 0644 $(@D)/LICENSE-MIT $(@D)/LICENSE-CC-BY-NC-SA-4.0.txt $(@D)/THIRD_PARTY.md \
		$(@D)/games/common/fonts/LICENSE-unifont-OFL.txt $(RSOS_VC_GAMES_TARGET_LICENSES)/
	cp $(@D)/.rsos-vc-commit $(RSOS_VC_GAMES_TARGET_LICENSES)/COMMIT
endef

$(eval $(generic-package))
