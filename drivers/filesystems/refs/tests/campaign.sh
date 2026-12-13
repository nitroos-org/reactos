#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
set -eu
src=$(cd "$(dirname "$0")/.." && pwd)
gcc -O1 -g -Wall -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all \
    -no-pie -I"$src/core" "$src"/core/*.c "$src"/{device,lz4,shim}.c "$src/tests/campaign.c" \
    -lzstd -o "$TMPDIR/campaign"
export ASAN_OPTIONS=detect_leaks=1:quarantine_size_mb=32
"$TMPDIR/campaign" 0 "$1"/*
"$TMPDIR/campaign" 2000 "$2"/data{0..7}.raw "$2"/v1{1,2}.raw
