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
 * @LFX_SHELL_DIFFICULTY: Easy, Medium, or Hard before the mine
 * @LFX_SHELL_DEATHMATCH: a hosted deathmatch
 * @LFX_SHELL_CTF: a hosted capture-the-flag
 *
 * What the shell is presenting.
 */
typedef enum {
	LFX_SHELL_MENU = 0,
	LFX_SHELL_NEW,
	LFX_SHELL_LOAD,
	LFX_SHELL_MULTI,
	LFX_SHELL_CAMPAIGN,
	LFX_SHELL_TRAINING,
	LFX_SHELL_DEATHMATCH,
	LFX_SHELL_CTF,
	LFX_SHELL_DIFFICULTY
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
 * Moves the highlight through the legacy five-entry mode selector.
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
 * Starts the highlighted mode in the legacy selector.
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

gint
lfx_shell_get_sub_cursor(LfxShell *self);

/**
 * lfx_shell_get_difficulty:
 * @self: an #LfxShell
 *
 * The row New Game confirmed.  Medium until that page is confirmed.
 */
LfxDifficulty
lfx_shell_get_difficulty(LfxShell *self);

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

/**
 * lfx_shell_apply_script:
 * @self: an #LfxShell
 * @frame: the frame index of the run loop
 *
 * Applies one token of =LIBREFACTION_KEYS= for this frame.  Tokens
 * are comma-separated: =enter=, =down=, =up=.  Enter on a start row
 * sets the pending start.  A normal launch leaves the variable unset.
 */
void
lfx_shell_apply_script(
	LfxShell *self,
	gint      frame
);

/**
 * lfx_shell_take_pending_start:
 * @self: an #LfxShell
 *
 * Enter on Training, Campaign, Deathmatch, or Capture the Flag sets
 * a pending start so the frame can present before the map loads.
 *
 * Returns: %TRUE once, then the pending flag is clear
 */
gboolean
lfx_shell_has_pending_start(LfxShell *self);

/**
 * lfx_shell_get_pending_mode:
 * @self: an #LfxShell
 *
 * The mode Enter asked to start.  Training stays off the visible
 * mode until the run loop consumes the pending start.
 */
LfxShellMode
lfx_shell_get_pending_mode(LfxShell *self);

gboolean
lfx_shell_take_pending_start(LfxShell *self);

void
lfx_shell_pump(
	LfxShell *self,
	gpointer  window,
	gfloat    dt
);

/**
 * lfx_shell_choose_front:
 * @self: an #LfxShell
 * @index: 0 New, 1 Load, 2 Multi, 3 Training, 4 Quit
 * @error: (nullable): return location for a #GError
 *
 * The window handles Options separately. New opens Easy, Medium, and Hard, then
 * loads L1S1.  Training is its own row and loads train01.  Multi
 * opens Deathmatch and Capture the Flag.  Load stays on the menu
 * with the Load status.  Quit returns to the front page.
 *
 * Returns: %TRUE when the choice was accepted
 */
gboolean
lfx_shell_choose_front(
	LfxShell *self,
	guint     index,
	GError  **error
);

/**
 * lfx_shell_choose_sub:
 * @self: an #LfxShell
 * @index: 0 Easy or Deathmatch, 1 Medium or Capture the Flag, 2 Hard
 * @error: (nullable): return location for a #GError
 *
 * Starts the highlighted row of the page #lfx_shell_choose_front opened.
 *
 * Returns: %TRUE when a mode started
 */
gboolean
lfx_shell_choose_sub(
	LfxShell *self,
	guint     index,
	GError  **error
);

void
lfx_shell_paint(
	LfxShell *self,
	gint      width,
	gint      height
);

/**
 * lfx_shell_menu_art:
 * @self: an #LfxShell
 * @name: an install member, such as `mars_background.tga`
 * @size: (out) (optional): byte length
 *
 * The bytes the menu draws for that member.  They are the pack
 * member, not a stand-in.
 *
 * Returns: (transfer none) (nullable): the member
 */
const guint8 *
lfx_shell_menu_art(
	LfxShell    *self,
	const gchar *name,
	gsize       *size
);

/**
 * lfx_shell_menu_label:
 * @self: an #LfxShell
 * @id: a strings.tbl id
 *
 * The English line the install stores for that id.  The front menu
 * uses 845, 986, 114, and 791.
 *
 * Returns: (transfer full) (nullable): the English string
 */
gchar *
lfx_shell_menu_label(
	LfxShell *self,
	gint      id
);

/**
 * lfx_shell_hud_art:
 * @self: an #LfxShell
 * @health: hit points, 0 to 100
 * @ammo: rounds in the held weapon
 * @size: (out) (optional): byte length of the health frame
 *
 * The health frame the HUD draws for that value.  The name is
 * `healthNN_0.tga`, with NN the nearest lower ten.
 *
 * Returns: (transfer none) (nullable): the health member
 */
const guint8 *
lfx_shell_hud_art(
	LfxShell *self,
	gint      health,
	gint      ammo,
	gsize    *size
);

/**
 * lfx_shell_hud_ammo_art:
 * @self: an #LfxShell
 * @ammo: rounds in the held weapon
 * @size: (out) (optional): byte length
 *
 * The clip bar or the empty-clip signal from `ui.vpp`.  A positive
 * count is `ammo_bar_0.tga`.  Zero is `ammo_signal_red_0.tga`.
 *
 * Returns: (transfer none) (nullable): the ammo member
 */
const guint8 *
lfx_shell_hud_ammo_art(
	LfxShell *self,
	gint      ammo,
	gsize    *size
);

/**
 * lfx_shell_hud_weapon_art:
 * @self: an #LfxShell
 * @weapon: (nullable): the held weapon name, or %NULL for the assault rifle
 * @size: (out) (optional): byte length
 *
 * The weapon icon the HUD stamps for the held weapon.  The name is
 * the `$Weapon Icon` field of that weapon's block in `weapons.tbl`.
 * That member is in `maps*.vpp` or `ui.vpp`.
 * A new campaign holds the assault rifle.  A pickup passes the name
 * the item stored, and the icon follows that name.
 *
 * Returns: (transfer none) (nullable): the weapon icon member
 */
const guint8 *
lfx_shell_hud_weapon_art(
	LfxShell    *self,
	const gchar *weapon,
	gsize       *size
);

/**
 * lfx_shell_glyph_rows:
 * @ch: a character
 *
 * Five-by-seven rows for the menu stamp.  Bit 4 of each row is the
 * left column.  Letters outside A-Z return a block.
 *
 * Returns: (transfer none): seven row bytes
 */
const guint8 *
lfx_shell_glyph_rows(gchar ch);

gboolean
lfx_shell_wants_quit(LfxShell *self);

G_END_DECLS

#endif /* LFX_SHELL_H */
