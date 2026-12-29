/*
 * lfx-campaign.c - the single-player order the 1.20 install ships
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

#include <string.h>

/*
 * Copy the map stem.  A trailing .rfl or .d4l is dropped so a link
 * string and a pack member compare as the same file.
 */
static void
stem_copy(
	const gchar *text,
	gchar       *out,
	gsize        out_len
){
	gsize n;
	const gchar *dot;

	if (out_len == 0) {
		return;
	}
	out[0] = '\0';
	if (text == NULL) {
		return;
	}
	n = strlen(text);
	dot = strrchr(text, '.');
	if (dot != NULL && (
		g_ascii_strcasecmp(dot, ".rfl") == 0
		|| g_ascii_strcasecmp(dot, ".d4l") == 0
	)) {
		n = (gsize)(dot - text);
	}
	if (n >= out_len) {
		n = out_len - 1;
	}
	memcpy(out, text, n);
	out[n] = '\0';
}

static const gchar * const campaign_order[] = {
	LFX_CAMPAIGN_LEVELS,
	NULL
};

static const gchar * const training_order[] = {
	LFX_TRAINING_LEVELS,
	NULL
};

static gboolean
install_has_level(
	LfxInstall  *install,
	const gchar *name
){
	static const gchar * const packs[] = {
		"levels1.vpp",
		"levels2.vpp",
		"levels3.vpp",
		"levelsm.vpp",
		NULL
	};
	guint i;

	for (i = 0; packs[i] != NULL; i++) {
		g_autofree gchar *path = NULL;
		g_autoptr(GError) error = NULL;
		g_autoptr(LfxVpp) pack = NULL;

		path = lfx_install_pack_path(install, packs[i]);
		if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
			continue;
		}
		pack = lfx_vpp_open(path, &error);
		if (pack == NULL) {
			continue;
		}
		if (lfx_vpp_find(pack, name) >= 0) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * L4S5.rfl and L4S5 name the same map.  A trailing .rfl or .d4l is
 * the pack suffix, not part of the campaign identity.
 */
static gboolean
names_same_map(
	const gchar *left,
	const gchar *right
){
	gchar a[64];
	gchar b[64];

	stem_copy(left, a, sizeof(a));
	stem_copy(right, b, sizeof(b));
	return a[0] != '\0' && g_ascii_strcasecmp(a, b) == 0;
}

static GPtrArray *
names_present(
	LfxInstall           *install,
	const gchar * const  *order
){
	GPtrArray *names;
	guint i;

	names = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; order[i] != NULL; i++) {
		if (install_has_level(install, order[i])) {
			g_ptr_array_add(names, g_strdup(order[i]));
		}
	}
	return names;
}

GPtrArray *
lfx_campaign_level_names(LfxInstall *install)
{
	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	return names_present(install, campaign_order);
}

GPtrArray *
lfx_campaign_training_names(LfxInstall *install)
{
	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	return names_present(install, training_order);
}

gchar *
lfx_campaign_next_name(
	LfxInstall  *install,
	const gchar *name
){
	g_autoptr(GPtrArray) names = NULL;
	guint i;

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	g_return_val_if_fail(name != NULL, NULL);
	names = lfx_campaign_level_names(install);
	for (i = 0; i + 1 < names->len; i++) {
		/*
		 * A save and a Load_Level string may omit .rfl.  The
		 * campaign list always stores the pack member name.
		 */
		if (names_same_map(g_ptr_array_index(names, i), name)) {
			return g_strdup(g_ptr_array_index(names, i + 1));
		}
	}
	return NULL;
}

static gchar *
first_present(
	LfxInstall          *install,
	const gchar * const *names
){
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		if (install_has_level(install, names[i])) {
			return g_strdup(names[i]);
		}
	}
	return NULL;
}

gchar *
lfx_campaign_deathmatch_name(LfxInstall *install)
{
	static const gchar * const names[] = { "dm01.rfl", "dm02.rfl", NULL };

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	return first_present(install, names);
}

gchar *
lfx_campaign_ctf_name(LfxInstall *install)
{
	static const gchar * const names[] = { "ctf01.rfl", "ctf02.rfl", NULL };

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	return first_present(install, names);
}
