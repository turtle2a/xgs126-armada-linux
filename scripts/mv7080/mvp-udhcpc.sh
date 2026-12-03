#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# busybox udhcpc event script for the mvpN front ports. Applies the leased
# address with route metric MVP_ROUTE_METRIC (1). The WAN port (MVP_IS_WAN=1)
# also gets a default route with that metric. DNS is not touched.
METRIC=${MVP_ROUTE_METRIC:-1}
case "$1" in
deconfig)
	ip -4 addr flush dev "$interface"
	;;
bound|renew)
	ip -4 addr replace "$ip/${mask:-24}" dev "$interface" metric "$METRIC" ||
		ip -4 addr replace "$ip/${mask:-24}" dev "$interface"
	# WAN port only: default route via the leased router, same metric
	if [ "${MVP_IS_WAN:-0}" = 1 ] && [ -n "${router:-}" ]; then
		for gw in $router; do
			ip -4 route replace default via "$gw" dev "$interface" metric "$METRIC"
			break
		done
	fi
	logger -t xgs-mv7080-mvp "$interface $1 $ip/${mask:-24} from ${serverid:-?} lease ${lease:-?}s"
	;;
esac
exit 0
