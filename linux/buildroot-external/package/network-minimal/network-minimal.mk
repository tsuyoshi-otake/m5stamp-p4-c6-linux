# Non-lab network profile. Keep the module-loader checks identical to the
# interactive image except for the deliberate strict NET_MINIMAL policy.
NETWORK_MINIMAL_SITE = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/network-minimal/src
NETWORK_MINIMAL_SITE_METHOD = local
NETWORK_MINIMAL_LICENSE = GPL-2.0-only
NETWORK_MINIMAL_NET = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/bootsyncd/src/net
NETWORK_MINIMAL_DEPENDENCIES = busybox $(if $(BR2_PACKAGE_IFUPDOWN_SCRIPTS),ifupdown-scripts)

define NETWORK_MINIMAL_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Os -std=gnu11 -D_GNU_SOURCE -DNET_MINIMAL \
		-Wall -Wextra -Werror -I$(NETWORK_MINIMAL_NET) $(TARGET_LDFLAGS) \
		-o $(@D)/S40network $(@D)/minimal.c $(NETWORK_MINIMAL_NET)/boot.c \
		$(NETWORK_MINIMAL_NET)/io.c
	set -e; for tool in "$(HOST_DIR)"/bin/*-flthdr; do \
		[ -x "$$tool" ] || continue; \
		"$$tool" -s 16384 "$(@D)/S40network"; \
		"$$tool" "$(@D)/S40network" | grep -q "Stack Size:[[:space:]]*0x4000"; \
		exit 0; \
	done; echo "network-minimal: flthdr not found" >&2; exit 1
endef

define NETWORK_MINIMAL_INSTALL_TARGET_CMDS
	rm -f $(TARGET_DIR)/etc/init.d/S40network
	$(INSTALL) -D -m 0755 $(@D)/S40network $(TARGET_DIR)/etc/init.d/S40network
endef

$(eval $(generic-package))
