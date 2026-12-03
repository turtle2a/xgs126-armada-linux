#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# XGS125/126 Linux preflight. Read-only: reports what it finds and changes
# nothing on the system. Run as root on the appliance, before install.sh.
set -u

PATH=/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin
export PATH

warn=0
say()  { printf '%s\n' "$*"; }
ok()   { printf '  [ ok ] %s\n' "$*"; }
note() { printf '  [warn] %s\n' "$*"; warn=$((warn + 1)); }

say "XGS125/126 Linux preflight (read-only)"
say ""

say "System"
if [ -r /etc/os-release ]; then
    . /etc/os-release
    say "  distro: ${PRETTY_NAME:-unknown}"
fi
say "  kernel: $(uname -r)"
say "  arch:   $(uname -m)"
say "  cpu:    $(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2- | sed 's/^ //')"
say "  cpus:   $(grep -c '^processor' /proc/cpuinfo 2>/dev/null)"
say "  mem:    $(awk '/MemTotal/ {print $2 " kB"}' /proc/meminfo 2>/dev/null)"
[ "$(id -u)" = "0" ] && ok "running as root" || note "not root; some checks may be empty"
[ -d /sys/firmware/efi ] && say "  boot:   UEFI" || say "  boot:   legacy/BIOS"

say ""
say "Serial console"
say "  cmdline: $(cat /proc/cmdline 2>/dev/null)"
if grep -q 'console=ttyS0,115200' /proc/cmdline 2>/dev/null; then
    ok "console=ttyS0,115200 is set (the speed and port seen working on the 126)"
else
    note "console=ttyS0,115200n8 not on the kernel command line (blank serial after GRUB)"
fi
if [ -r /proc/tty/driver/serial ]; then
    grep -v 'uart:unknown' /proc/tty/driver/serial | sed 's/^/  /'
fi
if [ -r /etc/default/grub ]; then
    grep -E '^GRUB_(CMDLINE_LINUX|TERMINAL|SERIAL_COMMAND)' /etc/default/grub | sed 's/^/  /'
else
    note "/etc/default/grub not found"
fi

say ""
say "Network"
for d in /sys/class/net/*; do
    n=$(basename "$d")
    [ "$n" = "lo" ] && continue
    dev=$(readlink -f "$d/device" 2>/dev/null)
    case "$dev" in
        *usb*) kind="USB" ;;
        *)     kind="other" ;;
    esac
    say "  $n  ($kind)  $(cat "$d/operstate" 2>/dev/null)"
done
if readlink -f /sys/class/net/*/device 2>/dev/null | grep -q usb; then
    ok "USB Ethernet adapter present"
else
    note "no USB Ethernet adapter seen; without one there is no network access"
fi

say ""
say "SSH"
if command -v sshd >/dev/null 2>&1 || [ -x /usr/sbin/sshd ]; then
    ok "openssh-server installed"
    if command -v systemctl >/dev/null 2>&1; then
        systemctl is-active ssh sshd 2>/dev/null | sed 's/^/    state: /'
    fi
else
    note "openssh-server not installed (needed when the console is blank)"
fi

say ""
say "USB devices"
if command -v lsusb >/dev/null 2>&1; then
    lsusb | sed 's/^/  /'
else
    say "  lsusb not installed"
fi

say ""
say "PCI devices"
if command -v lspci >/dev/null 2>&1; then
    lspci | sed 's/^/  /'
    if lspci -d 11ab:7080 2>/dev/null | grep -q .; then
        ok "Armada NPU (11ab:7080) present"
    else
        note "no Armada NPU (11ab:7080): the mv7080 driver does not apply"
    fi
else
    say "  lspci not installed"
fi

say ""
say "Storage"
lsblk -o NAME,SIZE,TYPE,MOUNTPOINT 2>/dev/null | sed 's/^/  /'

say ""
say "Network access"
if getent hosts deb.debian.org >/dev/null 2>&1; then
    ok "DNS resolves deb.debian.org"
else
    note "DNS lookup failed"
fi

say ""
say "Done: ${warn} warning(s). Nothing was changed."
exit 0
