/*
 * lfx-shell.h - the front menu and the campaign loop
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The shell is what a launch with no --level shows.  Campaign, New
 * Game, Training, and Multiplayer are selectable.  Starting a mode
 * loads the first map of that list and advances through it until the
 * list ends or the player leaves.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_SHELL_H
#define LFX_SHELL_H

#include <glib-object.h>
#include "install/lfx-install.h"
#include "play/lfx-net.h"

G_BEGIN_DECLS

/**
 * LfxShellMode:
 * @LFX_SHELL_MENU: the front menu is showing
 * @LFX_SHELL_CAMPAIGN: single-player campaign
 * @LFX_SHELL_TRAINING: the two training maps
 * @LFX_SHELL_DEATHMATCH: a hosted deathmatch
 * @LFX_SHELL_CTF: a hosted capture-the-flag
 *
 * What the shell is presenting.
 */
typedef enum {
	LFX_SHELL_MENU = 0,
	LFX_SHELL_CAMPAIGN,
	LFX_SHELL_TRAINING,
	LFX_SHELL_DEATHMATCH,
	LFX_SHELL_CTF
} LfxShellMode;

#define LFX_TYPE_SHELL (lfx_shell_get_type())

G_DECLARE_FINAL_TYPE(LfxShell, lfx_shell, LFX, SHELL, GObject)

/**
 * lfx_shell_new:
 * @install: the detected install
 *
 * Returns: (transfer full): a shell on the front menu
 */
LfxShell *
lfx_shell_new(LfxInstall *install);

void
lfx_shell_set_size(
	LfxShell *self,
	gint      width,
	gint      height
);

void
lfx_shell_set_frames(
	LfxShell *self,
	gint      frames
);

void
lfx_shell_set_screenshot(
	LfxShell    *self,
	const gchar *path
);

/**
 * lfx_shell_n_entries:
 * @self: an #LfxShell
 *
 * Returns: how many front-menu rows the install can start
 */
guint
lfx_shell_n_entries(LfxShell *self);

/**
 * lfx_shell_entry_label:
 * @self: an #LfxShell
 * @index: a row from #lfx_shell_n_entries
 *
 * Returns: (transfer none): the label of that row
 */
const gchar *
lfx_shell_entry_label(
	LfxShell *self,
	guint     index
);

/**
 * lfx_shell_get_cursor:
 * @self: an #LfxShell
 *
 * Returns: the highlighted row
 */
gint
lfx_shell_get_cursor(LfxShell *self);

/**
 * lfx_shell_move_cursor:
 * @self: an #LfxShell
 * @delta: rows to move; negative moves up
 *
 * Moves the highlight.  The play loop calls this for Up and Down.
 */
void
lfx_shell_move_cursor(
	LfxShell *self,
	gint      delta
);

/**
 * lfx_shell_activate:
 * @self: an #LfxShell
 * @error: (nullable): return location for a #GError
 *
 * Starts the highlighted row.  Enter in the play loop calls this.
 *
 * Returns: %TRUE when a map loaded, or when Quit was chosen
 */
gboolean
lfx_shell_activate(
	LfxShell *self,
	GError  **error
);

/**
 * lfx_shell_select:
 * @self: an #LfxShell
 * @index: a row from #lfx_shell_n_entries
 * @error: (nullable): return location for a #GError
 *
 * Starts that row.  Does not open a window.
 *
 * Returns: %TRUE when a map is loaded
 */
gboolean
lfx_shell_select(
	LfxShell *self,
	guint     index,
	GError  **error
);

/**
 * lfx_shell_get_mode:
 * @self: an #LfxShell
 *
 * Returns: the mode after the last select, or %LFX_SHELL_MENU
 */
LfxShellMode
lfx_shell_get_mode(LfxShell *self);

/**
 * lfx_shell_session:
 * @self: an #LfxShell
 *
 * Returns: (transfer none) (nullable): the session of the loaded map
 */
LfxSession *
lfx_shell_session(LfxShell *self);

/**
 * lfx_shell_server:
 * @self: an #LfxShell
 *
 * Returns: (transfer none) (nullable): the listen server when the
 *   shell is hosting deathmatch or capture-the-flag
 */
LfxServer *
lfx_shell_server(LfxShell *self);

/**
 * lfx_shell_local:
 * @self: an #LfxShell
 *
 * Returns: (transfer none) (nullable): the local client when the
 *   shell is hosting deathmatch or capture-the-flag
 */
LfxClient *
lfx_shell_local(LfxShell *self);

/**
 * lfx_shell_note_advanced:
 * @self: an #LfxShell
 *
 * The loaded session finished an exit.  Move the shell's map list to
 * the file that session now holds.  The last campaign file returns
 * to the menu.
 *
 * Returns: %TRUE when the shell followed the session onto another map
 */
gboolean
lfx_shell_note_advanced(LfxShell *self);

/**
 * lfx_shell_advance:
 * @self: an #LfxShell
 * @error: (nullable): return location for a #GError
 *
 * Loads the next map of the current mode.  The last map returns to
 * the menu and returns %FALSE.
 *
 * Returns: %TRUE when another map loaded
 */
gboolean
lfx_shell_advance(
	LfxShell *self,
	GError  **error
);

/**
 * lfx_shell_run:
 * @self: an #LfxShell
 * @error: (nullable): return location for a #GError
 *
 * Opens one window, draws the menu, and plays the chosen mode until
 * the window closes.
 *
 * Returns: %TRUE when the window closed cleanly
 */
gboolean
lfx_shell_run(
	LfxShell *self,
	GError  **error
);

void
lfx_shell_input(LfxShell *self);

void
lfx_shell_pump(
	LfxShell *self,
	gpointer  window,
	gfloat    dt
);

void
lfx_shell_paint(
	LfxShell *self,
	gint      width,
	gint      height
);

gboolean
lfx_shell_wants_quit(LfxShell *self);

G_END_DECLS

#endif /* LFX_SHELL_H */
