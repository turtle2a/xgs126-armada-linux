#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional script, LAN DHCP server off or on: disable | enable | status
# This file only starts mv7080/kea-lan-ctl.sh with the same arguments: the installed
# copy if there is one, otherwise the one in this folder. See README.md here.
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
for f in /usr/local/xgs126/linux/scripts/mv7080/kea-lan-ctl.sh "$HERE/mv7080/kea-lan-ctl.sh"; do
	[ -f "$f" ] && exec /bin/sh "$f" "$@"
done
echo "kea-lan-ctl.sh: mv7080/kea-lan-ctl.sh not found; run install.sh first" >&2
exit 1
