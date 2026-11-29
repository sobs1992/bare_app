#!/bin/sh
# The SDK's usb-disk for the PC tests (tests/usb_disk.py): start, status,
# stop as its exit codes say (0 ok, 1 not shared, 2 busy, 3 ejected, 4 no
# computer), each call written into $FAKE_USB_DIR/calls. Files of that
# directory steer it: busy (start: 2), eject (status: 3), nohost (status:
# 4), stop-fail (stop: 1, the games not back), stop-unmounted (stop: 1, not
# shared any more, the games not back), stop-lies (stop: 0, still shared),
# stop-hang (stop: sleeps FAKE_USB_STOP_HANG_S, 40 by default, first). FAKE_USB_GAMES, a directory inside FAKE_USB_DIR, goes away while
# shared (as /games unmounted) and comes back on stop. Nothing outside
# FAKE_USB_DIR is touched: without it (or with it empty) it refuses.
D=${FAKE_USB_DIR:-}
[ -n "$D" ] && [ -d "$D" ] || { echo "fake usb-disk: FAKE_USB_DIR not a directory" >&2; exit 1; }
G=${FAKE_USB_GAMES:-}
case $G in
"") ;;
"$D"/*) ;;
*) echo "fake usb-disk: FAKE_USB_GAMES not inside FAKE_USB_DIR" >&2; exit 1 ;;
esac
say() { echo "$(date +%s.%N) $*" >> "$D/calls"; }
say "$1 begin"
case $1 in
start)
	if [ -e "$D/busy" ]; then r=2; else
		sleep "${FAKE_USB_START_S:-2}"
		[ -z "$G" ] || [ ! -d "$G" ] || mv "$G" "$G.away"
		touch "$D/shared"; r=0
	fi ;;
status)
	if [ ! -e "$D/shared" ]; then r=1; elif [ -e "$D/eject" ]; then r=3
	elif [ -e "$D/nohost" ]; then r=4; else r=0; fi ;;
stop)
	# shared, or not shared but the games not back (a stop before failed to mount)
	if [ -e "$D/shared" ] || { [ -n "$G" ] && [ -d "$G.away" ]; }; then
		sleep "${FAKE_USB_STOP_S:-1}"
		if [ -e "$D/stop-hang" ]; then say "stop hangs"; sleep "${FAKE_USB_STOP_HANG_S:-40}"; fi
		# stop-fail: as the SDK's when it cannot mount /games again
		if [ -e "$D/stop-fail" ]; then say "stop end 1"; exit 1; fi
		# stop-unmounted: no longer shared, /games not mounted again: exit 1
		# (the SDK's usb-disk when its mount fails), status then says 1
		if [ -e "$D/stop-unmounted" ]; then rm -f "$D/shared"; say "stop end 1"; exit 1; fi
		# stop-lies: exit 0, still shared (status says so)
		if [ -e "$D/stop-lies" ]; then say "stop end 0"; exit 0; fi
		[ -z "$G" ] || [ ! -d "$G.away" ] || mv "$G.away" "$G"
		rm -f "$D/shared" "$D/eject"
		echo "fake usb-disk: back"
	fi
	r=0 ;;
*) r=1 ;;
esac
say "$1 end $r"
exit $r
