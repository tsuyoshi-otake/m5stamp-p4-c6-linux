# Optional device menus, sourced on first use by m5-config.
# _bl_preview PCT [r]: the tadjust preview hook for brightness (#42) --
# writes PCT to the backlight menu_display probed ($bl/$mx) so a tap
# on [-]/[+] is visible at once.  Builtin echo only: no subprocess,
# no $(...), so a NOMMU hush never forks mid-menu.  Called with a
# second arg "r" it is the cancel/EOF/signal restore: write back the
# exact raw value read on entry ($_bl_entry) -- PCT*mx/100 could
# come back one step off (128/255 -> 50% -> 127).
_bl_preview() {
	if [ "${2:-}" = r ]; then
		[ -n "$bl" ] && echo "$_bl_entry" > "$bl" 2>/dev/null || :
		return
	fi
	if [ -n "$bl" ] && [ "$mx" -gt 0 ]; then
		echo $(($1 * mx / 100)) > "$bl" 2>/dev/null || :
	fi
}

# menu_display: the Display entry.  With a backlight AND the text
# colour presets it is a normal item screen; with only one of them it
# opens that one directly so a board keeps the single screen it had.
menu_display() {
	key_present brightness && _has_bl=1 || _has_bl=0
	key_present text_color && _has_tc=1 || _has_tc=0
	if [ "$_has_bl" = 1 ] && [ "$_has_tc" = 1 ]; then
		while :; do
			scr_clear
			say "== Display =="
			item 1 brightness
			item 2 "text colour"
			item 0 back
			menu_pick || return
			case "$REPLY" in
				1) menu_brightness ;;
				2) menu_textcolor ;;
				0) return ;;
			esac
		done
	elif [ "$_has_bl" = 1 ]; then
		menu_brightness
	elif [ "$_has_tc" = 1 ]; then
		menu_textcolor
	fi
}

menu_brightness() {
	scr_clear
	say "== Display =="
	bl=""
	for d in "$BLDIR"/*/brightness; do
		[ -f "$d" ] && { bl=$d; break; }
	done
	[ -z "$bl" ] && { say " no backlight device"; pause; return; }
	mx=0
	[ -f "${bl%brightness}max_brightness" ] &&
		read -r mx < "${bl%brightness}max_brightness" 2>/dev/null || mx=0
	cur=0
	[ -f "$bl" ] && read -r cur < "$bl" 2>/dev/null || cur=0
	pct=0; [ "$mx" -gt 0 ] && pct=$((cur * 100 / mx))
	say " brightness: ${pct}%"
	nosave_note
	if [ "$_TOUCH" = 1 ]; then
		# never below ~5% from a tap: a touch-only user cannot
		# recover a black panel.  _bl_preview makes [-]/[+] live;
		# cancel restores the raw value read above ($_bl_entry).
		_bl_entry=$cur
		tadjust "brightness" "$pct" 5 100 5 _bl_preview || return
	else
		ask "  new brightness 5-100 (empty cancels): " || return
	fi
	[ -z "$REPLY" ] && { msg "  unchanged"; pause; return; }
	# a valid value lights the panel at once (also when the save
	# below cannot run, e.g. #43 NOT-SAVED); the managed key writes
	# config.txt so the next boot applies it, and do_set explains
	# any rejection.
	case "$REPLY" in
		[5-9]|[1-9][0-9]|100)
			[ "$mx" -gt 0 ] &&
				echo $((REPLY * mx / 100)) > "$bl" 2>/dev/null || :
			msg "  set to ${REPLY}%" ;;
	esac
	set_apply brightness "$REPLY" || true
	pause
}

# menu_textcolor: the console text colour presets -- tpick buttons in
# touch mode, the typed menu_choose prompt elsewhere.  The header
# shows the colour in effect.  A touch pick re-colours the menu at
# once, and the picked name is kept in _tc_now so _pal_restore can
# re-apply it at session end (the published config can lag the save).
menu_textcolor() {
	[ -z "$_tc_now" ] && {
		cfg_get text_color 2>/dev/null || CFG_VAL=""
		_tc_now=$CFG_VAL
	}
	if tpick "text colour (now: ${_tc_now:-white})" "$TEXTCOLOR_NAMES"; then
		if [ -n "$REPLY" ]; then
			_tc_now=$REPLY
			# The menu takes the new colours at once: the palette,
			# then a clean screen (drawn cells keep their old
			# pixels), the title, and the save -- so its result
			# shows in the colours it is about.
			_pal_apply "$_tc_now"
			scr_clear
			say "== text colour (now: $_tc_now) =="
			set_apply text_color "$REPLY" || true
		else
			msg "  unchanged"
		fi
	else
		while :; do
			ask "  text_color ($TEXTCOLOR_NAMES, empty cancels): " || return
			[ -z "$REPLY" ] && { msg "  unchanged"; pause; return; }
			do_set text_color "$REPLY" && break
		done
		_tc_now=$REPLY
	fi
	pause
}

menu_sound() {
	while :; do
		scr_clear
		say "== Sound =="
		item 1 "test tone (2 s)"
		item 2 "record 3 s and play back"
		item 0 back
		menu_pick || return
		case "$REPLY" in
			1) trun /usr/bin/pcm-sine 0 2 440 -12 || msg "  tone failed" ;;
			2)
				[ "$_TOUCH" = 1 ] && scr_clear
				if /usr/bin/pcm-rec 0 3 0 /tmp/m5cfg-rec.raw >/dev/null 2>&1; then
					/usr/bin/pcm-play 0 /tmp/m5cfg-rec.raw ||
						msg "  play failed"
				else
					msg "  record failed"
				fi
				rm -f /tmp/m5cfg-rec.raw ;;
			0) return ;;
		esac
		pause
	done
}

menu_ports() {
	while :; do
		scr_clear
		say "== Ports (expander) =="
		cfg_get ext5v_en 2>/dev/null || CFG_VAL=0
		_e5=$CFG_VAL
		cfg_get ext_ant_en 2>/dev/null || CFG_VAL=0
		say " ext5v_en:$_e5  ext_ant_en:$CFG_VAL"
		item 1 "ext5v_en 0/1 (EXT header 5 V)"
		item 2 "ext_ant_en 0/1 (MMCX antenna)"
		key_present camera && item 3 "camera on/off (reboot to apply)"
		item 0 back
		menu_pick || return
		case "$REPLY" in
			1) menu_set ext5v_en ;;
			2) menu_set ext_ant_en ;;
			3) key_present camera &&
				{ menu_choose camera "on off" "camera"
				  msg "  camera: applies at reboot" ; } ;;
			0) return ;;
		esac
	done
}

# _blescan FILE: fill tpick values "NAME_(..:EE:FF)" plus the parallel
# _bta_N (address) / _btn_N (name) slot lists from a ble-kbd scan or
# list output file.  Same-named keyboards stay apart through the
# address tail in the label; the tap is resolved by TPIDX slot index,
# never by comparing label text.
_blescan() {
	_i=0; _picks=""; _seen=" "
	while read -r _a _rest; do
		case "$_a" in
			??:??:??:??:??:??)
				# a scan prints every advertising report, so a
				# keyboard can appear twice: one slot per address
				case "$_seen" in *" $_a "*) continue ;; esac
				_seen="$_seen$_a "
				# scan lines end "name=X Y"; list lines have
				# no name at all -- fall back to the addr
				case "$_rest" in
					*name=*) _n=${_rest#*name=} ;;
					*) _n="" ;;
				esac
				_n=${_n:-$_a}
				# spaces to underscores, builtins only -- a
				# tr pipe would be two execs per list line.
				_s=""
				while :; do
					case "$_n" in
						*" "*)
							_s="$_s${_n%% *}_"
							_n=${_n#* } ;;
						*) _n="$_s$_n"; break ;;
					esac
				done
				_t5=${_a%:*}; _t5=${_t5##*:}
				eval "_bta_$_i=\$_a; _btn_$_i=\$_n"
				_picks="$_picks${_n}_(${_t5}:${_a##*:}) "
				_i=$((_i + 1)) ;;
		esac
	done < "$1"
}

# ble_persist_bonds: push the staged bond store into the boot image
# through the same drive machinery as a config save -- one applet
# exec per step from this shell, so it still works while the menu is
# up (the ble-kbd -> ble-bond-store -> boot-edit shell chain gets its
# execs denied under NOMMU at that pressure, #44).  Retries a few
# times with _spin pacing like the other denied-exec paths (#42);
# nosave (2) and unconfirmed (3) return at once.
ble_persist_bonds() {
	_i=0
	while :; do
		drive_put "$BLE_BONDS" ble-bonds.dat
		_rc=$?
		[ "$_rc" -eq 0 ] && return 0
		case "$_rc" in 2|3) return $_rc ;; esac
		_i=$((_i + 1))
		[ "$_i" -ge 4 ] && return 1
		_busy; _spin
	done
}

# After a bond ($1 = pair rc): persist FIRST, then restart the
# daemon -- the initd restart execs sh + killall and leaves a
# resident daemon, taking pool the save itself needs while the menu
# is up (#41 review).  The menu runs ble-kbd in stage-only mode
# (BLE_KBD_PERSIST=0 -> rc 8) and persists here, so the wording
# follows the real outcome: rc 7 means the staged write itself
# failed (the tool printed why).  The restart still runs on every
# accepted rc: the staged bond works this boot even when the save
# did not reach flash.
ble_after_pair() {
	case "$1" in 0|7|8) ;; *) return ;; esac
	case "$1" in
		0) say "  bond saved to the boot image" ;;
		8) if ble_persist_bonds; then
			say "  bond saved to the boot image"
		else
			say "  bond works this boot only (not saved)"
		fi ;;
		*) say "  bond works this boot only (not saved)" ;;
	esac
	if ble_restart_daemon; then
		say "  press a key on the keyboard to connect"
	else
		say "  keyboard service did not start (low memory)"
		say "  reboot to connect the keyboard"
	fi
}

# ble_daemon_up: is a ble-kbd process running?  Builtins only -- a
# pidof exec is the very allocation a low-memory menu cannot spare.
ble_daemon_up() {
	for _p in "$PROCDIR"/[0-9]*; do
		read -r _c < "$_p/comm" 2>/dev/null || continue
		[ "$_c" = ble-kbd ] && return 0
	done
	return 1
}

# ble_restart_daemon: the init script nests three shells (restart ->
# stop + start), and with the menu up NOMMU refuses those execs: the
# first finger pairing (#41) left no daemon at all while the panel
# said "press a key".  Retry the script, then start the daemon
# directly (one exec), and only report success when a ble-kbd process
# is really there.
ble_restart_daemon() {
	_ri=0
	while [ "$_ri" -lt 3 ]; do
		"$BLEKBD_INITD" restart >/dev/null 2>&1
		ble_daemon_up && return 0
		_spin
		ble_daemon_up && return 0
		_ri=$((_ri + 1))
	done
	"$BLEKBD" daemon >/dev/null 2>&1 &
	_spin
	ble_daemon_up
}

# After a forget: the tool ran stage-only (rc 8), so persist the
# removal through the menu's own save path, then stop the daemon
# when no bond is left (the store is an 8-byte header + entries).
# Only a positive "empty" answer may stop it: when the wc exec is
# refused (NOMMU reserve) _sz comes back empty and must not read as
# 0 -- the daemon keeps serving the bonds that are still there
# (#41 review).
ble_after_forget() {
	case "$1" in
		8) ble_persist_bonds ||
			say "  not saved -- the removal is this boot only" ;;
		0) ;;
		*) return ;;
	esac
	ble_maybe_stop_daemon
}

ble_maybe_stop_daemon() {
	if [ -f "$BLE_BONDS" ]; then
		_sz=$("$WC" -c < "$BLE_BONDS" 2>/dev/null) || _sz=
		[ -n "$_sz" ] && [ "$_sz" -le 8 ] || return 0
	fi
	"$BLEKBD_INITD" stop >/dev/null 2>&1
	return 0
}

# _ble_statuses LISTFILE: the daemon's hold file ($BLE_STATUS) has one
# "ADDR refused|failing SECS" line per bond it stopped retrying (#41).
# Under the `ble-kbd list` output goes one hint per entry whose address
# is really bonded; anything else in the file is ignored.  Builtins
# only, like _blescan: a grep per line is an exec the touch path
# cannot spare.
_ble_statuses() {
	[ -r "$BLE_STATUS" ] || return 0
	_addrs=" "
	while read -r _a _rest; do
		case "$_a" in
			??:??:??:??:??:??) _addrs="$_addrs$_a " ;;
		esac
	done < "$1"
	while read -r _a _st _s; do
		case "$_a" in ??:??:??:??:??:??) ;; *) continue ;; esac
		case "$_addrs" in *" $_a "*) ;; *) continue ;; esac
		case "$_st" in
			refused)
				echo "$_a: this keyboard no longer accepts the Tab5 -- put it in pairing mode, then \"scan & pair\"" ;;
			failing)
				echo "$_a: not usable as a keyboard right now (the Tab5 keeps retrying)" ;;
		esac
	done < "$BLE_STATUS"
}

# _ble_refused: does the daemon's status file hold a refused bond?
# Drives the one-line warning on the Bluetooth keyboard screen so the
# user sees it without opening the list first.
_ble_refused() {
	[ -r "$BLE_STATUS" ] || return 1
	while read -r _a _st _s; do
		[ "$_st" = refused ] && return 0
	done < "$BLE_STATUS"
	return 1
}

# _ble_list_show LISTFILE: print a captured `ble-kbd list` through
# builtins (trun calls this so touch mode gets scr_clear for free),
# then the hold-status hints for the bonded addresses.
_ble_list_show() {
	while IFS= read -r _l; do
		printf '%s\n' "$_l"
	done < "$1"
	_ble_statuses "$1"
}

menu_blekbd() {
	while :; do
		scr_clear
		say "== Bluetooth keyboard =="
		# the daemon stopped retrying a bond whose key the keyboard
		# refuses -- one header line, free row under the title (#41)
		_ble_refused &&
			say "  ! a bonded keyboard no longer accepts the Tab5 -- pair it again"
		item 1 "scan & pair"
		item 2 "paired keyboards"
		item 3 "forget a keyboard"
		item 0 back
		menu_pick || return
		case "$REPLY" in
			1)
				_addr=""
				if [ "$_TOUCH" = 1 ]; then
					msg " scanning 8 s ..."
					"$BLEKBD" scan 8 > /tmp/ble-scan.txt 2>&1
					_blescan /tmp/ble-scan.txt
					if [ -z "$_picks" ]; then
						msg "  no keyboards found"
						pause; continue
					fi
					tpick "pair which?" "$_picks" || continue
					[ -z "$TPIDX" ] && continue
					eval "_addr=\$_bta_$TPIDX; _name=\$_btn_$TPIDX"
					# pairing screen: the tool writes straight
					# to the tty so the passkey appears the
					# moment it exists (no file, no pipe -- a
					# pipe would park a whole extra hush).
					# ble-kbd itself renders the passkey in
					# block digits + bold result lines.
					scr_clear
					printf '\033[1;1H\033[1m== pairing %s (%s) ==\033[0m\033[K' \
						"$_name" "$_addr"
					printf '\033[3;1H'
					"$BLEKBD" pair "$_addr"; _rc=$?
					ble_after_pair "$_rc"
				else
					"$BLEKBD" scan 8
					ask "  address AA:BB:.. (empty cancels): " || continue
					_addr=$REPLY
					if [ -n "$_addr" ]; then
						"$BLEKBD" pair "$_addr"; _rc=$?
						ble_after_pair "$_rc"
					fi
				fi
				pause ;;
			2) "$BLEKBD" list > /tmp/ble-list.txt 2>&1
				trun _ble_list_show /tmp/ble-list.txt
				pause ;;
			3)
				if [ "$_TOUCH" = 1 ]; then
					"$BLEKBD" list > /tmp/ble-list.txt 2>&1
					_blescan /tmp/ble-list.txt
					if [ -z "$_picks" ]; then
						msg "  none bonded"; pause; continue
					fi
					tpick "forget which?" "$_picks" || continue
					[ -z "$TPIDX" ] && continue
					eval "_addr=\$_bta_$TPIDX; _name=\$_btn_$TPIDX"
					tconfirm "forget $_name?" || continue
					[ "$REPLY" = yes ] || continue
					trun "$BLEKBD" forget "$_addr"; _frc=$?
					ble_after_forget "$_frc"
				else
					"$BLEKBD" list
					ask "  address or all (empty cancels): " || continue
					if [ -n "$REPLY" ]; then
						"$BLEKBD" forget "$REPLY"; _frc=$?
						ble_after_forget "$_frc"
					fi
				fi
				pause ;;
			0) return ;;
		esac
	done
}
