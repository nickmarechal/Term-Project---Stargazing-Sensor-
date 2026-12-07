#!/bin/sh
# Installs dskyd as a systemd service on the Pi, for the current user and this
# checkout. Run from anywhere in the repo, after `make all`:
#
#   tools/install-service.sh
#
# Needs sudo (you type the password). It installs and reloads; it does NOT
# start anything: starting it starts the soak. Then:
#   sudo systemctl enable --now dskyd     start now, and again after a reboot
#   sudo systemctl stop dskyd             the orderly end (SIGTERM to dskyd)
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
user=$(id -un)
home=$HOME

[ -x "$repo/build/dskyd" ] || { echo "no $repo/build/dskyd: run make all first" >&2; exit 1; }
case "$repo$home" in
*'|'*) echo "a path contains '|', which this script can't handle" >&2; exit 1 ;;
esac

mkdir -p "$home/dsm/data" "$home/dsm/run" "$home/dsm/log"
# If the log doesn't exist, systemd creates it as root, and then inject.sh
# (run as you) can't write its PROVOKED line and refuses to inject anything.
# That happened in the first soak (2026-12-06). So create it as you, now.
log="$home/dsm/log/soak.log"
[ -e "$log" ] || : > "$log"
[ -w "$log" ] || { echo "$log is not writable by $user; fix: sudo chown $user: $log" >&2; exit 1; }
sed -e "s|@USER@|$user|g" -e "s|@HOME@|$home|g" -e "s|@REPO@|$repo|g" \
    "$repo/tools/dskyd.service.in" | sudo tee /etc/systemd/system/dskyd.service >/dev/null
sudo systemctl daemon-reload
echo "installed /etc/systemd/system/dskyd.service (user $user, repo $repo)"
echo "log: $log"
echo "start it (this starts the soak): sudo systemctl enable --now dskyd"
