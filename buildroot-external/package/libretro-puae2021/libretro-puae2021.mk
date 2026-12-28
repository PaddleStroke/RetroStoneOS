################################################################################
#
# libretro-puae2021
#
################################################################################

# libretro/libretro-uae branch 2.6.1 ("PUAE 2021"), 2026-12-14. The master
# branch (PUAE 5) needs about twice the CPU: docs/cores.md, "Amiga". No
# submodules: zlib, 7zip, zstd and libchdr are in the tree.
LIBRETRO_PUAE2021_VERSION = 7cb57adb4b83f7d00c02c34f84a400afd4d0613e
LIBRETRO_PUAE2021_SITE = $(call github,libretro,libretro-uae,$(LIBRETRO_PUAE2021_VERSION))
# sources/src/aros.rom.c is the AROS kernel (a free Kickstart replacement).
LIBRETRO_PUAE2021_LICENSE = GPL-2.0 (UAE, libretro port), AROS Public License 1.1 (AROS ROM), Zlib (zlib), BSD-3-Clause (libchdr, zstd), Public Domain (7zip)
LIBRETRO_PUAE2021_LICENSE_FILES = COPYING

# WHDLoad is not free software and may not be sold without its author's
# permission. Upstream compiles its files into the core: they are deleted here
# and patch 0001 builds without them.
define LIBRETRO_PUAE2021_REMOVE_WHDLOAD
	rm -f $(@D)/retrodep/WHDLoad_files.zip.c $(@D)/retrodep/WHDLoad_prefs.gz.c
endef
LIBRETRO_PUAE2021_POST_PATCH_HOOKS += LIBRETRO_PUAE2021_REMOVE_WHDLOAD

# platform=unix everywhere: -O3, plain C, CPU flags from the toolchain
# wrapper. GIT_VERSION= keeps "git rev-parse" (of whatever tree the build
# directory is in) out of the version string.
LIBRETRO_PUAE2021_PLATFORM = $(call rsos-libretro-select,default=unix)

LIBRETRO_PUAE2021_MAKE_OPTS = \
	platform=$(LIBRETRO_PUAE2021_PLATFORM) \
	GIT_VERSION= \
	CC="$(TARGET_CC)" \
	CXX="$(TARGET_CXX)" \
	AR="$(TARGET_AR)"

define LIBRETRO_PUAE2021_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(TARGET_CONFIGURE_OPTS) \
		$(MAKE) -C $(@D) -f Makefile $(LIBRETRO_PUAE2021_MAKE_OPTS)
endef

define LIBRETRO_PUAE2021_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/puae2021_libretro.so \
		$(TARGET_DIR)/usr/lib/libretro/puae2021_libretro.so
	$(INSTALL) -D -m 0644 $(LIBRETRO_PUAE2021_PKGDIR)/puae2021.ini \
		$(TARGET_DIR)/usr/share/rsos/cores/puae2021.ini
endef

$(eval $(generic-package))
