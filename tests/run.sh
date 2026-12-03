#!/bin/sh
# Builds and runs the host-side unit tests (needs a native C compiler, e.g. gcc or cc).
set -e
cd "$(dirname "$0")/.."
SDK=tools/pico-sdk
OUT=build/tests
mkdir -p "$OUT"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
    -Itests/stub -Isrc -I$SDK/lib/tinyusb/src -I$SDK/lib/btstack/src \
    tests/test_keymap.c src/keymap.c -o "$OUT/test_keymap"
"$OUT/test_keymap"
