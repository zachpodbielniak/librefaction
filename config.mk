# config.mk - librefaction build configuration
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# Every tunable build option lives here.  Override on the command line:
#   make DEBUG=1
#   make ASAN=1 DEBUG=1
#   make BUILD_GIR=0

# =============================================================================
# Project root
# =============================================================================

CONFIG_MK_PATH := $(dir $(lastword $(MAKEFILE_LIST)))
PROJECT_ROOT := $(realpath $(CONFIG_MK_PATH))

# =============================================================================
# Version (single source of truth; feeds lfx-version.h and the .pc file)
# =============================================================================

VERSION_MAJOR := 0
VERSION_MINOR := 1
VERSION_MICRO := 26
VERSION := $(VERSION_MAJOR).$(VERSION_MINOR).$(VERSION_MICRO)
API_VERSION := 1
SO_VERSION := 0

# =============================================================================
# Installation directories
# =============================================================================

PREFIX ?= /usr/local
EXEC_PREFIX ?= $(PREFIX)
BINDIR ?= $(EXEC_PREFIX)/bin
ifeq ($(shell test -d /usr/lib64 && echo yes),yes)
LIBDIR ?= $(EXEC_PREFIX)/lib64
else
LIBDIR ?= $(EXEC_PREFIX)/lib
endif
INCLUDEDIR ?= $(PREFIX)/include
DATADIR ?= $(PREFIX)/share
SYSCONFDIR ?= /etc
GIRDIR ?= $(DATADIR)/gir-1.0
TYPELIBDIR ?= $(LIBDIR)/girepository-1.0
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig

# =============================================================================
# Build switches
# =============================================================================

# 0 = release (-O2), 1 = debug (-g3 -O0)
DEBUG ?= 0

# AddressSanitizer / UBSan (only honoured with DEBUG=1)
ASAN ?= 0
UBSAN ?= 0

# GObject Introspection data (Librefaction-1.gir / .typelib)
BUILD_GIR ?= 1

# =============================================================================
# Tools
# =============================================================================

CC := gcc
AR := ar
PKG_CONFIG ?= pkg-config
INSTALL ?= install
INSTALL_DATA ?= $(INSTALL) -m 644
INSTALL_PROGRAM ?= $(INSTALL) -m 755
MKDIR_P ?= mkdir -p
SED ?= sed
GIR_SCANNER ?= g-ir-scanner
GIR_COMPILER ?= g-ir-compiler

# =============================================================================
# Build directories
# =============================================================================

SANITIZED := 0
ifeq ($(DEBUG),1)
ifneq ($(ASAN)$(UBSAN),00)
SANITIZED := 1
endif
endif

ifeq ($(SANITIZED),1)
BUILD_TYPE := sanitize
else ifeq ($(DEBUG),1)
BUILD_TYPE := debug
else
BUILD_TYPE := release
endif

BUILDDIR := build
OUTDIR := $(BUILDDIR)/$(BUILD_TYPE)
OBJDIR := $(OUTDIR)/obj
GIROUTDIR := $(OUTDIR)/gir
DEV_INCLUDE_DIR := $(PROJECT_ROOT)/$(BUILDDIR)/include

# =============================================================================
# libregnum (git submodule) and its vendored dependencies
# =============================================================================

LIBREGNUM_DIR ?= $(PROJECT_ROOT)/deps/libregnum

LRG_BUILDDIR := $(LIBREGNUM_DIR)/build/$(BUILD_TYPE)
LRG_LIBDIR := $(LRG_BUILDDIR)/lib
LRG_GIRDIR := $(LRG_BUILDDIR)/gir
GRAYLIB_DIR := $(LIBREGNUM_DIR)/deps/graylib
YAMLGLIB_DIR := $(LIBREGNUM_DIR)/deps/yaml-glib
CRISPY_DIR := $(LIBREGNUM_DIR)/deps/crispy

# Steam/CAD/MCP stay off.  Gameplay does not need them, and other agents
# are landing unrelated work on libregnum master.
AI ?= 0
LRG_MAKE_FLAGS := DEBUG=$(DEBUG) SANITIZE=$(SANITIZED) STEAM=0 CAD=0 MCP=0 FFMPEG=1 AI=$(AI) \
	BUILD_GIR=$(BUILD_GIR) BUILD_EXAMPLES=0 BUILD_TESTS=0
ifneq ($(AI_GLIB_DIR),)
LRG_MAKE_FLAGS += AI_GLIB_DIR=$(abspath $(AI_GLIB_DIR))
endif

# =============================================================================
# pkg-config dependencies
# =============================================================================

DEPS_REQUIRED := glib-2.0 gobject-2.0 gio-2.0 gmodule-2.0 json-glib-1.0 cairo \
	libavformat libavcodec libavutil libswscale libswresample

define check_dep
$(if $(shell $(PKG_CONFIG) --exists $(1) && echo yes),,$(error Missing dependency: $(1) (install the Fedora -devel package providing $(1).pc)))
endef

DEP_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(DEPS_REQUIRED) 2>/dev/null)
DEP_LIBS := $(shell $(PKG_CONFIG) --libs $(DEPS_REQUIRED) 2>/dev/null)

# =============================================================================
# Compiler flags
# =============================================================================

CSTD := -std=gnu89

WARN_CFLAGS := -Wall -Wextra -Werror
WARN_CFLAGS += -Wformat=2 -Wformat-security
WARN_CFLAGS += -Wstrict-prototypes -Wmissing-prototypes
WARN_CFLAGS += -Wold-style-definition
WARN_CFLAGS += -Wdeclaration-after-statement

ifeq ($(DEBUG),1)
OPT_CFLAGS := -g3 -O0 -DLFX_DEBUG=1
else
OPT_CFLAGS := -O2 -DNDEBUG
endif

SAN_FLAGS :=
ifeq ($(DEBUG),1)
ifeq ($(ASAN),1)
SAN_FLAGS += -fsanitize=address -fno-omit-frame-pointer
endif
ifeq ($(UBSAN),1)
SAN_FLAGS += -fsanitize=undefined
endif
endif

# Engine headers are included with -isystem: their warnings are not ours.
LRG_CFLAGS := -isystem $(LIBREGNUM_DIR)/src \
	-isystem $(GRAYLIB_DIR)/src \
	-isystem $(GRAYLIB_DIR)/deps/raylib/src \
	-isystem $(YAMLGLIB_DIR)/src

DEFINE_CFLAGS := -D_GNU_SOURCE \
	-DG_LOG_DOMAIN=\"Librefaction\" \
	-DLFX_VERSION_STRING_DEF=\"$(VERSION)\" \
	-DLFX_SYSCONFDIR=\"$(SYSCONFDIR)\" \
	-DLFX_DATADIR=\"$(DATADIR)\"

CFLAGS_INC := -I$(PROJECT_ROOT)/src

# -include stdbool.h: libregnum builds with it.  Under gnu89 <raylib.h>
# then declares bool as a one-byte _Bool.  Without it the build fails.
BASE_CFLAGS := $(CSTD) -include stdbool.h $(WARN_CFLAGS) $(OPT_CFLAGS) $(SAN_FLAGS) \
	$(DEFINE_CFLAGS) $(CFLAGS_INC) $(LRG_CFLAGS) $(DEP_CFLAGS)

LIB_CFLAGS := $(BASE_CFLAGS) -fPIC -DLIBREFACTION_COMPILATION

LRG_LIBS := -L$(LRG_LIBDIR) -llibregnum -Wl,-rpath,$(LRG_LIBDIR)

LIB_LDFLAGS := -shared -Wl,-soname,liblibrefaction.so.$(SO_VERSION) $(SAN_FLAGS)
LIB_LIBS := $(LRG_LIBS) $(DEP_LIBS) -lm

EXE_LDFLAGS := $(SAN_FLAGS) -Wl,--export-dynamic \
	-L$(PROJECT_ROOT)/$(OUTDIR) -llibrefaction \
	-Wl,-rpath,$(PROJECT_ROOT)/$(OUTDIR) $(LRG_LIBS) $(DEP_LIBS) -lm

# =============================================================================
# GObject Introspection
# =============================================================================

GIR_NAMESPACE := Librefaction
GIR_FILE := $(GIR_NAMESPACE)-$(API_VERSION).gir
TYPELIB_FILE := $(GIR_NAMESPACE)-$(API_VERSION).typelib

# =============================================================================
# Utility targets
# =============================================================================

.PHONY: show-config
show-config:
	@echo "librefaction $(VERSION) ($(BUILD_TYPE))"
	@echo "  CC        $(CC)"
	@echo "  PREFIX    $(PREFIX)"
	@echo "  LIBDIR    $(LIBDIR)"
	@echo "  libregnum $(LIBREGNUM_DIR)"
	@echo "  BUILD_GIR $(BUILD_GIR)"
	@echo "  ASAN      $(ASAN)  UBSAN $(UBSAN)"
