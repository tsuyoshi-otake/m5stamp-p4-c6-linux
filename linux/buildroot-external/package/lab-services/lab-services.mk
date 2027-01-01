# Dedicated M3-lab processes. The minimal startup code passes envp directly.
LAB_SERVICES_SITE = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/lab-services/src
LAB_SERVICES_SITE_METHOD = local
LAB_SERVICES_LICENSE = GPL-2.0-only
LAB_SERVICES_COMMON = $(BR2_EXTERNAL_STAMP_P4_PATH)/package/bootsyncd/src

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
endef

define LAB_SERVICES_INSTALL_TARGET_CMDS
	set -e; for name in init inetd syslogd udhcpc udhcpd lease-apply; do \
		$(INSTALL) -D -m 0755 "$(@D)/$$name" "$(TARGET_DIR)/usr/lib/board/$$name"; \
	done
endef

$(eval $(generic-package))
