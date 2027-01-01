################################################################################
# Stamp-P4 daemon respawn helper
################################################################################

RESPAWN_SITE = \
	$(BR2_EXTERNAL_STAMP_P4_PATH)/package/respawn/src
RESPAWN_SITE_METHOD = local
RESPAWN_LICENSE = GPL-2.0-only

define RESPAWN_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		$(TARGET_LDFLAGS) -o $(@D)/respawn \
		$(@D)/respawn.c
	$(TARGET_CC) $(TARGET_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-DCONSOLE_RV32 -Os -ffreestanding -fno-builtin -fno-stack-protector \
		-fno-pic -fno-pie -msmall-data-limit=0 -mno-relax -mcmodel=medany \
		$(TARGET_LDFLAGS) -nostdlib -o $(@D)/console-wait \
		$(@D)/console-start.S $(@D)/console-wait.c
endef

define RESPAWN_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/respawn \
		$(TARGET_DIR)/usr/sbin/respawn
	$(INSTALL) -D -m 0755 $(@D)/console-wait \
		$(TARGET_DIR)/usr/sbin/console-wait
endef

$(eval $(generic-package))
