################################################################################
#
# z86-userspace
#
################################################################################

Z86_USERSPACE_VERSION = 1.0
Z86_USERSPACE_SITE = $(BR2_EXTERNAL_Z86_PATH)/../userspace
Z86_USERSPACE_SITE_METHOD = local
Z86_USERSPACE_LICENSE = MIT

define Z86_USERSPACE_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) CC="$(TARGET_CC)" \
		INCDIR="$(BR2_EXTERNAL_Z86_PATH)/../include" \
		CFLAGS="$(TARGET_CFLAGS) -Wall -Wextra" LDFLAGS="$(TARGET_LDFLAGS)" \
		z86-run z86-drm z86-dbg
endef

define Z86_USERSPACE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/z86-run $(TARGET_DIR)/usr/bin/z86-run
	$(INSTALL) -D -m 0755 $(@D)/z86-drm $(TARGET_DIR)/usr/bin/z86-drm
	$(INSTALL) -D -m 0755 $(@D)/z86-dbg $(TARGET_DIR)/usr/bin/z86-dbg
endef

$(eval $(generic-package))
