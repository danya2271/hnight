#!/usr/bin/env bash
set -euo pipefail
binary="${1:-build/hnight}"
headers="$(readelf -l -- "$binary")"
dynamic="$(readelf -d -- "$binary")"
if [[ "$headers" == *INTERP* || "$dynamic" == *NEEDED* ]]; then
    echo "ERROR: $binary is dynamically linked; a fully static toolchain is required." >&2
    exit 1
fi
echo "Static ELF verified: $binary"
