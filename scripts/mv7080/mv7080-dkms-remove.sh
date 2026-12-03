#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Undo of mv7080-dkms-install.sh: removes the DKMS module and the modprobe file.
# The boot script then falls back to the installed copy in
# /usr/local/xgs126/linux/driver, then to the build folder. Nothing is unloaded.
#
# Usage: sudo /bin/sh mv7080-dkms-remove.sh
set -u
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
PKG=mv7080-probe
CONF=/etc/modprobe.d/mv7080.conf
if command -v dkms >/dev/null 2>&1; then
	dkms status 2>/dev/null | sed -n "s|^$PKG/\([^,: ]*\).*|\1|p" | sort -u | while IFS= read -r v; do
		[ -n "$v" ] || continue
		echo "mv7080-dkms-remove: dkms remove $PKG/$v"
		dkms remove "$PKG/$v" --all || true
	done
fi
# in case dkms itself is broken or gone
for f in /lib/modules/*/updates/dkms/mv7080_probe.ko*; do
	[ -e "$f" ] || continue
	mv -- "$f" "$f.removed-$(date +%Y%m%d-%H%M%S)" && echo "mv7080-dkms-remove: set aside $f"
done
if [ -f "$CONF" ]; then
	mv -- "$CONF" "/root/mv7080.conf.removed-$(date +%Y%m%d-%H%M%S)" && echo "mv7080-dkms-remove: removed $CONF (kept a copy in /root)"
fi
depmod -a 2>/dev/null || true
if modinfo -n mv7080_probe >/dev/null 2>&1; then
	echo "mv7080-dkms-remove: WARNING: modinfo still finds mv7080_probe: $(modinfo -n mv7080_probe)"
else
	echo "mv7080-dkms-remove: done; the driver is no longer installed for DKMS (the loaded one runs until power-off)"
fi
