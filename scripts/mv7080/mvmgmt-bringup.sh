#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Bring up mv7080/mvmgmt0 at boot: load the driver (ring bring-up and the
# pattern-detect handshake both happen in-kernel at probe time), wait for mvmgmt0 to appear, then assign its
# IPv6 link-local address via mvmgmt-link.sh.
#
# mv7080 has no sysfs state attributes (no sdp_state/sdp_start/sdp_handshake/
# barmap_rescan/sriov_vfs -- those are octep-only and do not exist on this
# driver). Ring arming and the pattern-detect wait are internal to
# mv7080_probe.c and cannot be observed or driven from sysfs today.
#
# IMPORTANT: pattern-detect is one-shot per real appliance power-cycle; a
# PCI function reset or sysfs bus reset does NOT re-arm it (confirmed on
# hardware). If mvmgmt0
# already came up once since the last real power-cycle, a reload here will
# just wait on the driver's internal 5s retry warnings indefinitely.
set -u

LOGFILE=${LOGFILE:-/var/log/xgs-mv7080-bringup.log}
LOGTAG=${LOGTAG:-xgs-mv7080-bringup}
IFACE=${MV7080_IFACE:-mvmgmt0}
WAIT_S=${MV7080_BRINGUP_WAIT_S:-540}
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LINK_SCRIPT=${MV7080_LINK_SCRIPT:-"$SCRIPT_DIR/../npuctl/mvmgmt-link.sh"}
KMSG_AVAILABLE=0
[ -w /dev/kmsg ] && KMSG_AVAILABLE=1

log() {
	message=$*
	printf '%s %s\n' "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" "$message" \
		>>"$LOGFILE" 2>/dev/null || true
	if [ "$KMSG_AVAILABLE" -eq 1 ] &&
	   ! printf '<6>xgs-mv7080-bringup: %s\n' "$message" >/dev/kmsg 2>/dev/null; then
		KMSG_AVAILABLE=0
	fi
	if [ -t 1 ]; then
		echo "$message"
	elif command -v logger >/dev/null 2>&1; then
		logger -t "$LOGTAG" -p daemon.notice -- "$message" || true
	fi
}

fail() {
	log "ERROR: $*"
	# Match only the kernel driver's own log lines, never our own
	# "xgs-mv7080-bringup:" kmsg entries -- otherwise each restart would
	# re-log the prior run's dmesg dump, snowballing without bound.
	command -v dmesg >/dev/null 2>&1 &&
		dmesg 2>&1 | grep -E 'mv7080 0000:|mvmgmt:|11ab:7080' | tail -n 40 |
		while IFS= read -r line || [ -n "$line" ]; do
			log "dmesg: $line"
		done
	exit 1
}

# Fallback when DKMS has no module: the copy install.sh puts in a root-owned folder.
# A file from a folder a user can write to is never loaded.
MODULE_INST=/usr/local/xgs126/linux/driver/mv7080_probe.ko
MODULE=${MV7080_MODULE_KO:-$MODULE_INST}
if [ -r "$MODULE" ] && [ "$(modinfo -F vermagic "$MODULE" 2>/dev/null | cut -d' ' -f1)" != "$(uname -r)" ]; then
	log "module $MODULE is not built for kernel $(uname -r)"
fi
# A DKMS-installed module (mv7080-dkms-install.sh) is loaded by name; if that
# does not load it, or MV7080_MODULE_KO / the file /etc/xgs-mv7080-no-dkms says
# otherwise, the file chosen above is used.
if ! grep -q '^mv7080_probe ' /proc/modules 2>/dev/null &&
   [ -z "${MV7080_MODULE_KO:-}" ] && [ ! -e /etc/xgs-mv7080-no-dkms ]; then
	DKMS_KO=$(modinfo -n mv7080_probe 2>/dev/null || true)
	if [ -n "$DKMS_KO" ]; then
		log "loading mv7080_probe with modprobe ($DKMS_KO)"
		modprobe mv7080_probe ${MV7080_INSMOD_OPTS:-} 2>&1 | while IFS= read -r line || [ -n "$line" ]; do
			log "modprobe: $line"
		done
		grep -q '^mv7080_probe ' /proc/modules 2>/dev/null ||
			log "modprobe did not load mv7080_probe; falling back to $MODULE"
	fi
fi
grep -q '^mv7080_probe ' /proc/modules 2>/dev/null || {
	[ -r "$MODULE" ] || fail "module not found: $MODULE"
	[ -z "$(find "$MODULE" \( ! -user root -o -perm -020 -o -perm -002 \) 2>/dev/null)" ] ||
		fail "refusing $MODULE: it must belong to root and not be writable by others"
	log "loading $MODULE"
	insmod "$MODULE" ${MV7080_INSMOD_OPTS:-} 2>&1 | while IFS= read -r line || [ -n "$line" ]; do
		log "insmod: $line"
	done
}
grep -q '^mv7080_probe ' /proc/modules 2>/dev/null ||
	fail "mv7080_probe did not load"

log "waiting up to ${WAIT_S}s for $IFACE (the driver retries the pattern-detect handshake indefinitely; a long wait here is expected after a real power-cycle, not a failure)"
t=0
while [ "$t" -lt "$WAIT_S" ]; do
	ip link show "$IFACE" >/dev/null 2>&1 && break
	sleep 1
	t=$((t + 1))
done
ip link show "$IFACE" >/dev/null 2>&1 ||
	fail "$IFACE did not appear after ${WAIT_S}s"

log "assigning IPv6 link-local address on $IFACE"
sh "$LINK_SCRIPT" assign || fail "mvmgmt-link.sh assign failed"

# Front ports: raise every external mvpN and start a DHCP client (busybox
# udhcpc, no NetworkManager) on those with link. Runs in the background so
# the unit does not wait on the link timers.
MVP_SCRIPT=${MV7080_MVP_SCRIPT:-"$SCRIPT_DIR/mvp-bringup.sh"}
if [ -f "$MVP_SCRIPT" ]; then
	sh "$MVP_SCRIPT" >/dev/null 2>&1 &
	log "front-port bring-up started ($MVP_SCRIPT)"
else
	log "$MVP_SCRIPT not found, front ports left down"
fi

# Snapshots of the driver's kernel log lines (link-up, NWA ordering, rxdiag) for
# the status scripts. Root and group adm only: the kernel log is not public.
DMESG_SNAP=${MV7080_DMESG_SNAP:-/var/log/xgs-mv7080-dmesg.log}
(
	for d in 20 40 90 150 300; do
		sleep "$d"
		{
			echo "=== $(date -u +%FT%TZ) uptime $(cut -d' ' -f1 /proc/uptime)s build $(cat /sys/module/mv7080_probe/version 2>/dev/null)"
			dmesg | grep -E 'mv7080|mvp[0-9]' | tail -150
			for p in /sys/class/net/mvp*; do
				[ -d "$p" ] && echo "$(basename "$p") rx=$(cat "$p/statistics/rx_packets") tx=$(cat "$p/statistics/tx_packets") carrier=$(cat "$p/carrier" 2>/dev/null)"
			done
		} > "$DMESG_SNAP.tmp" 2>&1 && mv "$DMESG_SNAP.tmp" "$DMESG_SNAP" && chmod 640 "$DMESG_SNAP" &&
			{ chgrp adm "$DMESG_SNAP" 2>/dev/null || true; }
	done
) &

log "mvmgmt0 bring-up complete"
exit 0
