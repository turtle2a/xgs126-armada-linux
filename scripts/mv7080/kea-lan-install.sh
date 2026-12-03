#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Install the LAN-only Kea DHCPv4 config (serves br-lan, never the WAN ports).
# The previous /etc/kea/kea-dhcp4.conf is kept as a dated copy.
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SRC="$HERE/kea-dhcp4-lan.conf"
DST=/etc/kea/kea-dhcp4.conf
SVC=
for u in kea-dhcp4-server kea-dhcp4; do	# Debian/Ubuntu, Fedora/RHEL
	if systemctl cat "$u.service" >/dev/null 2>&1; then SVC=$u; break; fi
done
[ -n "$SVC" ] || { echo "no Kea DHCPv4 service is installed" >&2; exit 1; }
[ -f "$SRC" ] || { echo "$SRC missing" >&2; exit 1; }
command -v kea-dhcp4 >/dev/null || { echo "kea-dhcp4 not installed" >&2; exit 1; }
# Kea refuses a config that names an interface which does not exist. On a fresh
# install the LAN bridge appears only after the first power-on with the driver,
# so until then the same file is checked without the interface names.
LAN_IF=$(sed -n 's/^[[:space:]]*"interface":[[:space:]]*"\([^"]*\)".*/\1/p' "$SRC" | head -n 1)
LAN_IF=${LAN_IF:-br-lan}
if [ -d "/sys/class/net/$LAN_IF" ]; then
	kea-dhcp4 -t "$SRC" >/dev/null || { kea-dhcp4 -t "$SRC" || true; echo "config check failed, nothing changed" >&2; exit 1; }
else
	TMPC=$(mktemp) || exit 1
	sed -e 's/"interfaces":[[:space:]]*\[[^]]*\]/"interfaces": [ ]/' -e '/^[[:space:]]*"interface":/d' "$SRC" > "$TMPC"
	if ! kea-dhcp4 -t "$TMPC" >/dev/null; then
		kea-dhcp4 -t "$TMPC" || true
		rm -f -- "$TMPC"
		echo "config check failed, nothing changed" >&2
		exit 1
	fi
	rm -f -- "$TMPC"
	echo "kea-lan-install: $LAN_IF does not exist yet; config checked without the interface names"
fi
if [ -f "$DST" ]; then
	bak="$DST.bak-$(date +%Y%m%d-%H%M%S)"
	cp -p -- "$DST" "$bak"
	echo "kea-lan-install: previous config kept as $bak"
	cp -- "$SRC" "$DST"	# keeps owner and mode of the existing file
else
	install -m 0644 -- "$SRC" "$DST"
fi
systemctl enable "$SVC" >/dev/null 2>&1 || true
if [ -d "/sys/class/net/$LAN_IF" ]; then
	systemctl restart "$SVC" || true
	sleep 2
	echo "kea-lan-install: $SVC is $(systemctl is-active "$SVC")"
	ip -br addr show "$LAN_IF" 2>/dev/null || true
else
	# starting it now would only fail: the boot script starts it once the bridge exists
	systemctl stop "$SVC" >/dev/null 2>&1 || true
	echo "kea-lan-install: $SVC is enabled; it starts at the next power-on, when $LAN_IF exists"
fi
