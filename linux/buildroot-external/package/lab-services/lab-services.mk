# Dedicated M3-lab processes. The minimal startup code passes envp directly.
LAB_SERVICES_SITE = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/lab-services/src
LAB_SERVICES_SITE_METHOD = local
LAB_SERVICES_LICENSE = GPL-2.0-only
LAB_SERVICES_COMMON = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/bootsyncd/src

LAB_SERVICES_RESPAWN = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/respawn/src
LAB_SERVICES_CFG = -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Os \
	-ffunction-sections -fdata-sections -DM5_TAB5=0
# Leave Zbs off for images that also boot on pre-revision-3 P4 silicon.
M5CFG_ZBS ?= 0
S05_ZBS ?= 0
# Enable only on targets known to support Zbb.
SYSINFO_ZBB ?= 0

define LAB_SERVICES_BUILD_CMDS
	set -e; for name in init inetd syslogd udhcpc udhcpd; do \
		$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror \
			-DBOOTSYNC_RV32 -Os -fPIC -ffreestanding -fno-stack-protector \
			-msmall-data-limit=0 -mno-relax -mcmodel=medany -I$(LAB_SERVICES_COMMON) \
			$(TARGET_LDFLAGS) -nostdlib -o "$(@D)/$$name" \
			$(LAB_SERVICES_COMMON)/start.S "$(@D)/$$name.c" \
			-Wl,--start-group -lc -lgcc -Wl,--end-group; \
	done
	# The short-lived lease hook uses normal libc startup and environ.
	$(TARGET_CC) $(TARGET_CFLAGS) -D_GNU_SOURCE -std=gnu11 -Wall -Wextra -Werror -Os \
		$(TARGET_LDFLAGS) -o $(@D)/lease-apply $(@D)/lease-apply.c
	# sysinfo is a one-shot reader using direct Linux syscalls.
	$(TARGET_CC) $(TARGET_CFLAGS) $(LAB_SERVICES_CFG) -DM5_RV32 -DM5_NO_SPAWN \
		-DINFO_ZBB=$(SYSINFO_ZBB) -ffreestanding -fno-builtin -fno-stack-protector \
		-fno-pic -fno-pie -msmall-data-limit=0 -mno-relax -mcmodel=medany -fno-jump-tables \
		$(TARGET_LDFLAGS) -nostdlib -Wl,--gc-sections -o $(@D)/sysinfo-cli \
		$(LAB_SERVICES_RESPAWN)/respawn-start.S $(@D)/sysinfo/*.c -lgcc
	# Only the read path and dispatcher use raw syscalls and a 16 KiB stack.
	$(TARGET_CC) $(TARGET_CFLAGS) $(LAB_SERVICES_CFG) -DM5_RV32 -DCFG_RAW \
		-DCFG_ZBS=$(M5CFG_ZBS) -DM5_NO_SPAWN -ffreestanding -fno-builtin \
		-fno-stack-protector -fno-pic -fno-pie -msmall-data-limit=0 -mno-relax \
		-mcmodel=medany -fno-jump-tables -I$(LAB_SERVICES_RESPAWN)/m5sh \
		$(TARGET_LDFLAGS) -nostdlib -Wl,--gc-sections -o $(@D)/m5-config-cli \
		$(LAB_SERVICES_RESPAWN)/respawn-start.S $(LAB_SERVICES_RESPAWN)/m5sh/rv.c \
		$(@D)/m5-config/cli.c $(@D)/m5-config/config.c -lgcc
	$(TARGET_CC) $(TARGET_CFLAGS) $(LAB_SERVICES_CFG) $(TARGET_LDFLAGS) \
		-Wl,--gc-sections -o $(@D)/m5-config-write $(@D)/m5-config/config.c \
		$(@D)/m5-config/write*.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(LAB_SERVICES_CFG) $(TARGET_LDFLAGS) \
		-Wl,--gc-sections -o $(@D)/m5-config-menu $(@D)/m5-config/config.c \
		$(@D)/m5-config/menu*.c $(@D)/m5-config/ui*.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(LAB_SERVICES_CFG) -DS05_ZBS=$(S05_ZBS) \
		$(TARGET_LDFLAGS) -Wl,--gc-sections -o $(@D)/s05tmpfs $(@D)/s05/*.c
endef

define LAB_SERVICES_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 "$(@D)/sysinfo-cli" "$(TARGET_DIR)/usr/lib/board/sysinfo"
	set -e; for name in init inetd syslogd udhcpc udhcpd lease-apply \
		m5-config-cli m5-config-write m5-config-menu s05tmpfs; do \
		$(INSTALL) -D -m 0755 "$(@D)/$$name" "$(TARGET_DIR)/usr/lib/board/$$name"; \
	done
endef

$(eval $(generic-package))
