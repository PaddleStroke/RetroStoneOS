################################################################################
#
# rsos-video - the player of the Movies section (docs/movies.md)
#
################################################################################

RSOS_VIDEO_VERSION = 1
RSOS_VIDEO_SITE = $(BR2_EXTERNAL_RETROSTONE_PATH)/package/rsos-video
RSOS_VIDEO_SITE_METHOD = local
RSOS_VIDEO_LICENSE = MIT
RSOS_VIDEO_DEPENDENCIES = mpv ffmpeg

define RSOS_VIDEO_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/rsos-video $(TARGET_DIR)/usr/bin/rsos-video
endef

$(eval $(generic-package))
