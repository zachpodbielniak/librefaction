/*
 * lfx-install-locator.h - find the original game directory
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Candidates are tried in #LfxInstallSource order:
 *
 * 1. `LIBREFACTION_GAME` (colon-separated list allowed)
 * 2. the path given to lfx_install_locator_set_explicit()
 * 3. native Steam libraries, then the Flatpak Steam library
 * 4. Lutris Wine prefixes, then Heroic
 * 5. well-known directories under the home directory
 *
 * An explicit path that is set but invalid fails resolution.  It does
 * not fall through to autodetection.  Autodetected candidates are
 * tried until one holds RF.exe and levels1.vpp.
 *
 * Paths are derived from the locator's home-dir, so tests can point
 * that at a fixture tree.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_INSTALL_LOCATOR_H
#define LFX_INSTALL_LOCATOR_H

#include <glib-object.h>
#include "install/lfx-install.h"

G_BEGIN_DECLS

#define LFX_TYPE_INSTALL_LOCATOR (lfx_install_locator_get_type())

G_DECLARE_FINAL_TYPE(LfxInstallLocator, lfx_install_locator, LFX, INSTALL_LOCATOR, GObject)

/**
 * lfx_install_locator_new:
 * @home_dir: (nullable): home directory used to derive launcher paths,
 *   or %NULL for the real home directory
 *
 * Returns: (transfer full): a new locator
 */
LfxInstallLocator *
lfx_install_locator_new(const gchar *home_dir);

/**
 * lfx_install_locator_set_explicit:
 * @self: an #LfxInstallLocator
 * @path: (nullable): a directory from `--game`, or %NULL to clear it
 *
 * An explicit path is checked before autodetection and does not fall
 * through when it is invalid.
 */
void
lfx_install_locator_set_explicit(
	LfxInstallLocator *self,
	const gchar       *path
);

/**
 * lfx_install_locator_set_autodetect:
 * @self: an #LfxInstallLocator
 * @autodetect: whether to scan launchers
 */
void
lfx_install_locator_set_autodetect(
	LfxInstallLocator *self,
	gboolean           autodetect
);

/**
 * lfx_install_locator_resolve:
 * @self: an #LfxInstallLocator
 * @error: (nullable): return location for a #GError
 *
 * Returns: (transfer full) (nullable): the chosen install
 */
LfxInstall *
lfx_install_locator_resolve(
	LfxInstallLocator *self,
	GError           **error
);

/**
 * lfx_install_locator_list:
 * @self: an #LfxInstallLocator
 *
 * Returns: (transfer full) (element-type LfxInstall): every valid
 *   candidate, explicit ones first
 */
GPtrArray *
lfx_install_locator_list(LfxInstallLocator *self);

G_END_DECLS

#endif /* LFX_INSTALL_LOCATOR_H */
