# Validation, image editing and persistence. Sourced once on first write.
[ -r "$_lib/boot-lock.sh" ] || return 1
. "$_lib/boot-lock.sh" || return 1

# ---------------------------------------------------------- validation ----

bad() { VALIDATE_MSG=$1; return 1; }
VALIDATE_MSG=""

# Leading or trailing blanks are a lock-out for secrets: conf_get
# strips them on read, so the stored value would differ from what was
# typed.  Reject before they reach a file.
no_edge_blank() {
	case "$1" in
		" "*|"	"*|*" "|*"	")
			bad "value must not start or end with a blank"
			return 1 ;;
	esac
	return 0
}

validate() { # $1 key, $2 value
	k=$1; v=$2
	case "$k" in
		hostname)
			[ "${#v}" -le 32 ] || { bad "hostname is at most 32 characters"; return 1; }
			case "$v" in
				""|*[!A-Za-z0-9-]*|-*|*-)
					bad "hostname is letters, digits and dashes (no edge dashes)" ;;
				*) return 0 ;;
			esac ;;
		wifi_ap_prefix)
			case "$v" in 24|27) return 0 ;; esac
			bad "wifi_ap_prefix is 24 or 27" ;;
		wifi_mode)
			case "$v" in ap|sta) return 0 ;; esac
			bad "wifi_mode is ap or sta" ;;
		wifi_ssid)
			no_edge_blank "$v" || return 1
			[ -n "$v" ] || { bad "empty SSID (set wifi_ssid \"\" returns to wpa_supplicant.conf)"; return 1; }
			[ "${#v}" -le 32 ] || { bad "SSID is at most 32 bytes"; return 1; }
			case "$v" in
				*\"*|*\\*) bad "wifi_ssid must not contain \" or \\" ;;
				*) return 0 ;;
			esac ;;
		wifi_psk)
			no_edge_blank "$v" || return 1
			[ "${#v}" -ge 8 ] || { bad "passphrase is 8-63 characters"; return 1; }
			[ "${#v}" -le 63 ] || { bad "passphrase is 8-63 characters"; return 1; }
			case "$v" in
				*\"*|*\\*) bad "wifi_psk must not contain \" or \\" ;;
				*) return 0 ;;
			esac ;;
		wifi_pmf|debug|watchdog|ext5v_en|ext_ant_en)
			case "$v" in 0|1) return 0 ;; esac
			bad "$k is 0 or 1" ;;
		channel)
			case "$v" in
				[1-9]|1[0-3]) return 0 ;;
				*) bad "channel is 1-13" ;;
			esac ;;
		brightness)
			case "$v" in
				[5-9]|[1-9][0-9]|100) return 0 ;;
				*) bad "brightness is 5-100 (percent)" ;;
			esac ;;
		text_color)
			textcolor_seq "$v" && return 0
			bad "text_color is one of: $TEXTCOLOR_NAMES" ;;
		country)
			case "$v" in
				[A-Za-z][A-Za-z]) return 0 ;;
				*) bad "country is a two-letter code (e.g. JP)" ;;
			esac ;;
		wifi_txpower)
			case "$v" in
				auto|[8-9]|1[0-9]|20) return 0 ;;
				*) bad "wifi_txpower is 8-20 (dBm) or auto" ;;
			esac ;;
		ntp_server)
			[ "$v" = none ] && return 0
			case "$v" in
				*[!A-Za-z0-9._:-]*) bad "ntp_server is a host name or IP, or none" ;;
				*) return 0 ;;
			esac ;;
		sdio_mhz)
			case "$v" in 1|2|5|10|20|40) return 0 ;; esac
			bad "sdio_mhz is 1, 2, 5, 10, 20 or 40" ;;
		ssh_password_auth|deepsleep|auto_reboot|autorun_restart)
			case "$v" in yes|no) return 0 ;; esac
			bad "$k is yes or no" ;;
		autorun)
			case "$v" in
				off|no|0) return 0 ;;
				*[!A-Za-z0-9._-]*) bad "autorun is off or a file name" ;;
				*) return 0 ;;
			esac ;;
		lp_core)
			case "$v" in always|sleep|off) return 0 ;; esac
			bad "lp_core is always, sleep or off" ;;
		lp_program)
			case "$v" in
				*[!A-Za-z0-9._-]*) bad "lp_program is a file name on the drive" ;;
				*) return 0 ;;
			esac ;;
		camera)
			case "$v" in on|off) return 0 ;; esac
			bad "camera is on or off" ;;
		charger)
			case "$v" in auto|on|off) return 0 ;; esac
			bad "charger is auto, on or off" ;;
		lp_period)
			# Mirror S05tmpfs exactly: "0, 500ms, 1s, 1m ... up to 1h"
			# (1-9 digits + ms|s|m|h, or bare seconds; <= 3600000 ms).
			n=${v%%[!0-9]*}; u=${v#"$n"}
			case "$n" in ''|??????????*) bad "lp_period looks like 1s or 500ms"; return 1 ;; esac
			# The input is decimal, including strings such as 010s.  ash
			# arithmetic otherwise treats the leading zero as an octal prefix.
			while [ "${n#0}" != "$n" ] && [ "${#n}" -gt 1 ]; do n=${n#0}; done
			case "$u" in
				ms) ms=$n ;;
				''|s) ms=$((n * 1000)) ;;
				m) ms=$((n * 60000)) ;;
				h) ms=$((n * 3600000)) ;;
				*) bad "lp_period unit is ms, s, m or h"; return 1 ;;
			esac
			[ "$ms" -le 3600000 ] || { bad "lp_period is at most 1h"; return 1; }
			return 0 ;;
		password|root_password)
			no_edge_blank "$v" || return 1
			[ "${#v}" -ge 8 ] || { bad "password is 8-64 characters"; return 1; }
			[ "${#v}" -le 64 ] || { bad "password is 8-64 characters"; return 1; }
			case "$v" in
				*:*|*"$CR"*|*"$NL"*) bad "password must not contain : or a line break" ;;
				*) return 0 ;;
			esac ;;
		authorized_keys|root_authorized_keys)
			case "$v" in
				ssh-rsa\ *|ssh-dss\ *|ssh-ed25519\ *|ecdsa-*\ *|sk-*) return 0 ;;
				*) bad "not an SSH public key line (ssh-ed25519 AAAA...)" ;;
			esac ;;
		*) bad "unknown key" ;;
	esac
	# A "bad" in any arm set the message; success paths returned 0 above.
	return 1
}

# -------------------------------------------------------- key editing ----
# These run inside the mounted working copy ($MNT).  The first valid
# definition wins when reading, so an edit keeps that definition and
# removes later duplicates.  Comments, order, CRLF on other lines and
# indentation are copied through unchanged.

# Remove every line that sets $2 in file $1 (builtins only), so a stale
# duplicate cannot revive a setting after its effective definition is gone.
editor_del() {
	{
		_edit_n=0
		while IFS= read -r _l || [ -n "$_l" ]; do
			_edit_n=$((_edit_n + 1))
			is_key_line "$_l" "$2" "$_edit_n" || printf '%s\n' "$_l"
		done
	} < "$1" > "$1.new" || { rm -f "$1.new"; return 1; }
	mv -f "$1.new" "$1"
}

# Set $2=$3 in file $1: replace the first existing line in place
# (keeping its leading blanks), or append at the end when absent.
editor_set() {
	_s_done=0
	{
		_edit_n=0
		while IFS= read -r _l || [ -n "$_l" ]; do
			_edit_n=$((_edit_n + 1))
			if is_key_line "$_l" "$2" "$_edit_n"; then
				[ "$_s_done" -eq 0 ] || continue
				_bom=""
				case "$_l" in "$BOM"*) _bom=$BOM; _l=${_l#"$BOM"} ;; esac
				# the leading blanks of the original line
				_kk=${_l%%=*}
				while :; do
					case "$_kk" in
						*" "|*"	") _kk=${_kk%?} ;;
						*) break ;;
					esac
				done
				_indent=${_kk%"$2"}
				case "$_l" in
					*"$CR") _eol=$CR ;;   # keep a CRLF line ending
					*) _eol="" ;;
				esac
				printf '%s%s%s\n' "$_bom$_indent$2=$3" "$_eol"
				_s_done=1
			else
				printf '%s\n' "$_l"
			fi
		done
		# || : the last [ -eq 0 ] must not decide the group's exit status.
		[ "$_s_done" -eq 1 ] || printf '%s\n' "$2=$3"
	} < "$1" > "$1.new" || { rm -f "$1.new"; return 1; }
	mv -f "$1.new" "$1"
}

# Apply one validated edit inside the mounted image.  $1 key, $2 value,
# $3 = set|del.
apply_edit() {
	key_file "$1"; f=$MNT/$KF
	case "$1" in
		authorized_keys|root_authorized_keys)
			if [ "$3" = del ]; then
				rm -f "$f"
			else
				printf '%s\n' "$2" >> "$f"
			fi ;;
		*)
			if [ "$3" = del ]; then
				editor_del "$f" "$1"
			else
				editor_set "$f" "$1" "$2"
			fi ;;
	esac
}

# --------------------------------------------------------- the save ----

# Replace the command substitution's hush with the applet so both do
# not stay resident during the save on NOMMU. Keep the applet's status.
img_hash() {
	HASH=""
	_line=$(exec md5sum "$1" 2>/dev/null)
	_rc=$?
	case $_rc in 126|127|139) return 4 ;; esac
	[ "$_rc" -eq 0 ] || return 1
	HASH=${_line%% *}
	[ -n "$HASH" ]
}

lun_file() { # -> LF
	for LF in "$UDC_ROOT"/*/device/udc/*/gadget/lun*/file; do
		[ -f "$LF" ] && return 0
	done
	LF=""; return 1
}

# _drive_clean: drive_write's own resources only.  It runs on every
# save, mid-session, so it must NOT touch traps, the palette, or the
# tty -- those belong to the session teardown below.
_drive_clean() {
	umount "$MNT" 2>/dev/null
	rm -rf "$MNT" "$WORK_IMG"
	drop_drive
	if [ "$reserved" = 1 ]; then
		rm -f "$RUN_DIR/.boot-reserve/ready" "$RUN_DIR/.boot-reserve/error" "$RUN_DIR/.boot-reserve/pid"
		rmdir "$RUN_DIR/.boot-reserve"
		reserved=""
	fi
}
drive_available() {
	if lun_file; then
		_b=""
		# An ejected sysfs attribute returns zero bytes but stat reports
		# a page. Preserve a real read error rather than testing its size.
		_b=$(exec cat "$LF" 2>/dev/null) || return 1
		[ -z "$_b" ]
	else
		for _u in "$UDC_ROOT"/*; do [ ! -e "$_u" ] || return 1; done
	fi
}
reserve_drive() {
	lun_file || { drive_available; return; }
	[ -f "$RUN_DIR/.bootsync-ready" ] || { drive_available; return; }
	mkdir "$RUN_DIR/.boot-reserve" || return 1
	reserved=1
	echo "$$" > "$RUN_DIR/.boot-reserve/pid" || return 1
	# A bound gadget keeps an open backing file even without a USB
	# cable. Only request a normal unload while physically detached.
	# The kernel still enforces medium-removal protection. Wait for
	# bootsyncd to import and grant the reservation on either path.
	state=""
	for controller in "$UDC_ROOT"/*; do
		[ -r "$controller/state" ] || continue
		read -r state < "$controller/state" || state=""
		break
	done
	if [ "$state" = "not attached" ] &&
		_b=$(exec cat "$LF") && [ "$_b" = "$BOOT_IMG" ]; then
		read -r state < "$controller/state" &&
			[ "$state" = "not attached" ] &&
			printf '\n' > "$LF" || return 1
	else
		echo "m5-config: safely eject the drive on the PC to continue" >&2
	fi
	_wait=0
	while [ "$_wait" -lt 30 ]; do
		[ ! -f "$RUN_DIR/.boot-reserve/error" ] || return 1
		[ -f "$RUN_DIR/.boot-reserve/ready" ] && drive_available && return 0
		_nap 5 || sleep 1 || return 1
		_wait=$((_wait + 1))
	done
	return 1
}
# _x CMD...: one of drive_write's external steps.  A denied exec
# (126/127/139 -- the same low-memory wall the menu survives) becomes
# rc 4 so the caller can say "busy" instead of a misleading
# no-space/corrupt-image reason (#42).
_x() {
	"$@"
	_rc=$?
	case $_rc in 126|127|139) return 4 ;; esac
	return $_rc
}

# _apply_count -> AC: saves dealt with so far ("" before the first).
_apply_count() {
	AC=""
	# The writers truncate the counter before writing its next line.
	# An empty or incomplete read is not a completion notification.
	if [ -f "$APPLY_DONE" ] && read -r AC < "$APPLY_DONE" 2>/dev/null; then
		case "$AC" in *[!0-9]*) AC="" ;; esac
	else
		AC=""
	fi
	return 0
}

# Report the result written atomically by S40network for the save generation
# that just completed. A stale, partial, or malformed record is deliberately
# not a success: the config may be saved even when a live regulatory change
# still needs a reboot or could not be confirmed by the driver.
_country_apply_report() { # $1 expected generation
	[ "${APPLY_KEY:-}" = country ] || return 0
	_country_file="$RUN_DIR/.netapply.country"
	[ -r "$_country_file" ] || {
		echo "m5-config: country saved; live application result is awaiting confirmation" >&2
		return 0
	}
	_c_gen=""; _c_state=""; _c_requested=""; _c_applied=""
	while IFS= read -r _c_line || [ -n "$_c_line" ]; do
		case "$_c_line" in
			generation=*) [ -z "$_c_gen" ] && _c_gen=${_c_line#generation=} ;;
			state=*) [ -z "$_c_state" ] && _c_state=${_c_line#state=} ;;
			requested=*) [ -z "$_c_requested" ] && _c_requested=${_c_line#requested=} ;;
			applied=*) [ -z "$_c_applied" ] && _c_applied=${_c_line#applied=} ;;
		esac
	done < "$_country_file"
	case "$_c_gen" in ''|*[!0-9]*) _c_gen="" ;; esac
	if [ "$_c_gen" != "$1" ]; then
		echo "m5-config: country saved; live application result is awaiting confirmation" >&2
		return 0
	fi
	case "$_c_state" in
		applied)
			echo "m5-config: country applied: requested $_c_requested, driver reports $_c_applied" >&2 ;;
		restart-required)
			echo "m5-config: country saved; reboot required to confirm: requested $_c_requested, driver reports $_c_applied" >&2 ;;
		failed)
			echo "m5-config: country saved; live application failed: requested $_c_requested, driver reports $_c_applied" >&2 ;;
		*)
			echo "m5-config: country saved; live application result is awaiting confirmation" >&2 ;;
	esac
}

# _uptime -> UP: whole seconds since boot, "" where /proc is not there.
_uptime() {
	UP=""
	[ -r /proc/uptime ] && read -r UP _r < /proc/uptime 2>/dev/null
	UP=${UP%%.*}
	case "$UP" in *[!0-9]*) UP="" ;; esac
}

# _apply_wait: "set" on the command line returns when the change is live,
# not when it is saved.  After the save bootsyncd publishes the files and
# hands the changed keys to S40network, and while that runs the next
# 480 KB program is the one the kernel turns away: our own cleanup, then
# whatever the caller runs next ("Segmentation fault" on the console).
# The count in APPLY_DONE moves when that work is over -- S40network moves
# it at the end of an apply, bootsyncd when there was nothing to apply.
# Builtins only: a sleep here would be one more program in the way
# (usleep is not one -- see _nap).
#
# The menu does not wait: it stays up and starts nothing by itself.
_apply_wait() {
	if [ "$_AWAIT" != 1 ] || [ "$APPLY_WAIT" -le 0 ]; then
		if [ "${APPLY_KEY:-}" = country ]; then
			echo "m5-config: country saved; awaiting driver confirmation" >&2
		fi
		return 0
	fi
	_uptime
	_aw0=$UP
	[ -n "$_aw0" ] || return 0
	while :; do
		_apply_count
		if [ -n "$AC" ] && [ "$AC" != "$_ac0" ]; then
			# The one that counted is on its way out; let it go.
			_nap 1 || {
				_sp=0
				while [ "$_sp" -lt 600 ]; do _sp=$((_sp + 1)); done
			}
			_country_apply_report "$AC"
			return 0
		fi
		_nap 1 || :
		_uptime
		[ -n "$UP" ] && [ $((UP - _aw0)) -lt "$APPLY_WAIT" ] || break
	done
	if [ "${APPLY_KEY:-}" = country ]; then
		echo "m5-config: country saved; live application result is awaiting confirmation" >&2
	else
		echo "m5-config: saved; the change is still being applied" >&2
	fi
}

# drive_write KEY VALUE set|del -- edit a key=value file in the image.
# drive_put SRC NAME            -- copy SRC into the image as NAME
#                                  (binary files like ble-bonds.dat).
# Both share _drive_save: working copy -> loop mount -> edit step ->
# swap -> eject -> bootsyncd wait.  The edit step runs inside this
# shell, one applet exec at a time -- that is what keeps a save
# affordable while the menu holds most of the user pool (#44).
drive_write() { _drive_save apply_edit "$@"; }
_file_put()   { _x cp -f "$1" "$MNT/$2"; }

# _drive_save EDITFN ARGS...: the shared save path.  Prints one result
# line; rc 0 saved/no-change, 1 failed/rejected, 2 nosave, 3 unconfirmed.
_drive_save() {
	if [ -f "$NOSAVE_MARK" ]; then
		_reason=""
		read -r _reason < "$NOSAVE_MARK" 2>/dev/null || true
		echo "m5-config: not saved: ${_reason:-kernel could not read the boot image}" >&2
		return 2
	fi
	_uid=""
	while read -r _k _u _r; do
		[ "$_k" = Uid: ] && { _uid=$_u; break; }
	done < /proc/self/status 2>/dev/null
	# Refuse only a uid we can read and know is not root; a platform
	# without /proc/self/status cannot check at all, and host tests run
	# with M5CFG_ASSUME_ROOT=1.
	if [ -z "${M5CFG_ASSUME_ROOT:-}" ] && [ -n "$_uid" ] && [ "$_uid" != 0 ]; then
		echo "m5-config: only root can change the boot drive" >&2
		return 1
	fi
	[ -f "$BOOT_IMG" ] || { echo "m5-config: $BOOT_IMG is missing" >&2; return 1; }

	trap _cleanup EXIT
	trap '_cleanup; exit 130' HUP INT TERM
	if ! reserve_drive || ! take_drive || ! drive_available || ! generation || ! img_hash "$BOOT_IMG"; then
		echo "m5-config: drive busy; safely eject the USB drive first" >&2
		_drive_clean; return 1
	fi
	origin_gen=$GEN
	origin_hash=$HASH
	_x mkdir -p "$MNT" 2>/dev/null || {
		[ "$?" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2
		_drive_clean; return 1; }
	_x cp -f "$BOOT_IMG" "$WORK_IMG" 2>/dev/null || {
		[ "$?" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2 ||
			echo "m5-config: no room in $PUB_DIR for a working copy" >&2
		_drive_clean; return 1; }
	_x mount -t vfat -o "loop,rw,noatime,umask=0077" "$WORK_IMG" "$MNT" 2>/dev/null || {
		[ "$?" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2 ||
			echo "m5-config: the boot image is not a mountable FAT volume" >&2
		_drive_clean; return 1; }

	rc=0
	"$@" || rc=$?
	sync
	_x umount "$MNT" 2>/dev/null || {
		[ "$?" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2 ||
			echo "m5-config: could not unmount the working copy; nothing was changed" >&2
		_drive_clean; return 1; }
	[ "$rc" -eq 0 ] || {
		[ "$rc" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2 ||
			echo "m5-config: the change failed; the drive is as it was" >&2
		_drive_clean; return 1; }

	img_hash "$WORK_IMG" || {
		[ "$?" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2
		_drive_clean; return 1; }
	new=$HASH
	img_hash "$BOOT_IMG" || {
		[ "$?" = 4 ] &&
			echo "m5-config: busy (low memory); nothing was changed" >&2
		_drive_clean; return 1; }
	if [ "$new" = "$HASH" ]; then
		echo "m5-config: no change"
		_drive_clean
		return 0
	fi
	_apply_count
	_ac0=$AC
	if ! drive_available || ! publish_image "$WORK_IMG"; then
		echo "m5-config: drive changed or unavailable; edit again" >&2
		_drive_clean; return 1
	fi
	_drive_clean

	# The save can take SAVE_WAIT seconds; on the panel the message
	# area says what the wait is for instead of looking hung.  The
	# area is one row, so the notice ends with a carriage return and
	# the result line takes its place.  With a newline the result
	# went to the first nav row, where [ tap to continue ] covered
	# all but its first character.
	[ "$_TOUCH" = 1 ] && { _tmsg; printf 'saving ...\r'; }
	i=0
	while [ "$i" -lt "$SAVE_WAIT" ]; do
		# A denied sleep must not turn the wait into a hot loop.
		_nap 5 || sleep 1 2>/dev/null || _spin
		_saved=""
		[ -f "$FLASH_HASH_FILE" ] && read -r _saved < "$FLASH_HASH_FILE"
		if [ -s "$RUN_DIR/.boot-staged" ]; then
			read -r _crc _hash < "$RUN_DIR/.boot-staged"
			if [ "$_hash" = "$new" ] && [ "$_crc" != unknown ]; then
				echo "m5-config: waiting for software reboot; power loss discards this change" >&2
				return 3
			fi
		fi
		if save_result "$_saved"; then
			echo "m5-config: saved to flash"
			_apply_wait
			_drive_clean
			return 0
		fi
		i=$((i + 1))
	done
	echo "m5-config: not confirmed after ${SAVE_WAIT} s; read the [bootsync] lines on the console" >&2
	_drive_clean
	return 3
}
