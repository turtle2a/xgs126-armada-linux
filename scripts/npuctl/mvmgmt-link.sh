#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Host-side bring-up for the mvmgmt control-plane link (mvmgmt0), created by
# the mv7080 driver's Stage 3 rings. The NPU side here is firmware, not a
# separate OS, so there is no coprocessor console/ssh path to manage (unlike
# the xgs2300 OCTEON tooling this was forked from).
set -eu

LINK=${NPU_MGMT_IF:-mvmgmt0}

require_link() {
	ip link show dev "$LINK" >/dev/null 2>&1 ||
		{ echo "no management-link interface: $LINK (driver not loaded / rings not up yet?)" >&2; return 1; }
}

# NOTE: on the appliance's original firmware mvmgmt0 carries NO IPv4 address at
# all -- only a /64 IPv6 link-local address (fe80::.../64). The
# 169.254.x.x/30 scheme previously used here was confirmed (via real Rx
# frame capture: the target only ever sends IPv6 ND/MLD multicast, never an
# ARP reply) to belong to a *different* interface (pport_l254), not
# mvmgmt0. So there is nothing to assign/firewall here -- the kernel
# auto-assigns the link-local address as soon as the link is up.
npu_lladdr() {
	# Learn the NPU's link-local address from the IPv6 neighbour table,
	# populated by its own periodic ND/MLD multicast traffic (no active
	# probe needed, but a quick ping to the all-nodes multicast nudges it
	# if the table is still empty).
	addr=$(ip -6 neigh show dev "$LINK" 2>/dev/null | awk '$1 ~ /^fe80:/ {print $1; exit}')
	if [ -z "$addr" ]; then
		ping6 -I "$LINK" -c 1 -W 2 ff02::1 >/dev/null 2>&1 || true
		addr=$(ip -6 neigh show dev "$LINK" 2>/dev/null | awk '$1 ~ /^fe80:/ {print $1; exit}')
	fi
	printf '%s\n' "$addr"
}

# mvmgmt0 also gets a udev predictable-name altname (e.g. enp1s0), which makes
# NetworkManager auto-detect and try to manage/DHCP it, racing our own static
# addressing below. Install a drop-in telling NM to leave the mv7080 driver's
# netdevs alone entirely.
unmanage_nm() {
	command -v nmcli >/dev/null 2>&1 || return 0
	script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
	src="$script_dir/99-unmanaged-mvmgmt.conf"
	dst=/etc/NetworkManager/conf.d/99-unmanaged-mvmgmt.conf
	[ -f "$src" ] || { echo "99-unmanaged-mvmgmt.conf not found next to $0" >&2; return 1; }
	if ! cmp -s "$src" "$dst" 2>/dev/null; then
		cp "$src" "$dst" && nmcli general reload conf 2>/dev/null
	fi
}

host_up() {
	require_link
	unmanage_nm || echo "$LINK: could not install the NetworkManager unmanaged-device rule" >&2
	ip link set dev "$LINK" up
}

case ${1:-status} in
assign|start)
	host_up
	echo "$LINK is up (IPv6 link-local only, no IPv4)"
	;;
status)
	if ! ip link show dev "$LINK" >/dev/null 2>&1; then
		echo "management-link interface unavailable; set NPU_MGMT_IF after the driver creates it"
		exit 0
	fi
	ip -brief address show dev "$LINK"
	ip link show dev "$LINK" | head -1
	npu_addr=$(npu_lladdr)
	if [ -z "$npu_addr" ]; then
		echo "NPU link-local address: not yet learned (no ND/MLD traffic seen)"
	elif ping6 -I "$LINK" -c 2 -W 2 "$npu_addr" >/dev/null 2>&1; then
		echo "NPU $npu_addr%$LINK: reachable"
	else
		echo "NPU $npu_addr%$LINK: not reachable"
	fi
	;;
*)
	echo "usage: $0 assign|start|status" >&2
	exit 2
	;;
esac
