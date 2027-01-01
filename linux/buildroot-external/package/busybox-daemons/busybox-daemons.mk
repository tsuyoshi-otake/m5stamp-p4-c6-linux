################################################################################
#
# busybox-daemons
#
################################################################################

BUSYBOX_DAEMONS_VERSION = $(BUSYBOX_VERSION)
BUSYBOX_DAEMONS_SITE = $(BUSYBOX_SITE)
BUSYBOX_DAEMONS_SOURCE = $(BUSYBOX_SOURCE)
BUSYBOX_DAEMONS_DL_SUBDIR = busybox
BUSYBOX_DAEMONS_LICENSE = GPL-2.0
BUSYBOX_DAEMONS_LICENSE_FILES = LICENSE
BUSYBOX_DAEMONS_DEPENDENCIES = busybox

# FEATURE_SYSLOG is hidden. In the combined build init and inetd selected
# it for all four applets. Keep it in the other two builds too, otherwise
# udhcpd accepts -S but LOGMODE_SYSLOG is zero and the logs disappear.
define BUSYBOX_DAEMONS_APPLY_BUSYBOX_PATCHES
	$(APPLY_PATCHES) $(@D) $(BUSYBOX_PKGDIR) \*.patch
	$(SED) '/^config FEATURE_SYSLOG$$/a\	default y if UDHCPD || SYSLOGD' $(@D)/Config.in
endef
BUSYBOX_DAEMONS_POST_PATCH_HOOKS += BUSYBOX_DAEMONS_APPLY_BUSYBOX_PATCHES

# Use one clean output tree per applet. Merge the shared settings and the
# applet's options after allnoconfig, then check what oldconfig retained.
define BUSYBOX_DAEMONS_BUILD_VARIANT
	mkdir -p $(@D)/out-$(1)
	$(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/out-$(1) allnoconfig
	cat $(BUSYBOX_DAEMONS_PKGDIR)/busybox-daemons.config \
		$(BUSYBOX_DAEMONS_PKGDIR)/$(1).config > $(@D)/out-$(1)/.requested
	cd $(@D)/out-$(1) && \
		sed -n 's/^\(# \)\{0,1\}\(CONFIG_[A-Z0-9_]*\)[= ].*/\2/p' .requested > .keys && \
		grep -v -w -F -f .keys .config > .config.base && \
		cat .config.base .requested > .config
	yes "" | $(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/out-$(1) oldconfig
	grep '^\(# \)\{0,1\}CONFIG_' $(@D)/out-$(1)/.requested | \
		while IFS= read -r line; do \
			grep -qxF -- "$$line" $(@D)/out-$(1)/.config || { \
				echo "busybox-$(1): oldconfig dropped: $$line" >&2; exit 1; }; \
		done
	# Separate goals avoid parallel sub-makes racing on bb_libtest.c with O=.
	$(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/out-$(1) busybox
	$(BUSYBOX_MAKE_ENV) $(MAKE) $(BUSYBOX_MAKE_OPTS) -C $(@D) O=$(@D)/out-$(1) busybox.links
	test "$$(cat $(@D)/out-$(1)/busybox.links)" = "/$(2)/$(1)" || { \
		echo "busybox-$(1): expected only /$(2)/$(1)" >&2; exit 1; }
endef

define BUSYBOX_DAEMONS_BUILD_CMDS
	$(call BUSYBOX_DAEMONS_BUILD_VARIANT,init,sbin)
	$(call BUSYBOX_DAEMONS_BUILD_VARIANT,inetd,usr/sbin)
	$(call BUSYBOX_DAEMONS_BUILD_VARIANT,syslogd,sbin)
	$(call BUSYBOX_DAEMONS_BUILD_VARIANT,udhcpd,usr/sbin)
endef

define BUSYBOX_DAEMONS_INSTALL_TARGET_CMDS
	for applet in init inetd syslogd udhcpd; do \
		$(INSTALL) -D -m 0755 $(@D)/out-$$applet/busybox \
			$(TARGET_DIR)/bin/busybox-$$applet || exit 1; \
	done
endef

$(eval $(generic-package))
