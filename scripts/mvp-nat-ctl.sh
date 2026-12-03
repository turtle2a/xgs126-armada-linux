#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Optional script, NAT off or on: disable | enable | status
# This file only starts mv7080/mvp-nat-ctl.sh with the same arguments: the installed
# copy if there is one, otherwise the one in this folder. See README.md here.
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
for f in /usr/local/xgs126/linux/scripts/mv7080/mvp-nat-ctl.sh "$HERE/mv7080/mvp-nat-ctl.sh"; do
	[ -f "$f" ] && exec /bin/sh "$f" "$@"
done
echo "mvp-nat-ctl.sh: mv7080/mvp-nat-ctl.sh not found; run install.sh first" >&2
exit 1
