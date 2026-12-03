#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Read-only security check of an XGS 126 running this project. Changes nothing.
#
# Usage: sudo /bin/sh xgs126-vuln-check.sh
# Prints one line per check (PASS, WARN, FAIL or INFO) and a summary; the same
# text goes to tests/logs/ (XGS_LOG_DIR to change). Run as root for the full
# check; without root some items read "skip". IDs match
# vulnerabilities/docs/vulnerability-mitigation.md.
# Exit: 0 = no FAIL, 1 = at least one FAIL.
set -u
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=/usr/local/xgs126/linux
CONF=/etc/xgs-mv7080.conf
[ -r "$CONF" ] && . "$CONF"
WAN_PORTS=${MVP_WAN_PORTS:-"mvp3 mvp1"}
LAN_BR=${MVP_LAN_BR:-br-lan}
LOG_DIR=${XGS_LOG_DIR:-"$HERE/../../tests/logs"}
mkdir -p "$LOG_DIR" 2>/dev/null || LOG_DIR=/tmp
LOG="$LOG_DIR/xgs126-vuln-check-$(date +%Y%m%d-%H%M%S).log"
RES=$(mktemp) || exit 2
trap 'rm -f "$RES"' EXIT
IS_ROOT=0
[ "$(id -u)" = 0 ] && IS_ROOT=1
have() { command -v "$1" >/dev/null 2>&1; }
row() {	# id severity result check detail
	printf '%-4s %-6s %-5s %-34s %s\n' "$1" "$2" "$3" "$4" "$5"
	echo "$3" >> "$RES"
}
cmdline=$(cat /proc/cmdline)
opt() { case " $cmdline " in *" $1 "*) return 0 ;; esac; return 1; }

{
echo "xgs126-vuln-check: $(date '+%F %T') kernel $(uname -r) driver $(cat /sys/module/mv7080_probe/version 2>/dev/null || echo 'not loaded') root=$IS_ROOT"
printf '%-4s %-6s %-5s %-34s %s\n' ID SEV RES CHECK DETAIL

# --- boot options ---
if opt iommu=pt; then row V1 HIGH FAIL "NPU DMA restricted by IOMMU" "iommu=pt is set: the NPU can reach all host memory"
else row V1 HIGH PASS "NPU DMA restricted by IOMMU" "iommu=pt not set"; fi
d=
opt spectre_v2=off && d="$d spectre_v2=off"
opt spec_rstack_overflow=off && d="$d spec_rstack_overflow=off"
opt mitigations=off && d="$d mitigations=off"
if [ -n "$d" ]; then row V2 MEDIUM WARN "CPU side-channel mitigations" "switched off:$d"
else row V2 MEDIUM PASS "CPU side-channel mitigations" "kernel defaults"; fi
if opt clearcpuid=smap; then row V3 LOW WARN "SMAP" "disabled by clearcpuid=smap"
else row V3 LOW PASS "SMAP" "not disabled"; fi
lsm=$(cat /sys/kernel/security/lsm 2>/dev/null)
case ",$lsm," in
*,selinux,*|*,apparmor,*) row V4 MEDIUM PASS "Mandatory access control" "active: $lsm" ;;
*) row V4 MEDIUM WARN "Mandatory access control" "no SELinux or AppArmor (lsm: ${lsm:-unknown})" ;;
esac

# --- network exposure ---
if [ "$IS_ROOT" = 1 ] && have iptables; then
	fpol=$(iptables -S FORWARD 2>/dev/null | sed -n 's/^-P FORWARD //p')
	ipol=$(iptables -S INPUT 2>/dev/null | sed -n 's/^-P INPUT //p')
	bad=
	for w in $WAN_PORTS; do
		[ -d "/sys/class/net/$w" ] || continue
		iptables -S FORWARD 2>/dev/null | grep -Eq -- "-i $w .*-j (DROP|REJECT|XGS-WAN-FWD)" || bad="$bad $w"
	done
	if [ "$fpol" = ACCEPT ] && [ -n "$bad" ]; then
		row V5 HIGH FAIL "WAN cannot start traffic to LAN" "FORWARD policy ACCEPT and no drop rule for:$bad"
	else row V5 HIGH PASS "WAN cannot start traffic to LAN" "drop rule on every WAN port, or FORWARD policy ${fpol:-?}"; fi
	bad=
	for w in $WAN_PORTS; do
		[ -d "/sys/class/net/$w" ] || continue
		iptables -S INPUT 2>/dev/null | grep -Eq -- "-i $w .*-j (DROP|REJECT|XGS-WAN-IN)" || bad="$bad $w"
	done
	if [ "$ipol" = ACCEPT ] && [ -n "$bad" ]; then
		row V6 HIGH FAIL "Router services closed to the WAN" "INPUT policy ACCEPT and no drop rule for:$bad"
	else row V6 HIGH PASS "Router services closed to the WAN" "drop rule on every WAN port, or INPUT policy ${ipol:-?}"; fi
else
	row V5 HIGH INFO "WAN cannot start traffic to LAN" "skip (needs root and iptables)"
	row V6 HIGH INFO "Router services closed to the WAN" "skip (needs root and iptables)"
fi
if have ss; then
	l=$(ss -H -tuln 2>/dev/null | awk '$5 ~ /^(0\.0\.0\.0|\*|\[::\]):/ { n = split($5, a, ":"); print $1 "/" a[n] }' | sort -u | tr '\n' ' ')
	if [ -n "$l" ]; then row V7 MEDIUM WARN "Services listening on all addresses" "$l"
	else row V7 MEDIUM PASS "Services listening on all addresses" "none"; fi
fi
if [ "$IS_ROOT" = 1 ] && have sshd; then
	s=$(sshd -T 2>/dev/null | grep -E '^(permitrootlogin|passwordauthentication) ' | tr '\n' ' ')
	case $s in
	*"permitrootlogin yes"*) row V8 MEDIUM FAIL "ssh settings" "$s" ;;
	*"passwordauthentication yes"*) row V8 MEDIUM WARN "ssh settings" "$s" ;;
	*) row V8 MEDIUM PASS "ssh settings" "${s:-not readable}" ;;
	esac
fi
bad=
for w in $WAN_PORTS all; do
	f=/proc/sys/net/ipv4/conf/$w/rp_filter
	[ -r "$f" ] && [ "$(cat "$f")" = 0 ] && bad="$bad $w"
done
case " $bad " in
*" all "*) row V9 MEDIUM WARN "Reverse-path filter on the WAN" "rp_filter=0 on:$bad" ;;
*) row V9 MEDIUM PASS "Reverse-path filter on the WAN" "on (strict or loose)" ;;
esac
f6=$(cat /proc/sys/net/ipv6/conf/all/forwarding 2>/dev/null || echo 0)
if [ "$f6" = 1 ]; then
	p6=?
	[ "$IS_ROOT" = 1 ] && have ip6tables && p6=$(ip6tables -S FORWARD 2>/dev/null | sed -n 's/^-P FORWARD //p')
	if [ "$p6" = DROP ]; then row V10 MEDIUM PASS "IPv6 forwarding" "on, FORWARD policy DROP"
	else row V10 MEDIUM WARN "IPv6 forwarding" "on, FORWARD policy $p6 (IPv6 is not filtered by this project)"; fi
else row V10 MEDIUM PASS "IPv6 forwarding" "off"; fi
if [ -d /sys/class/net/mvmgmt0 ]; then
	if [ "$IS_ROOT" = 1 ] && have ip6tables && ip6tables -S INPUT 2>/dev/null | grep -q -- "-i mvmgmt0 "; then
		row V11 MEDIUM PASS "Firewall on the NPU link" "rules present for mvmgmt0"
	else row V11 MEDIUM WARN "Firewall on the NPU link" "no rule for mvmgmt0: the NPU can reach host services over IPv6"; fi
fi

# --- local files ---
snap=/var/log/xgs-mv7080-dmesg.log
if [ -e "$snap" ] && [ -n "$(find "$snap" -perm -004 2>/dev/null)" ]; then
	row V12 LOW WARN "Kernel log snapshot private" "$snap is readable by every user (dmesg_restrict=$(cat /proc/sys/kernel/dmesg_restrict 2>/dev/null))"
else row V12 LOW PASS "Kernel log snapshot private" "not world-readable or absent"; fi
n=$(find /sys/module/mv7080_probe/parameters -type f -perm -002 2>/dev/null | wc -l)
if [ "$n" -gt 0 ]; then row V13 HIGH FAIL "Driver settings root-only" "$n parameter(s) writable by every user"
else row V13 HIGH PASS "Driver settings root-only" "no world-writable parameter"; fi
bad=$(find "$ROOT" "$CONF" /etc/systemd/system/xgs-mv7080-mvmgmt-bringup.service /etc/systemd/system/xgs-mv7080-mvmgmt-bringup.service.d /etc/modprobe.d/mv7080.conf \( ! -user root -o -perm -002 -o -perm -020 \) 2>/dev/null | head -5 | tr '\n' ' ')
if [ -n "$bad" ]; then row V14 HIGH FAIL "Installed files owned by root" "not root-owned or group/world-writable: $bad"
else row V14 HIGH PASS "Installed files owned by root" "all root-owned, not writable by others"; fi
mb=$(sed -n 's/^MODULE_BUILD=//p' "$ROOT/scripts/mv7080/mvmgmt-bringup.sh" 2>/dev/null | tr -d '"' | head -1)
# the boot script falls back to this path; a path outside root-owned folders lets
# its owner have root load a kernel module, whether or not the file exists now
case $mb in
''|/lib/modules/*|/usr/local/xgs126/*) row V15 HIGH PASS "Driver loaded only from root paths" "no fallback path outside root-owned folders" ;;
*) row V15 HIGH FAIL "Driver loaded only from root paths" "boot script can load $mb (present now: $([ -e "$mb" ] && echo yes || echo no))" ;;
esac
key=/var/lib/dkms/mok.key
if [ -e "$key" ] && [ -n "$(find "$key" \( -perm -004 -o -perm -040 \) 2>/dev/null)" ]; then
	row V16 MEDIUM FAIL "Module signing key private" "$key is readable by group or others"
else row V16 MEDIUM PASS "Module signing key private" "not readable by others or absent"; fi
sb=unknown
have mokutil && sb=$(mokutil --sb-state 2>/dev/null | head -1)
row V17 LOW INFO "Secure Boot" "${sb:-unknown}"

# --- updates ---
if have apt-get; then
	n=$(apt list --upgradable 2>/dev/null | grep -c '/')
	if [ "$n" -gt 0 ]; then row V18 MEDIUM WARN "System up to date" "$n package update(s) pending or held back"
	else row V18 MEDIUM PASS "System up to date" "no pending updates in the local lists"; fi
elif have dnf; then
	n=$(dnf -q check-update 2>/dev/null | grep -c '^[a-zA-Z0-9]')
	if [ "$n" -gt 0 ]; then row V18 MEDIUM WARN "System up to date" "$n package update(s) pending"
	else row V18 MEDIUM PASS "System up to date" "no pending updates"; fi
fi

echo ""
echo "summary: $(grep -c '^PASS$' "$RES") pass, $(grep -c '^WARN$' "$RES") warn, $(grep -c '^FAIL$' "$RES") fail, $(grep -c '^INFO$' "$RES") info"
} 2>&1 | tee "$LOG"
echo "log: $LOG"
grep -q '^FAIL$' "$RES" && exit 1
exit 0
