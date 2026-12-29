/*
 * lfx-enums.c - librefaction enumeration registration
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

G_DEFINE_ENUM_TYPE(
	LfxInstallSource,
	lfx_install_source,
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_ENV, "env"),
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_CLI, "cli"),
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_STEAM, "steam"),
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_STEAM_FLATPAK, "steam-flatpak"),
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_LUTRIS, "lutris"),
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_HEROIC, "heroic"),
	G_DEFINE_ENUM_VALUE(LFX_INSTALL_SOURCE_WELL_KNOWN, "well-known")
)
