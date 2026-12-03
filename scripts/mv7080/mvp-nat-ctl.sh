#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional: turn NAT (LAN masqueraded out of the WAN port) off or on.
# Usage: mvp-nat-ctl.sh disable|enable|status
# "disable" removes the NAT rules now and keeps NAT off across reboots (the file
# /etc/xgs-nat-off; mvp-bringup.sh then skips NAT). "enable" removes that file
# and applies the rules now. IP forwarding is left as it is, so with NAT off
# the appliance still routes between LAN and WAN without translating.
# The NAT port is chosen with: mvp-port-role.sh nat <port>
# The WAN firewall (mvp-wan-fw.sh) is separate and stays as it is: with NAT off
# it still stops hosts on the WAN side from starting connections to the LAN.
# For plain routing in both directions also run: mvp-wan-fw.sh disable
set -u
OFF=/etc/xgs-nat-off
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ -r /etc/xgs-mv7080.conf ] && . /etc/xgs-mv7080.conf
case ${1:-} in
disable)
	[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
	: > "$OFF" || exit 1
	/bin/sh "$HERE/mvp-nat.sh" stop || exit 1
	;;
enable)
	[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
	rm -f -- "$OFF" || exit 1
	/bin/sh "$HERE/mvp-nat.sh" start || exit 1
	;;
status) ;;
*) echo "usage: $0 disable|enable|status" >&2; exit 64 ;;
esac
if [ -e "$OFF" ]; then boot="off ($OFF exists)"
elif [ "${MVP_NAT:-1}" != 1 ]; then boot="off (MVP_NAT=${MVP_NAT} in /etc/xgs-mv7080.conf)"
else boot=on
fi
echo "mvp-nat-ctl: NAT at start-up is $boot"
[ "$(id -u)" = 0 ] && /bin/sh "$HERE/mvp-nat.sh" status
exit 0
