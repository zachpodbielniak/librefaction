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

# The host only needs the wrapper tools. Probe build dependencies in the box.
ifneq ($(filter distrobox test-distrobox,$(MAKECMDGOALS)),)
.PHONY: distrobox test-distrobox
distrobox:
	@bash tools/librefaction-distrobox.sh $(if $(BOX),--box "$$BOX") $(if $(IMAGE),--image "$$IMAGE") $(if $(JOBS),--jobs "$$JOBS") $(DISTROBOX_ARGS)
test-distrobox:
	@bash tests/test-distrobox.sh
else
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
		$(CURDIR)/$(BIN) --no-sound --frames 2 --width 1280 --height 720 \
		--screenshot $(CURDIR)/$(OUTDIR)/screenshots/l1s1.png
	WINDOW_SIZE=$(WINDOW_SIZE) LIBREFACTION_TEST_WINDOW=1 \
		$(CURDIR)/tests/window/run-display.sh $(WINDOW_DISPLAY) \
		$(CURDIR)/$(OUTDIR)/tests/test-actors-hud

# Four independent working directories keep saves, logs and sockets apart.
# Each recipe is one game; make -j4 test-playtest runs the four together.
PLAYTESTS := pause shutter charge explore
PLAY_RUN := $(CURDIR)/tests/window/run-display.sh headless $(CURDIR)/$(BIN) \
	--no-sound -w 640 -H 400 --screenshot frame.png
.PHONY: test-playtest $(addprefix playtest-,$(PLAYTESTS))
test-playtest: $(addprefix playtest-,$(PLAYTESTS))

# Explicit opt-in only. This contacts the configured decision provider.
# Run directories live outside the clean target so a rebuild keeps saves.
JEV_ROOT ?= $(CURDIR)/jev-runs
JEV_RUNS := jev-1 jev-2 jev-3 jev-4
.PHONY: test-jev $(JEV_RUNS)
test-jev: $(JEV_RUNS)
$(JEV_RUNS): $(OUTDIR)/tests/test-campaign
	@mkdir -p "$(JEV_ROOT)/$@"
	@cd "$(JEV_ROOT)/$@" && \
		if test -f campaign.log; then mv -b --suffix=.old campaign.log campaign.previous; fi && \
		LIBREFACTION_MUTE=1 "$(CURDIR)/tests/window/run-display.sh" headless \
		"$(CURDIR)/$<" --jev --no-sound $(RESUME) > campaign.log 2>&1
	@grep 'Complete visits=' "$(JEV_ROOT)/$@/campaign.log"

$(OUTDIR)/tests/test-campaign: tests/jev-campaign.inc

playtest-pause: bin
	@mkdir -p $(OUTDIR)/playtest/$@
	cd $(OUTDIR)/playtest/$@ && \
		printf '%s\n' 'forward 15' pause down enter pause 'forward 24' pause down down enter > commands && \
		LIBREFACTION_START=medium $(PLAY_RUN) --control commands > run.log && \
		grep -q 'status=Game saved' run.log && grep -q 'status=loaded' run.log && \
		test "$$(awk '/status=Game saved/ {print $$3; exit}' run.log)" = "$$(awk '/status=loaded/ {print $$3; exit}' run.log)"

playtest-shutter: bin
	@mkdir -p $(OUTDIR)/playtest/$@
	cd $(OUTDIR)/playtest/$@ && \
		printf '%s\n' 'use 5' 'forward 60' > commands && \
		LIBREFACTION_PROOF_FEET='54.1 -1.99 49 1.571 0' $(PLAY_RUN) -l L1S2.rfl --control commands > run.log && \
		grep -q 'door=1 open=0' run.log && grep -q 'feet=58.*open=1' run.log

playtest-charge: bin
	@mkdir -p $(OUTDIR)/playtest/$@
	cd $(OUTDIR)/playtest/$@ && \
		printf '%s\n' 'lfx-save 1' 'level L1S1.rfl' 'feet -119.19 -0.51 59.44' 'health 100' 'ammo 0' 'reserve 0' \
		"state (1.571, 0.0, 1, 1, 0, [b'Remote Charges'], [], ([], [], [], []))" > librefaction-save.txt && \
		printf '%s\n' load 'wait 10' 'fire 48' > commands && \
		$(PLAY_RUN) -l L1S1.rfl --control commands > run.log && \
		grep -q 'ammo=1 reserve=0 deployed=0' run.log && grep -q 'ammo=0 reserve=0 deployed=1' run.log

playtest-explore: bin
	@mkdir -p $(OUTDIR)/playtest/$@
	cd $(OUTDIR)/playtest/$@ && \
		LIBREFACTION_PROOF_FEET='54.1 -1.99 49 1.571 0' $(PLAY_RUN) -l L1S2.rfl --brain local --frames 144 > run.log && \
		grep -q 'scene=door action=use' run.log && grep -q 'frame=144 .*open=1' run.log

print-deps:
	@echo "Fedora packages to build librefaction:"
	@echo "  gcc make pkgconf-pkg-config git"
	@echo "  glib2-devel json-glib-devel gobject-introspection-devel"
	@echo "  cairo-devel google-noto-sans-vf-fonts"
	@echo "  libavformat-free-devel libavcodec-free-devel libavutil-free-devel libswscale-free-devel libswresample-free-devel (or ffmpeg-devel)"
	@echo "  mesa-libGL-devel mesa-libEGL-devel"
	@echo "  libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel"
	@echo "  wayland-devel wayland-protocols-devel libxkbcommon-devel"
	@echo "  libregnum also needs: openssl-devel sqlite-devel zlib-ng-compat-devel"
	@echo "  make test-window (private display, not required to play): mutter dbus-daemon"

help:
	@echo "make            release build"
	@echo "make distrobox  build in BOX=games (IMAGE=Fedora 45 by default, JOBS=, DISTROBOX_ARGS=--help)"
	@echo "make test-distrobox  check the wrapper without starting a container"
	@echo "make DEBUG=1    debug build"
	@echo "make tests      windowless GTest suite"
	@echo "make test-render  installed weapon and character checks with surfaceless Mesa EGL"
	@echo "make -j4 test-playtest  four muted games on private headless Mutter displays"
	@echo "make -j4 test-jev       four route-assisted campaigns (AI=1, live Jev requests)"
	@echo "make test-window  window and GPU checks on private headless mutter (WINDOW_DISPLAY=headless|host|xvfb; default headless)"
	@echo "make gir        GObject Introspection"
	@echo "make print-deps Fedora package names"
	@echo "make show-config"
	@echo "make clean"

include rules.mk

# Only the wrapper requests these targets, from the isolated source copy.
ifdef LFX_IN_DISTROBOX
# Graylib also invokes raylib from its separate audio directory. Give the
# Wayland scanner absolute paths there. Skip the unused M3D importer whose
# voxel decoder can read an uninitialized index on malformed input.
BOX_RAYLIB := $(GRAYLIB_DIR)/deps/raylib/src
LRG_MAKE_FLAGS += RAYLIB_EXTRA_FLAGS='WL_PROTOCOLS_DIR=$(BOX_RAYLIB)/external/glfw/deps/wayland RAYLIB_SRC_PATH=$(BOX_RAYLIB) CUSTOM_CFLAGS+=-DSUPPORT_FILEFORMAT_M3D=0'

.PHONY: distrobox-build distrobox-install
distrobox-build: all
	@echo "$(BIN)" > build/.player

distrobox-install: $(PC_FILE) install
	cp -a $(LRG_LIBDIR)/liblibregnum.so* $(DESTDIR)$(LIBDIR)/
endif

.PHONY: test-render
$(OUTDIR)/tests/render: EXE_LDFLAGS += -lEGL -lGL
test-render: $(OUTDIR)/tests/render
	@LD_LIBRARY_PATH=$(PROJECT_ROOT)/$(OUTDIR):$(LRG_LIBDIR) $<
endif
