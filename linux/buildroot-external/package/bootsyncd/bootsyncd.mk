# Idle supervisor. The overlay retains /usr/sbin/bootsyncd as the entry
# point and transactional worker for upgrades and standalone debugging.
BOOTSYNCD_SITE = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/bootsyncd/src
BOOTSYNCD_SITE_METHOD = local
BOOTSYNCD_LICENSE = GPL-2.0-only

# Opt in only for boards with verified Zbb support.
BOOTSYNC_ZBB ?= 0
# Set to 0 to compare the original BusyBox one-shot client.
NTP_NATIVE ?= 1

define BOOTSYNCD_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Os \
		$(TARGET_LDFLAGS) -o $(@D)/ntp-once $(@D)/ntp-once.c
	$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror \
		-DBOOTSYNC_RV32 -DBOOTSYNC_ZBB=$(BOOTSYNC_ZBB) -Os -fPIC -ffreestanding -fno-stack-protector \
		-msmall-data-limit=0 -mno-relax -mcmodel=medany \
		$(TARGET_LDFLAGS) -nostdlib -o $(@D)/bootsyncd $(@D)/start.S \
		$(@D)/bootsyncd.c $(@D)/network.c -Wl,--start-group -lc -lgcc -Wl,--end-group
	$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror \
		-DBOOTSYNC_RV32 -Os -fPIC -ffreestanding -fno-stack-protector \
		-msmall-data-limit=0 -mno-relax -mcmodel=medany \
		$(TARGET_LDFLAGS) -nostdlib -o $(@D)/c6-recover $(@D)/start.S \
		$(@D)/c6-recover.c $(@D)/c6-rebind.c $(@D)/net/gpio.c -Wl,--start-group -lc -lgcc -Wl,--end-group
	$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Os \
		-DNTP_NATIVE=$(NTP_NATIVE) $(TARGET_LDFLAGS) -o $(@D)/network-init $(@D)/net/*.c $(@D)/c6-rebind.c
	$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror \
		$(TARGET_LDFLAGS) -o $(@D)/link-txpower $(@D)/txpower.c
endef

define BOOTSYNCD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/ntp-once $(TARGET_DIR)/usr/lib/board/ntp-once
	$(INSTALL) -D -m 0755 $(@D)/network-init $(TARGET_DIR)/usr/lib/board/network-init
	$(INSTALL) -D -m 0755 $(@D)/bootsyncd $(TARGET_DIR)/usr/lib/board/bootsyncd
	$(INSTALL) -D -m 0755 $(@D)/c6-recover $(TARGET_DIR)/usr/lib/board/c6-recover
	$(INSTALL) -D -m 0755 $(@D)/link-txpower $(TARGET_DIR)/usr/lib/board/link-txpower
endef

$(eval $(generic-package))
