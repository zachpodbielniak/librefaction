/* Internal queries shared by the level and session.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

GVariant *lfx_level_checkpoint(LfxLevel *self);
void lfx_level_restore_checkpoint(LfxLevel *self, GVariant *state);

gboolean
lfx_level_find_pickup(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius,
	guint    *index,
	gboolean (*skip_kind)(const gchar *)
);
