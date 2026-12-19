#!/bin/bash
set -eu
cd "$(dirname "$0")"
if ! pkg-config --exists Qt5Widgets; then
 echo "Install dependencies first: sudo apt install build-essential pkg-config qtbase5-dev"
 exit 1
fi
make -j2
exec ./bin/desktop
