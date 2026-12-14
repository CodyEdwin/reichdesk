#!/bin/sh
# Render PNG fallbacks for the ReichArch icon theme.
set -eu
cd "$(dirname "$0")"
mkdir -p 48x48/apps 256x256/apps
for src in scalable/apps/*.svg; do
    name=$(basename "$src" .svg)
    rsvg-convert -w 48 -h 48 "$src" -o "48x48/apps/$name.png"
    rsvg-convert -w 256 -h 256 "$src" -o "256x256/apps/$name.png"
done
echo "rendered icon PNGs"
