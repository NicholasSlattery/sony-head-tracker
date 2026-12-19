cmake_minimum_required(VERSION 3.25)
project(sony_head_tracker LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SHT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(SHT_WARNINGS_AS_ERRORS "Treat Clang warnings as errors for this build" OFF)

function(sht_apply_macos_hardening target)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    if(SHT_WARNINGS_AS_ERRORS)
        target_compile_options(${target} PRIVATE -Werror)
    endif()
    if(SHT_ENABLE_SANITIZERS)
        target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined INTERFACE -fsanitize=address,undefined)
    endif()
endfunction()

add_library(sony_head_tracker_core STATIC
    src/math.cpp
    src/orientation.cpp
    src/protocol.cpp
    src/hid_descriptor.cpp
    src/app_config.cpp
    src/diagnostics.cpp
)
target_include_directories(sony_head_tracker_core PUBLIC include)
add_executable(replay tools/replay.cpp)
target_link_libraries(replay PRIVATE sony_head_tracker_core)
if(CMAKE_CXX_COMPILER_ID MATCHES "AppleClang|Clang")
    sht_apply_macos_hardening(sony_head_tracker_core)
endif()

enable_testing()
add_executable(sony_head_tracker_tests
    src/headphones_protocol.cpp
    src/headphones_session.cpp
    src/headphones_emulator.cpp
    tests/test_headphones_protocol.cpp
    tests/test_headphones_session.cpp
    tests/test_main.cpp
    tests/math_tests.cpp
    tests/macos_support_tests.cpp
    tests/orientation_tests.cpp
    tests/protocol_tests.cpp
    tests/descriptor_tests.cpp
    tests/config_tests.cpp
    tests/diagnostics_tests.cpp
)
target_link_libraries(sony_head_tracker_tests PRIVATE sony_head_tracker_core)
add_test(NAME core COMMAND sony_head_tracker_tests)

if(APPLE)
    enable_language(OBJCXX)
    add_library(sony_head_tracker_macos_platform STATIC
        src/macos/app_config_store_macos.cpp
        src/macos/audio_wake_macos.cpp
        src/macos/bluetooth_recovery_macos.mm
        src/macos/hid_backend_macos.cpp
        src/macos/logger_macos.cpp
        src/macos/output_udp_posix.cpp
    )
    target_link_libraries(sony_head_tracker_macos_platform PUBLIC
        sony_head_tracker_core
        "-framework AudioToolbox"
        "-framework AudioUnit"
        "-framework CoreAudio"
        "-framework CoreFoundation"
        "-framework Foundation"
        "-framework IOBluetooth"
        "-framework IOKit"
    )
    sht_apply_macos_hardening(sony_head_tracker_macos_platform)

    add_library(sony_head_tracker_macos_bridge STATIC
        macos/Bridge/sony_head_tracker_c.mm
    )
    target_include_directories(sony_head_tracker_macos_bridge PUBLIC macos/Bridge)
    target_link_libraries(sony_head_tracker_macos_bridge PUBLIC
        sony_head_tracker_macos_platform
    )
    sht_apply_macos_hardening(sony_head_tracker_macos_bridge)

    add_executable(sony-head-tracker-macos
        src/macos/main_macos.cpp
    )
    target_link_libraries(sony-head-tracker-macos PRIVATE
        sony_head_tracker_macos_platform
    )
    sht_apply_macos_hardening(sony-head-tracker-macos)

    add_executable(sony_head_tracker_c_api_tests
        tests/test_main.cpp
        tests/c_api_tests.cpp
        tests/c_api_v3_tests.cpp
        tests/macos_persistence_tests.cpp
        tests/posix_udp_tests.cpp
    )
    target_link_libraries(sony_head_tracker_c_api_tests PRIVATE
        sony_head_tracker_macos_bridge
    )
    sht_apply_macos_hardening(sony_head_tracker_tests)
    sht_apply_macos_hardening(sony_head_tracker_c_api_tests)
    add_test(NAME c-api COMMAND sony_head_tracker_c_api_tests)
endif()

# Linux port (contributed by melcodesdev in PR #22). The Makefile builds the same
# sources without CMake; see docs/LINUX.md.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)

    # hidraw backend, the HID report-descriptor parser that stands in for the
    # Windows HidP_* / macOS IOKit element parsing, the POSIX UDP transport
    # shared with macOS, and the logger/string shims.
    add_library(sony_head_tracker_linux_platform STATIC
        src/linux/hid_backend_linux.cpp
        src/linux/hid_report_parser.cpp
        src/linux/logger_linux.cpp
        src/linux/platform_compat.cpp
        src/macos/output_udp_posix.cpp
    )
    target_link_libraries(sony_head_tracker_linux_platform PUBLIC
        sony_head_tracker_core
        Threads::Threads
    )
    target_compile_options(sony_head_tracker_linux_platform PRIVATE -Wall -Wextra)

    add_executable(sony-head-tracker src/linux/main_linux.cpp)
    target_link_libraries(sony-head-tracker PRIVATE sony_head_tracker_linux_platform)
    target_compile_options(sony-head-tracker PRIVATE -Wall -Wextra)

    add_executable(sony_head_tracker_linux_tests
        tests/test_main.cpp
        tests/report_parser_tests.cpp
        tests/posix_udp_tests.cpp
    )
    target_link_libraries(sony_head_tracker_linux_tests PRIVATE sony_head_tracker_linux_platform)
    add_test(NAME linux COMMAND sony_head_tracker_linux_tests)

    include(GNUInstallDirs)
    install(TARGETS sony-head-tracker RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES extras/70-sony-head-tracker.rules DESTINATION lib/udev/rules.d)
endif()

if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(src/controls)
endif()
