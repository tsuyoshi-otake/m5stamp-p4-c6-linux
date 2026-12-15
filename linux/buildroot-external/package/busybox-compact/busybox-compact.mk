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
	$(APPLY_PATCHES) $(@D) $(BUSYBOX_TOOLS_PKGDIR) 0001-timeout-pass-p-before-the-duration-on-nommu.patch
	$(APPLY_PATCHES) $(@D) $(BUSYBOX_PKGDIR) \*.patch
endef
BUSYBOX_COMPACT_POST_PATCH_HOOKS += BUSYBOX_COMPACT_APPLY_BUSYBOX_PATCHES

# Restrict nc to images which include the lab transfer tools. Keep the
# network code out of the image loaded by every cat, dd and checksum.
ifeq ($(BR2_PACKAGE_DROPBEAR_CLIENT),y)
define BUSYBOX_COMPACT_BUILD_NET
	$(call BUSYBOX_COMPACT_BUILD_VARIANT,net,$(BUSYBOX_DIR))
endef
define BUSYBOX_COMPACT_INSTALL_NET
	$(INSTALL) -D -m 0755 $(@D)/net/busybox $(TARGET_DIR)/bin/busybox-net
endef
define BUSYBOX_COMPACT_LINK_NET
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py link net $(BUSYBOX_COMPACT_DIR)/net $(TARGET_DIR)
endef
endif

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
	$(BUSYBOX_COMPACT_BUILD_NET)
endef

define BUSYBOX_COMPACT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/io/busybox $(TARGET_DIR)/bin/busybox-io
	$(INSTALL) -D -m 0755 $(@D)/codec/busybox $(TARGET_DIR)/bin/busybox-codec
	$(BUSYBOX_COMPACT_INSTALL_NET)
endef

# Repeat after any incremental install of the original BusyBox packages.
ifeq ($(BR2_PACKAGE_BUSYBOX_COMPACT),y)
define BUSYBOX_COMPACT_LINKS
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py link io $(BUSYBOX_COMPACT_DIR)/io $(TARGET_DIR)
	python3 $(BUSYBOX_COMPACT_PKGDIR)/compact.py link codec $(BUSYBOX_COMPACT_DIR)/codec $(TARGET_DIR)
	$(BUSYBOX_COMPACT_LINK_NET)
endef
TARGET_FINALIZE_HOOKS += BUSYBOX_COMPACT_LINKS
endif

$(eval $(generic-package))
