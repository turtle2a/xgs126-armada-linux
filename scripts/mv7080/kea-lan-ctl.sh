#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional: turn the LAN DHCP server (Kea on br-lan) off or on.
# Usage: kea-lan-ctl.sh disable|enable|status
# "disable" stops it now and keeps it off across reboots (mvp-bringup.sh only
# restarts Kea when it is enabled); LAN clients then need static addresses or
# another DHCP server. The LAN bridge and its address are not touched.
set -u
SVC=
for u in kea-dhcp4-server kea-dhcp4; do	# Debian/Ubuntu, Fedora/RHEL
	if systemctl cat "$u.service" >/dev/null 2>&1; then SVC=$u; break; fi
done
[ -n "$SVC" ] || { echo "kea-lan-ctl: no Kea DHCPv4 service is installed"; exit 0; }
case ${1:-} in
disable|enable)
	[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
	systemctl "$1" --now "$SVC" || exit 1
	;;
status) ;;
*) echo "usage: $0 disable|enable|status" >&2; exit 64 ;;
esac
echo "kea-lan-ctl: $SVC is $(systemctl is-enabled "$SVC" 2>/dev/null || echo unknown), $(systemctl is-active "$SVC" 2>/dev/null)"
exit 0
