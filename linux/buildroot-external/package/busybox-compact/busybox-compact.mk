################################################################################
#
# busybox-compact
#
################################################################################

BUSYBOX_COMPACT_VERSION = $(BUSYBOX_VERSION)
BUSYBOX_COMPACT_SITE = $(BUSYBOX_SITE)
BUSYBOX_COMPACT_SOURCE = $(BUSYBOX_SOURCE)
BUSYBOX_COMPACT_DL_SUBDIR = busybox
BUSYBOX_COMPACT_LICENSE = GPL-2.0
BUSYBOX_COMPACT_LICENSE_FILES = LICENSE
BUSYBOX_COMPACT_DEPENDENCIES = busybox busybox-tools

define BUSYBOX_COMPACT_APPLY_BUSYBOX_PATCHES
	$(APPLY_PATCHES) $(@D) $(BUSYBOX_PKGDIR) \*.patch
endef
BUSYBOX_COMPACT_POST_PATCH_HOOKS += BUSYBOX_COMPACT_APPLY_BUSYBOX_PATCHES

# Keep the main and tools configurations separate (e.g. DESKTOP affects
# accepted arguments). Neither build needs a shell or a privileged applet.
define BUSYBOX_COMPACT_BUILD_VARIANT
	mkdir -p $(@D)/$(1)
	$(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/$(1) allnoconfig
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py configure $(1) $(@D)/$(1) $(2)
	yes "" | $(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/$(1) oldconfig
	$(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/$(1) busybox busybox.links
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py verify $(1) $(@D)/$(1) $(2)
endef

define BUSYBOX_COMPACT_BUILD_CMDS
	$(call BUSYBOX_COMPACT_BUILD_VARIANT,io,$(BUSYBOX_DIR))
	$(call BUSYBOX_COMPACT_BUILD_VARIANT,codec,$(BUSYBOX_TOOLS_DIR))
endef

define BUSYBOX_COMPACT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/io/busybox $(TARGET_DIR)/bin/busybox-io
	$(INSTALL) -D -m 0755 $(@D)/codec/busybox $(TARGET_DIR)/bin/busybox-codec
endef

# Repeat after any incremental install of the original BusyBox packages.
ifeq ($(BR2_PACKAGE_BUSYBOX_COMPACT),y)
define BUSYBOX_COMPACT_LINKS
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py link io $(BUSYBOX_COMPACT_DIR)/io $(TARGET_DIR)
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py link codec $(BUSYBOX_COMPACT_DIR)/codec $(TARGET_DIR)
endef
TARGET_FINALIZE_HOOKS += BUSYBOX_COMPACT_LINKS
endif

$(eval $(generic-package))
