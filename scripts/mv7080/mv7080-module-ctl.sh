#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Keeps the mv7080_probe driver from loading at boot, or allows it again.
# For recovery when a new build or a DKMS install misbehaves. Nothing is
# unloaded now; it takes effect at the next power-on.
#
# Usage: sudo /bin/sh mv7080-module-ctl.sh disable|enable|status
set -u
UNIT=xgs-mv7080-mvmgmt-bringup.service
BLOCK=/etc/modprobe.d/mv7080-disable.conf
case ${1:-status} in
disable)
	[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
	systemctl disable "$UNIT" || echo "could not disable $UNIT" >&2
	printf '# mv7080-module-ctl.sh disable\nblacklist mv7080_probe\ninstall mv7080_probe /bin/false\n' > "$BLOCK"
	echo "disabled: $UNIT will not run and modprobe refuses mv7080_probe; front ports stay down after the next power-on"
	;;
enable)
	[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
	rm -f -- "$BLOCK"
	systemctl enable "$UNIT" || echo "could not enable $UNIT" >&2
	echo "enabled: the driver loads again at the next power-on"
	;;
status) ;;
*) echo "usage: $0 disable|enable|status" >&2; exit 64 ;;
esac
echo "unit:        $(systemctl is-enabled "$UNIT" 2>/dev/null || echo 'not installed')"
echo "block file:  $([ -f "$BLOCK" ] && echo "present ($BLOCK)" || echo absent)"
echo "dkms module: $(modinfo -n mv7080_probe 2>/dev/null || echo none)"
echo "loaded now:  $(cat /sys/module/mv7080_probe/version 2>/dev/null || echo no)"
