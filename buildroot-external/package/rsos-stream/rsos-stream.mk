################################################################################
#
# rsos-stream - the Steam section's program (docs/streaming.md)
#
################################################################################

RSOS_STREAM_VERSION = 1
RSOS_STREAM_SITE = $(BR2_EXTERNAL_RETROSTONE_PATH)/../frontend
RSOS_STREAM_SITE_METHOD = local
RSOS_STREAM_LICENSE = MIT
RSOS_STREAM_LICENSE_FILES = LICENSE
RSOS_STREAM_DEPENDENCIES = ihslib ffmpeg opus alsa-lib libdrm host-pkgconf

define RSOS_STREAM_COPY_PROJECT_LICENSE
	$(INSTALL) -m 0644 $(BR2_EXTERNAL_RETROSTONE_PATH)/../LICENSE $(@D)/LICENSE
endef
RSOS_STREAM_POST_RSYNC_HOOKS += RSOS_STREAM_COPY_PROJECT_LICENSE

define RSOS_STREAM_BUILD_CMDS
	rm -rf $(@D)/build
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) $(TARGET_CONFIGURE_OPTS) PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
		BUILDDIR=$(@D)/build rsos-stream
endef

define RSOS_STREAM_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build/rsos-stream $(TARGET_DIR)/usr/bin/rsos-stream
	$(INSTALL) -D -m 0755 $(RSOS_STREAM_PKGDIR)/rsos-steam $(TARGET_DIR)/usr/bin/rsos-steam
endef

$(eval $(generic-package))
