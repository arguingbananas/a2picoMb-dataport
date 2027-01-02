cmake_minimum_required(VERSION 3.13...3.27)

# Fetch the a2pico library, pinned to a commit (a branch can move under a build).
# The commit is upstream a2pico (oliverschmidt/a2pico 6cf1f40) plus the Lite W warm-restart fix
# (oliverschmidt/a2pico#4, not merged yet), which keeps the card working after an update in place,
# a radio check that also works when the firmware starts late, and 225 MHz instead of 200.
include(FetchContent)
FetchContent_Declare(a2pico
        GIT_REPOSITORY https://github.com/arguingbananas/a2pico.git
        GIT_TAG 6e566014ef60ea8e0d3d40c61827661ddd4686ff   # clock-225
        )
FetchContent_MakeAvailable(a2pico)

if (NOT DEFINED PICO_BOARD)
    set(PICO_BOARD "a2pico2" CACHE STRING "Target board" FORCE)
endif ()

include(pico_sdk_import.cmake)

set(PROJECT_NAME a2picoMb)
option(A2PICOMB_CRASH_REPORT "Note a crash or hang, restart the card and report it on the USB port (USB_DEVICE)" OFF)
option(A2PICOMB_CRASH_TEST "With it: crash on command from the USB port, for tests only" OFF)
option(A2PICOMB_OTA "Experiment: signed firmware updates over Wi-Fi, two slots with rollback (needs A2PICOMB_WIFI; README, \"Updates over Wi-Fi\")" OFF)
option(A2PICOMB_OTA_TEST_BAD "With it: a firmware that never keeps itself, for tests only" OFF)
set(A2PICOMB_OTA_KEY "" CACHE FILEPATH "With it: the public key (PEM, Ed25519) that updates must be signed with")
set(A2PICOMB_OTA_VERSION "1" CACHE STRING "With it: the version, 1 to 65535; the card takes only a higher one over Wi-Fi")
project(${PROJECT_NAME} C CXX ASM)
pico_sdk_init()

add_subdirectory(mb_core)

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif ()

set(VERSION "2026-12-11" CACHE STRING "Firmware release date/version")
# What programs on the Apple II read as the firmware's version ($Cn20); releases set it to their tag
set(A2PICOMB_RELEASE "" CACHE STRING "The data port firmware's version, 31 characters at most; empty: <VERSION>-dev")

# Audio sink backend selection: BTSTACK (default), USB_DEVICE, or ALL
set(A2PICOMB_AUDIO_BACKEND "BTSTACK" CACHE STRING "Audio sink backend (BTSTACK, USB_DEVICE, ALL)")
set_property(CACHE A2PICOMB_AUDIO_BACKEND PROPERTY STRINGS BTSTACK USB_DEVICE ALL)

# Build standalone Core 0 Stage 0-2 self-test target alongside USB_DEVICE
# The data port (from a2pico-dataport) alongside the Mockingboard: clips uploaded through the
# Apple II and read back through the $C800 window. Needs ~390 KB of RAM: USB_DEVICE only for now.
option(A2PICOMB_DATAPORT "Add the data port to the USB_DEVICE firmware (a2picoMb-USB-DEV-DP_<VERSION>.uf2)" OFF)

# The data port's $C800 window served by DMA instead of Core 1 (docs/design/dma-read-table.md).
# On by default in data port builds; -DA2PICOMB_DMA_WINDOW=OFF builds a2picoMb-USB-DEV-DP-NODMA_<VERSION>.uf2,
# where Core 1 serves the whole window as before. Ignored in builds without the data port.
option(A2PICOMB_DMA_WINDOW "Serve the data port's $C800-$CBFF window by DMA (data port builds; on a Lite without the radio Core 1 serves it)" ON)

# The data port over Wi-Fi (infra/net/wifi.h, tools/dpwifi.py): clips and live data from a computer on
# the network, for boards with the radio. Builds a2picoMb-USB-DEV-DP-WIFI_<VERSION>.uf2. Needs the data port.
option(A2PICOMB_WIFI "Add Wi-Fi uploads and live streaming to the data port (data port builds)" OFF)

# The SSI-263's voice, set to be understood rather than to sound like the chip (mb_core/src/ssi263_synth.c). Any build;
# its file name gets -CLEAR.
option(A2PICOMB_CLEAR_SPEECH "Speech that is easier to understand, and less like the real SSI-263" OFF)

# Test registers: the Apple II reads the PHI0 cycle counter at $Cn90-$Cn93 (tests/hardware/phi0test.s).
option(A2PICOMB_PHI0_TESTREGS "Let the Apple II read the PHI0 cycle counter at $Cn90-$Cn93 (for tests)" OFF)
option(USB_DEV_SELFTEST "Build standalone USB Audio Device self-test firmware (a2picoMb-USB-DEV-TEST_<VERSION>.uf2)" ON)

if (NOT A2PICOMB_AUDIO_BACKEND MATCHES "^(BTSTACK|USB_DEVICE|ALL)$")
    message(FATAL_ERROR "Unsupported A2PICOMB_AUDIO_BACKEND='${A2PICOMB_AUDIO_BACKEND}'. Expected BTSTACK, USB_DEVICE, or ALL.")
endif ()

function(a2picomb_configure_target tgt backend enable_mock)
    add_executable(${tgt})
    if (A2PICOMB_OTA AND A2PICOMB_DATAPORT AND backend STREQUAL "USB_DEVICE")
        pico_hash_binary(${tgt})        # the boot ROM checks the whole image before it starts it
    endif ()
    pico_add_extra_outputs(${tgt})

    target_include_directories(${tgt} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/infra
            ${CMAKE_CURRENT_SOURCE_DIR}/infra/audio
            ${CMAKE_CURRENT_SOURCE_DIR}/infra/bt
            )

    if (A2PICOMB_CLEAR_SPEECH)
        target_compile_definitions(${tgt} PRIVATE A2PICOMB_CLEAR_SPEECH=1)
    endif ()

    pico_enable_stdio_uart(${tgt} 0)

    target_sources(${tgt} PRIVATE
            board.c
            main.c
            infra/audio/audio_sink.c
            )
    if (enable_mock)
        target_include_directories(${tgt} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/test)
        target_sources(${tgt} PRIVATE test/ssi263_mock.c)
    endif ()

    target_link_libraries(${tgt} PRIVATE
            a2pico_mb_core
            a2pico
            pico_multicore
            pico_stdlib
            m
            )

    # The PHI0 cycle counter the VIA timers count (mb_cycles() in via6522.h).
    target_include_directories(${tgt} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/infra/phi0)
    target_sources(${tgt} PRIVATE infra/phi0/phi0_counter.c)
    target_link_libraries(${tgt} PRIVATE hardware_pio hardware_dma)
    if (A2PICOMB_PHI0_TESTREGS)
        target_compile_definitions(${tgt} PRIVATE A2PICOMB_PHI0_TESTREGS=1)
    endif ()

    # Notes where the firmware crashed or hung, restarts the card and reports it on the USB port
    if (A2PICOMB_CRASH_REPORT AND backend STREQUAL "USB_DEVICE")
        target_include_directories(${tgt} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/infra/crash)
        target_sources(${tgt} PRIVATE infra/crash/crash.c)
        target_link_libraries(${tgt} PRIVATE hardware_watchdog hardware_exception)
        target_compile_definitions(${tgt} PRIVATE A2PICOMB_CRASH_REPORT=1 PICO_PANIC_FUNCTION=crash_panic
                PICO_PANIC_FUNCTION_DOES_NOT_RETURN=1
                A2PICOMB_CRASH_TEST=$<BOOL:${A2PICOMB_CRASH_TEST}>)
        if (A2PICOMB_WIFI)
            target_link_options(${tgt} PRIVATE LINKER:--wrap=cyw43_await_background_or_timeout_us
                                LINKER:--wrap=cyw43_cb_process_ethernet)
        endif ()
    endif ()

    if (A2PICOMB_OTA AND A2PICOMB_DATAPORT AND backend STREQUAL "USB_DEVICE")
        target_include_directories(${tgt} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/infra/ota)
        target_sources(${tgt} PRIVATE infra/ota/ota.c infra/ota/ota_update.c
                third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c)
        # -Os: 5 KB less than -O3, and an update checks one signature.
        set_source_files_properties(third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
                PROPERTIES COMPILE_OPTIONS -Os)
        if (A2PICOMB_CRASH_REPORT)
            message(FATAL_ERROR "A2PICOMB_OTA and A2PICOMB_CRASH_REPORT don't go together yet: both use the watchdog")
        endif ()
        if (NOT A2PICOMB_WIFI)
            message(FATAL_ERROR "A2PICOMB_OTA needs A2PICOMB_WIFI: that is how the updates come")
        endif ()
        if (NOT A2PICOMB_OTA_VERSION MATCHES "^[1-9][0-9]?[0-9]?[0-9]?[0-9]?$" OR A2PICOMB_OTA_VERSION GREATER 65535)
            message(FATAL_ERROR "A2PICOMB_OTA_VERSION must be a whole number from 1 to 65535: the boot ROM has 16 bits for it")
        endif ()
        file(STRINGS ${a2pico_SOURCE_DIR}/a2pico2.c sturdier_radio_check REGEX "radio_step")
        if (NOT sturdier_radio_check)
            message(FATAL_ERROR "A2PICOMB_OTA needs an a2pico that recognises the radio when the firmware starts late (from a slot): with the usual one the card stops the Apple II at power-on")
        endif ()
        if (NOT EXISTS "${A2PICOMB_OTA_KEY}")
            message(FATAL_ERROR "A2PICOMB_OTA needs A2PICOMB_OTA_KEY, your public key for signing updates. To make one, outside the source folder:\n"
                    "  (umask 077; openssl genpkey -algorithm ed25519 -aes256 -out ~/ota-private.pem)\n"
                    "  openssl pkey -in ~/ota-private.pem -pubout -out ~/ota-public.pem")
        endif ()
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set(ota_key_dir ${CMAKE_CURRENT_BINARY_DIR}/ota_key)
        file(MAKE_DIRECTORY ${ota_key_dir})
        execute_process(COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/infra/ota/key_header.py
                ${A2PICOMB_OTA_KEY} ${ota_key_dir}/ota_key.h RESULT_VARIABLE key_failed)
        if (key_failed)
            message(FATAL_ERROR "A2PICOMB_OTA_KEY can't be used")
        endif ()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${A2PICOMB_OTA_KEY})
        target_include_directories(${tgt} PRIVATE ${ota_key_dir} third_party/monocypher)
        target_link_libraries(${tgt} PRIVATE pico_bootrom pico_flash)
        target_compile_definitions(${tgt} PRIVATE A2PICOMB_OTA=1 A2PICOMB_OTA_TEST_BAD=$<BOOL:${A2PICOMB_OTA_TEST_BAD}>
                PICO_CRT0_IMAGE_TYPE_TBYB=1 PICO_CRT0_VERSION_MAJOR=1 PICO_CRT0_VERSION_MINOR=${A2PICOMB_OTA_VERSION}
                PICO_FLASH_ASSUME_CORE1_SAFE=1)
        # The two-slot layout, which goes on the card once, before the firmware
        add_custom_command(TARGET ${tgt} POST_BUILD COMMAND picotool partition create --quiet
                ${CMAKE_CURRENT_SOURCE_DIR}/infra/ota/partitions.json ${CMAKE_CURRENT_BINARY_DIR}/two-slots.uf2 VERBATIM)
    endif ()

    target_compile_definitions(${tgt} PRIVATE
            PICO_STDIO_USB_STDOUT_TIMEOUT_US=1000
            SSI263_ENABLE_MOCK=$<BOOL:${enable_mock}>
            )

    if (backend STREQUAL "BTSTACK")
        pico_enable_stdio_usb(${tgt} 1)
        target_sources(${tgt} PRIVATE
                infra/audio/backend_btstack.c
                infra/bt/bt_a2dp_source.c
                )
        target_link_libraries(${tgt} PRIVATE
                pico_cyw43_arch_poll
                pico_btstack_cyw43
                pico_btstack_classic
                pico_btstack_sbc_encoder
                )
        target_compile_definitions(${tgt} PRIVATE
                A2PICOMB_AUDIO_BACKEND_BTSTACK=1
                CYW43_LWIP=0
                ENABLE_CLASSIC=1
                CYW43_USE_SPI=1
                USE_SDIOIT=0
                CYW43_WL_GPIO_LED_PIN=0
                CYW43_PIO_CLOCK_DIV=3
                )
    elseif (backend STREQUAL "USB_DEVICE")
        # Disable USB stdio to prevent conflict with TinyUSB audio device stack
        pico_enable_stdio_usb(${tgt} 0)
        target_include_directories(${tgt} PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/infra/usb
                )
        target_sources(${tgt} PRIVATE
                infra/audio/backend_usb_device.c
                infra/audio/usb_dev_telemetry.c
                infra/audio/audio_ringbuf.c
                infra/usb/usb_descriptors.c
                )
        target_link_libraries(${tgt} PRIVATE
                tinyusb_device
                pico_unique_id
                )
        target_compile_definitions(${tgt} PRIVATE
                A2PICOMB_AUDIO_BACKEND_USB_DEVICE=1
                )
        if (A2PICOMB_DATAPORT)
            target_include_directories(${tgt} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/dataport)
            target_sources(${tgt} PRIVATE dataport/dataport.c dataport/clipdec.c)
            set(release "${A2PICOMB_RELEASE}")
            if (release STREQUAL "")
                set(release "${VERSION}-dev")
            endif ()
            target_compile_definitions(${tgt} PRIVATE A2PICOMB_DATAPORT=1 "A2PICOMB_RELEASE=\"${release}\"")
            if (A2PICOMB_DMA_WINDOW)
                pico_generate_pio_header(${tgt} ${CMAKE_CURRENT_SOURCE_DIR}/dataport/dp_window.pio)
                target_sources(${tgt} PRIVATE dataport/dp_window.c)
                target_compile_definitions(${tgt} PRIVATE A2PICOMB_DMA_WINDOW=1)
            endif ()
            if (A2PICOMB_WIFI)
                target_include_directories(${tgt} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/infra/net)
                target_sources(${tgt} PRIVATE
                        dataport/dp_net.c
                        infra/net/card_flash.c
                        infra/net/wifi.c
                        infra/net/wifi_config.c
                        )
                target_link_libraries(${tgt} PRIVATE
                        pico_cyw43_arch_lwip_poll
                        pico_lwip_mdns
                        hardware_flash
                        )
                # The radio's SPI at 225 / 3 MHz / 2 as in the Bluetooth build; a 4 KB stack for lwIP
                target_compile_definitions(${tgt} PRIVATE
                        A2PICOMB_WIFI=1
                        CYW43_PIO_CLOCK_DIV=3
                        CYW43_WL_GPIO_LED_PIN=0
                        PICO_STACK_SIZE=0x1000
                        PICO_CORE1_STACK_SIZE=0x800     # as before; MB_BUS_DATA shares its bank
                        )
            endif ()
        endif ()
    else ()
        message(FATAL_ERROR "Unknown backend '${backend}' passed to a2picomb_configure_target")
    endif ()
endfunction()

# Bluetooth A2DP Source firmware (a2picoMb-BT_<VERSION>.uf2)
if (A2PICOMB_AUDIO_BACKEND STREQUAL "BTSTACK" OR A2PICOMB_AUDIO_BACKEND STREQUAL "ALL")
    set(BT_TARGET_NAME "${PROJECT_NAME}-BT")
    if (A2PICOMB_CLEAR_SPEECH)
        string(APPEND BT_TARGET_NAME "-CLEAR")
    endif ()
    string(APPEND BT_TARGET_NAME "_${VERSION}")
    a2picomb_configure_target(${BT_TARGET_NAME} "BTSTACK" OFF)

    # Standalone mock-speech unit test firmware (a2picoMb-BT_<VERSION>_test.uf2)
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/ssi263_mock.c")
        a2picomb_configure_target("${BT_TARGET_NAME}_test" "BTSTACK" ON)
    endif ()
endif ()

# USB Audio Device firmware (a2picoMb-USB-DEV_<VERSION>.uf2)
if (A2PICOMB_AUDIO_BACKEND STREQUAL "USB_DEVICE" OR A2PICOMB_AUDIO_BACKEND STREQUAL "ALL")
    set(USB_DEV_TARGET_NAME "${PROJECT_NAME}-USB-DEV")
    if (A2PICOMB_DATAPORT)
        string(APPEND USB_DEV_TARGET_NAME "-DP")
        if (NOT A2PICOMB_DMA_WINDOW)
            string(APPEND USB_DEV_TARGET_NAME "-NODMA")
        endif ()
        if (A2PICOMB_WIFI)
            string(APPEND USB_DEV_TARGET_NAME "-WIFI")
        endif ()
        if (A2PICOMB_OTA)
            string(APPEND USB_DEV_TARGET_NAME "-OTA")
        endif ()
    endif ()
    if (A2PICOMB_CLEAR_SPEECH)
        string(APPEND USB_DEV_TARGET_NAME "-CLEAR")
    endif ()
    string(APPEND USB_DEV_TARGET_NAME "_${VERSION}")
    a2picomb_configure_target(${USB_DEV_TARGET_NAME} "USB_DEVICE" OFF)

    # Standalone Core 0 Stage 0-2 self-test firmware (a2picoMb-USB-DEV-TEST_<VERSION>.uf2)
    if (USB_DEV_SELFTEST AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/usb_dev_selftest.c")
        set(USB_DEV_TEST_TARGET_NAME "${PROJECT_NAME}-USB-DEV-TEST_${VERSION}")
        a2picomb_configure_target(${USB_DEV_TEST_TARGET_NAME} "USB_DEVICE" OFF)
        target_include_directories(${USB_DEV_TEST_TARGET_NAME} PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/test
                )
        target_sources(${USB_DEV_TEST_TARGET_NAME} PRIVATE
                test/usb_dev_selftest.c
                )
        target_compile_definitions(${USB_DEV_TEST_TARGET_NAME} PRIVATE
                USB_DEV_SELFTEST=1
                )
    endif ()
endif ()
