# Keep Buildroot's selected programs, configuration and authentication.
# ssh is an alias, not an upstream program. Remove old multicall symlinks
# before installing standalone files into a reused target directory.
ifeq ($(BR2_PACKAGE_LAB_SERVICES):$(P4_SPLIT_SSH),y:1)
P4_DB_TOOLS = $(sort $(filter-out ssh,$(DROPBEAR_TARGET_BINS)))
DROPBEAR_MAKE = $(MAKE) MULTI=0 SCPPROGRESS=1 PROGRAMS="dropbear $(P4_DB_TOOLS)"

define DROPBEAR_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/dropbear $(TARGET_DIR)/usr/sbin/dropbear
	set -e; for f in $(P4_DB_TOOLS); do \
		rm -f $(TARGET_DIR)/usr/bin/$$f; \
		$(INSTALL) -D -m 0755 $(@D)/$$f $(TARGET_DIR)/usr/bin/$$f; \
	done
	rm -f $(TARGET_DIR)/usr/bin/ssh
	$(if $(filter dbclient,$(P4_DB_TOOLS)),ln -snf dbclient $(TARGET_DIR)/usr/bin/ssh)
	ln -snf /var/run/dropbear $(TARGET_DIR)/etc/dropbear
endef
endif
