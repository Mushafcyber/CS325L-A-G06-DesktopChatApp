#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
base=$(mktemp -d)
scratch=$base/bin
mkdir -p "$scratch" "$base/graphs"
cp graphs/pause.csv "$base/graphs/"
trap 'rm -rf "$base"' EXIT
cp bin/{desktop,chat_client,chat_server,chat_logger,room_worker,file_service,xfer_worker} "$scratch/"
truncate -s 5M "$scratch/lab.bin"
QT_QPA_PLATFORM=offscreen "$scratch/desktop" --walkthrough
cmp "$scratch/lab.bin" "$scratch/data/inbox/sara/lab.bin"
QT_QPA_PLATFORM=offscreen "$scratch/desktop" --studio-test
mkdir -p docs/screens
cp "$scratch/"*.png docs/screens/
