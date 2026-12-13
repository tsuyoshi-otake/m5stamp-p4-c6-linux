# Short shared exclusion for publishing the boot image. The owner file is
# also checked by EXIT handlers that can run after a successful unlock.
LOCK="$RUN_DIR/.boot-edit.lock"
REQUEST="$RUN_DIR/.boot-request"
TOKEN=""
take_drive() {
	mkdir "$LOCK.guard" 2>/dev/null || return 1
	if [ -d "$LOCK" ]; then
		holder=""
		read -r holder rest < "$LOCK/pid" 2>/dev/null || holder=""
		case "$holder" in
			""|*[!0-9]*) rmdir "$LOCK.guard"; return 1 ;;
		esac
		if kill -0 "$holder" 2>/dev/null; then
			rmdir "$LOCK.guard"
			return 1
		fi
		rm -rf "$LOCK"
	fi
	if ! mkdir "$LOCK"; then rmdir "$LOCK.guard"; return 1; fi
	serial_n=$((${serial_n:-0} + 1))
	if ! echo "$$ $serial_n" > "$LOCK/pid"; then
		rm -rf "$LOCK"; rmdir "$LOCK.guard"; return 1
	fi
	TOKEN="$$ $serial_n"
	rmdir "$LOCK.guard"
}
drop_drive() {
	[ -n "$TOKEN" ] || return 0
	owner=""
	if read -r owner < "$LOCK/pid" && [ "$owner" = "$TOKEN" ]; then
		rm -rf "$LOCK" || rm -rf "$LOCK" || return 1
	fi
	TOKEN=""
}
generation() {
	GEN=0
	if [ -f "$RUN_DIR/.boot-generation" ]; then
		read -r GEN < "$RUN_DIR/.boot-generation" || return 1
	fi
	case "$GEN" in ""|*[!0-9]*) return 1 ;; esac
}
publish_image() {
	generation || return 1
	[ "$GEN" = "$origin_gen" ] && img_hash "$BOOT_IMG" && [ "$HASH" = "$origin_hash" ] || return 1
	NEXT=$((GEN + 1))
	echo "$NEXT" > "$RUN_DIR/.generation.$$" &&
		mv -f "$RUN_DIR/.generation.$$" "$RUN_DIR/.boot-generation" &&
		echo "$new" > "$RUN_DIR/.boot-wanted.$$" &&
		mv -f "$RUN_DIR/.boot-wanted.$$" "$RUN_DIR/.boot-wanted" &&
		echo "$NEXT" > "$REQUEST.$$" && chmod 644 "$REQUEST.$$" &&
		mv -f "$REQUEST.$$" "$REQUEST" || return 1
	# Wake the daemon even after an interrupted rename. It compares the
	# actual bytes with the requested hash before acknowledging this ID.
	mv -f "$1" "$BOOT_IMG"
}
save_result() {
	[ -f "$RUN_DIR/.boot-staged" ] && return 1
	if [ -e "$RUN_DIR/.bootsync-ready" ]; then
		[ -s "$RUN_DIR/.boot-ack" ] &&
			read -r ack hash 2>/dev/null < "$RUN_DIR/.boot-ack" &&
			[ "$ack $hash" = "$NEXT $new" ]
	else
		[ "$1" = "$new" ]
	fi
}
