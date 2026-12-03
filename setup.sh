#!/usr/bin/env bash
# Download the build tools into ./tools (nothing is installed system-wide).
#   - Arm GNU toolchain (arm-none-eabi-gcc)
#   - Raspberry Pi Pico SDK (with BTstack, TinyUSB, CYW43 driver)
# picotool is fetched and built automatically by CMake on the first build.
#
# Needs: git, curl, tar, cmake, ninja, a host C/C++ compiler (for picotool), python3.
set -euo pipefail
cd "$(dirname "$0")"

TOOLCHAIN_VERSION=14.3.rel1
PICO_SDK_VERSION=2.3.1

mkdir -p tools

if [ ! -x tools/arm-gnu-toolchain/bin/arm-none-eabi-gcc ]; then
    case "$(uname -s)-$(uname -m)" in
        Linux-x86_64)  host=x86_64 ;;
        Linux-aarch64) host=aarch64 ;;
        *) echo "Unsupported host $(uname -s)-$(uname -m)"; exit 1 ;;
    esac
    url="https://developer.arm.com/-/media/Files/downloads/gnu/$TOOLCHAIN_VERSION/binrel/arm-gnu-toolchain-$TOOLCHAIN_VERSION-$host-arm-none-eabi.tar.xz"
    echo "Downloading Arm GNU toolchain $TOOLCHAIN_VERSION..."
    curl -fL "$url" -o tools/toolchain.tar.xz
    mkdir -p tools/arm-gnu-toolchain
    tar -xJf tools/toolchain.tar.xz -C tools/arm-gnu-toolchain --strip-components=1
    rm tools/toolchain.tar.xz
fi
tools/arm-gnu-toolchain/bin/arm-none-eabi-gcc --version | head -1

if [ ! -d tools/pico-sdk/.git ]; then
    echo "Cloning Pico SDK $PICO_SDK_VERSION..."
    git clone --depth 1 --branch "$PICO_SDK_VERSION" https://github.com/raspberrypi/pico-sdk.git tools/pico-sdk
    git -C tools/pico-sdk submodule update --init --depth 1
fi
echo "Pico SDK: $(git -C tools/pico-sdk describe --tags --always)"

echo "Done. Now run ./build.sh"
