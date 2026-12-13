#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
sh -n bin/reichdesk
echo "reichdesk syntax: ok"
