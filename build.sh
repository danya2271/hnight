#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$(readlink -f -- "${BASH_SOURCE[0]}")")"
for tool in make cmake curl tar sha256sum readelf; do
    command -v "$tool" >/dev/null || { echo "Missing build dependency: $tool" >&2; exit 1; }
done
export HNIGHT_JOBS="${HNIGHT_JOBS:-$(getconf _NPROCESSORS_ONLN)}"
if [[ ! "$HNIGHT_JOBS" =~ ^[1-9][0-9]*$ ]]; then
    echo "HNIGHT_JOBS must be a positive integer" >&2
    exit 1
fi
# Avoid excessive memory use on large systems.
if ((HNIGHT_JOBS > 8)); then HNIGHT_JOBS=8; fi
make deps
make -j"$HNIGHT_JOBS" "$@"
