#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Updates this folder from GitHub (fast-forward only), lists what changed and
# reruns the installer only when installed files changed.
#
# Usage: sudo /bin/sh xgs-repo-update.sh           update, reinstall if needed
#        /bin/sh xgs-repo-update.sh --check        report only, changes nothing
#
# The folder must be a git clone of the project. Nothing that is running is
# unloaded or restarted; a changed driver is used after the next full power-off
# and power-on. Local changes to tracked files stop the update.
set -eu
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$SCRIPT_DIR"
say() { echo "xgs-repo-update: $*"; }
die() { echo "xgs-repo-update: ERROR: $*" >&2; exit 1; }

CHECK=0
case ${1:-} in
'') ;;
--check) CHECK=1 ;;
*) echo "usage: $0 [--check]" >&2; exit 64 ;;
esac
command -v git >/dev/null 2>&1 || die "git is not installed"
[ -d .git ] || die "$SCRIPT_DIR is not a git clone; download the project again instead"

# git refuses a clone owned by another user: as root, run git as the owner
OWNER=$(stat -c %U .)
g() {
	if [ "$(id -u)" = 0 ] && [ "$OWNER" != root ] && command -v runuser >/dev/null 2>&1; then
		runuser -u "$OWNER" -- git "$@"
	else
		git "$@"
	fi
}

before=$(g rev-parse HEAD)
say "current version $(g rev-parse --short HEAD)"
g fetch --quiet origin || die "could not reach GitHub"
g rev-parse '@{u}' >/dev/null 2>&1 || die "this branch does not follow a branch on GitHub"
behind=$(g rev-list --count 'HEAD..@{u}')
if [ "$behind" -eq 0 ]; then
	say "up to date"
	exit 0
fi
say "$behind new commit(s); files changed:"
g diff --stat 'HEAD..@{u}' | sed 's/^/  /'
if [ "$CHECK" = 1 ]; then
	say "nothing was changed (--check)"
	exit 0
fi
[ "$(id -u)" = 0 ] || die "run with sudo to update (the installer needs root)"

g merge --quiet --ff-only '@{u}' || die "cannot update: local changes or local commits are in the way"
after=$(g rev-parse HEAD)
say "updated to $(g rev-parse --short HEAD)"
changed=$(g diff --name-only "$before" "$after")

if printf '%s\n' "$changed" | grep -Eq '^(driver/|scripts/|systemd/|install\.sh$|uninstall\.sh$|preflight\.sh$)'; then
	say "installed files changed; running the installer"
	/bin/sh "$SCRIPT_DIR/install.sh" --replace-managed
else
	say "only documents changed; nothing to reinstall"
fi
if printf '%s\n' "$changed" | grep -Eq '^driver/'; then
	say "POWER-OFF NEEDED: the driver changed. The old build keeps running until a full power-off and power-on."
else
	say "no power-off needed"
fi
