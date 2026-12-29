/*
 * lfx-campaign.h - the single-player order the 1.20 install ships
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The order is the published campaign sequence of the files in
 * levels1.vpp, levels2.vpp and levels3.vpp.  A name that the install
 * does not ship is omitted, so a partial install still has a finishable
 * chain of the maps it has.  Training maps are a separate list.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_CAMPAIGN_H
#define LFX_CAMPAIGN_H

#include <glib-object.h>
#include "install/lfx-install.h"

G_BEGIN_DECLS

/**
 * lfx_campaign_level_names:
 * @install: an #LfxInstall
 *
 * Returns: (transfer full) (element-type utf8): campaign file names
 *   that this install actually contains, in play order
 */
GPtrArray *
lfx_campaign_level_names(LfxInstall *install);

/**
 * lfx_campaign_training_names:
 * @install: an #LfxInstall
 *
 * Returns: (transfer full) (element-type utf8): training file names
 *   that this install actually contains
 */
GPtrArray *
lfx_campaign_training_names(LfxInstall *install);

/**
 * lfx_campaign_next_name:
 * @install: an #LfxInstall
 * @name: a campaign file name
 *
 * Returns: (transfer full) (nullable): the next campaign file, or
 *   %NULL when @name is the last map the install ships.  A missing
 *   `.rfl` still matches the pack member.
 */
gchar *
lfx_campaign_next_name(
	LfxInstall  *install,
	const gchar *name
);

/**
 * lfx_campaign_deathmatch_name:
 * @install: an #LfxInstall
 *
 * Returns: (transfer full) (nullable): the first deathmatch map
 */
gchar *
lfx_campaign_deathmatch_name(LfxInstall *install);

/**
 * lfx_campaign_ctf_name:
 * @install: an #LfxInstall
 *
 * Returns: (transfer full) (nullable): the first capture-the-flag map
 */
gchar *
lfx_campaign_ctf_name(LfxInstall *install);

G_END_DECLS

#endif /* LFX_CAMPAIGN_H */
