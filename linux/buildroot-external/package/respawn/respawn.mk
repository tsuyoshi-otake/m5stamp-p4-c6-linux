################################################################################
# Stamp-P4 daemon respawn helper
################################################################################

RESPAWN_SITE = \
	$(BR2_EXTERNAL_STAMP_P4_PATH)/package/respawn/src
RESPAWN_SITE_METHOD = local
RESPAWN_LICENSE = GPL-2.0-only

RESPAWN_CFLAGS = -std=gnu11 -Wall -Wextra -Werror -Os \
	-ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie \
	-msmall-data-limit=0 -mno-relax -mcmodel=medany

# 0 = scalar C, 2 = RV32IMAC, 1 = opt-in Zbs (P4 rev >= 3 only).
M5SH_BITS ?= 2

define RESPAWN_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(RESPAWN_CFLAGS) -DRESPAWN_RV32 \
		$(TARGET_LDFLAGS) -nostdlib -o $(@D)/respawn \
		$(@D)/respawn-start.S $(@D)/respawn.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(RESPAWN_CFLAGS) -DCONSOLE_RV32 \
		$(TARGET_LDFLAGS) -nostdlib -o $(@D)/console-wait \
		$(@D)/console-start.S $(@D)/console-wait.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(RESPAWN_CFLAGS) -DM5_RV32 \
		-DSH_P4_BITS=$(M5SH_BITS) $(TARGET_LDFLAGS) -nostdlib \
		-o $(@D)/m5sh-bin $(@D)/respawn-start.S $(@D)/m5sh/*.c -lgcc
endef

define RESPAWN_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/respawn \
		$(TARGET_DIR)/usr/sbin/respawn
	$(INSTALL) -D -m 0755 $(@D)/console-wait \
		$(TARGET_DIR)/usr/sbin/console-wait
	$(INSTALL) -D -m 0755 $(@D)/m5sh-bin \
		$(TARGET_DIR)/usr/bin/m5sh
endef

$(eval $(generic-package))
