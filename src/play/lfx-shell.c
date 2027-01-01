/*
 * lfx-shell.c - the front menu and the campaign loop
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Up and Down move the highlight.  Enter starts that row.  Escape on
 * the menu closes the window.  Escape during play returns to the menu.
 * Use, fire, blast, and the vehicle key are read by the loaded
 * session.  A use key does not skip to the next file.
 */

#include "librefaction.h"
#include "lfx-window-private.h"
#include "lfx-pad-private.h"
#include "lfx-options-private.h"
#include "lfx-menu-layout-private.h"

#include <string.h>

struct _LfxShell {
	GObject     parent_instance;
	LfxPad      pad;
	gboolean    options_requested;
	LfxInstall *install;
	gint        width;
	gint        height;
	gint        frames;
	gchar      *screenshot;
	LfxShellMode mode;
	gint        cursor;
	gint        pointer_x, pointer_y;
	GPtrArray  *maps;
	guint       map_index;
	LfxSession *session;
	LfxServer  *server;
	LfxClient  *local;
	gchar      *status;
	LfxVpp     *ui_pack;
	LfxVpp     *tables;
	guint8     *art_copy;
	gsize       art_copy_size;
	gboolean    sub_menu;
	gint        sub_cursor;
	gboolean    pending_start;
	LfxShellMode pending_mode;
	LfxDifficulty difficulty;
};

G_DEFINE_FINAL_TYPE(LfxShell, lfx_shell, G_TYPE_OBJECT)

static void set_status(LfxShell *self, const gchar *text);
static gboolean start_named_mode(LfxShell *self, LfxShellMode mode, GError **error);

/*
 * Front page of the 1.20 PC menu.  New opens Easy, Medium, and Hard,
 * then L1S1.  Training is its own row and loads train01.  Multi opens
 * Deathmatch and Capture the Flag.
 */
/*
 * Rows the existing start calls use.  0 is New Game, which loads
 * L1S1.  1 is Training.  2 and 3 host deathmatch and capture the
 * flag. The window inserts Options just before the public Quit row.
 */
static const gchar * const entry_labels[] = {
	"New Game",
	"Training",
	"Deathmatch",
	"Capture the Flag",
	"Quit"
};

static const gchar * const front_labels[] = {
	"New Game",
	"Load Game",
	"Multiplayer",
	"Training",
	"Quit Red Faction"
};

static const gint front_string_ids[] = {
	42,
	986,
	845,
	48,
	791
};

static const gchar * const new_labels[] = {
	"Easy",
	"Medium",
	"Hard"
};

static const gint new_string_ids[] = {
	85,
	86,
	87
};

static const gchar * const multi_labels[] = {
	"Deathmatch",
	"Capture the Flag"
};

static void
lfx_shell_dispose(GObject *object)
{
	LfxShell *self;

	self = LFX_SHELL(object);
	g_clear_object(&self->local);
	g_clear_object(&self->session);
	g_clear_object(&self->server);
	g_clear_object(&self->install);
	G_OBJECT_CLASS(lfx_shell_parent_class)->dispose(object);
}

static void
lfx_shell_finalize(GObject *object)
{
	LfxShell *self;

	self = LFX_SHELL(object);
	g_free(self->screenshot);
	g_free(self->status);
	if (self->maps != NULL) {
		g_ptr_array_unref(self->maps);
	}
	g_clear_object(&self->ui_pack);
	g_clear_object(&self->tables);
	g_free(self->art_copy);
	G_OBJECT_CLASS(lfx_shell_parent_class)->finalize(object);
}

static void
lfx_shell_class_init(LfxShellClass *klass)
{
	G_OBJECT_CLASS(klass)->dispose = lfx_shell_dispose;
	G_OBJECT_CLASS(klass)->finalize = lfx_shell_finalize;
}

static void
lfx_shell_init(LfxShell *self)
{
	self->install = NULL;
	self->width = 0;
	self->height = 0;
	self->frames = 0;
	self->screenshot = NULL;
	self->mode = LFX_SHELL_MENU;
	self->cursor = 0;
	self->maps = NULL;
	self->map_index = 0;
	self->session = NULL;
	self->server = NULL;
	self->local = NULL;
	self->status = g_strdup("Red Faction");
	self->ui_pack = NULL;
	self->tables = NULL;
	self->sub_menu = FALSE;
	self->sub_cursor = 0;
	self->pending_start = FALSE;
	self->pending_mode = LFX_SHELL_MENU;
	self->difficulty = LFX_DIFFICULTY_MEDIUM;
}

LfxShell *
lfx_shell_new(LfxInstall *install)
{
	LfxShell *self;

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	self = g_object_new(LFX_TYPE_SHELL, NULL);
	self->install = g_object_ref(install);
	return self;
}

void
lfx_shell_set_size(
	LfxShell *self,
	gint      width,
	gint      height
){
	g_return_if_fail(LFX_IS_SHELL(self));
	/* A resize can move a new row under a stationary pointer. */
	if (self->width != width || self->height != height) {
		self->pointer_x = self->pointer_y = -1;
	}
	self->width = width;
	self->height = height;
}

void
lfx_shell_set_frames(
	LfxShell *self,
	gint      frames
){
	g_return_if_fail(LFX_IS_SHELL(self));
	self->frames = frames;
}

void
lfx_shell_set_screenshot(
	LfxShell    *self,
	const gchar *path
){
	g_return_if_fail(LFX_IS_SHELL(self));
	g_free(self->screenshot);
	self->screenshot = g_strdup(path);
}

guint
lfx_shell_n_entries(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), 0);
	return G_N_ELEMENTS(entry_labels);
}

const gchar *
lfx_shell_entry_label(
	LfxShell *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	if (index >= G_N_ELEMENTS(entry_labels)) {
		return NULL;
	}
	return entry_labels[index];
}

gint
lfx_shell_get_cursor(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), 0);
	return self->cursor;
}

void
lfx_shell_move_cursor(
	LfxShell *self,
	gint      delta
){
	gint n;

	g_return_if_fail(LFX_IS_SHELL(self));
	n = (gint)G_N_ELEMENTS(entry_labels);
	if (n == 0) {
		return;
	}
	self->cursor = (self->cursor + delta) % n;
	if (self->cursor < 0) {
		self->cursor += n;
	}
}

gboolean
lfx_shell_activate(
	LfxShell *self,
	GError  **error
){
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	if (self->cursor == 4) {
		self->mode = LFX_SHELL_MENU;
		set_status(self, "quit");
		return TRUE;
	}
	return lfx_shell_select(self, (guint)self->cursor, error);
}

LfxShellMode
lfx_shell_get_mode(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), LFX_SHELL_MENU);
	return self->mode;
}

gint
lfx_shell_get_sub_cursor(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), 0);
	return self->sub_cursor;
}

LfxDifficulty
lfx_shell_get_difficulty(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), LFX_DIFFICULTY_MEDIUM);
	return self->difficulty;
}

LfxSession *
lfx_shell_session(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	return self->session;
}

LfxServer *
lfx_shell_server(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	return self->server;
}

LfxClient *
lfx_shell_local(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	return self->local;
}

gboolean
lfx_shell_note_advanced(LfxShell *self)
{
	const gchar *file_name;
	guint i;

	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	if (self->session == NULL || self->maps == NULL || lfx_session_get_level(self->session) == NULL) {
		return FALSE;
	}
	file_name = lfx_level_get_file_name(lfx_session_get_level(self->session));
	if (file_name == NULL) {
		return FALSE;
	}
	for (i = 0; i < self->maps->len; i++) {
		if (g_ascii_strcasecmp(g_ptr_array_index(self->maps, i), file_name) == 0) {
			self->map_index = i;
			set_status(self, lfx_level_get_name(lfx_session_get_level(self->session)));
			return i > 0;
		}
	}
	/*
	 * The session finished the last file in this list.  Return to
	 * the menu instead of leaving a stale map index.
	 */
	if (self->map_index + 1 >= self->maps->len) {
		self->mode = LFX_SHELL_MENU;
		g_clear_object(&self->session);
		set_status(self, "campaign complete");
	}
	return FALSE;
}

static void
set_status(
	LfxShell    *self,
	const gchar *text
){
	g_free(self->status);
	self->status = g_strdup(text);
}

static gboolean
load_current(
	LfxShell *self,
	GError  **error
){
	const gchar *name;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;

	if (self->maps == NULL || self->map_index >= self->maps->len) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_NOT_FOUND, "no map in this list");
		return FALSE;
	}
	name = g_ptr_array_index(self->maps, self->map_index);
	level = lfx_level_load_named(self->install, name, error);
	if (level == NULL) {
		return FALSE;
	}
	session = lfx_session_new(level);
	if (!lfx_session_prepare(session, error)) {
		return FALSE;
	}
	lfx_session_set_difficulty(session, self->difficulty);
	g_set_object(&self->session, session);
	lfx_session_set_install(self->session, self->install);
	set_status(self, lfx_level_get_name(level));
	return TRUE;
}

/*
 * Deathmatch and capture-the-flag host the map.  The local player is
 * the first joined client.  A second client joins the same host.
 */
static gboolean
host_current(
	LfxShell *self,
	GError  **error
){
	const gchar *name;
	g_autoptr(LfxServer) server = NULL;
	g_autoptr(LfxClient) local = NULL;
	LfxSession *hosted;

	if (self->maps == NULL || self->map_index >= self->maps->len) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_NOT_FOUND, "no map in this list");
		return FALSE;
	}
	name = g_ptr_array_index(self->maps, self->map_index);
	server = lfx_server_new(self->install);
	if (!lfx_server_host(server, name, error)) {
		return FALSE;
	}
	local = lfx_client_join(server, "red", error);
	if (local == NULL) {
		return FALSE;
	}
	hosted = lfx_server_get_session(server);
	g_set_object(&self->server, server);
	g_set_object(&self->local, local);
	g_set_object(&self->session, hosted);
	lfx_session_set_install(self->session, self->install);
	set_status(self, lfx_server_get_map(server));
	return TRUE;
}

gboolean
lfx_shell_select(
	LfxShell *self,
	guint     index,
	GError  **error
){
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	if (index >= G_N_ELEMENTS(entry_labels)) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "menu row %u does not exist", index);
		return FALSE;
	}
	if (index == 4) {
		self->mode = LFX_SHELL_MENU;
		self->sub_menu = FALSE;
		g_clear_object(&self->session);
		return TRUE;
	}
	if (self->maps != NULL) {
		g_ptr_array_unref(self->maps);
		self->maps = NULL;
	}
	self->map_index = 0;
	self->sub_menu = FALSE;
	if (index == 0) {
		self->mode = LFX_SHELL_CAMPAIGN;
		self->maps = lfx_campaign_level_names(self->install);
	} else if (index == 1) {
		self->mode = LFX_SHELL_TRAINING;
		self->maps = lfx_campaign_training_names(self->install);
	} else if (index == 2) {
		g_autofree gchar *name = NULL;

		self->mode = LFX_SHELL_DEATHMATCH;
		name = lfx_campaign_deathmatch_name(self->install);
		self->maps = g_ptr_array_new_with_free_func(g_free);
		if (name != NULL) {
			g_ptr_array_add(self->maps, g_steal_pointer(&name));
		}
	} else {
		g_autofree gchar *name = NULL;

		self->mode = LFX_SHELL_CTF;
		name = lfx_campaign_ctf_name(self->install);
		self->maps = g_ptr_array_new_with_free_func(g_free);
		if (name != NULL) {
			g_ptr_array_add(self->maps, g_steal_pointer(&name));
		}
	}
	if (self->maps == NULL || self->maps->len == 0) {
		self->mode = LFX_SHELL_MENU;
		g_set_error(error, LFX_ERROR, LFX_ERROR_NOT_FOUND, "that mode has no maps in this install");
		return FALSE;
	}
	g_clear_object(&self->server);
	if (index == 2 || index == 3) {
		return host_current(self, error);
	}
	return load_current(self, error);
}

gboolean
lfx_shell_choose_front(
	LfxShell *self,
	guint     index,
	GError  **error
){
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	if (index >= G_N_ELEMENTS(front_labels)) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "front row %u does not exist", index);
		return FALSE;
	}
	self->cursor = (gint)index;
	/*
	 * 0 New opens the difficulty page.  1 Load stays.  2 Multi
	 * opens Deathmatch and Capture the Flag.  3 Training loads
	 * train01 after this frame.  4 Quit requests window shutdown.
	 */
	if (index == 4) {
		set_status(self, "quit");
		self->mode = LFX_SHELL_MENU;
		self->sub_menu = FALSE;
		g_clear_object(&self->session);
		return TRUE;
	}
	if (index == 1) {
		self->mode = LFX_SHELL_LOAD;
		self->sub_menu = FALSE;
		set_status(self, "Load");
		return TRUE;
	}
	if (index == 3) {
		/*
		 * Do not load train01 inside the key read.  The run
		 * loop presents this frame, then starts the mode that
		 * was pending.  The visible mode stays the menu so the
		 * next Enter is not read as a second start.
		 */
		self->pending_mode = LFX_SHELL_TRAINING;
		self->pending_start = TRUE;
		self->mode = LFX_SHELL_MENU;
		self->sub_menu = FALSE;
		return TRUE;
	}
	if (index == 0) {
		self->mode = LFX_SHELL_DIFFICULTY;
		self->sub_menu = TRUE;
		self->sub_cursor = 1;
		return TRUE;
	}
	self->mode = LFX_SHELL_MULTI;
	self->sub_menu = TRUE;
	self->sub_cursor = 0;
	return TRUE;
}

gboolean
lfx_shell_choose_sub(
	LfxShell *self,
	guint     index,
	GError  **error
){
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	if (!self->sub_menu || index > 2) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "no submenu row");
		return FALSE;
	}
	self->sub_cursor = (gint)index;
	/*
	 * Easy, Medium, Hard.  The mine is L1S1.  Training is the
	 * front-page row, not a choice on this page.
	 */
	if (self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW) {
		if (index > 2) {
			g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "no difficulty row");
			return FALSE;
		}
		self->difficulty = (LfxDifficulty)index;
		return start_named_mode(self, LFX_SHELL_CAMPAIGN, error);
	}
	if (self->mode == LFX_SHELL_MULTI) {
		return start_named_mode(
			self,
			index == 0 ? LFX_SHELL_DEATHMATCH : LFX_SHELL_CTF,
			error
		);
	}
	g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "that page has no start");
	return FALSE;
}

static gboolean
start_named_mode(
	LfxShell    *self,
	LfxShellMode mode,
	GError     **error
){
	if (self->maps != NULL) {
		g_ptr_array_unref(self->maps);
		self->maps = NULL;
	}
	self->map_index = 0;
	self->sub_menu = FALSE;
	self->mode = mode;
	if (mode == LFX_SHELL_CAMPAIGN) {
		self->maps = lfx_campaign_level_names(self->install);
	} else if (mode == LFX_SHELL_TRAINING) {
		self->maps = lfx_campaign_training_names(self->install);
	} else if (mode == LFX_SHELL_DEATHMATCH) {
		g_autofree gchar *name = NULL;

		name = lfx_campaign_deathmatch_name(self->install);
		self->maps = g_ptr_array_new_with_free_func(g_free);
		if (name != NULL) {
			g_ptr_array_add(self->maps, g_steal_pointer(&name));
		}
	} else if (mode == LFX_SHELL_CTF) {
		g_autofree gchar *name = NULL;

		name = lfx_campaign_ctf_name(self->install);
		self->maps = g_ptr_array_new_with_free_func(g_free);
		if (name != NULL) {
			g_ptr_array_add(self->maps, g_steal_pointer(&name));
		}
	}
	if (self->maps == NULL || self->maps->len == 0) {
		self->mode = LFX_SHELL_MENU;
		g_set_error(error, LFX_ERROR, LFX_ERROR_NOT_FOUND, "that mode has no maps in this install");
		return FALSE;
	}
	g_clear_object(&self->server);
	if (mode == LFX_SHELL_DEATHMATCH || mode == LFX_SHELL_CTF) {
		return host_current(self, error);
	}
	return load_current(self, error);
}

gboolean
lfx_shell_advance(
	LfxShell *self,
	GError  **error
){
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	if (self->mode == LFX_SHELL_MENU || self->maps == NULL) {
		return FALSE;
	}
	if (self->map_index + 1 >= self->maps->len) {
		self->mode = LFX_SHELL_MENU;
		g_clear_object(&self->session);
		set_status(self, "campaign complete");
		return FALSE;
	}
	self->map_index++;
	return load_current(self, error);
}

static void
quad(
	gfloat x0,
	gfloat y0,
	gfloat x1,
	gfloat y1,
	gfloat z,
	GrlColor *color
);

/*
 * Five columns by seven rows.  Bit 4 of each row is the left column.
 * The menu camera looks along +Z, and that view puts +X on the left
 * of the frame, so a stamp walks toward smaller X.
 */
const guint8 *
lfx_shell_glyph_rows(gchar ch)
{
	static const guint8 blank[7] = { 0, 0, 0, 0, 0, 0, 0 };
	static const guint8 block[7] = { 0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F };
	static const guint8 rows[26][7] = {
		{ 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* A */
		{ 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E }, /* B */
		{ 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E }, /* C */
		{ 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E }, /* D */
		{ 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F }, /* E */
		{ 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 }, /* F */
		{ 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F }, /* G */
		{ 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 }, /* H */
		{ 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* I */
		{ 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C }, /* J */
		{ 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 }, /* K */
		{ 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F }, /* L */
		{ 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 }, /* M */
		{ 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 }, /* N */
		{ 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* O */
		{ 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 }, /* P */
		{ 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D }, /* Q */
		{ 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 }, /* R */
		{ 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E }, /* S */
		{ 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 }, /* T */
		{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E }, /* U */
		{ 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 }, /* V */
		{ 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A }, /* W */
		{ 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 }, /* X */
		{ 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 }, /* Y */
		{ 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F }  /* Z */
	};

	if (ch == ' ') {
		return blank;
	}
	if (ch >= 'a' && ch <= 'z') {
		ch = (gchar)(ch - 'a' + 'A');
	}
	if (ch >= 'A' && ch <= 'Z') {
		return rows[ch - 'A'];
	}
	return block;
}

static void
stamp(
	gfloat       x,
	gfloat       y,
	gfloat       z,
	const gchar *text,
	GrlColor    *ink
){
	guint i;

	for (i = 0; text[i] != '\0' && i < 24; i++) {
		const guint8 *rows;
		gint row;
		gint col;

		rows = lfx_shell_glyph_rows(text[i]);
		for (row = 0; row < 7; row++) {
			for (col = 0; col < 5; col++) {
				if ((rows[row] & (1u << (4 - col))) == 0) {
					continue;
				}
				{
					gfloat cx;
					gfloat cy;

					/*
					 * +X is the left of this view.  Column 0 is the
					 * left of the glyph, so it is the larger X.
					 */
					cx = x - (gfloat)i * 0.14f - (gfloat)col * 0.022f;
					cy = y - (gfloat)row * 0.022f;
					quad(cx - 0.020f, cy - 0.020f, cx, cy, z, ink);
				}
			}
		}
	}
}

static void
quad(
	gfloat x0,
	gfloat y0,
	gfloat x1,
	gfloat y1,
	gfloat z,
	GrlColor *color
){
	g_autoptr(GrlVector3) a = NULL;
	g_autoptr(GrlVector3) b = NULL;
	g_autoptr(GrlVector3) c = NULL;
	g_autoptr(GrlVector3) d = NULL;

	a = grl_vector3_new(x0, y0, z);
	b = grl_vector3_new(x1, y0, z);
	c = grl_vector3_new(x1, y1, z);
	d = grl_vector3_new(x0, y1, z);
	grl_draw_triangle_3d(a, b, c, color);
	grl_draw_triangle_3d(a, c, d, color);
}

static gboolean
ensure_packs(LfxShell *self)
{
	gchar *path;

	if (self->install == NULL) {
		return FALSE;
	}
	if (self->ui_pack == NULL) {
		path = lfx_install_pack_path(self->install, "ui.vpp");
		self->ui_pack = lfx_vpp_open(path, NULL);
		g_free(path);
	}
	if (self->tables == NULL) {
		path = lfx_install_pack_path(self->install, "tables.vpp");
		self->tables = lfx_vpp_open(path, NULL);
		g_free(path);
	}
	return self->ui_pack != NULL;
}

const guint8 *
lfx_shell_menu_art(
	LfxShell    *self,
	const gchar *name,
	gsize       *size
){
	gint index;

	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	g_return_val_if_fail(name != NULL, NULL);
	if (!ensure_packs(self)) {
		return NULL;
	}
	index = lfx_vpp_find(self->ui_pack, name);
	if (index >= 0) {
		return lfx_vpp_get_member(self->ui_pack, index, size);
	}
	/*
	 * Health and ammo live in ui.vpp.  $Weapon Icon names live in
	 * maps1.vpp through maps4.vpp.  ws_assault.tga is in maps4.
	 */
	{
		static const gchar * const packs[] = {
			"maps_en.vpp",
			"maps1.vpp",
			"maps2.vpp",
			"maps3.vpp",
			"maps4.vpp",
			NULL
		};
		guint i;

		for (i = 0; packs[i] != NULL; i++) {
			gchar *path;
			g_autoptr(LfxVpp) pack = NULL;

			path = lfx_install_pack_path(self->install, packs[i]);
			pack = lfx_vpp_open(path, NULL);
			g_free(path);
			if (pack == NULL) {
				continue;
			}
			index = lfx_vpp_find(pack, name);
			if (index >= 0) {
				const guint8 *bytes;
				gsize n;
				guint8 *copy;

				bytes = lfx_vpp_get_member(pack, index, &n);
				if (bytes == NULL) {
					continue;
				}
				/*
				 * The pack is closed when this function
				 * returns.  The caller compares the bytes,
				 * so the copy has to outlive the pack.
				 * The shell keeps the last copy.
				 */
				copy = g_memdup2(bytes, n);
				g_free(self->art_copy);
				self->art_copy = copy;
				self->art_copy_size = n;
				if (size != NULL) {
					*size = n;
				}
				return copy;
			}
		}
	}
	return NULL;
}

gchar *
lfx_shell_menu_label(
	LfxShell *self,
	gint      id
){
	gint index;
	const guint8 *bytes;
	gsize size;
	gchar marker[32];
	const gchar *hit;
	const gchar *en;
	const gchar *quote;
	const gchar *end;

	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	if (!ensure_packs(self) || self->tables == NULL) {
		return NULL;
	}
	index = lfx_vpp_find(self->tables, "strings.tbl");
	if (index < 0) {
		return NULL;
	}
	bytes = lfx_vpp_get_member(self->tables, index, &size);
	g_snprintf(marker, sizeof(marker), "#%d\n", id);
	hit = g_strstr_len((const gchar *)bytes, (gssize)size, marker);
	if (hit == NULL) {
		g_snprintf(marker, sizeof(marker), "#%d\r", id);
		hit = g_strstr_len((const gchar *)bytes, (gssize)size, marker);
	}
	if (hit == NULL) {
		return NULL;
	}
	en = g_strstr_len(hit, 200, "En: \"");
	if (en == NULL) {
		return NULL;
	}
	quote = en + 5;
	end = strchr(quote, '"');
	if (end == NULL) {
		return NULL;
	}
	return g_strndup(quote, (gsize)(end - quote));
}

const guint8 *
lfx_shell_hud_art(
	LfxShell *self,
	gint      health,
	gint      ammo,
	gsize    *size
){
	gint bucket;
	gchar name[32];

	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	(void)ammo;
	if (health < 0) {
		health = 0;
	}
	if (health > 100) {
		health = 100;
	}
	bucket = (health / 10) * 10;
	g_snprintf(name, sizeof(name), "health%d_0.tga", bucket);
	return lfx_shell_menu_art(self, name, size);
}

const guint8 *
lfx_shell_hud_ammo_art(
	LfxShell *self,
	gint      ammo,
	gsize    *size
){
	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	if (ammo <= 0) {
		return lfx_shell_menu_art(self, "ammo_signal_red_0.tga", size);
	}
	return lfx_shell_menu_art(self, "ammo_bar_0.tga", size);
}

/*
 * A quoted token on a weapons.tbl line.  Empty quotes are not a
 * member name.
 */
static gchar *
quoted_field(const gchar *line, gsize length)
{
	const gchar *open;
	const gchar *close;

	open = memchr(line, '"', length);
	if (open == NULL || open + 1 >= line + length) {
		return NULL;
	}
	close = memchr(open + 1, '"', (gsize)((line + length) - (open + 1)));
	if (close == NULL || close == open + 1) {
		return NULL;
	}
	return g_strndup(open + 1, (gsize)(close - (open + 1)));
}

/*
 * Item rows say "Handgun".  The table says "12mm handgun".  A match
 * is that word bounded by a non-letter, so "gun" does not select
 * the rail gun and "Rifle" does not select the sniper rifle.
 */
static gboolean
quoted_has_word(
	const gchar *quoted,
	const gchar *word
){
	gchar *up_q;
	gchar *up_w;
	const gchar *hit;
	gsize wlen;
	gboolean match;

	up_q = g_ascii_strup(quoted, -1);
	up_w = g_ascii_strup(word, -1);
	wlen = strlen(up_w);
	hit = strstr(up_q, up_w);
	match = FALSE;
	while (hit != NULL) {
		gboolean left;
		gboolean right;
		gchar after;

		left = hit == up_q || !g_ascii_isalpha(hit[-1]);
		after = hit[wlen];
		right = after == '\0' || !g_ascii_isalpha(after);
		if (left && right) {
			match = TRUE;
			break;
		}
		hit = strstr(hit + 1, up_w);
	}
	g_free(up_q);
	g_free(up_w);
	return match;
}

/*
 * $Weapon Icon inside the $Name block.  $HUD Icon Filename is empty
 * on every player weapon in this table.  The icon the install draws
 * is the $Weapon Icon member of ui.vpp.
 */
static gchar *
weapon_icon_in_table(
	const gchar *table,
	gsize        length,
	const gchar *weapon
){
	const gchar *cursor;
	const gchar *end;
	gboolean in_block;
	gsize wlen;

	if (table == NULL || weapon == NULL || weapon[0] == '\0') {
		return NULL;
	}
	wlen = strlen(weapon);
	end = table + length;
	cursor = table;
	in_block = FALSE;
	while (cursor < end) {
		const gchar *nl;
		const gchar *line;
		gsize n;
		gchar *quoted;

		nl = memchr(cursor, '\n', (gsize)(end - cursor));
		if (nl == NULL) {
			nl = end;
		}
		line = cursor;
		n = (gsize)(nl - line);
		if (n > 0 && line[n - 1] == '\r') {
			n--;
		}
		while (n > 0 && (line[0] == ' ' || line[0] == '\t')) {
			line++;
			n--;
		}
		if (n > 6 && g_ascii_strncasecmp(line, "$Name:", 6) == 0) {
			quoted = quoted_field(line, n);
			in_block = quoted != NULL && (
				g_ascii_strcasecmp(quoted, weapon) == 0
				|| (wlen >= 4 && quoted_has_word(quoted, weapon))
			);
			g_free(quoted);
		} else if (in_block && n > 12 && g_ascii_strncasecmp(line, "$Weapon Icon:", 13) == 0) {
			return quoted_field(line, n);
		}
		cursor = nl < end ? nl + 1 : end;
	}
	return NULL;
}

const guint8 *
lfx_shell_hud_weapon_art(
	LfxShell    *self,
	const gchar *weapon,
	gsize       *size
){
	const guint8 *table;
	gsize table_size;
	gint index;
	gchar *icon;
	const guint8 *bytes;

	g_return_val_if_fail(LFX_IS_SHELL(self), NULL);
	/*
	 * weapons.tbl names the HUD frame in $Weapon Icon.  A new
	 * campaign holds the assault rifle, whose row names
	 * ws_assault.tga.  A pickup changes the held name, so the
	 * icon changes with it.  bullet_icon_0.tga is a two-pixel
	 * sliver and is not the weapon frame.  fifty_cal_0.tga is
	 * the ammo glyph, not the weapon.
	 */
	if (weapon == NULL || weapon[0] == '\0') {
		weapon = "Assault Rifle";
	}
	if (!ensure_packs(self) || self->tables == NULL) {
		return NULL;
	}
	index = lfx_vpp_find(self->tables, "weapons.tbl");
	if (index < 0) {
		return NULL;
	}
	table = lfx_vpp_get_member(self->tables, index, &table_size);
	icon = weapon_icon_in_table((const gchar *)table, table_size, weapon);
	if (icon == NULL) {
		return NULL;
	}
	bytes = lfx_shell_menu_art(self, icon, size);
	g_free(icon);
	return bytes;
}

void
lfx_shell_paint(
	LfxShell *self,
	gint      width,
	gint      height
){
	g_autoptr(GrlColor) panel = NULL;
	g_autoptr(GrlColor) bar = NULL;
	guint i;

	g_return_if_fail(LFX_IS_SHELL(self));
	(void)width;
	(void)height;
	/*
	 * The menu camera sits at the origin looking +Z, eye height 1.6.
	 * A panel from y = -1 to 1 is below that eye.  These rows sit in
	 * front of the eye so the highlight and the labels are in frame.
	 */
	panel = grl_color_new(90, 60, 28, 255);
	bar = grl_color_new(210, 170, 70, 255);
	/*
	 * The screenshot path draws into a 3D camera, not the window.
	 * The install bitmap is sampled onto quads in that camera so
	 * the offscreen read sees the member texels.
	 */
	{
		const guint8 *bytes;
		gsize size;
		gint tw;
		gint th;
		guint8 *rgba;
		gint y;
		gint x;
		gint step;

		bytes = lfx_shell_menu_art(self, "mars_background.tga", &size);
		rgba = NULL;
		if (bytes != NULL) {
			rgba = lfx_image_decode_rgba(bytes, size, &tw, &th, NULL);
		}
		if (rgba != NULL) {
			step = tw / 96;
			if (step < 1) {
				step = 1;
			}
			for (y = 0; y < th; y += step) {
				for (x = 0; x < tw; x += step) {
					const guint8 *texel;
					g_autoptr(GrlColor) ink = NULL;
					gfloat x0;
					gfloat x1;
					gfloat y0;
					gfloat y1;

					texel = rgba + ((gsize)y * (gsize)tw + (gsize)x) * 4;
					ink = grl_color_new(texel[0], texel[1], texel[2], 255);
					x0 = 1.8f - ((gfloat)x / (gfloat)tw) * 3.6f;
					x1 = 1.8f - ((gfloat)(x + step) / (gfloat)tw) * 3.6f;
					y0 = 2.6f - ((gfloat)y / (gfloat)th) * 2.4f;
					y1 = 2.6f - ((gfloat)(y + step) / (gfloat)th) * 2.4f;
					quad(x1, y1, x0, y0, 2.05f, ink);
				}
			}
			g_free(rgba);
		} else {
			quad(-1.6f, 0.4f, 1.6f, 2.8f, 2.0f, panel);
		}
		/*
		 * The title is the install VBM, drawn as a texture above
		 * the four rows.  The bytes are the pack member.
		 */
		bytes = lfx_shell_menu_art(self, "main_title.vbm", &size);
		rgba = NULL;
		if (bytes != NULL) {
			rgba = lfx_image_decode_rgba(bytes, size, &tw, &th, NULL);
		}
		if (rgba != NULL) {
			step = tw / 48;
			if (step < 1) {
				step = 1;
			}
			for (y = 0; y < th; y += step) {
				for (x = 0; x < tw; x += step) {
					const guint8 *texel;
					g_autoptr(GrlColor) ink = NULL;
					gfloat x0;
					gfloat x1;
					gfloat y0;
					gfloat y1;

					texel = rgba + ((gsize)y * (gsize)tw + (gsize)x) * 4;
					if (texel[3] < 16) {
						continue;
					}
					ink = grl_color_new(texel[0], texel[1], texel[2], 255);
					x0 = 1.3f - ((gfloat)x / (gfloat)tw) * 2.6f;
					x1 = 1.3f - ((gfloat)(x + step) / (gfloat)tw) * 2.6f;
					y0 = 2.55f - ((gfloat)y / (gfloat)th) * 0.55f;
					y1 = 2.55f - ((gfloat)(y + step) / (gfloat)th) * 0.55f;
					quad(x1, y1, x0, y0, 1.9f, ink);
				}
			}
			g_free(rgba);
		}
	}
	{
		g_autoptr(GrlColor) ink = NULL;
		const gchar * const *labels;
		gint n_labels;
		gint cursor;

		ink = grl_color_new(240, 220, 180, 255);
		labels = front_labels;
		n_labels = (gint)G_N_ELEMENTS(front_labels);
		cursor = self->cursor;
		if (self->sub_menu && (self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW)) {
			labels = new_labels;
			n_labels = (gint)G_N_ELEMENTS(new_labels);
			cursor = self->sub_cursor;
		} else if (self->sub_menu && self->mode == LFX_SHELL_MULTI) {
			labels = multi_labels;
			n_labels = (gint)G_N_ELEMENTS(multi_labels);
			cursor = self->sub_cursor;
		}
		for (i = 0; i < (guint)n_labels; i++) {
			gfloat y;
			GrlColor *row_ink;
			gchar *from_table;

			y = 2.15f - (gfloat)i * 0.32f;
			row_ink = ink;
			from_table = NULL;
			if (self->sub_menu && (self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW)) {
				from_table = lfx_shell_menu_label(self, new_string_ids[i]);
			} else if (!self->sub_menu && (gint)i < (gint)G_N_ELEMENTS(front_string_ids)) {
				from_table = lfx_shell_menu_label(self, front_string_ids[i]);
			}
			{
				g_autoptr(GrlColor) dark = NULL;
				const guint8 *button;
				gsize button_size;
				gint bw;
				gint bh;
				guint8 *button_rgba;
				const gchar *button_name;

				/*
				 * Every row is the install button.  The
				 * highlight is the selected member.  The
				 * other rows are the plain button.
				 */
				button_name = (gint)i == cursor ? "button_selected.tga" : "button.tga";
				button = lfx_shell_menu_art(self, button_name, &button_size);
				button_rgba = NULL;
				if (button != NULL) {
					button_rgba = lfx_image_decode_rgba(button, button_size, &bw, &bh, NULL);
				}
				if (button_rgba != NULL) {
					gint sx;
					gint sstep;

					/*
					 * A strip of the button member, not one
					 * texel stretched across the row.  The
					 * selected row uses the selected member.
					 */
					sstep = bw / 24;
					if (sstep < 1) {
						sstep = 1;
					}
					for (sx = 0; sx < bw; sx += sstep) {
						const guint8 *texel;
						g_autoptr(GrlColor) face = NULL;
						gfloat x0;
						gfloat x1;
						gint mid;

						mid = bh / 2;
						texel = button_rgba + ((gsize)mid * (gsize)bw + (gsize)sx) * 4;
						face = grl_color_new(texel[0], texel[1], texel[2], 255);
						x0 = -1.4f + ((gfloat)sx / (gfloat)bw) * 2.8f;
						x1 = -1.4f + ((gfloat)(sx + sstep) / (gfloat)bw) * 2.8f;
						quad(x0, y - 0.20f, x1, y + 0.04f, 1.95f, face);
					}
					g_free(button_rgba);
				} else {
					quad(-1.4f, y - 0.20f, 1.4f, y + 0.04f, 1.95f, (gint)i == cursor ? bar : panel);
				}
				dark = grl_color_new(40, 24, 8, 255);
				row_ink = (gint)i == cursor ? dark : ink;
				stamp(1.2f, y, 1.9f, from_table != NULL ? from_table : labels[i], row_ink);
			}
			g_free(from_table);
		}
	}
}

/* The window owns the settings shared with the paused game. */
gboolean
lfx_shell_take_options(LfxShell *self)
{
	gboolean requested = self->options_requested;

	self->options_requested = FALSE;
	return requested;
}

void
lfx_shell_input_pad(LfxShell *self, const LfxPad *pad)
{
	gboolean back = grl_input_is_key_pressed(GRL_KEY_ESCAPE) ||
		LFX_PAD_PRESS(pad, RIGHT_FACE_UP) || LFX_PAD_PRESS(pad, RIGHT_FACE_RIGHT);
	gboolean confirm = LFX_PAD_PRESS(pad, RIGHT_FACE_DOWN);

	if (self->mode == LFX_SHELL_LOAD && back) {
		lfx_shell_leave_game(self);
		return;
	}
	if (self->mode == LFX_SHELL_MENU || self->sub_menu) {
		LfxMenuLayout box;
		gint rows, x, y, i;
		gboolean click;

		/* A stationary pointer must not undo keyboard navigation. */
		rows = !self->sub_menu ? 6 : self->mode == LFX_SHELL_MULTI ? 2 : 3;
		box = lfx_menu_layout(self->width, self->height, rows);
		x = grl_input_get_mouse_x();
		y = grl_input_get_mouse_y();
		click = FALSE;
		if (x >= box.x && x < box.x + box.width && !self->pending_start) {
			for (i = 0; i < rows; i++, box.y += box.height + box.gap) {
				if (y >= box.y && y < box.y + box.height) {
					click = grl_input_is_mouse_button_pressed(GRL_MOUSE_BUTTON_LEFT);
					if (click || x != self->pointer_x || y != self->pointer_y) {
						if (self->sub_menu) {
							self->sub_cursor = i;
						} else {
							self->cursor = i;
						}
					}
					break;
				}
			}
		}
		self->pointer_x = x;
		self->pointer_y = y;
		if (grl_input_is_key_pressed(GRL_KEY_ESCAPE) && !self->sub_menu) {
			set_status(self, "quit");
			return;
		}
		if (pad->navigation < 0 || grl_input_is_key_pressed(GRL_KEY_UP) || grl_input_is_key_pressed(GRL_KEY_W)) {
			if (self->sub_menu) {
				gint n_sub;

				n_sub = self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW
					? (gint)G_N_ELEMENTS(new_labels)
					: (gint)G_N_ELEMENTS(multi_labels);
				self->sub_cursor--;
				if (self->sub_cursor < 0) {
					self->sub_cursor = n_sub - 1;
				}
			} else {
				self->cursor = (self->cursor + rows - 1) % rows;
			}
		}
		if (pad->navigation > 0 || grl_input_is_key_pressed(GRL_KEY_DOWN) || grl_input_is_key_pressed(GRL_KEY_S)) {
			if (self->sub_menu) {
				gint n_sub;

				n_sub = self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW
					? (gint)G_N_ELEMENTS(new_labels)
					: (gint)G_N_ELEMENTS(multi_labels);
				self->sub_cursor++;
				if (self->sub_cursor >= n_sub) {
					self->sub_cursor = 0;
				}
			} else {
				self->cursor = (self->cursor + 1) % rows;
			}
		}
		if (back && self->sub_menu) {
			/*
			 * Escape on Easy, Medium, Hard, or the multi page
			 * returns to the front page.  It does not start a map.
			 */
			self->sub_menu = FALSE;
			self->mode = LFX_SHELL_MENU;
			self->pending_start = FALSE;
			return;
		}
		if (click || confirm || grl_input_is_key_pressed(GRL_KEY_ENTER)) {
			g_autoptr(GError) error = NULL;

			/*
			 * Loading the map here blocks the frame that just
			 * read the key.  The window looks frozen, then a
			 * compositor that stopped presenting closes it.
			 * Remember the row and load after this frame ends.
			 */
			if (self->pending_start) {
				return;
			}
			if (self->sub_menu && (
				self->mode == LFX_SHELL_DIFFICULTY
				|| self->mode == LFX_SHELL_NEW
				|| self->mode == LFX_SHELL_MULTI
			)) {
				self->pending_mode = self->mode;
				self->pending_start = TRUE;
				return;
			}
			if (self->cursor == 1) {
				g_autoptr(LfxSession) saved = NULL;

				/* Stage the saved campaign so a failed load leaves the menu usable. */
				saved = lfx_session_new_menu(self->install);
				lfx_session_set_install(saved, self->install);
				if (lfx_session_read_save(saved, "librefaction-save.txt", &error)) {
					g_set_object(&self->session, saved);
					self->mode = LFX_SHELL_CAMPAIGN;
				} else {
					g_printerr("Load failed: %s\n", error->message);
					self->mode = LFX_SHELL_LOAD;
				}
				return;
			}
			/* Keep the public five-entry API's Quit index stable. */
			if (self->cursor == 4) {
				self->options_requested = TRUE;
				return;
			}
			if (!lfx_shell_choose_front(self, MIN((guint)self->cursor, 4u), &error)) {
				/*
				 * Front-page Enter uses New, Load, Multi, and
				 * Quit.  New opens Easy, Medium, and Hard.
				 * Training is its own row and loads train01.
				 * The five-row select path stays for callers
				 * that already name a mode.
				 */
				set_status(self, error != NULL ? error->message : "could not start");
				self->mode = LFX_SHELL_MENU;
				self->sub_menu = FALSE;
			}
		}
		return;
	}
	/* Keep the final session alive while its completion frame is drawn. */
	if (self->session != NULL && lfx_session_credits_done(self->session)
		&& (confirm || grl_input_is_key_down(GRL_KEY_ENTER))) {
		self->mode = LFX_SHELL_MENU;
		self->sub_menu = FALSE;
		g_clear_object(&self->session);
		set_status(self, "campaign complete");
		return;
	}
	if (self->session != NULL) {
		lfx_session_set_install(self->session, self->install);
	}
}

/* Only an explicit menu exit discards the running game. */
void
lfx_shell_leave_game(LfxShell *self)
{
	self->mode = LFX_SHELL_MENU;
	self->sub_menu = FALSE;
	g_clear_object(&self->session);
	set_status(self, "Red Faction");
}

void
lfx_shell_apply_script(
	LfxShell *self,
	gint      frame
){
	const gchar *script;
	gchar **tokens;
	gint n_tokens;

	g_return_if_fail(LFX_IS_SHELL(self));
	if (frame < 0) {
		return;
	}
	script = g_getenv("LIBREFACTION_KEYS");
	if (script == NULL || script[0] == '\0') {
		return;
	}
	tokens = g_strsplit(script, ",", 16);
	n_tokens = (gint)g_strv_length(tokens);
	if (frame >= n_tokens || tokens[frame] == NULL || tokens[frame][0] == '\0') {
		g_strfreev(tokens);
		return;
	}
	/*
	 * A headless proof cannot press keys on the session display.
	 * One token per frame matches the menu: enter opens New,
	 * down moves to Campaign, enter starts it after present.
	 */
	if (g_ascii_strcasecmp(tokens[frame], "down") == 0) {
		if (self->sub_menu) {
			gint n_sub;

			n_sub = self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW
				? (gint)G_N_ELEMENTS(new_labels)
				: (gint)G_N_ELEMENTS(multi_labels);
			self->sub_cursor++;
			if (self->sub_cursor >= n_sub) {
				self->sub_cursor = 0;
			}
		} else {
			self->cursor = (self->cursor + 1) % 6;
		}
	} else if (g_ascii_strcasecmp(tokens[frame], "up") == 0) {
		if (self->sub_menu) {
			gint n_sub;

			n_sub = self->mode == LFX_SHELL_DIFFICULTY || self->mode == LFX_SHELL_NEW
				? (gint)G_N_ELEMENTS(new_labels)
				: (gint)G_N_ELEMENTS(multi_labels);
			self->sub_cursor--;
			if (self->sub_cursor < 0) {
				self->sub_cursor = n_sub - 1;
			}
		} else {
			self->cursor = (self->cursor + 5) % 6;
		}
	} else if (g_ascii_strcasecmp(tokens[frame], "enter") == 0) {
		/*
		 * The first Enter on New opens Easy, Medium, and Hard.
		 * A second Enter while that start is already pending must
		 * not open the page again or load the mine twice.
		 */
		if (self->pending_start) {
			g_strfreev(tokens);
			return;
		}
		if (self->sub_menu && (
			self->mode == LFX_SHELL_DIFFICULTY
			|| self->mode == LFX_SHELL_NEW
			|| self->mode == LFX_SHELL_MULTI
		)) {
			self->pending_mode = self->mode;
			self->pending_start = TRUE;
		} else {
			if (self->cursor == 4) {
				self->options_requested = TRUE;
			} else {
				(void)lfx_shell_choose_front(self, MIN((guint)self->cursor, 4u), NULL);
			}
		}
	}
	g_strfreev(tokens);
}

void
lfx_shell_input(LfxShell *self)
{
	g_return_if_fail(LFX_IS_SHELL(self));
	lfx_pad_poll(&self->pad);
	lfx_shell_input_pad(self, &self->pad);
}

gboolean
lfx_shell_has_pending_start(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	return self->pending_start;
}

LfxShellMode
lfx_shell_get_pending_mode(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), LFX_SHELL_MENU);
	return self->pending_mode;
}

gboolean
lfx_shell_take_pending_start(LfxShell *self)
{
	gboolean pending;

	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	pending = self->pending_start;
	self->pending_start = FALSE;
	return pending;
}

void
lfx_shell_pump(
	LfxShell *self,
	gpointer  window,
	gfloat    dt
){
	g_return_if_fail(LFX_IS_SHELL(self));
	/*
	 * The run loop ticks the loaded session and draws it.  This
	 * entry stays so a caller that only has the shell can still
	 * present one frame without a second key read.
	 */
	(void)window;
	(void)dt;
	if (self->mode == LFX_SHELL_MENU || self->session == NULL) {
		return;
	}
}

gboolean
lfx_shell_wants_quit(LfxShell *self)
{
	g_return_val_if_fail(LFX_IS_SHELL(self), FALSE);
	return self->status != NULL && g_strcmp0(self->status, "quit") == 0;
}
