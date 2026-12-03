#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Registers the mv7080_probe driver source with DKMS, builds and installs it for
# the running kernel, so it is rebuilt automatically when the kernel is updated.
# The module is NOT loaded here and is blacklisted from automatic loading: only
# xgs-mv7080-mvmgmt-bringup.service loads it, in the usual bring-up order.
#
# Usage: sudo /bin/sh mv7080-dkms-install.sh
# Undo:  sudo /bin/sh mv7080-dkms-remove.sh
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
command -v dkms >/dev/null 2>&1 || { echo "FAIL: dkms is not installed (apt install dkms)" >&2; exit 1; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
DRV=${MV7080_DRIVER_DIR:-"$HERE/../../driver"}
PKG=mv7080-probe
UNIT=xgs-mv7080-mvmgmt-bringup.service
CONF=/etc/modprobe.d/mv7080.conf
for f in mv7080_probe.c Makefile dkms.conf; do
	[ -f "$DRV/$f" ] || { echo "FAIL: $DRV/$f missing" >&2; exit 1; }
done
BUILD=$(sed -n 's/^#define MV7080_BUILD "\(.*\)"/\1/p' "$DRV/mv7080_probe.c" | head -n 1)
[ -n "$BUILD" ] || { echo "FAIL: no MV7080_BUILD in $DRV/mv7080_probe.c" >&2; exit 1; }
VER=$(echo "$BUILD" | tr '-' '.')
SRC=/usr/src/$PKG-$VER
KVER=$(uname -r)
echo "mv7080-dkms: build $BUILD -> $PKG/$VER for kernel $KVER"

# one registered version at a time
dkms status 2>/dev/null | sed -n "s|^$PKG/\([^,: ]*\).*|\1|p" | sort -u | while IFS= read -r old; do
	[ -n "$old" ] || continue
	echo "mv7080-dkms: removing registered $PKG/$old"
	dkms remove "$PKG/$old" --all >/dev/null 2>&1 || true
	[ "$old" = "$VER" ] || [ ! -d "/usr/src/$PKG-$old" ] || mv -- "/usr/src/$PKG-$old" "/usr/src/$PKG-$old.old-$(date +%Y%m%d-%H%M%S)"
done
mkdir -p "$SRC"
install -m 0644 -- "$DRV/mv7080_probe.c" "$DRV/Makefile" "$SRC/"
sed "s/@VERSION@/$VER/" "$DRV/dkms.conf" > "$SRC/dkms.conf"
dkms add "$PKG/$VER"
dkms build "$PKG/$VER" -k "$KVER"
dkms install "$PKG/$VER" -k "$KVER" --force

OPTS=$(systemctl show "$UNIT" -p Environment 2>/dev/null | sed -n 's/.*MV7080_INSMOD_OPTS=\([^"]*\).*/\1/p')
[ -n "$OPTS" ] || OPTS="mgmt_cmd_test=1 mgmt_init_test=3 nwa_cmd_test=1 nwa_netdev=1 nwa_features=1 rx_queues=4"
[ ! -f "$CONF" ] || cp -p -- "$CONF" "$CONF.bak-$(date +%Y%m%d-%H%M%S)"
cat > "$CONF" <<CONF_EOF
# Written by mv7080-dkms-install.sh.
# No automatic loading when the PCI device is seen: the NPU handshake happens once
# per power cycle and must run in the bring-up order of $UNIT.
blacklist mv7080_probe
# The same options the unit passes, so a manual "modprobe mv7080_probe" gets them too.
options mv7080_probe $OPTS
CONF_EOF
echo "mv7080-dkms: wrote $CONF"

KO=$(modinfo -n mv7080_probe 2>/dev/null || true)
[ -n "$KO" ] || { echo "FAIL: modinfo does not find mv7080_probe after the install" >&2; exit 1; }
GOT=$(modinfo -F version mv7080_probe 2>/dev/null || true)
echo "mv7080-dkms: module  $KO"
echo "mv7080-dkms: version ${GOT:-?} (source build $BUILD), vermagic $(modinfo -F vermagic mv7080_probe | cut -d' ' -f1)"
[ "$GOT" = "$BUILD" ] || echo "mv7080-dkms: WARNING: the installed module reports '$GOT', expected '$BUILD'"
dkms status | grep "^$PKG" || true
echo "mv7080-dkms: done. Nothing was loaded; takes effect at the next full power-off."
echo "mv7080-dkms: the installed boot script must be the current one, which loads it with modprobe (install.sh puts it in place)."
