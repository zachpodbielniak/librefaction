/* Internal queries shared by the level and session.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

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
