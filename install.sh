#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")"
destdir="${DESTDIR:-}"
if [[ -n "$destdir" && "$destdir" != /* ]]; then
    echo "DESTDIR must be an absolute staging directory" >&2
    exit 1
fi
enable_service=false
if [[ "${1:-}" == "--enable-service" ]]; then
    enable_service=true
    shift
fi
if (($#)); then echo "Usage: ./install.sh [--enable-service] (optional DESTDIR=/path)" >&2; exit 1; fi
if $enable_service && [[ -n "$destdir" ]]; then
    echo "--enable-service cannot be combined with DESTDIR" >&2
    exit 1
fi
# Build as the invoking user; elevate only the installation commands.
./build.sh
elevate=()
if [[ -z "$destdir" && "$EUID" -ne 0 ]]; then elevate=(sudo); fi
"${elevate[@]}" install -Dm755 build/hnight "$destdir/usr/bin/hnight"
"${elevate[@]}" install -Dm644 packaging/hnight.service "$destdir/usr/lib/systemd/system/hnight.service"
"${elevate[@]}" install -Dm644 packaging/hnight-clean.timer "$destdir/usr/lib/systemd/system/hnight-clean.timer"
"${elevate[@]}" install -Dm644 packaging/hnight-tweaks.service "$destdir/usr/lib/systemd/system/hnight-tweaks.service"
"${elevate[@]}" install -Dm644 config/hnight.conf "$destdir/usr/share/hnight/hnight.conf.example"
"${elevate[@]}" install -Dm644 LICENSE "$destdir/usr/share/licenses/hnight/LICENSE"
"${elevate[@]}" install -Dm644 THIRD_PARTY.md "$destdir/usr/share/licenses/hnight/THIRD_PARTY.md"
"${elevate[@]}" install -d -m755 "$destdir/etc/hnight"
if [[ ! -e "$destdir/etc/hnight/hnight.conf" && ! -L "$destdir/etc/hnight/hnight.conf" ]]; then
    "${elevate[@]}" install -m644 config/hnight.conf "$destdir/etc/hnight/hnight.conf"
fi
if [[ -z "$destdir" && -d /run/systemd/system ]]; then
    "${elevate[@]}" systemctl daemon-reload
fi
if $enable_service; then
    "${elevate[@]}" systemctl enable --now hnight.service
fi
echo "Installed: $destdir/usr/bin/hnight"
echo "Configuration: $destdir/etc/hnight/hnight.conf (existing configuration preserved)"
echo "Persistent tweaks: $destdir/usr/lib/systemd/system/hnight-tweaks.service (enabled after first persistent profile)"
