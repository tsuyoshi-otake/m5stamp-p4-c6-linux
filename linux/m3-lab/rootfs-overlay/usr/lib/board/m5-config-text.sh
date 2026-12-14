# --- on-screen keyboard (#42 step 2) ---------------------------------
# Three layers of tappable keys inside the 80x22 geometry, on a 3-row
# pitch under the field line (rows 2-16; nav keeps rows 19-21, the
# message strip row 18): lower, upper and digits+symbols.  Shift is
# one-shot -- a tapped letter on the upper layer reverts to lower; the
# [abc] key drops back without typing.  Char keys plus [spc]/[del]
# cover every printable ASCII 0x20-0x7e.  Key rows: kw=80/n columns
# each, centred by off=(80-n*kw)/2 -- the tap hit-test recomputes the
# same arithmetic the draw used, so a key box can never drift from its
# pixels (a >7-column key's right-hand 1-column gap folds into the key,
# the menus do the same with gap rows).  A char tap repaints only the
# field line and flashes the tapped key in _TAP; a layer tap repaints
# the key grid and nothing else.  m5-key K bytes append like taps
# (Enter = [OK]), so a real keyboard works at the same time.
KB_TOP=2
# Single-char words are keys; [abc]/[ABC]/[123] switch layers, [del] is
# backspace, [spc] the space bar (a bare space cannot be a word).
# _KB<layer>_<row 0..4>; the letter layers leave row 3 empty.
_KB0_0="q w e r t y u i o p"
_KB0_1="a s d f g h j k l"
_KB0_2="[ABC] z x c v b n m"
_KB0_4="[123] [spc] [del]"
_KB1_0="Q W E R T Y U I O P"
_KB1_1="A S D F G H J K L"
_KB1_2="[abc] Z X C V B N M"
_KB1_4="[123] [spc] [del]"
_KB2_0="1 2 3 4 5 6 7 8 9 0"
_KB2_1="! \" # $ % & ' ( ) * +"
_KB2_2=", - . / : ; < = > ? @"
_KB2_3="[ \\ ] ^ _ \` { | } ~"
_KB2_4="[abc] [spc] [del]"

# _kbroww: next word of row spec $_kbs into $_kwt (builtins only -- a
# for-split would glob-expand the *, ? and [ ] keys).
_kbroww() {
	_kwt=${_kbs%% *}
	case "$_kbs" in
		*' '*) _kbs=${_kbs#* } ;;
		*) _kbs="" ;;
	esac
}

# _kblock TOP COL KW LABEL: one key -- KW wide, 3 rows tall (the right
# column is left blank when KW > 7, as a visual gap).
_kblock() {
	_kdw=$3
	[ "$_kdw" -gt 7 ] && _kdw=$((_kdw - 1))
	_kdl=${#4}; [ "$_kdl" -gt "$((_kdw - 2))" ] && _kdl=$((_kdw - 2))
	_kdp=$(( (_kdw - _kdl) / 2 )); _kdr=$((_kdw - _kdp - _kdl))
	printf "\033[%s;%sH${_BTN}%-${_kdw}s\033[0m" \
		"$(($1 + 1))" "$(($2 + 1))" ""
	printf "\033[%s;%sH${_BTN}%${_kdp}s%-${_kdl}.${_kdl}s%${_kdr}s\033[0m" \
		"$(($1 + 2))" "$(($2 + 1))" "" "$4" ""
	printf "\033[%s;%sH${_BTN}%-${_kdw}s\033[0m" \
		"$(($1 + 3))" "$(($2 + 1))" ""
}

# _kb_keys: (re)draw the key grid of layer $_kbl, the nav block and the
# hint line.  Everything below the field line is redrawn: a layer
# switch changes every key, and starting clean also drops keys that
# only existed on the previous layer.
_kb_keys() {
	case "$_kbl" in
		0) _krows="0 1 2 4"; _kbly=abc ;;
		1) _krows="0 1 2 4"; _kbly=ABC ;;
		*) _krows="0 1 2 3 4"; _kbly="123+sym" ;;
	esac
	printf '\033[%s;1H\033[J' "$((KB_TOP + 1))"
	for _ri in $_krows; do
		eval "_kbs=\$_KB${_kbl}_${_ri}"
		_n=0; _s=$_kbs
		while [ -n "$_s" ]; do
			_n=$((_n + 1))
			case "$_s" in
				*' '*) _s=${_s#* } ;;
				*) _s="" ;;
			esac
		done
		_kkw=$((80 / _n)); _off=$(( (80 - _n * _kkw) / 2 ))
		_top=$((KB_TOP + _ri * 3)); _col=$_off
		while [ -n "$_kbs" ]; do
			_kbroww
			_kblock "$_top" "$_col" "$_kkw" "$_kwt"
			_col=$((_col + _kkw))
		done
	done
	_tblock "$NAVTOP" 0 "[ cancel ]"
	_tblock "$NAVTOP" 40 "[ OK ]"
	msg "  layer $_kbly -- tap keys or type, [OK] saves"
}

# _kb_field: repaint just the field line (row 1).  Secret mode draws
# one '*' per char and the length -- never the plaintext.
_kb_field() {
	if [ "$_sec" = 1 ]; then
		_s=""
		while [ ${#_s} -lt ${#_buf} ]; do _s="$_s*"; done
		printf '\033[2;1H\033[0m> %s (%s)\033[K' "$_s" "${#_buf}"
	else
		_d=$_buf
		while [ ${#_d} -gt 76 ]; do _d=${_d#?}; done
		printf '\033[2;1H\033[0m> %.76s_\033[K' "$_d"
	fi
}

# _kb_char C: append C with the caller's cap, then repaint the field.
_kb_char() {
	if [ -n "$_max" ] && [ "${#_buf}" -ge "$_max" ]; then
		msg "  limit: $_max chars"
		return
	fi
	_buf="$_buf$1"
	_kb_field
}

# _kb_hit ROW COL: which key (if any) holds cell ROW,COL -- recomputes
# the draw arithmetic: row pitch, per-row kw/off, key j=(col-off)/kw.
# -> _kri (row idx), _kj (word idx), _kcol, _kkw, _ktop; rc 1 = no key.
_kb_hit() {
	for _ri in $_krows; do
		_t=$((KB_TOP + _ri * 3))
		[ "$1" -ge "$_t" ] && [ "$1" -lt $((_t + 3)) ] || continue
		eval "_kbs=\$_KB${_kbl}_${_ri}"
		_n=0; _s=$_kbs
		while [ -n "$_s" ]; do
			_n=$((_n + 1))
			case "$_s" in
				*' '*) _s=${_s#* } ;;
				*) _s="" ;;
			esac
		done
		_kkw=$((80 / _n)); _off=$(( (80 - _n * _kkw) / 2 ))
		[ "$2" -lt "$_off" ] && return 1
		_kj=$((($2 - _off) / _kkw))
		[ "$_kj" -ge "$_n" ] && return 1
		_kri=$_ri; _kcol=$((_off + _kj * _kkw)); _ktop=$_t
		return 0
	done
	return 1
}

# _kb_press RI J TOP COL KW: flash the tapped key in _TAP, then act --
# a char key appends (and drops the one-shot upper layer), [del]
# erases, [abc]/[ABC]/[123] repaint the grid on the new layer.
_kb_press() {
	eval "_kbs=\$_KB${_kbl}_$1"
	_j=0
	while [ -n "$_kbs" ]; do
		_kbroww
		[ "$_j" = "$2" ] && break
		_j=$((_j + 1))
	done
	[ -n "$_kwt" ] || return 0
	_s=$_BTN; _BTN=$_TAP
	_kblock "$3" "$4" "$5" "$_kwt"
	_BTN=$_s
	_flash
	case "$_kwt" in
		"[ABC]") _kbl=1; _kb_keys ;;
		"[abc]") _kbl=0; _kb_keys ;;
		"[123]") _kbl=2; _kb_keys ;;
		"[del]")
			_kblock "$3" "$4" "$5" "$_kwt"
			[ -n "$_buf" ] && { _buf=${_buf%?}; _kb_field; } ;;
		"[spc]") _kblock "$3" "$4" "$5" "$_kwt"; _kb_char " " ;;
		*)
			_kblock "$3" "$4" "$5" "$_kwt"
			_kb_char "$_kwt"
			[ "$_kbl" = 1 ] && { _kbl=0; _kb_keys; } ;;
	esac
}

# ttext TITLE [SECRET [MAX [INIT]]] (touch only): the on-screen
# keyboard above.  MAX caps typing at that many chars when passed
# (the key's validator is still the final gate); INIT reopens the
# field with a kept value after a rejected set -- secret included.
# A tap lands in $EVF as "T <row> <col>" -- coordinates only; a K
# event leaves the typed byte there until the next event, so the
# file is truncated right after each read here.
_ttext_run() {
	_sec=${2:-0}; _max=${3:-}; _buf=${4:-}
	REPLY=""; _r=0; _kbl=0
	if [ "$_sec" = 1 ]; then
		# Echo off BEFORE the first m5-key call: m5-key then saves
		# and restores a termios that already has ECHO off, so a
		# fast byte cannot echo in clear during the vfork+exec gap
		# between two m5-key runs.  The trap puts echo back if the
		# field is killed mid-edit.  Both flips retry through
		# _echo_off/_echo_on so a transient exec denial cannot
		# strand the tty no-echo (#42).
		_echo_off
		trap '_echo_on; exit 130' HUP INT TERM
	fi
	scr_clear
	say "== $1 =="
	_kb_field
	_kb_keys
	while :; do
		_tget; _tg=$?
		[ "$_tg" = 1 ] && { _r=1; break; }
		# A denied exec is not the end of the field: keep the
		# buffer, the grid and the layer; just say busy (#42).
		[ "$_tg" = 2 ] && { _busy; _spin; continue; }
		: > "$EVF" 2>/dev/null || :
		case "$_ev" in
			T\ *) ;;
			K\ *)
				_c=${_ev#K }
				case "$_c" in
					enter) REPLY=$_buf; break ;;
					bs) [ -n "$_buf" ] &&
						{ _buf=${_buf%?}; _kb_field; } ;;
					?) _kb_char "$_c" ;;
				esac
				continue ;;
			*)	# drift safety: an unknown event repaints all
				scr_clear; say "== $1 =="
				_kb_field; _kb_keys
				continue ;;
		esac
		_tr=${_ev#T }; _tc=${_tr#* }; _tr=${_tr%% *}
		if [ "$_tr" -ge "$NAVTOP" ]; then
			[ "$_tc" -ge 40 ] && REPLY=$_buf
			break
		fi
		_kb_hit "$_tr" "$_tc" &&
			_kb_press "$_kri" "$_kj" "$_ktop" "$_kcol" "$_kkw"
	done
	if [ "$_sec" = 1 ]; then
		_echo_on
		# Back to the session trap, not "no trap": a signal later in
		# the session must still reach _cleanup (palette, tty, EVF).
		trap '_cleanup; exit 130' HUP INT TERM
	fi
	return $_r
}
