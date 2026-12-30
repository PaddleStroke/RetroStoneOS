################################################################################
#
# ihslib - Steam's Remote Play protocol, for rsos-stream (docs/streaming.md)
#
################################################################################

# kxn's maintained continuation of mariotaku/ihslib. Its interface is not the
# original's: rsos-stream is written for (and was tested with) this commit.
IHSLIB_VERSION = b831ca1407ecfb85b340ab7c1dc28dfdc1513a4c
IHSLIB_SITE = https://github.com/kxn/ihslib.git
IHSLIB_SITE_METHOD = git
IHSLIB_LICENSE = LGPL-3.0, Apache-2.0 with LLVM-exception (outgoing_sort.c), BSD-2-Clause (protobuf-c)
IHSLIB_LICENSE_FILES = LICENSE src/session/LLVM-LICENSE.txt rsos/protobuf-c/LICENSE-protobuf-c.txt
IHSLIB_INSTALL_STAGING = YES
IHSLIB_DEPENDENCIES = mbedtls host-pkgconf

# rsos/: a frame for its CMake files, with protobuf-c's run-time part.
# Buildroot's protobuf-c package would build Google's protobuf compiler for the
# PC first, only to install that one file.
define IHSLIB_COPY_FRAME
	cp -r $(IHSLIB_PKGDIR)/rsos $(@D)/rsos
endef
IHSLIB_POST_EXTRACT_HOOKS += IHSLIB_COPY_FRAME
IHSLIB_SUBDIR = rsos

# no SDL: rsos-stream brings its own controllers
IHSLIB_CONF_OPTS = -DIHSLIB_HID_SDL=OFF

# it has no install rules of its own
define IHSLIB_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0755 $(@D)/rsos/ihslib/libihslib.so $(STAGING_DIR)/usr/lib/libihslib.so
	cp -a $(@D)/include/ihslib.h $(@D)/include/ihslib $(STAGING_DIR)/usr/include/
endef

define IHSLIB_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/rsos/ihslib/libihslib.so $(TARGET_DIR)/usr/lib/libihslib.so
endef

$(eval $(cmake-package))
