/* CLI-only window options. SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

gboolean lfx_window_run(LfxSession *self, gboolean silent, const gchar *control,
	const gchar *brain, GError **error);
void lfx_shell_leave_game(LfxShell *self);
gfloat lfx_session_eye_y(LfxSession *self);
