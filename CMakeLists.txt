cmake_minimum_required(VERSION 3.13)

# Everything (SDK, toolchain, picotool) lives under ./tools so the project is self-contained.
set(PROJECT_TOOLS_DIR ${CMAKE_CURRENT_LIST_DIR}/tools)
if (NOT DEFINED PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH})
    set(PICO_SDK_PATH ${PROJECT_TOOLS_DIR}/pico-sdk)
endif()
if (NOT DEFINED PICO_TOOLCHAIN_PATH AND NOT DEFINED ENV{PICO_TOOLCHAIN_PATH})
    set(PICO_TOOLCHAIN_PATH ${PROJECT_TOOLS_DIR}/arm-gnu-toolchain)
endif()
# The SDK builds picotool (needed to produce the .uf2); keep its sources under ./tools too.
set(PICOTOOL_FETCH_FROM_GIT_PATH ${PROJECT_TOOLS_DIR}/picotool-src)

set(PICO_BOARD pico2_w CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(akb_dongle C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

# Files shown on the dongle's USB drive (hold BOOTSEL 2-8 s), packed into a FAT12 image
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(DISK_IMAGE_C ${CMAKE_CURRENT_BINARY_DIR}/disk_image.c)
add_custom_command(
    OUTPUT ${DISK_IMAGE_C}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/scripts/make_disk_image.py ${DISK_IMAGE_C}
            "${CMAKE_CURRENT_LIST_DIR}/drive/config.html=AKB Dongle Settings.html"
            "${CMAKE_CURRENT_LIST_DIR}/scripts/dongle_config.py=dongle_config.py"
            "${CMAKE_CURRENT_LIST_DIR}/drive/README.TXT=README.TXT"
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/scripts/make_disk_image.py
            ${CMAKE_CURRENT_LIST_DIR}/drive/config.html
            ${CMAKE_CURRENT_LIST_DIR}/scripts/dongle_config.py
            ${CMAKE_CURRENT_LIST_DIR}/drive/README.TXT
    COMMENT "Building USB drive image"
    VERBATIM
)

add_executable(akb_dongle
    src/main.c
    src/bt_keyboard.c
    src/console.c
    src/keymap.c
    src/usb_hid.c
    src/usb_msc.c
    src/usb_descriptors.c
    ${DISK_IMAGE_C}
)

target_include_directories(akb_dongle PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src)

target_compile_options(akb_dongle PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_compile_definitions(akb_dongle PRIVATE
    CYW43_LWIP=0                 # no Wi-Fi / IP stack
)

target_link_libraries(akb_dongle
    pico_stdlib
    pico_unique_id
    hardware_watchdog
    pico_cyw43_arch_poll       # everything runs in one main loop: no locking between BT and USB
    pico_btstack_classic       # Apple A1314 is a Bluetooth Classic HID device
    pico_btstack_cyw43
    tinyusb_device
)

# Log over our own USB CDC port (see usb_hid.c) and the hardware UART on GP0/GP1.
pico_enable_stdio_usb(akb_dongle 0)
pico_enable_stdio_uart(akb_dongle 1)

pico_set_program_name(akb_dongle "AKB Dongle: Bluetooth Apple keyboard to USB")
pico_add_extra_outputs(akb_dongle)
