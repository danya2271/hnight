#!/usr/bin/env bash
set -euo pipefail
revision=f921fad208912747c17d129a8ef75ec7624b6eec # FTXUI v7.0.3
expected=00e1426f5b13d7748af44925768cca3bc4f64aa3b02e4c82567fd85716911a5b
target="${1:-.cache/ftxui}"
if [[ -f "$target/.hnight-verified" ]] && [[ "$(cat "$target/.hnight-verified")" == "$revision" ]]; then exit 0; fi
if [[ -e "$target" || -L "$target" ]]; then
    echo "Refusing to replace an existing unverified FTXUI directory: $target" >&2
    echo "Use a new FTXUI_DIR, or explicitly remove the old dependency cache." >&2
    exit 1
fi
parent="$(dirname -- "$target")"
mkdir -p -- "$parent"
temp="$(mktemp -d "$parent/ftxui-fetch.XXXXXX")"
trap 'rm -rf -- "$temp"' EXIT
curl --proto '=https' --tlsv1.2 -fsSL --retry 3 "https://codeload.github.com/ArthurSonzogni/FTXUI/tar.gz/$revision" -o "$temp/source.tar.gz"
printf '%s  %s\n' "$expected" "$temp/source.tar.gz" | sha256sum --check --status
mkdir "$temp/source"
tar -xzf "$temp/source.tar.gz" -C "$temp/source" --strip-components=1
printf '%s\n' "$revision" > "$temp/source/.hnight-verified"
mv -- "$temp/source" "$target"
