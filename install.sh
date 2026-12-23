#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# XGS126 (Armada NPU, PCI 11ab:7080) Linux installer: required packages (apt, dnf
# or yum), the mv7080_probe driver through DKMS, the boot unit, the front-port
# scripts and the LAN DHCP server (Kea).
#
# Usage: sudo /bin/sh install.sh [--replace-managed] [--no-dhcp]
#   --replace-managed  replace installed files that differ from this folder
#                      (the old ones are kept under /var/backups/xgs126-linux)
#   --no-dhcp          leave the LAN DHCP server (Kea) alone
# Firewall: ufw is installed and enabled with basic rules (management and LAN subnets in,
# everything else in blocked). XGS_UFW=0 before the command leaves the firewall alone; the
# other settings are listed at the "firewall (ufw)" step below.
# Undo:  sudo /bin/sh uninstall.sh
#
# Packages installed when missing (names for apt; dnf and yum use their own):
#   dkms build-essential linux-headers-<running kernel> kmod      (required)
#   iproute2 procps busybox ethtool pciutils iptables nftables
#   kea-dhcp4-server git gh curl tcpdump iperf3 net-tools bridge-utils ufw
# The same list as command lines is in docs/install-requirements.md.
#
# Nothing that is running is unloaded or restarted, apart from the LAN DHCP server
# when its configuration changes. The driver is first loaded at the next full
# power-off and power-on. NetworkManager and the USB Ethernet adapter are never
# touched. Check the hardware first with: sudo /bin/sh preflight.sh
set -eu
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
XGS_ROOT=/usr/local/xgs126/linux
UNIT=xgs-mv7080-mvmgmt-bringup.service
UNIT_DST=/etc/systemd/system/$UNIT
UDEV_RULE=71-mv7080-mvmgmt.rules
NM_CONF=zz-unmanaged-mv7080.conf
# name used by earlier revisions of this installer; read too early on Mint/Ubuntu
NM_CONF_OLD=/etc/NetworkManager/conf.d/99-unmanaged-mv7080.conf
OPTS_DROPIN=/etc/systemd/system/$UNIT.d/opts.conf
MODPROBE_CONF=/etc/modprobe.d/mv7080.conf
DISABLE_CONF=/etc/modprobe.d/mv7080-disable.conf
KEA_CONF=/etc/kea/kea-dhcp4.conf
BACKUP_ROOT=/var/backups/xgs126-linux
# the same default as scripts/mv7080/mv7080-dkms-install.sh
DEFAULT_OPTS="mgmt_cmd_test=1 mgmt_init_test=3 nwa_cmd_test=1 nwa_netdev=1 nwa_features=1 rx_queues=4"
MV_SCRIPTS="mvmgmt-bringup.sh mvp-bringup.sh mvp-udhcpc.sh mvp-nat.sh kea-lan-install.sh kea-lan-ctl.sh accel.sh mv7080-module-ctl.sh mv7080-dkms-install.sh mv7080-dkms-remove.sh mvp-nat-ctl.sh mvp-port-role.sh mvp-wan-fw.sh"
KVER=$(uname -r)
KDIR=/lib/modules/$KVER/build
STAMP=$(date +%Y%m%d-%H%M%S)
REPLACE_MANAGED=0
LAN_DHCP=1
STEP_NO=0
STEP_TOTAL=7
WARNINGS=0
APT_UPDATED=0

say() { echo "xgs126-install: $*"; }
# a warning is shown when it happens and listed again at the end
WARN_LIST=
warn() {
	echo "xgs126-install: WARNING: $*" >&2
	WARNINGS=$((WARNINGS + 1))
	WARN_LIST="$WARN_LIST
  - $*"
}
fail() { echo "xgs126-install: ERROR: $*" >&2; exit 1; }
# any stop before the end says so, and where: the scroll above it can be long
STEP_TITLE=
on_exit() {
	rc=$?
	[ -z "${TMP:-}" ] || rm -rf "$TMP"
	# 64 = wrong usage or --help: the usage text is the whole answer
	if [ "$rc" -ne 0 ] && [ "$rc" -ne 64 ]; then
		echo "" >&2
		if [ "$STEP_NO" = 0 ]; then
			echo "xgs126-install: *** INSTALL NOT COMPLETED: stopped before the first step ***" >&2
		else
			echo "xgs126-install: *** INSTALL NOT COMPLETED: stopped in step $STEP_NO of $STEP_TOTAL ($STEP_TITLE) ***" >&2
		fi
		echo "xgs126-install: the steps after it were not done. Fix the error shown above and run the installer again." >&2
	fi
}
trap on_exit EXIT
step() {
	STEP_NO=$((STEP_NO + 1))
	STEP_TITLE=$*
	echo ""
	echo "xgs126-install: [$STEP_NO/$STEP_TOTAL] $* ($(date +%H:%M:%S))"
}
have() { command -v "$1" >/dev/null 2>&1; }

for arg in "$@"; do
	case $arg in
	--replace-managed) REPLACE_MANAGED=1 ;;
	--no-dhcp) LAN_DHCP=0 ;;
	*) echo "usage: $0 [--replace-managed] [--no-dhcp]" >&2; exit 64 ;;
	esac
done

# src (in this folder), destination, mode
manifest() {
	for f in install.sh uninstall.sh preflight.sh; do echo "$f $XGS_ROOT/$f 0755"; done
	for f in Makefile mv7080_probe.c dkms.conf; do echo "driver/$f $XGS_ROOT/driver/$f 0644"; done
	for f in $MV_SCRIPTS; do echo "scripts/mv7080/$f $XGS_ROOT/scripts/mv7080/$f 0755"; done
	echo "scripts/mv7080/kea-dhcp4-lan.conf $XGS_ROOT/scripts/mv7080/kea-dhcp4-lan.conf 0644"
	echo "scripts/npuctl/mvmgmt-link.sh $XGS_ROOT/scripts/npuctl/mvmgmt-link.sh 0755"
	# kept next to accel.sh, which looks for mvp-path-check.sh there first
	echo "scripts/tests/mvp-path-check.sh $XGS_ROOT/scripts/mv7080/mvp-path-check.sh 0755"
	echo "scripts/tests/mvp-accel-compare.sh $XGS_ROOT/scripts/mv7080/mvp-accel-compare.sh 0755"
	echo "systemd/$UNIT $XGS_ROOT/systemd/$UNIT 0644"
	echo "systemd/$UNIT $UNIT_DST 0644"
	# keeps the name mvmgmt0, which the boot script waits for; without it some
	# distributions rename the control interface (enp1s0) and nothing starts
	echo "driver/$UDEV_RULE /etc/udev/rules.d/$UDEV_RULE 0644"
	# only where NetworkManager is installed: without it NetworkManager takes
	# the LAN ports out of the bridge and runs its own DHCP on the WAN port
	[ -d /etc/NetworkManager/conf.d ] &&
		echo "scripts/npuctl/$NM_CONF /etc/NetworkManager/conf.d/$NM_CONF 0644"
	return 0
}

have_npu() {
	for d in /sys/bus/pci/devices/*; do
		[ -r "$d/vendor" ] && [ -r "$d/device" ] || continue
		if [ "$(cat "$d/vendor")" = 0x11ab ] && [ "$(cat "$d/device")" = 0x7080 ]; then
			return 0
		fi
	done
	return 1
}

# module options the boot unit passes to the driver
unit_opts() {
	systemctl show "$UNIT" -p Environment 2>/dev/null |
		sed -n 's/.*MV7080_INSMOD_OPTS=\([^"]*\).*/\1/p'
}

kea_unit() {
	for u in kea-dhcp4-server kea-dhcp4; do	# Debian/Ubuntu, Fedora/RHEL
		if systemctl cat "$u.service" >/dev/null 2>&1; then echo "$u"; return 0; fi
	done
	return 0
}

pkg_install() {
	if [ "$PM_KIND" = apt ]; then
		if [ "$APT_UPDATED" = 0 ]; then
			APT_UPDATED=1
			"$PM" update -q || say "apt-get update failed (no internet connection?); continuing with the package lists already present"
		fi
		DEBIAN_FRONTEND=noninteractive NEEDRESTART_MODE=a "$PM" install -y --no-install-recommends \
			-o Dpkg::Options::=--force-confdef -o Dpkg::Options::=--force-confold "$@"
	else
		"$PM" install -y "$@"
	fi
}

PKGS=
add() { case " $PKGS " in *" $1 "*) ;; *) PKGS="$PKGS $1" ;; esac; }

step "checking the system"
[ "$(id -u)" -eq 0 ] || fail "run as root: sudo /bin/sh $SCRIPT_DIR/install.sh"
[ "$SCRIPT_DIR" != "$XGS_ROOT" ] || fail "run install.sh from the project folder, not from the installed copy in $XGS_ROOT"
for c in systemctl install cmp sed grep mktemp; do
	have "$c" || fail "$c is required (systemd, coreutils, diffutils, sed, grep)"
done
if ! have_npu; then
	[ "${XGS_ALLOW_NO_NPU:-0}" = 1 ] ||
		fail "no Armada NPU (PCI 11ab:7080) in this machine: this is not an XGS126. Nothing was changed."
	warn "no Armada NPU (PCI 11ab:7080) found; continuing because XGS_ALLOW_NO_NPU=1"
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/xgs126-install.XXXXXX")
trap 'exit 1' HUP INT TERM
manifest > "$TMP/manifest"

missing=0
differs=0
while read -r src dst mode; do
	if [ ! -f "$SCRIPT_DIR/$src" ]; then
		echo "  missing in this folder: $src" >&2
		missing=1
	elif [ -e "$dst" ] && ! cmp -s "$SCRIPT_DIR/$src" "$dst"; then
		differs=$((differs + 1))
		[ "$REPLACE_MANAGED" = 1 ] || echo "  differs from this folder: $dst" >&2
	fi
done < "$TMP/manifest"
[ "$missing" = 0 ] || fail "this folder is incomplete. Nothing was changed."
if [ "$differs" -gt 0 ] && [ "$REPLACE_MANAGED" != 1 ]; then
	fail "$differs installed file(s) differ from this folder. Nothing was changed. To replace them (the old ones are kept in $BACKUP_ROOT) run: sudo /bin/sh $SCRIPT_DIR/install.sh --replace-managed"
fi

BUILD=$(sed -n 's/^#define MV7080_BUILD "\(.*\)"/\1/p' "$SCRIPT_DIR/driver/mv7080_probe.c" | head -n 1)
[ -n "$BUILD" ] || fail "no MV7080_BUILD in $SCRIPT_DIR/driver/mv7080_probe.c"
DKMS_VER=$(echo "$BUILD" | tr '-' '.')

PM=
PM_KIND=
if have dnf; then PM=$(command -v dnf); PM_KIND=dnf
elif have yum; then PM=$(command -v yum); PM_KIND=yum
elif have apt-get; then PM=$(command -v apt-get); PM_KIND=apt
fi

# Read before anything is replaced, so options set on this appliance are kept.
OPTS=$(unit_opts)
[ -n "$OPTS" ] || OPTS=$(sed -n 's/^options mv7080_probe //p' "$MODPROBE_CONF" 2>/dev/null | head -n 1)
[ -n "$OPTS" ] || OPTS=$DEFAULT_OPTS
say "kernel $KVER, driver build $BUILD, package manager: ${PM_KIND:-none found}"
say "driver options: $OPTS"
[ "$differs" = 0 ] || say "$differs installed file(s) will be replaced; the old ones go to $BACKUP_ROOT/$STAMP"

step "required packages"
PKGS=
have dkms || add dkms
if [ "$PM_KIND" = apt ]; then
	{ have make && have gcc && have ld; } || add build-essential
	[ -f "$KDIR/Makefile" ] || add "linux-headers-$KVER"
else
	have make || add make
	have gcc || add gcc
	have ld || add binutils
	[ -f "$KDIR/Makefile" ] || add "kernel-devel-$KVER"
fi
{ have modinfo && have depmod && have modprobe; } || add kmod
if [ -n "$PKGS" ]; then
	[ -n "$PM" ] || fail "no dnf, yum or apt-get here; install these yourself and run again:$PKGS"
	say "installing build requirements:$PKGS"
	say "these are downloaded with $PM_KIND: an internet connection is needed"
	# shellcheck disable=SC2086
	pkg_install $PKGS ||
		fail "could not download or install:$PKGS (check the internet connection; on RHEL-type systems dkms comes from EPEL; the kernel headers must match the running kernel $KVER)"
else
	say "build requirements already present (dkms, compiler, kernel headers)"
fi
for c in dkms make gcc ld modinfo depmod modprobe; do
	have "$c" || fail "$c is still missing after the package install"
done
[ -f "$KDIR/Makefile" ] ||
	fail "kernel headers for the running kernel are missing ($KDIR). Install them, or boot the newest installed kernel, and run again."

PKGS=
if [ "$PM_KIND" = apt ]; then
	{ have ip && have tc; } || add iproute2
	have sysctl || add procps
else
	have ip || add iproute
	have tc || add iproute-tc
	have sysctl || add procps-ng
fi
have busybox || add busybox
have ethtool || add ethtool
have lspci || add pciutils
{ have iptables || have nft; } || add iptables
# tools used by the test scripts, the update script and for fault-finding
have nft || add nftables
have git || add git
have gh || add gh
have curl || add curl
have tcpdump || add tcpdump
have iperf3 || add iperf3
have ifconfig || add net-tools
have brctl || add bridge-utils
# the firewall: part of the standard install (XGS_UFW=0 leaves it out; not next to an active firewalld)
[ "${XGS_UFW:-1}" != 1 ] || systemctl is-active --quiet firewalld 2>/dev/null || have ufw || add ufw
if [ -n "$PKGS" ]; then
	if [ -z "$PM" ]; then
		warn "no dnf, yum or apt-get here; install these yourself:$PKGS"
	else
		say "installing runtime requirements and tools:$PKGS"
		say "these are downloaded with $PM_KIND: an internet connection is needed"
		# shellcheck disable=SC2086
		if ! pkg_install $PKGS; then
			for p in $PKGS; do
				pkg_install "$p" || warn "could not download or install $p (no internet connection?)"
			done
		fi
	fi
else
	say "runtime requirements and tools already present (ip, tc, busybox, ethtool, nft, git, gh, curl, tcpdump, iperf3, net-tools, bridge-utils)"
fi
have ip || fail "the ip command (iproute2) is required"
if have busybox && busybox --list 2>/dev/null | grep -qx udhcpc; then
	:
else
	warn "busybox with the udhcpc applet is missing: the WAN ports will not request a DHCP address"
fi
have ethtool || warn "ethtool is missing: port speed, transceiver and wire-rate checks will not work"
{ have iptables || have nft; } || warn "neither iptables nor nft found: NAT will not be applied"

step "installing the scripts, driver source and boot unit"
replaced=0
while read -r src dst mode; do
	if [ -e "$dst" ]; then
		if cmp -s "$SCRIPT_DIR/$src" "$dst"; then
			chmod "$mode" "$dst"
			continue
		fi
		install -D -p -m 0644 -- "$dst" "$BACKUP_ROOT/$STAMP$dst"
		replaced=$((replaced + 1))
	fi
	install -D -m "$mode" -- "$SCRIPT_DIR/$src" "$dst"
	say "installed $dst"
done < "$TMP/manifest"
[ "$replaced" = 0 ] || say "$replaced replaced file(s) kept in $BACKUP_ROOT/$STAMP"
# only the copy an earlier revision of this installer wrote; a file of the same
# name made by hand is left alone
if [ -f "$NM_CONF_OLD" ] && [ -e "/etc/NetworkManager/conf.d/$NM_CONF" ] &&
	grep -q 'set up by mvp-bringup.sh' "$NM_CONF_OLD"; then
	install -D -p -m 0644 -- "$NM_CONF_OLD" "$BACKUP_ROOT/$STAMP$NM_CONF_OLD"
	rm -f -- "$NM_CONF_OLD"
	say "removed $NM_CONF_OLD (replaced by $NM_CONF, copy kept in $BACKUP_ROOT/$STAMP)"
fi

systemctl daemon-reload
if [ -z "$(unit_opts)" ]; then
	mkdir -p "${OPTS_DROPIN%/*}"
	printf '# Written by install.sh: options the boot unit passes to the mv7080_probe driver.\n[Service]\nEnvironment="MV7080_INSMOD_OPTS=%s"\n' "$OPTS" > "$OPTS_DROPIN"
	systemctl daemon-reload
	say "wrote $OPTS_DROPIN"
else
	say "driver options of the boot unit kept as they are"
fi

# Fallback copy the boot script loads when DKMS has no module: only a module
# built from this source for the running kernel is worth installing.
KO_SRC=$SCRIPT_DIR/driver/mv7080_probe.ko
if [ -f "$KO_SRC" ] &&
   [ "$(modinfo -F version "$KO_SRC" 2>/dev/null || true)" = "$BUILD" ] &&
   [ "$(modinfo -F vermagic "$KO_SRC" 2>/dev/null | cut -d' ' -f1)" = "$KVER" ] &&
   ! cmp -s "$KO_SRC" "$XGS_ROOT/driver/mv7080_probe.ko"; then
	install -D -m 0644 -- "$KO_SRC" "$XGS_ROOT/driver/mv7080_probe.ko"
	say "installed $XGS_ROOT/driver/mv7080_probe.ko (fallback copy, build $BUILD)"
fi

step "driver (DKMS build for kernel $KVER, about a minute)"
if [ "$(modinfo -F version mv7080_probe 2>/dev/null || true)" = "$BUILD" ] &&
   [ "$(modinfo -F vermagic mv7080_probe 2>/dev/null | cut -d' ' -f1)" = "$KVER" ] &&
   cmp -s "$SCRIPT_DIR/driver/mv7080_probe.c" "/usr/src/mv7080-probe-$DKMS_VER/mv7080_probe.c" &&
   grep -qx 'blacklist mv7080_probe' "$MODPROBE_CONF" 2>/dev/null &&
   grep -qx "options mv7080_probe $OPTS" "$MODPROBE_CONF" 2>/dev/null; then
	say "build $BUILD is already installed for $KVER; nothing to rebuild"
else
	MV7080_DRIVER_DIR="$SCRIPT_DIR/driver" /bin/sh "$SCRIPT_DIR/scripts/mv7080/mv7080-dkms-install.sh" ||
		fail "the DKMS build or install failed (see the messages above)"
fi
KO=$(modinfo -n mv7080_probe 2>/dev/null || true)
[ -n "$KO" ] || fail "no mv7080_probe module is installed for kernel $KVER"
[ "$(modinfo -F vermagic mv7080_probe 2>/dev/null | cut -d' ' -f1)" = "$KVER" ] ||
	fail "the installed module $KO was not built for kernel $KVER"
modinfo -F alias mv7080_probe 2>/dev/null | grep -qi '^pci:v000011ABd00007080' ||
	fail "the installed module $KO does not claim the NPU (PCI 11ab:7080)"
say "module: $KO"

step "LAN DHCP server (Kea)"
if [ "$LAN_DHCP" != 1 ]; then
	say "skipped (--no-dhcp). To set it up later: sudo /bin/sh $XGS_ROOT/scripts/mv7080/kea-lan-install.sh"
else
	KEA=$(kea_unit)
	if [ -z "$KEA" ]; then
		if [ "$PM_KIND" = apt ]; then kea_pkg=kea-dhcp4-server; else kea_pkg=kea; fi
		if [ -n "$PM" ]; then
			say "installing $kea_pkg"
			pkg_install "$kea_pkg" || warn "could not install $kea_pkg"
		fi
		KEA=$(kea_unit)
	fi
	if [ -z "$KEA" ]; then
		warn "no Kea DHCPv4 service: the LAN ports will not hand out addresses"
	elif cmp -s "$SCRIPT_DIR/scripts/mv7080/kea-dhcp4-lan.conf" "$KEA_CONF"; then
		systemctl enable "$KEA" >/dev/null 2>&1 || warn "could not enable $KEA"
		if systemctl is-active --quiet "$KEA"; then
			say "$KEA already has the LAN configuration; not restarted"
		elif [ -d /sys/class/net/br-lan ] && systemctl start "$KEA" >/dev/null 2>&1; then
			say "$KEA already has the LAN configuration; it was stopped and has been started"
		else
			say "$KEA already has the LAN configuration; it starts at the next power-on"
		fi
	else
		if [ -e "$KEA_CONF" ] && [ ! -e "$KEA_CONF.dist" ]; then
			cp -p -- "$KEA_CONF" "$KEA_CONF.dist"
			say "kept the previous Kea configuration as $KEA_CONF.dist"
		fi
		/bin/sh "$SCRIPT_DIR/scripts/mv7080/kea-lan-install.sh" ||
			warn "the LAN DHCP configuration was not installed (see the messages above)"
	fi
	say "to switch the LAN DHCP server off or on: sudo /bin/sh $XGS_ROOT/scripts/mv7080/kea-lan-ctl.sh disable|enable|status"
fi

step "boot unit"
if [ -e "$DISABLE_CONF" ]; then
	say "the driver is switched off with mv7080-module-ctl.sh ($DISABLE_CONF); left that way"
	say "to allow it again: sudo /bin/sh $XGS_ROOT/scripts/mv7080/mv7080-module-ctl.sh enable"
else
	systemctl enable "$UNIT" >/dev/null 2>&1 || fail "could not enable $UNIT"
	say "$UNIT is $(systemctl is-enabled "$UNIT" 2>/dev/null || echo unknown) (not started or restarted now)"
fi
[ ! -e /etc/xgs-accel-off ] || say "note: firewall acceleration stays off at boot while /etc/xgs-accel-off exists"
[ ! -e /etc/xgs-nat-off ] || say "note: NAT stays off at boot while /etc/xgs-nat-off exists"

step "firewall (ufw)"
# ufw is installed and enabled here, and stays enabled at boot. Basic inbound rules by source
# subnet, none tied to a port name: the management subnet(s) and the LAN subnet, plus forwarding
# from the LAN bridge, and a deny for the NPU control link. Everything else inbound, including the WAN ports, is left to ufw's default
# deny; outbound to its default allow. The WAN firewall (mvp-wan-fw.sh) is separate and stays on.
#   XGS_UFW=0            leave the firewall alone (nothing installed, enabled or changed)
#   XGS_UFW_MGMT_NET=    management subnet(s); default: the subnet of every port that is not an
#                        NPU port and has an address now (so a USB Ethernet adapter needs no name)
#   XGS_UFW_LAN_NETS=    LAN subnet(s); default: the LAN bridge's; "none" adds no LAN rule
#   XGS_UFW_FORCE=1      enable ufw even when no management subnet was found
#   XGS_UFW_NPU_ISOLATE=0  no rules for the NPU control link (XGS_NPU_LINK_IF names it; default mvmgmt0)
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
ufw_active() { ufw status 2>/dev/null | grep -q '^Status: active'; }
ufw_mgmt_nets() {
	if [ -n "${XGS_UFW_MGMT_NET:-}" ]; then
		echo "$XGS_UFW_MGMT_NET"
		return 0
	fi
	lan_br=$(xgs_lan_br)
	ip -o -4 route show scope link 2>/dev/null | while read -r net _ dev _; do
		case $dev in lo | mvp* | mvmgmt* | "$lan_br" | br-lan* | docker* | virbr* | veth* | tun* | tap* | wg*) continue ;; esac
		case $net in 169.254.* | *[!0-9./]* | '') continue ;; esac
		echo "$net"
	done | sort -u
}
UFW_MGMT_OK=0
ufw_rules() {
	for mgmt_net in $(ufw_mgmt_nets); do
		case $mgmt_net in *[!0-9./]*) warn "ufw: skipping invalid management subnet $mgmt_net"; continue ;; esac
		if ufw allow in from "$mgmt_net" >/dev/null; then
			say "ufw: allow in from $mgmt_net (management subnet)"
			UFW_MGMT_OK=1
		fi
	done
	[ "$UFW_MGMT_OK" = 1 ] || warn "ufw: no management subnet found (no port outside the NPU has an address); set XGS_UFW_MGMT_NET=<subnet> and run the installer again"
	lan_nets=${XGS_UFW_LAN_NETS:-$(xgs_lan_net)}
	if [ "$lan_nets" != none ]; then
		for net in $lan_nets; do
			case $net in *[!0-9./]*) warn "ufw: skipping invalid LAN subnet $net"; continue ;; esac
			if ufw allow in from "$net" >/dev/null; then say "ufw: allow in from $net (LAN subnet)"; fi
		done
	fi
	# ufw drops forwarded traffic by default: let the LAN bridge out
	lan_br=$(xgs_lan_br)
	if ufw route allow in on "$lan_br" >/dev/null; then say "ufw: forwarding allowed from $lan_br"; fi
	# The NPU is a separate system with DMA into the host: nothing new comes in from its control
	# link and nothing is forwarded from it. Replies to what the host started and ICMPv6 still pass
	# (ufw's own first rules). Put first, ahead of the subnet rules.
	if [ "${XGS_UFW_NPU_ISOLATE:-1}" = 1 ]; then
		npu_if=${XGS_NPU_LINK_IF:-mvmgmt0}
		case $npu_if in *[!A-Za-z0-9_.-]* | '') warn "ufw: invalid NPU link name $npu_if; NPU link rules skipped"; npu_if= ;; esac
		if [ -n "$npu_if" ]; then
			ufw insert 1 deny in on "$npu_if" >/dev/null 2>&1 || ufw deny in on "$npu_if" >/dev/null || true
			ufw route insert 1 deny in on "$npu_if" >/dev/null 2>&1 || ufw route deny in on "$npu_if" >/dev/null || true
			say "ufw: nothing in and nothing forwarded from the NPU link $npu_if"
		fi
	fi
}
if [ "${XGS_UFW:-1}" != 1 ]; then
	say "skipped (XGS_UFW=${XGS_UFW:-}); the firewall is left as it is"
elif systemctl is-active --quiet firewalld 2>/dev/null; then
	warn "firewalld is active; ufw is not enabled next to it. The firewall rules are yours to set"
elif ! have ufw; then
	warn "ufw is not installed: the appliance's own services are not firewalled (the WAN firewall still closes the WAN ports)"
elif ufw_active; then
	say "ufw is already active: adding the basic rules"
	ufw_rules
else
	# the allow rules go in first, so a session from the management or the LAN subnet survives the enable
	ufw_rules
	if [ "$UFW_MGMT_OK" = 1 ] || [ "${XGS_UFW_FORCE:-0}" = 1 ]; then
		if ufw --force enable >/dev/null; then say "ufw enabled (also at boot)"; fi
		systemctl enable ufw.service >/dev/null 2>&1 || true
	else
		warn "ufw NOT enabled: without a management rule it could lock you out. Set XGS_UFW_MGMT_NET=<subnet>, or XGS_UFW_FORCE=1 to enable anyway"
	fi
fi

# Name resolution for the appliance itself (git, package updates over SSH).
# /etc/resolv.conf must name at least one DNS server other than this host.
# When it does not, keep a copy and put two public servers first; lines already
# in the file stay below them. A file that names an outside server is left
# alone, and no NetworkManager profile is changed.
dns_remote=$(awk '$1 == "nameserver" && $2 !~ /^(127\.|::1$)/ { print $2 }' /etc/resolv.conf 2>/dev/null || true)
if [ -z "$dns_remote" ]; then
	if [ -L /etc/resolv.conf ]; then
		say "note: /etc/resolv.conf is a link to $(readlink /etc/resolv.conf) (managed by a local resolver); left unchanged"
	else
		[ -e /etc/resolv.conf ] && cp -p /etc/resolv.conf /etc/resolv.conf.xgs-bak
		{
			printf 'nameserver 9.9.9.9\nnameserver 64.6.64.6\n'
			if [ -e /etc/resolv.conf ]; then cat /etc/resolv.conf.xgs-bak; fi
		} > /etc/resolv.conf.xgs-new && mv /etc/resolv.conf.xgs-new /etc/resolv.conf
		say "/etc/resolv.conf named no outside DNS server: added 9.9.9.9 and 64.6.64.6 (a previous file is kept as /etc/resolv.conf.xgs-bak)"
		say "NetworkManager can rewrite this file at a reboot; to keep your own servers, set them on the management adapter"
	fi
fi

echo ""
LOADED=$(cat /sys/module/mv7080_probe/version 2>/dev/null || true)
if [ -z "$LOADED" ]; then
	say "done. Power the appliance fully off and on again (a reboot is not enough) to load the driver."
elif [ "$LOADED" = "$BUILD" ]; then
	say "done. Driver build $BUILD is loaded and running; nothing was interrupted."
else
	say "done. Build $LOADED keeps running; build $BUILD loads after a full power-off and power-on."
fi
say "status after start-up: sudo /bin/sh $XGS_ROOT/scripts/mv7080/accel.sh show"
say "settings (ports, NAT, acceleration): /etc/xgs-mv7080.conf, described at the top of $XGS_ROOT/scripts/mv7080/mvp-bringup.sh"
[ "$WARNINGS" = 0 ] || say "$WARNINGS warning(s) need attention:$WARN_LIST"
exit 0
