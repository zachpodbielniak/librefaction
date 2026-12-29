/*
 * lfx-install.h - one located copy of the original game
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * An install is the directory that holds RF.exe and the VPP packs.
 * librefaction reads those packs in place.  It never copies them.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_INSTALL_H
#define LFX_INSTALL_H

#include <glib-object.h>
#include "lfx-enums.h"

G_BEGIN_DECLS

/**
 * LFX_INSTALL_STEAM_APP_ID:
 *
 * Steam application id of Red Faction (the 2001 game, app 20530).
 */
#define LFX_INSTALL_STEAM_APP_ID "20530"

/**
 * LFX_INSTALL_ENV:
 *
 * Environment variable naming the game directory.  A colon-separated
 * list is tried in order and overrides every other source.
 */
#define LFX_INSTALL_ENV "LIBREFACTION_GAME"

/**
 * LFX_INSTALL_NO_AUTODETECT_ENV:
 *
 * When set to a non-empty value other than "0", autodetection is
 * disabled.  The hermetic test suite sets this.
 */
#define LFX_INSTALL_NO_AUTODETECT_ENV "LIBREFACTION_NO_AUTODETECT"

#define LFX_TYPE_INSTALL (lfx_install_get_type())

G_DECLARE_FINAL_TYPE(LfxInstall, lfx_install, LFX, INSTALL, GObject)

/**
 * lfx_install_new:
 * @path: a candidate directory
 * @source: where the candidate came from
 * @detail: (nullable): a short note (app id, prefix name)
 * @error: (nullable): return location for a #GError
 *
 * Opens an install when @path contains `RF.exe` and `levels1.vpp`.
 *
 * Returns: (transfer full) (nullable): the install, or %NULL on error
 */
LfxInstall *
lfx_install_new(
	const gchar     *path,
	LfxInstallSource source,
	const gchar     *detail,
	GError         **error
);

/**
 * lfx_install_get_path:
 * @self: an #LfxInstall
 *
 * Returns: (transfer none): the game directory
 */
const gchar *
lfx_install_get_path(LfxInstall *self);

/**
 * lfx_install_get_source:
 * @self: an #LfxInstall
 *
 * Returns: where the install was found
 */
LfxInstallSource
lfx_install_get_source(LfxInstall *self);

/**
 * lfx_install_get_detail:
 * @self: an #LfxInstall
 *
 * Returns: (transfer none) (nullable): the locator note
 */
const gchar *
lfx_install_get_detail(LfxInstall *self);

/**
 * lfx_install_pack_path:
 * @self: an #LfxInstall
 * @name: a pack file name, for example `levels1.vpp`
 *
 * Returns: (transfer full): the absolute path of the pack
 */
gchar *
lfx_install_pack_path(
	LfxInstall  *self,
	const gchar *name
);

/**
 * lfx_install_describe:
 * @self: an #LfxInstall
 *
 * Returns: (transfer full): one line naming the source and the path
 */
gchar *
lfx_install_describe(LfxInstall *self);

G_END_DECLS

#endif /* LFX_INSTALL_H */
