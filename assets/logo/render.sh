#!/bin/sh
# Render the ReichArch logo PNG set from the SVG masters.
set -eu
cd "$(dirname "$0")"
if ! command -v rsvg-convert >/dev/null 2>&1; then
    echo "render.sh: rsvg-convert is required" >&2
    exit 1
fi
mkdir -p png
rsvg-convert -w 512 -h 512 reicharch.svg -o png/reicharch-512.png
rsvg-convert -w 256 -h 256 reicharch.svg -o png/reicharch-256.png
rsvg-convert -w 128 -h 128 reicharch-orb.svg -o png/reicharch-orb-128.png
rsvg-convert -w 256 -h 256 reicharch-orb.svg -o png/reicharch-orb-256.png
rsvg-convert -w 48 -h 48 reicharch-orb.svg -o png/reicharch-orb-48.png
echo "rendered assets/logo/png"
