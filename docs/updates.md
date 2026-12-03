<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Updates

Run these in the project folder.

| Run | What it does |
| --- | --- |
| `sudo /bin/sh xgs-repo-update.sh` | Gets the new version from GitHub, re-installs by itself if needed, and says if a power-off is needed. |
| `/bin/sh xgs-repo-update.sh --check` | Shows what is new. Changes nothing. |
| `sudo /bin/sh install.sh --replace-managed` | Re-install after copying new files in by hand (no git). |
| `sudo dkms status` | After a kernel update: `mv7080-probe` must be listed for the new kernel before you power off into it. |
| `sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/accel.sh show` | Check after any update. |

Nothing running is interrupted. Replaced files are kept in
`/var/backups/xgs126-linux`. A changed driver is used after a full power-off
and power-on.
