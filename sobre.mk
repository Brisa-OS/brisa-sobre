SOBRE_VERSION = 1.0
SOBRE_SITE = $(BR2_EXTERNAL_AINOL_PATH)/package/sobre/src
SOBRE_SITE_METHOD = local
SOBRE_LICENSE = GPL-3.0+
SOBRE_DEPENDENCIES = xlib_libX11 cairo
define SOBRE_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu99 -O2 -Wall -I$(BR2_EXTERNAL_AINOL_PATH)/package/comum -o $(@D)/sobre $(@D)/sobre.c \
		$$($(PKG_CONFIG_HOST_BINARY) --cflags --libs cairo cairo-xlib x11) -lm $(TARGET_LDFLAGS)
endef
define SOBRE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/sobre $(TARGET_DIR)/usr/bin/sobre
endef
$(eval $(generic-package))
