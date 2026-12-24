SOBRE_VERSION = 3.0
SOBRE_SITE = $(BR2_EXTERNAL_AINOL_PATH)/package/sobre/src
SOBRE_SITE_METHOD = local
SOBRE_LICENSE = GPL-3.0+
SOBRE_DEPENDENCIES = xlib_libX11 xlib_libXtst xlib_libXi cairo mesa3d host-pkgconf
define SOBRE_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu99 -O2 -Wall -Wno-format-truncation -I$(BR2_EXTERNAL_AINOL_PATH)/package/comum -o $(@D)/sobre $(@D)/sobre.c \
		$$($(PKG_CONFIG_HOST_BINARY) --cflags --libs cairo cairo-xlib x11) -lm $(TARGET_LDFLAGS)
	# 3.0 (23/12, A6): teste de GPU (EGL/GLES2, sai desmontando o GL) e teste automático da aba Testes
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu99 -O2 -Wall -o $(@D)/sobre-gpu $(@D)/sobre-gpu.c \
		$$($(PKG_CONFIG_HOST_BINARY) --cflags --libs egl glesv2 x11) -lm $(TARGET_LDFLAGS)
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu99 -O2 -Wall -Wno-format-truncation -I$(BR2_EXTERNAL_AINOL_PATH)/package/comum -o $(@D)/sobre-teste $(@D)/sobre-teste.c \
		$$($(PKG_CONFIG_HOST_BINARY) --cflags --libs cairo x11 xtst xi) -lm $(TARGET_LDFLAGS)
endef
define SOBRE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/sobre $(TARGET_DIR)/usr/bin/sobre
	$(INSTALL) -D -m 0755 $(@D)/sobre-gpu $(TARGET_DIR)/usr/bin/sobre-gpu
	$(INSTALL) -D -m 0755 $(@D)/sobre-teste $(TARGET_DIR)/usr/bin/sobre-teste
	# catálogos de tradução (15/12, docs/19-idiomas.md): idiomas/<código>.txt → /usr/share/estacao/idiomas/<código>/sobre.txt
	for f in $(BR2_EXTERNAL_AINOL_PATH)/package/sobre/idiomas/*.txt; do \
		$(INSTALL) -D -m 0644 $$f $(TARGET_DIR)/usr/share/estacao/idiomas/$$(basename $$f .txt)/sobre.txt || exit 1; \
	done
endef
$(eval $(generic-package))
