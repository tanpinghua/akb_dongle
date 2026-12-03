# Source this file:  . ./env.sh
# Puts the project-local Arm toolchain on PATH and points at the project-local Pico SDK.
_AKB_DONGLE_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
export PICO_SDK_PATH="$_AKB_DONGLE_ROOT/tools/pico-sdk"
export PICO_TOOLCHAIN_PATH="$_AKB_DONGLE_ROOT/tools/arm-gnu-toolchain"
case ":$PATH:" in
    *":$PICO_TOOLCHAIN_PATH/bin:"*) ;;
    *) export PATH="$PICO_TOOLCHAIN_PATH/bin:$PATH" ;;
esac
unset _AKB_DONGLE_ROOT
