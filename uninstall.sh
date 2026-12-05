#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Removes what install.sh installed for the XGS126: the boot unit, the DKMS
# driver, the scripts in /usr/local/xgs126/linux and the LAN DHCP configuration.
#
# Usage: sudo /bin/sh uninstall.sh [--remove-all]
#   --remove-all   also remove installed files that differ from this folder and
#                  whatever is left under /usr/local/xgs126; copies are kept in
#                  /var/backups/xgs126-linux. A later install then needs no
#                  --replace-managed.
#
# Nothing that is running is unloaded: the driver, the ports and their addresses
# stay as they are until the appliance is powered off. Installed OS packages,
# /etc/xgs-mv7080.conf, the logs in /var/log and the backups in
# /var/backups/xgs126-linux are left in place. A file that differs from the one in
# this folder is kept and reported, unless --remove-all is given. NetworkManager
# and the USB Ethernet adapter are never touched.
set -eu
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
XGS_ROOT=/usr/local/xgs126/linux
UNIT=xgs-mv7080-mvmgmt-bringup.service
UNIT_DST=/etc/systemd/system/$UNIT
UDEV_RULE=71-mv7080-mvmgmt.rules
NM_CONF=zz-unmanaged-mv7080.conf
NM_CONF_OLD=/etc/NetworkManager/conf.d/99-unmanaged-mv7080.conf
OPTS_DROPIN=/etc/systemd/system/$UNIT.d/opts.conf
MODPROBE_CONF=/etc/modprobe.d/mv7080.conf
DISABLE_CONF=/etc/modprobe.d/mv7080-disable.conf
KEA_CONF=/etc/kea/kea-dhcp4.conf
DKMS_PKG=mv7080-probe
BACKUP_DIR=/var/backups/xgs126-linux/uninstall-$(date +%Y%m%d-%H%M%S)
MV_SCRIPTS="mvmgmt-bringup.sh mvp-bringup.sh mvp-udhcpc.sh mvp-nat.sh kea-lan-install.sh kea-lan-ctl.sh accel.sh mv7080-module-ctl.sh mv7080-dkms-install.sh mv7080-dkms-remove.sh mvp-nat-ctl.sh mvp-port-role.sh mvp-wan-fw.sh"

say() { echo "xgs126-uninstall: $*"; }
fail() { echo "xgs126-uninstall: ERROR: $*" >&2; exit 1; }

# The same list as in install.sh: reference file in this folder, installed file.
# uninstall.sh comes last because it may be the copy that is running.
manifest() {
	echo "systemd/$UNIT $UNIT_DST"
	echo "systemd/$UNIT $XGS_ROOT/systemd/$UNIT"
	echo "driver/$UDEV_RULE /etc/udev/rules.d/$UDEV_RULE"
	echo "scripts/npuctl/$NM_CONF /etc/NetworkManager/conf.d/$NM_CONF"
	for f in $MV_SCRIPTS; do echo "scripts/mv7080/$f $XGS_ROOT/scripts/mv7080/$f"; done
	echo "scripts/mv7080/kea-dhcp4-lan.conf $XGS_ROOT/scripts/mv7080/kea-dhcp4-lan.conf"
	echo "scripts/npuctl/mvmgmt-link.sh $XGS_ROOT/scripts/npuctl/mvmgmt-link.sh"
	echo "scripts/tests/mvp-path-check.sh $XGS_ROOT/scripts/mv7080/mvp-path-check.sh"
	echo "scripts/tests/mvp-accel-compare.sh $XGS_ROOT/scripts/mv7080/mvp-accel-compare.sh"
	for f in Makefile mv7080_probe.c dkms.conf; do echo "driver/$f $XGS_ROOT/driver/$f"; done
	for f in preflight.sh install.sh uninstall.sh; do echo "$f $XGS_ROOT/$f"; done
}

# Remove an installed file unless it was changed after the install.
remove_managed() {
	ref=$1
	target=$2
	[ -e "$target" ] || [ -L "$target" ] || return 0
	if [ -f "$ref" ] && ! cmp -s "$ref" "$target"; then
		if [ "$REMOVE_ALL" != 1 ]; then
			echo "xgs126-uninstall: kept (differs from this folder): $target" >&2
			return 0
		fi
		install -D -p -m 0644 -- "$target" "$BACKUP_DIR$target"
		rm -f -- "$target"
		say "removed $target (differs from this folder, copy in $BACKUP_DIR)"
		return 0
	fi
	rm -f -- "$target"
	say "removed $target"
}

# Move a generated file out of the way, keeping a copy.
set_aside() {
	[ -e "$1" ] || return 0
	mkdir -p "$BACKUP_DIR"
	mv -- "$1" "$BACKUP_DIR/$(basename -- "$1")"
	say "removed $1 (copy in $BACKUP_DIR)"
}

remove_empty_dir() {
	[ -d "$1" ] || return 0
	rmdir -- "$1" 2>/dev/null || true
}

REMOVE_ALL=0
case "$#:${1:-}" in
0:) ;;
1:--remove-all) REMOVE_ALL=1 ;;
*) echo "usage: $0 [--remove-all]" >&2; exit 64 ;;
esac
[ "$(id -u)" -eq 0 ] || fail "run as root: sudo /bin/sh $SCRIPT_DIR/uninstall.sh"
for c in systemctl cmp sed; do
	command -v "$c" >/dev/null 2>&1 || fail "$c is required"
done

say "boot unit"
# Disabled only, never stopped: stopping it would end the DHCP clients of the WAN
# ports, which run under this unit.
if systemctl cat "$UNIT" >/dev/null 2>&1; then
	systemctl disable "$UNIT" >/dev/null 2>&1 || fail "could not disable $UNIT"
	say "disabled $UNIT (left running until power-off)"
fi

say "LAN DHCP server (Kea)"
KEA=
for u in kea-dhcp4-server kea-dhcp4; do	# Debian/Ubuntu, Fedora/RHEL
	if systemctl cat "$u.service" >/dev/null 2>&1; then KEA=$u; break; fi
done
KEA_REF=$SCRIPT_DIR/scripts/mv7080/kea-dhcp4-lan.conf
if [ -f "$KEA_CONF" ] && [ -f "$KEA_REF" ] && cmp -s "$KEA_REF" "$KEA_CONF"; then
	if [ -n "$KEA" ]; then
		systemctl disable --now "$KEA" >/dev/null 2>&1 || say "could not stop $KEA"
		say "stopped and disabled $KEA"
	fi
	if [ -f "$KEA_CONF.dist" ]; then
		# cp keeps the owner and mode the Kea package gave the file
		cp -- "$KEA_CONF.dist" "$KEA_CONF" && rm -f -- "$KEA_CONF.dist"
		say "restored the previous Kea configuration"
	else
		say "left $KEA_CONF in place (no earlier configuration to restore)"
	fi
elif [ -f "$KEA_CONF" ]; then
	say "kept $KEA_CONF and the Kea service: not the configuration from this folder"
fi

say "driver (DKMS)"
if [ -f "$SCRIPT_DIR/scripts/mv7080/mv7080-dkms-remove.sh" ]; then
	/bin/sh "$SCRIPT_DIR/scripts/mv7080/mv7080-dkms-remove.sh" || say "the DKMS removal reported a problem (see above)"
elif command -v dkms >/dev/null 2>&1; then
	dkms status 2>/dev/null | sed -n "s|^$DKMS_PKG/\([^,: ]*\).*|\1|p" | sort -u | while IFS= read -r v; do
		[ -n "$v" ] || continue
		dkms remove "$DKMS_PKG/$v" --all || true
	done
fi
for d in /usr/src/"$DKMS_PKG"-*; do
	[ -d "$d" ] || continue
	rm -rf -- "$d"
	say "removed $d"
done
set_aside "$MODPROBE_CONF"
set_aside "$DISABLE_CONF"
for f in "$MODPROBE_CONF".bak-*; do
	set_aside "$f"
done

say "scripts, driver source and boot unit"
manifest | while read -r src dst; do
	remove_managed "$SCRIPT_DIR/$src" "$dst"
done
# name used by earlier revisions of the installer; a file made by hand is kept
if [ -f "$NM_CONF_OLD" ] && grep -q 'set up by mvp-bringup.sh' "$NM_CONF_OLD"; then
	rm -f -- "$NM_CONF_OLD"
	say "removed $NM_CONF_OLD"
fi
# generated at install time, so there is nothing in this folder to compare with
if [ -e "$XGS_ROOT/driver/mv7080_probe.ko" ]; then
	rm -f -- "$XGS_ROOT/driver/mv7080_probe.ko"
	say "removed $XGS_ROOT/driver/mv7080_probe.ko"
fi
set_aside "$OPTS_DROPIN"
remove_empty_dir "${OPTS_DROPIN%/*}"
systemctl daemon-reload || say "systemctl daemon-reload failed"

for d in scripts/mv7080 scripts/npuctl scripts driver systemd; do
	remove_empty_dir "$XGS_ROOT/$d"
done
remove_empty_dir "$XGS_ROOT"
remove_empty_dir "${XGS_ROOT%/*}"
if [ -d "$XGS_ROOT" ] && [ "$REMOVE_ALL" = 1 ] && [ "$XGS_ROOT" = /usr/local/xgs126/linux ]; then
	mkdir -p "$BACKUP_DIR/usr/local/xgs126"
	cp -a -- "$XGS_ROOT" "$BACKUP_DIR/usr/local/xgs126/"
	rm -rf -- "$XGS_ROOT"
	remove_empty_dir "${XGS_ROOT%/*}"
	say "removed what was left under $XGS_ROOT (copy in $BACKUP_DIR)"
elif [ -d "$XGS_ROOT" ]; then
	say "still present under $XGS_ROOT (changed files, older copies or test logs):"
	find "$XGS_ROOT" -type f | sed 's/^/  /'
	say "to remove these too (copies are kept): sudo /bin/sh $SCRIPT_DIR/uninstall.sh --remove-all"
fi

# Firewall: the LAN rule, the LAN forwarding rule and the NPU link rules go. ufw stays enabled and the management
# subnet rule stays, so a remote session is not cut off.
# a.b.c.d/p -> network/p
xgs_net_of() {
	IFS=./ read -r a b c d p <<XGSNET
$1
XGSNET
	case "$a$b$c$d$p" in *[!0-9]* | '') return 1 ;; esac
	[ "$p" -ge 1 ] && [ "$p" -le 32 ] || return 1
	n=$(( ((a << 24) | (b << 16) | (c << 8) | d) & ((0xffffffff << (32 - p)) & 0xffffffff) ))
	echo "$(( (n >> 24) & 255 )).$(( (n >> 16) & 255 )).$(( (n >> 8) & 255 )).$(( n & 255 ))/$p"
}
# LAN bridge name and its subnet, from /etc/xgs-mv7080.conf or the defaults
xgs_lan_br() { ( set +eu; [ -r /etc/xgs-mv7080.conf ] && . /etc/xgs-mv7080.conf; echo "${MVP_LAN_BR:-br-lan}" ) 2>/dev/null; }
xgs_lan_net() {
	net=$(ip -o -4 route show dev "$(xgs_lan_br)" scope link 2>/dev/null | awk 'NR==1{print $1}')
	[ -n "$net" ] || net=$(xgs_net_of "$( ( set +eu; [ -r /etc/xgs-mv7080.conf ] && . /etc/xgs-mv7080.conf; echo "${MVP_LAN_ADDR:-10.4.4.10/28}" ) 2>/dev/null )") || net=
	echo "$net"
}
if command -v ufw >/dev/null 2>&1 && ufw status 2>/dev/null | grep -q '^Status: active'; then
	say "firewall (ufw)"
	for net in ${XGS_UFW_LAN_NETS:-$(xgs_lan_net)}; do
		case $net in none | *[!0-9./]*) continue ;; esac
		if ufw delete allow in from "$net" >/dev/null 2>&1; then say "removed the ufw rule for the LAN subnet $net"; fi
	done
	if ufw route delete allow in on "$(xgs_lan_br)" >/dev/null 2>&1; then say "removed the ufw forwarding rule for $(xgs_lan_br)"; fi
	npu_if=${XGS_NPU_LINK_IF:-mvmgmt0}
	case $npu_if in *[!A-Za-z0-9_.-]* | '') npu_if= ;; esac
	if [ -n "$npu_if" ]; then
		ufw delete deny in on "$npu_if" >/dev/null 2>&1 || true
		if ufw route delete deny in on "$npu_if" >/dev/null 2>&1; then say "removed the ufw rules for the NPU link $npu_if"; fi
	fi
	say "ufw stays enabled and the management subnet rule is kept (see: sudo ufw status numbered)"
fi

echo ""
if [ -d /sys/module/mv7080_probe ]; then
	say "done. The driver and the ports keep running until the appliance is powered off."
else
	say "done."
fi
LEFT="installed OS packages"
[ -e /etc/xgs-mv7080.conf ] && LEFT="$LEFT, /etc/xgs-mv7080.conf"
for f in /etc/xgs-nat-off /etc/xgs-wan-fw-off /etc/xgs-accel-off; do
	[ -e "$f" ] && LEFT="$LEFT, $f"
done
say "left in place: $LEFT, /var/log/xgs-mv7080-*.log, /var/backups/xgs126-linux"
exit 0
