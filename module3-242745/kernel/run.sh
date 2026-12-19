#!/bin/bash
set -eu
cd "$(dirname "$0")"
mode=${1:-combined}
case "$mode" in combined|priotest|sctest|w2test);; *) exit 2;; esac
mkdir -p build
dir=$(mktemp -d "build/$mode.XXXXXX")
tar -xzf base.tar.gz -C "$dir" --strip-components=1
cd "$dir"
patch -p1 < "../../$mode.patch"
echo "Source directory: $PWD"
make -j4 CPUS=1 kernel/kernel fs.img
exec make CPUS=1 qemu
