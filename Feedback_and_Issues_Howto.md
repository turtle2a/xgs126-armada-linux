<!-- SPDX-License-Identifier: GPL-2.0 -->
<!-- -->
<!-- 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> -->
# Feedback and Issues: How To

How to send feedback or report a problem with this project.

## In a browser

1. Open the repository on GitHub: <https://github.com/turtle2a/xgs126-armada-linux>

2. Click **Issues**, then **New issue**. A free GitHub account is needed.

3. Say what happened and what you expected. Give the appliance model, the
   distribution and the kernel version (`uname -r`).

4. Attach the logs (drag the file into the text box), or paste the text.

5. Click **Submit new issue**. Replies arrive in the same issue.

## Logs to attach

If the ports do not come up, collect the service and kernel logs:

```sh
sudo journalctl -b -u xgs-mv7080-mvmgmt-bringup.service --no-pager > "$HOME/bringup-log.txt"
sudo journalctl -k -b --no-pager > "$HOME/kernel-log.txt"
```

For a port, NAT, firewall or address problem, add:

```sh
sudo journalctl -b -t xgs-mv7080-mvp -t xgs-mv7080-nat -t xgs-mv7080-fw --no-pager > "$HOME/ports-log.txt"
sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/mvp-port-role.sh status > "$HOME/port-status.txt"
sudo /bin/sh /usr/local/xgs126/linux/scripts/mv7080/accel.sh show > "$HOME/accel-status.txt"
```

## Before you attach anything

**Issues are public.** Remove MAC addresses, IP addresses, host names and
serial numbers from the logs first.

## Email

Email is not used for this project. The address in the file headers is a
GitHub privacy address and does not receive mail. Please use Issues.
