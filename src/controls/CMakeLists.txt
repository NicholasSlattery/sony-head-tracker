# Optional companion with no linkage to the motion transport.
find_package(Threads REQUIRED)
if(APPLE)
    set(control_transport mac.mm)
    set_source_files_properties(mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(GIO QUIET IMPORTED_TARGET gio-2.0)
    endif()
    find_path(BLUEZ_INCLUDE bluetooth/bluetooth.h)
    find_library(BLUEZ_LIBRARY bluetooth)
    if(NOT GIO_FOUND OR NOT BLUEZ_INCLUDE OR NOT BLUEZ_LIBRARY)
        message(STATUS "Skipping optional headphone controls. Install BlueZ and GIO development packages to enable.")
        return()
    endif()
    set(control_transport linux.cpp)
else()
    return()
endif()
add_executable(sony-headphones main.cpp ${control_transport} ../headphones_protocol.cpp ../headphones_session.cpp)
target_include_directories(sony-headphones PRIVATE ../../include)
target_link_libraries(sony-headphones PRIVATE Threads::Threads)
set_target_properties(sony-headphones PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(APPLE)
    set_target_properties(sony-headphones PROPERTIES OBJCXX_STANDARD 20)
    target_link_libraries(sony-headphones PRIVATE "-framework Foundation" "-framework IOBluetooth")
    # A command-line tool has no bundle, so macOS reads its Bluetooth privacy
    # string from an Info.plist embedded in __TEXT,__info_plist. Without it TCC
    # terminates the process on first IOBluetooth access.
    set(sht_controls_plist "${CMAKE_CURRENT_BINARY_DIR}/sony-headphones-Info.plist")
    file(WRITE "${sht_controls_plist}" [=[<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleIdentifier</key>
    <string>io.github.NicholasSlattery.SonyHeadTracker.headphones</string>
    <key>CFBundleName</key>
    <string>sony-headphones</string>
    <key>NSBluetoothAlwaysUsageDescription</key>
    <string>Connects to a paired compatible headset to read and change its settings.</string>
</dict>
</plist>
]=])
    target_link_options(sony-headphones PRIVATE
        "LINKER:-sectcreate,__TEXT,__info_plist,${sht_controls_plist}")
    set_property(TARGET sony-headphones APPEND PROPERTY LINK_DEPENDS "${sht_controls_plist}")
else()
    target_include_directories(sony-headphones PRIVATE ${BLUEZ_INCLUDE})
    target_link_libraries(sony-headphones PRIVATE PkgConfig::GIO ${BLUEZ_LIBRARY})
    install(TARGETS sony-headphones RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_executable(companion-test-server main.cpp ../../tests/companion_platform.cpp
            ../headphones_protocol.cpp ../headphones_session.cpp ../headphones_emulator.cpp)
        target_include_directories(companion-test-server PRIVATE ../../include)
        target_link_libraries(companion-test-server PRIVATE Threads::Threads)
        add_test(NAME companion COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/companion.py $<TARGET_FILE:companion-test-server>)
        set_tests_properties(companion PROPERTIES TIMEOUT 30)
    endif()
endif()
