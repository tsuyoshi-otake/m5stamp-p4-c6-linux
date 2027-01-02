# Optional station/SoftAP profile. P2P and TDLS network settings need
# the full build. Do not change the TLS backend, roaming, SAE, PMF or AP.
ifeq ($(BR2_PACKAGE_LAB_SERVICES):$(P4_WPA_COMPACT),y:1)
define P4_WPA_LIMIT_FEATURES
	sed -i -E 's/^(CONFIG_(P2P|TDLS|CTRL_IFACE_DBUS_INTRO|MATCH_IFACE|DEBUG_FILE)=)/#\1/' $(WPA_SUPPLICANT_CONFIG)
	grep -qx CONFIG_AP=y $(WPA_SUPPLICANT_CONFIG)
	grep -qx CONFIG_CTRL_IFACE=y $(WPA_SUPPLICANT_CONFIG)
endef
WPA_SUPPLICANT_POST_CONFIGURE_HOOKS += P4_WPA_LIMIT_FEATURES
endif
