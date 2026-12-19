# Linux build for sony-head-tracker.
# The cross-platform CMake build (CMakeLists.txt) is the source of truth used by
# CI and by the macOS/Windows builds; this Makefile is a dependency-free Linux
# convenience that produces build/sony-head-tracker with the same sources as the
# CMake `if(LINUX)` target. See docs/LINUX.md.
#
#   make            build the CLI (and sony-headphones when BlueZ/GIO dev files exist)
#   make test       build + run the Linux and core test suites
#   make gui        run the GTK GUI against the built CLI
#   make install-gui   add the GUI to your application menu
#   make portable   build for redistribution (see PORTABLE below)
#   make clean
#
# PORTABLE=1 links libstdc++ and libgcc statically. Distribution packages should
# NOT use it (they want the shared libraries), but a binary shipped to arbitrary
# systems does: std::format pulls in GLIBCXX_3.4.35 and 3.4.36 symbols, and a
# system whose libstdc++ is older then refuses to load the binary at all. The
# most important case is SteamOS 3.8 on the Steam Deck, which caps at
# GLIBCXX_3.4.34 (its glibc 2.41 is new enough, so only the C++ runtime is the
# problem). Three std::format symbols are the entire reason, so this one flag is
# far cheaper than rewriting every std::format call site.

# c++ rather than g++: resolves to g++ on glibc distros and to clang++ where no
# GCC is shipped (Chimera Linux). Needs g++ 13+ or clang 16+ for std::format.
CXX      ?= c++
PYTHON   ?= python3
# Respect a packager's optimization flags (makepkg/dpkg-buildflags export CXXFLAGS),
# but always append the flags the build cannot go without via `override`.
CXXFLAGS ?= -O2 -Wall -Wextra
override CXXFLAGS += -std=c++20 -Iinclude
override LDFLAGS  += -pthread
# 32-bit targets without an 8-byte atomic (ARMv6, e.g. Pi Zero/1) need -latomic.
ATOMIC_LIB := $(shell printf '#include <atomic>\n#include <cstdint>\nstd::atomic<std::uint64_t> a;int main(){return (int)a.fetch_add(1);}\n' \
	| $(CXX) -std=c++20 -x c++ - -o /dev/null 2>/dev/null && echo "" || echo "-latomic")
override LDFLAGS  += $(ATOMIC_LIB)
# Redistributable build: drop the libstdc++/libgcc version ceiling (see header).
ifeq ($(PORTABLE),1)
override LDFLAGS  += -static-libstdc++ -static-libgcc
endif
BUILD    := build
BIN      := $(BUILD)/sony-head-tracker
GUI_SCRIPT := $(CURDIR)/gui/sony_head_tracker_gui.py
# PREFIX/DESTDIR are for the packaging `install` target (default /usr; AUR and
# distro packages use DESTDIR staging). The dev `install-gui` target always uses
# ~/.local and runs the app straight from this checkout.
PREFIX   ?= /usr
DESTDIR  ?=
LOCAL    := $(HOME)/.local
DATADIR  := $(DESTDIR)$(PREFIX)/share/sony-head-tracker

# Portable core (matches the sony_head_tracker_core CMake library).
CORE := \
	src/math.cpp \
	src/orientation.cpp \
	src/protocol.cpp \
	src/hid_descriptor.cpp \
	src/app_config.cpp \
	src/diagnostics.cpp

# Linux platform layer (matches the if(LINUX) CMake block). The POSIX UDP
# transport is shared with macOS.
PLATFORM := \
	src/linux/hid_backend_linux.cpp \
	src/linux/hid_report_parser.cpp \
	src/linux/logger_linux.cpp \
	src/linux/platform_compat.cpp \
	src/macos/output_udp_posix.cpp

APP_SRC  := $(CORE) $(PLATFORM) src/linux/main_linux.cpp

# Optional Sony headphone controls helper, the same sources as the CMake
# sony-headphones target. Like CMake, build it when the BlueZ and GIO development
# files are installed. Packagers pass CONTROLS=1 to require it (the build fails
# without them) or CONTROLS=0 to leave it out, so a package's contents never
# depend on what the build machine happens to have.
HEADPHONES     := $(BUILD)/sony-headphones
HEADPHONES_SRC := src/controls/main.cpp src/controls/linux.cpp \
	src/headphones_protocol.cpp src/headphones_session.cpp
ifndef CONTROLS
CONTROLS := $(shell pkg-config --exists gio-2.0 bluez 2>/dev/null && echo 1 || echo 0)
endif
TEST_SRC := src/hid_descriptor.cpp src/linux/hid_report_parser.cpp \
	tests/test_main.cpp tests/report_parser_tests.cpp \
	tests/posix_udp_tests.cpp src/macos/output_udp_posix.cpp src/protocol.cpp
TEST_BIN := $(BUILD)/linux-tests
# Core suite: the same sources as the sony_head_tracker_tests CMake target, so
# `make test` covers what `ctest` does (packagers run it during their builds).
CORE_TEST_SRC := $(CORE) \
	src/headphones_protocol.cpp src/headphones_session.cpp src/headphones_emulator.cpp \
	tests/test_main.cpp tests/test_headphones_protocol.cpp tests/test_headphones_session.cpp \
	tests/math_tests.cpp tests/macos_support_tests.cpp tests/orientation_tests.cpp \
	tests/protocol_tests.cpp tests/descriptor_tests.cpp tests/config_tests.cpp \
	tests/diagnostics_tests.cpp
CORE_TEST_BIN := $(BUILD)/core-tests

all: $(BIN)
ifeq ($(CONTROLS),1)
all: $(HEADPHONES)
endif

# Redistributable CLI (AppImage, release tarball, Steam Deck).
portable:
	$(MAKE) clean
	$(MAKE) PORTABLE=1

$(BIN): $(APP_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(APP_SRC) -o $@ $(LDFLAGS)

$(HEADPHONES): $(HEADPHONES_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags gio-2.0 bluez) $(HEADPHONES_SRC) -o $@ \
		$(LDFLAGS) $(shell pkg-config --libs gio-2.0 bluez)

$(TEST_BIN): $(TEST_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(TEST_SRC) -o $@ $(LDFLAGS)

$(CORE_TEST_BIN): $(CORE_TEST_SRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(CORE_TEST_SRC) -o $@ $(LDFLAGS)

test: $(TEST_BIN) $(CORE_TEST_BIN)
	$(TEST_BIN)
	$(CORE_TEST_BIN)

gui: $(BIN)
	$(PYTHON) $(GUI_SCRIPT)

# Dev convenience: add the app to your menu, running straight from this checkout
# (launchers point back here). No root, no udev rule. Use `install` for a real
# system install.
install-gui:
	@mkdir -p $(LOCAL)/bin $(LOCAL)/share/applications $(LOCAL)/share/icons/hicolor/scalable/apps
	@printf '#!/usr/bin/env bash\nexec $(PYTHON) "%s" "$$@"\n' '$(GUI_SCRIPT)' > $(LOCAL)/bin/sony-head-tracker-gui
	@chmod +x $(LOCAL)/bin/sony-head-tracker-gui
	@printf '#!/usr/bin/env bash\nexec "%s" "$$@"\n' '$(CURDIR)/scripts/recenter.sh' > $(LOCAL)/bin/sony-head-tracker-recenter
	@chmod +x $(LOCAL)/bin/sony-head-tracker-recenter
	@cp gui/io.github.sonyheadtracker.desktop $(LOCAL)/share/applications/
	@cp gui/io.github.sonyheadtracker.svg $(LOCAL)/share/icons/hicolor/scalable/apps/
	@command -v update-desktop-database >/dev/null && update-desktop-database $(LOCAL)/share/applications || true
	@echo "Installed 'Sony Head Tracker' to your app menu (runs from this checkout)."

# Self-contained system install for packagers and manual installs:
#   sudo make install            # to /usr
#   make install DESTDIR=pkg PREFIX=/usr   # staged (AUR, .deb, .rpm)
install: $(BIN) $(if $(filter 1,$(CONTROLS)),$(HEADPHONES))
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DATADIR)/scripts $(DATADIR)/extras \
	         $(DESTDIR)$(PREFIX)/lib/udev/rules.d \
	         $(DESTDIR)$(PREFIX)/share/applications \
	         $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	install -m755 $(BIN) $(DESTDIR)$(PREFIX)/bin/sony-head-tracker
ifeq ($(CONTROLS),1)
	install -m755 $(HEADPHONES) $(DESTDIR)$(PREFIX)/bin/sony-headphones
endif
	install -m644 gui/sony_head_tracker_gui.py $(DATADIR)/sony_head_tracker_gui.py
	install -m755 scripts/recenter.sh $(DATADIR)/scripts/recenter.sh
	install -m755 scripts/connect-headset-hid.sh $(DATADIR)/scripts/connect-headset-hid.sh
	install -m755 scripts/setup-recenter-shortcut.sh $(DATADIR)/scripts/setup-recenter-shortcut.sh
	install -m755 scripts/setup-steam-game.sh $(DATADIR)/scripts/setup-steam-game.sh
	install -m755 scripts/install-opentrack.sh $(DATADIR)/scripts/install-opentrack.sh
	install -m644 extras/70-sony-head-tracker.rules $(DATADIR)/extras/70-sony-head-tracker.rules
	install -m644 extras/70-sony-head-tracker.rules $(DESTDIR)$(PREFIX)/lib/udev/rules.d/70-sony-head-tracker.rules
	install -m644 gui/io.github.sonyheadtracker.desktop $(DESTDIR)$(PREFIX)/share/applications/io.github.sonyheadtracker.desktop
	install -m644 gui/io.github.sonyheadtracker.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/io.github.sonyheadtracker.svg
	printf '#!/bin/sh\nexec %s "%s/share/sony-head-tracker/sony_head_tracker_gui.py" "$$@"\n' '$(PYTHON)' '$(PREFIX)' \
		> $(DESTDIR)$(PREFIX)/bin/sony-head-tracker-gui
	chmod 755 $(DESTDIR)$(PREFIX)/bin/sony-head-tracker-gui
	printf '#!/bin/sh\nexec "%s/share/sony-head-tracker/scripts/recenter.sh" "$$@"\n' '$(PREFIX)' \
		> $(DESTDIR)$(PREFIX)/bin/sony-head-tracker-recenter
	chmod 755 $(DESTDIR)$(PREFIX)/bin/sony-head-tracker-recenter
	@echo "Installed to $(DESTDIR)$(PREFIX)."

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/sony-head-tracker \
	      $(DESTDIR)$(PREFIX)/bin/sony-headphones \
	      $(DESTDIR)$(PREFIX)/bin/sony-head-tracker-gui \
	      $(DESTDIR)$(PREFIX)/bin/sony-head-tracker-recenter \
	      $(DESTDIR)$(PREFIX)/lib/udev/rules.d/70-sony-head-tracker.rules \
	      $(DESTDIR)$(PREFIX)/share/applications/io.github.sonyheadtracker.desktop \
	      $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/io.github.sonyheadtracker.svg
	rm -rf $(DATADIR)

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD)

.PHONY: all portable test gui install-gui install uninstall clean
