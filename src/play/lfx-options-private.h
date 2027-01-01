/* SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

typedef enum {
	LFX_BRIGHTNESS, LFX_CONTRAST, LFX_FOV, LFX_VOLUME, LFX_MOUSE,
	LFX_STICK_SPEED, LFX_INVERT, LFX_CINEMATICS, LFX_N_OPTIONS
} LfxOption;

typedef struct {
	gint value[LFX_N_OPTIONS];
} LfxOptions;

typedef struct {
	const gchar *key, *label;
	gint minimum, maximum, step, initial;
} LfxSetting;

extern const LfxSetting lfx_settings[LFX_N_OPTIONS];
void lfx_options_reset(LfxOptions *options);
void lfx_options_load(LfxOptions *options, const gchar *path);
gboolean lfx_options_save(const LfxOptions *options, const gchar *path, GError **error);
gboolean lfx_shell_take_options(LfxShell *shell);
