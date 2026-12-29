#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wno-unused-function -Wno-unused-variable -fno-omit-frame-pointer \
    -fsanitize=address,undefined -I"$ROOT/third_party/stb" -DFONT_DIR="\"$ROOT/fonts/\"" \
    "$ROOT/src/test/edit.c" -lm -lutil -o "$WORK/edit"
mkdir "$WORK/files"
ASAN_OPTIONS=detect_leaks=1 "$WORK/edit" "$WORK/files"
[ -z "${SHOTS:-}" ] || cp "$WORK"/files/*.pgm "$SHOTS"/
