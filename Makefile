# Makefile - librefaction
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# A native GLib/GObject player for Red Faction, built on libregnum.
#
#   make              build libregnum, the library, and librefaction
#   make tests        build and run the windowless GTest suite
#   make gir          build Librefaction-1.gir/.typelib
#   make DEBUG=1      debug build into build/debug
#   make help         list every target

include config.mk

.DEFAULT_GOAL := all

LIB_SRCS := $(filter-out src/main.c,$(wildcard src/*.c) $(wildcard src/*/*.c))
LIB_HDRS := $(wildcard src/*.h) $(wildcard src/*/*.h)
PUBLIC_HDRS := $(filter-out %-private.h,$(LIB_HDRS))
LIB_OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(LIB_SRCS))
GIR_HDRS := $(filter-out %-private.h,$(LIB_HDRS))

BIN_SRCS := src/main.c
BIN_OBJS := $(OBJDIR)/main.o
BIN := $(OUTDIR)/librefaction

TEST_SRCS := $(wildcard tests/test-*.c)
TEST_BINS := $(patsubst tests/%.c,$(OUTDIR)/tests/%,$(TEST_SRCS))

LIB_STATIC := $(OUTDIR)/liblibrefaction.a
LIB_SHARED := $(OUTDIR)/liblibrefaction.so
LIB_SHARED_SONAME := $(LIB_SHARED).$(SO_VERSION)
LIB_SHARED_VERSION := $(LIB_SHARED).$(VERSION)

PC_FILE := librefaction-$(API_VERSION).pc
GEN_VERSION_H := src/lfx-version.h

.PHONY: all deps lib bin tests test test-window gir check-deps help print-deps

# Windowed smoke.  Default is private headless mutter, never the session.
# WINDOW_DISPLAY=host is the only mode that opens on the session display.
WINDOW_DISPLAY ?= headless
WINDOW_SIZE ?= 1280x800

all: check-deps deps
	@$(MAKE) --no-print-directory lib bin
ifeq ($(BUILD_GIR),1)
	@$(MAKE) --no-print-directory gir
endif

check-deps:
	$(foreach dep,$(DEPS_REQUIRED),$(call check_dep,$(dep)))
	@test -f $(LIBREGNUM_DIR)/Makefile || \
		{ echo "deps/libregnum missing: run 'git submodule update --init --recursive'"; exit 1; }

deps: MAKEOVERRIDES :=
deps:
	@$(MAKE) --no-print-directory -C $(LIBREGNUM_DIR) $(LRG_MAKE_FLAGS)

lib: $(LIB_STATIC) $(LIB_SHARED)

bin: $(BIN)

gir: $(GIROUTDIR)/$(TYPELIB_FILE)

tests: lib
	@$(MAKE) --no-print-directory $(TEST_BINS)
	@fail=0; \
	for t in $(TEST_BINS); do \
		echo "  TEST    $$t"; \
		LD_LIBRARY_PATH=$(PROJECT_ROOT)/$(OUTDIR):$(LRG_LIBDIR) \
			LIBREFACTION_NO_AUTODETECT=1 LIBREFACTION_TEST_WINDOW=0 \
			$$t || fail=1; \
	done; \
	exit $$fail

test: tests

# Window and GPU checks on a private compositor.  Does not use WAYLAND_DISPLAY.
test-window: bin $(OUTDIR)/tests/test-actors-hud
	@mkdir -p $(OUTDIR)/screenshots
	WINDOW_SIZE=$(WINDOW_SIZE) \
		$(CURDIR)/tests/window/run-display.sh $(WINDOW_DISPLAY) \
		$(CURDIR)/$(BIN) --frames 2 --width 1280 --height 720 \
		--screenshot $(CURDIR)/$(OUTDIR)/screenshots/l1s1.png
	WINDOW_SIZE=$(WINDOW_SIZE) LIBREFACTION_TEST_WINDOW=1 \
		$(CURDIR)/tests/window/run-display.sh $(WINDOW_DISPLAY) \
		$(CURDIR)/$(OUTDIR)/tests/test-actors-hud

print-deps:
	@echo "Fedora packages to build librefaction:"
	@echo "  gcc make pkgconf-pkg-config git"
	@echo "  glib2-devel json-glib-devel gobject-introspection-devel"
	@echo "  mesa-libGL-devel mesa-libEGL-devel"
	@echo "  libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel"
	@echo "  wayland-devel wayland-protocols-devel libxkbcommon-devel"
	@echo "  libregnum also needs: openssl-devel sqlite-devel zlib-ng-compat-devel"
	@echo "  make test-window (private display, not required to play): mutter dbus-daemon"

help:
	@echo "make            release build"
	@echo "make DEBUG=1    debug build"
	@echo "make tests      windowless GTest suite"
	@echo "make test-render  installed weapon and character checks with surfaceless Mesa EGL"
	@echo "make test-window  window and GPU checks on private headless mutter (WINDOW_DISPLAY=headless|host|xvfb; default headless)"
	@echo "make gir        GObject Introspection"
	@echo "make print-deps Fedora package names"
	@echo "make show-config"
	@echo "make clean"

include rules.mk

.PHONY: test-render
$(OUTDIR)/tests/render: EXE_LDFLAGS += -lEGL -lGL
test-render: $(OUTDIR)/tests/render
	@LD_LIBRARY_PATH=$(PROJECT_ROOT)/$(OUTDIR):$(LRG_LIBDIR) $<
