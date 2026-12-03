#!/usr/bin/env bash
# Configure (first time) and build the firmware. Output: build/akb_dongle.uf2
set -euo pipefail
cd "$(dirname "$0")"
. ./env.sh
if [ ! -f build/build.ninja ]; then
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
fi
cmake --build build
ls -l build/akb_dongle.uf2
