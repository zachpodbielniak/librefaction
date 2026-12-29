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

#include <string.h>

struct _LfxShell {
	GObject     parent_instance;
	LfxInstall *install;
	gint        width;
	gint        height;
	gint        frames;
	gchar      *screenshot;
	LfxShellMode mode;
	gint        cursor;
	GPtrArray  *maps;
	guint       map_index;
	LfxSession *session;
	LfxServer  *server;
	LfxClient  *local;
	gchar      *status;
};

G_DEFINE_FINAL_TYPE(LfxShell, lfx_shell, G_TYPE_OBJECT)

static void set_status(LfxShell *self, const gchar *text);

static const gchar * const entry_labels[] = {
	"New Game",
	"Training",
	"Deathmatch",
	"Capture the Flag",
	"Quit"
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
		g_clear_object(&self->session);
		return TRUE;
	}
	if (self->maps != NULL) {
		g_ptr_array_unref(self->maps);
		self->maps = NULL;
	}
	self->map_index = 0;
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
static const guint8 *
glyph_rows(gchar ch)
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

		rows = glyph_rows(text[i]);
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
	quad(-1.6f, 0.4f, 1.6f, 2.8f, 2.0f, panel);
	{
		g_autoptr(GrlColor) ink = NULL;

		ink = grl_color_new(240, 220, 180, 255);
		stamp(1.35f, 2.55f, 1.9f, "LIBREFACTION", ink);
		for (i = 0; i < G_N_ELEMENTS(entry_labels); i++) {
			gfloat y;
			GrlColor *row_ink;

			y = 2.15f - (gfloat)i * 0.32f;
			row_ink = ink;
			if ((gint)i == self->cursor) {
				g_autoptr(GrlColor) dark = NULL;

				quad(-1.4f, y - 0.20f, 1.4f, y + 0.04f, 1.95f, bar);
				dark = grl_color_new(40, 24, 8, 255);
				row_ink = dark;
				stamp(1.2f, y, 1.9f, entry_labels[i], row_ink);
			} else {
				stamp(1.2f, y, 1.9f, entry_labels[i], row_ink);
			}
		}
	}
}

static void
shell_input(LfxShell *self)
{
	if (self->mode == LFX_SHELL_MENU) {
		if (grl_input_is_key_pressed(GRL_KEY_UP) || grl_input_is_key_pressed(GRL_KEY_W)) {
			lfx_shell_move_cursor(self, -1);
		}
		if (grl_input_is_key_pressed(GRL_KEY_DOWN) || grl_input_is_key_pressed(GRL_KEY_S)) {
			lfx_shell_move_cursor(self, 1);
		}
		if (grl_input_is_key_pressed(GRL_KEY_ENTER)) {
			g_autoptr(GError) error = NULL;

			if (!lfx_shell_activate(self, &error)) {
				set_status(self, error != NULL ? error->message : "could not start");
				self->mode = LFX_SHELL_MENU;
			}
		}
		return;
	}
	if (grl_input_is_key_pressed(GRL_KEY_ESCAPE)) {
		self->mode = LFX_SHELL_MENU;
		g_clear_object(&self->session);
		set_status(self, "Red Faction");
		return;
	}
	if (self->session != NULL) {
		lfx_session_set_install(self->session, self->install);
	}
}

void
lfx_shell_input(LfxShell *self)
{
	g_return_if_fail(LFX_IS_SHELL(self));
	shell_input(self);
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
