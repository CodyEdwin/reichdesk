#!/bin/sh
# Fetch a pinned noVNC into $1 (default /usr/share/novnc).
set -eu
version=${NOVNC_VERSION:-1.5.0}
dest=${1:-/usr/share/novnc}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
curl -fsSL -o "$tmp/novnc.tar.gz" \
  "https://github.com/novnc/noVNC/archive/refs/tags/v$version.tar.gz"
tar -xzf "$tmp/novnc.tar.gz" -C "$tmp" --strip-components=1
mkdir -p "$dest"
cp -R "$tmp/app" "$tmp/core" "$tmp/vendor" "$tmp/vnc.html" "$tmp/vnc_lite.html" "$dest/"
echo "noVNC $version -> $dest"
