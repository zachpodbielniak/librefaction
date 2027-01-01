/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "librefaction.h"
#include "lfx-options-private.h"
#include <errno.h>

/* UI limits and file validation use the same units and defaults. */
const LfxSetting lfx_settings[LFX_N_OPTIONS] = {
	{ "brightness", "Brightness", 50, 200, 5, 100 },
	{ "contrast", "Contrast", 50, 150, 5, 100 },
	{ "field-of-view", "Vertical field of view", 50, 110, 5, 75 },
	{ "volume", "Master volume", 0, 100, 5, 100 },
	{ "mouse", "Mouse sensitivity", 10, 300, 10, 100 },
	{ "stick", "Stick sensitivity", 10, 300, 10, 100 },
	{ "invert", "Invert vertical look", 0, 1, 1, 0 },
	{ "cutscenes", "Cutscenes", 0, 1, 1, 1 }
};

void
lfx_options_reset(LfxOptions *options)
{
	gint i;

	for (i = 0; i < LFX_N_OPTIONS; i++) {
		options->value[i] = lfx_settings[i].initial;
	}
}

/* A missing or invalid key leaves just that setting at its default. */
void
lfx_options_load(LfxOptions *options, const gchar *path)
{
	g_autoptr(GKeyFile) file = g_key_file_new();
	gint i;

	lfx_options_reset(options);
	if (!g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL)) {
		return;
	}
	for (i = 0; i < LFX_N_OPTIONS; i++) {
		g_autoptr(GError) error = NULL;
		const LfxSetting *setting = &lfx_settings[i];
		gint value = g_key_file_get_integer(file, "options", setting->key, &error);

		if (!error && value >= setting->minimum && value <= setting->maximum) {
			options->value[i] = value;
		}
	}
}

/* Keep preferences independent of the working directory and campaign slot. */
gboolean
lfx_options_save(const LfxOptions *options, const gchar *path, GError **error)
{
	g_autoptr(GKeyFile) file = g_key_file_new();
	g_autofree gchar *dir = g_path_get_dirname(path);
	gint i;

	if (g_mkdir_with_parents(dir, 0700) != 0) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", dir, g_strerror(errno));
		return FALSE;
	}
	for (i = 0; i < LFX_N_OPTIONS; i++) {
		g_key_file_set_integer(file, "options", lfx_settings[i].key, options->value[i]);
	}
	return g_key_file_save_to_file(file, path, error);
}
