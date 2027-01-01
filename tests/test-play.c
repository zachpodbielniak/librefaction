/*
 * test-play.c - walk and hitscan without a window
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A synthetic room: floor, ceiling, and four walls.  The shipped
 * session steps a capsule into a wall and casts the same hitscan the
 * fire button uses.  No window is opened.
 */

#include "librefaction.h"
#include "play/lfx-pad-private.h"
#include "play/lfx-window-private.h"
#include <raylib.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

static void
put_u8(
	GByteArray *bytes,
	guint8      value
){
	g_byte_array_append(bytes, &value, 1);
}

static void
put_u16(
	GByteArray *bytes,
	guint16     value
){
	guint8 raw[2];

	raw[0] = (guint8)(value & 0xff);
	raw[1] = (guint8)(value >> 8);
	g_byte_array_append(bytes, raw, 2);
}

static void
put_i32(
	GByteArray *bytes,
	gint32      value
){
	guint8 raw[4];
	guint32 u;

	u = (guint32)value;
	raw[0] = (guint8)(u & 0xff);
	raw[1] = (guint8)((u >> 8) & 0xff);
	raw[2] = (guint8)((u >> 16) & 0xff);
	raw[3] = (guint8)((u >> 24) & 0xff);
	g_byte_array_append(bytes, raw, 4);
}

static void
put_f32(
	GByteArray *bytes,
	gfloat      value
){
	guint32 u;

	memcpy(&u, &value, sizeof(u));
	put_i32(bytes, (gint32)u);
}

static void
put_vstr(
	GByteArray  *bytes,
	const gchar *text
){
	put_u16(bytes, (guint16)strlen(text));
	g_byte_array_append(bytes, (const guint8 *)text, strlen(text));
}

static void
put_zeros(
	GByteArray *bytes,
	gsize       count
){
	guint8 *raw;

	raw = g_malloc0(count);
	g_byte_array_append(bytes, raw, count);
	g_free(raw);
}

static void
put_face(
	GByteArray *geom,
	gint        i0,
	gint        i1,
	gint        i2,
	gint        i3
){
	gint order[4];
	gint i;

	order[0] = i0;
	order[1] = i1;
	order[2] = i2;
	order[3] = i3;
	put_zeros(geom, 16);
	put_i32(geom, 0);
	put_i32(geom, -1);
	put_i32(geom, 1);
	put_i32(geom, -1);
	put_i32(geom, -1);
	put_i32(geom, 0);
	put_u8(geom, 0);
	put_u8(geom, 0);
	put_u8(geom, 0);
	put_u8(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 4);
	for (i = 0; i < 4; i++) {
		put_i32(geom, order[i]);
		put_f32(geom, 0.0f);
		put_f32(geom, 0.0f);
	}
}

/*
 * A 6 m by 6 m room, floor at y = 0, ceiling at y = 3.  The player
 * starts in the middle.  One extra portal quad is written and must
 * not become a triangle.
 */
static GByteArray *
build_sloped_room(gfloat grade)
{
	GByteArray *file;
	GByteArray *geom;
	GByteArray *player;
	guint8 flags[8];
	gfloat verts[8][3];
	gint i;

	verts[0][0] = 0.0f; verts[0][1] = 0.0f; verts[0][2] = 0.0f;
	verts[1][0] = 6.0f; verts[1][1] = 0.0f; verts[1][2] = 0.0f;
	verts[2][0] = 6.0f; verts[2][1] = 0.0f; verts[2][2] = 6.0f;
	verts[3][0] = 0.0f; verts[3][1] = 0.0f; verts[3][2] = 6.0f;
	verts[4][0] = 0.0f; verts[4][1] = 3.0f; verts[4][2] = 0.0f;
	verts[5][0] = 6.0f; verts[5][1] = 3.0f; verts[5][2] = 0.0f;
	verts[6][0] = 6.0f; verts[6][1] = 3.0f; verts[6][2] = 6.0f;
	verts[7][0] = 0.0f; verts[7][1] = 3.0f; verts[7][2] = 6.0f;
	for (i = 0; i < 8; i++) {
		verts[i][1] += grade * verts[i][2];
	}

	file = g_byte_array_new();
	put_i32(file, (gint32)0xD4BADA55);
	put_i32(file, 0xB4);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 3);
	put_i32(file, 0);
	put_vstr(file, "Room");
	put_vstr(file, "");

	geom = g_byte_array_new();
	put_vstr(geom, "");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_vstr(geom, "wall.tga");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_i32(geom, 1);
	put_zeros(geom, 24);
	memset(flags, 0, sizeof(flags));
	g_byte_array_append(geom, flags, 8);
	put_f32(geom, -1.0f);
	put_vstr(geom, "");
	put_i32(geom, 1);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 8);
	for (i = 0; i < 8; i++) {
		put_f32(geom, verts[i][0]);
		put_f32(geom, verts[i][1]);
		put_f32(geom, verts[i][2]);
	}
	/* No ceiling: a steep look leaves the room and must miss. */
	put_i32(geom, 6);
	put_face(geom, 3, 2, 1, 0);
	put_face(geom, 1, 5, 4, 0);
	put_face(geom, 2, 6, 5, 1);
	put_face(geom, 3, 7, 6, 2);
	put_face(geom, 0, 4, 7, 3);
	/* portal: texture -1, same floor, must not add triangles */
	put_zeros(geom, 16);
	put_i32(geom, -1);
	put_i32(geom, -1);
	put_i32(geom, 1);
	put_i32(geom, -1);
	put_i32(geom, -1);
	put_i32(geom, 0);
	put_u8(geom, 0);
	put_u8(geom, 0);
	put_u8(geom, 0);
	put_u8(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 4);
	for (i = 0; i < 4; i++) {
		put_i32(geom, i);
		put_f32(geom, 0.0f);
		put_f32(geom, 0.0f);
	}

	player = g_byte_array_new();
	put_f32(player, 3.0f);
	put_f32(player, 0.0f);
	put_f32(player, 3.0f);
	for (i = 0; i < 9; i++) {
		put_f32(player, i == 4 ? 1.0f : 0.0f);
	}

	/* The synthetic faces have no lightmap surfaces. */
	put_i32(geom, 0);
	put_i32(file, 0x100);
	put_i32(file, (gint32)geom->len);
	g_byte_array_append(file, geom->data, geom->len);
	put_i32(file, 0x70000);
	put_i32(file, (gint32)player->len);
	g_byte_array_append(file, player->data, player->len);
	put_i32(file, 0);
	put_i32(file, 0);
	g_byte_array_unref(geom);
	g_byte_array_unref(player);
	return file;
}

static GByteArray *
build_room(void)
{
	return build_sloped_room(0);
}

/* A continuous slope crosses a triangle seam halfway up. Compare
 * against the plane at every frame, including at sprint speed. */
static void
test_sprint_slope(void)
{
	const gint rates[] = { 30, 60, 144 };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rates); i++) {
		g_autoptr(GByteArray) file = build_sloped_room(0.6f);
		g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
		g_autoptr(LfxSession) session = lfx_session_new(level);
		gfloat y, z, last, offset;
		gint frame;

		g_assert_true(lfx_session_prepare(session, NULL));
		lfx_session_set_feet(session, 3, 0.7f, 1);
		lfx_session_set_look(session, 0, 0);
		for (frame = 0; frame < rates[i]; frame++) {
			lfx_session_move(session, LFX_MOVE_NONE, 1.0f / rates[i]);
		}
		lfx_session_get_feet(session, NULL, &last, &z);
		offset = last - 0.6f * z;
		for (frame = 0; frame < rates[i] / 2; frame++) {
			lfx_session_move(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, 1.0f / rates[i]);
			lfx_session_get_feet(session, NULL, &y, &z);
			g_assert_cmpfloat(y, >, last);
			g_assert_cmpfloat_with_epsilon(y - 0.6f * z, offset, 0.015f);
			last = y;
		}
		g_assert_cmpfloat(z, >, 3.1f);
	}
}

static void
test_walk_and_hitscan(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat start_z;
	gfloat moved_z;
	gfloat blocked_z;
	gfloat distance;
	gint i;

	file = build_room();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	g_assert_nonnull(level);
	/* floor, four walls, portal excluded */
	g_assert_cmpuint(lfx_level_get_n_triangles(level), ==, 10);

	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	lfx_session_get_feet(session, &x, &y, &start_z);

	for (i = 0; i < 20; i++) {
		lfx_session_move(session, LFX_MOVE_FORWARD, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &moved_z);
	g_assert_cmpfloat(moved_z, >, start_z + 0.5f);

	for (i = 0; i < 400; i++) {
		lfx_session_move(session, LFX_MOVE_FORWARD, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &blocked_z);
	g_assert_cmpfloat(blocked_z, <, 6.0f);
	g_assert_cmpfloat(blocked_z, >, moved_z);
	lfx_session_move(session, LFX_MOVE_FORWARD, 1.0f / 60.0f);
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(fabsf(z - blocked_z), <, 0.02f);

	lfx_session_set_look(session, 0.0f, 0.0f);
	distance = -1.0f;
	g_assert_true(lfx_session_hitscan(session, &distance));
	g_assert_cmpfloat(distance, >, 0.05f);
	g_assert_cmpfloat(distance, <, 6.0f);

	/* Steep enough to clear the wall top.  The room has no ceiling. */
	lfx_session_set_look(session, 0.0f, 1.45f);
	distance = 99.0f;
	g_assert_false(lfx_session_hitscan(session, &distance));
}

/*
 * A wall at z = 4, from x = 0 to 6, y = 0 to 3.  The player stands
 * south of it looking north.  A blast removes the centre.  A hard
 * copy of the same wall must stay solid.
 */
static GByteArray *
build_wall(
	gfloat x0,
	gfloat z0
){
	GByteArray *file;
	GByteArray *geom;
	GByteArray *player;
	guint8 flags[8];
	gfloat verts[12][3];
	gint i;

	verts[0][0] = x0;        verts[0][1] = 0.0f; verts[0][2] = z0;
	verts[1][0] = x0 + 6.0f; verts[1][1] = 0.0f; verts[1][2] = z0;
	verts[2][0] = x0 + 6.0f; verts[2][1] = 3.0f; verts[2][2] = z0;
	verts[3][0] = x0;        verts[3][1] = 3.0f; verts[3][2] = z0;
	/* floor south of the wall, outside the blast sphere */
	verts[4][0] = x0;        verts[4][1] = 0.0f; verts[4][2] = z0 - 6.0f;
	verts[5][0] = x0 + 6.0f; verts[5][1] = 0.0f; verts[5][2] = z0 - 6.0f;
	verts[6][0] = x0 + 6.0f; verts[6][1] = 0.0f; verts[6][2] = z0;
	verts[7][0] = x0;        verts[7][1] = 0.0f; verts[7][2] = z0;
	/* floor north of the wall, outside the blast sphere */
	verts[8][0] = x0;        verts[8][1] = 0.0f; verts[8][2] = z0 + 0.5f;
	verts[9][0] = x0 + 6.0f; verts[9][1] = 0.0f; verts[9][2] = z0 + 0.5f;
	verts[10][0] = x0 + 6.0f; verts[10][1] = 0.0f; verts[10][2] = z0 + 6.0f;
	verts[11][0] = x0;        verts[11][1] = 0.0f; verts[11][2] = z0 + 6.0f;

	file = g_byte_array_new();
	put_i32(file, (gint32)0xD4BADA55);
	put_i32(file, 0xB4);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 2);
	put_i32(file, 0);
	put_vstr(file, "Wall");
	put_vstr(file, "");

	geom = g_byte_array_new();
	put_vstr(geom, "");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_vstr(geom, "rock.tga");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_i32(geom, 1);
	put_zeros(geom, 24);
	memset(flags, 0, sizeof(flags));
	g_byte_array_append(geom, flags, 8);
	put_f32(geom, -1.0f);
	put_vstr(geom, "");
	put_i32(geom, 1);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 12);
	for (i = 0; i < 12; i++) {
		put_f32(geom, verts[i][0]);
		put_f32(geom, verts[i][1]);
		put_f32(geom, verts[i][2]);
	}
	put_i32(geom, 3);
	/* Face the shooter, as the installed levels do. */
	put_face(geom, 3, 2, 1, 0);
	put_face(geom, 7, 6, 5, 4);
	put_face(geom, 11, 10, 9, 8);

	player = g_byte_array_new();
	put_f32(player, x0 + 3.0f);
	put_f32(player, 0.0f);
	put_f32(player, z0 - 2.0f);
	for (i = 0; i < 9; i++) {
		put_f32(player, i == 4 ? 1.0f : 0.0f);
	}

	/* The synthetic faces have no lightmap surfaces. */
	put_i32(geom, 0);
	put_i32(file, 0x100);
	put_i32(file, (gint32)geom->len);
	g_byte_array_append(file, geom->data, geom->len);
	put_i32(file, 0x70000);
	put_i32(file, (gint32)player->len);
	g_byte_array_append(file, player->data, player->len);
	put_i32(file, 0);
	put_i32(file, 0);
	g_byte_array_unref(geom);
	g_byte_array_unref(player);
	return file;
}

static void
test_geomod_hole(void)
{
	g_autoptr(GByteArray) soft_file = NULL;
	g_autoptr(GByteArray) hard_file = NULL;
	g_autoptr(LfxLevel) soft = NULL;
	g_autoptr(LfxLevel) hard = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat before;
	gfloat after;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat distance;
	gint ammo;
	gint i;
	const gfloat *drawn;
	gsize n_floats;
	gboolean hole_in_draw;

	soft_file = build_wall(0.0f, 4.0f);
	hard_file = build_wall(20.0f, 4.0f);
	soft = lfx_level_load(soft_file->data, soft_file->len, &error);
	g_assert_no_error(error);
	hard = lfx_level_load(hard_file->data, hard_file->len, &error);
	g_assert_no_error(error);
	before = (gfloat)lfx_level_get_n_triangles(soft);
	g_assert_cmpuint(lfx_level_get_n_triangles(soft), >, 0);

	session = lfx_session_new(soft);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	g_assert_true(lfx_session_hitscan(session, &distance));
	ammo = lfx_session_get_ammo(session);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, TRUE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "blast");
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo - 1);
	after = (gfloat)lfx_level_get_n_triangles(lfx_session_get_level(session));
	g_assert_cmpfloat(after, >, before);

	drawn = lrg_mesh_data_get_positions(
		lfx_level_mesh(lfx_session_get_level(session)),
		&n_floats
	);
	hole_in_draw = TRUE;
	for (i = 0; i + 8 < (gint)n_floats; i += 9) {
		gfloat cx;
		gfloat cz;

		cx = (drawn[i] + drawn[i + 3] + drawn[i + 6]) / 3.0f;
		cz = (drawn[i + 2] + drawn[i + 5] + drawn[i + 8]) / 3.0f;
		if (fabsf(cx - 3.0f) < 0.4f && fabsf(cz - 4.0f) < 0.2f) {
			hole_in_draw = FALSE;
		}
	}
	g_assert_true(hole_in_draw);
	g_assert_false(lfx_session_hitscan(session, &distance));
	/* Rebuild from untouched bytes so the original collision mesh
	 * cannot make a missing terrain checkpoint look successful. */
	{
		g_autoptr(LfxLevel) fresh = lfx_level_load(soft_file->data, soft_file->len, &error);
		g_autoptr(LfxSession) restored = lfx_session_new(fresh);
		g_autofree gchar *dir = g_dir_make_tmp("lfx-wall-XXXXXX", &error);
		g_autofree gchar *path = g_build_filename(dir, "wall.save", NULL);

		g_assert_no_error(error);
		lfx_level_set_file_name(soft, "wall.rfl");
		g_assert_true(lfx_session_prepare(restored, &error));
		g_assert_true(lfx_session_write_save(session, path, &error));
		g_assert_true(lfx_session_read_save(restored, path, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(lfx_level_get_n_triangles(fresh), ==, (guint)after);
		g_assert_false(lfx_session_hitscan(restored, &distance));
		lrg_mesh_data_get_positions(lfx_level_mesh(fresh), &n_floats);
		g_assert_cmpuint(n_floats, ==, (guint)after * 9);
		g_assert_cmpint(remove(path), ==, 0);
		g_assert_cmpint(remove(dir), ==, 0);
	}

	for (i = 0; i < 200; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(z, >, 4.2f);

	g_clear_object(&session);
	/*
	 * Hardness is on the level.  The tick reads it.  A blast that
	 * still takes a caller flag would cut this wall.
	 */
	lfx_level_set_hardness(hard, 100.0f);
	session = lfx_session_new(hard);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	before = (gfloat)lfx_level_get_n_triangles(hard);
	ammo = lfx_session_get_ammo(session);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, TRUE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "blast");
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo - 1);
	g_assert_cmpuint(lfx_level_get_n_triangles(hard), ==, (guint)before);
	g_assert_true(lfx_session_hitscan(session, &distance));
	for (i = 0; i < 200; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(z, <, 4.0f);
}

static void
test_save_and_vehicle(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(LfxSession) restored = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	const gchar *before;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	lfx_session_damage(session, 35.0f);
	lfx_session_get_feet(session, &x, &y, &z);
	before = lfx_level_get_file_name(lfx_session_get_level(session));
	g_assert_cmpstr(before, ==, "L1S1.rfl");
	/* Save state that cannot be recovered from a fresh map load. */
	lfx_level_damage_hostile(level, 0, 10000);
	lfx_level_damage_hostile(level, 1, 17);
	g_assert_true(lfx_level_take_item(level, 0));
	lfx_level_add_item(level, "Shotgun", x, y + 0.9f, z, 8);
	lfx_session_set_difficulty(session, LFX_DIFFICULTY_HARD);
	path = g_build_filename(g_get_tmp_dir(), "librefaction-play-save.txt", NULL);
	remove(path);
	/*
	 * F5 and F9 are wishes the run loop's frame consumes.  Calling
	 * write_save here would stay green if that frame ignored them.
	 */
	lfx_session_set_save_path(session, path);
	lfx_session_set_wish(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, TRUE, FALSE);
	g_assert_true(lfx_session_frame_loaded(session, 1.0f / 60.0f) == session);
	g_assert_no_error(error);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "saved");
	g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));

	restored = lfx_session_new(level);
	lfx_session_set_install(restored, install);
	g_assert_true(lfx_session_prepare(restored, &error));
	g_assert_no_error(error);
	lfx_session_set_health(restored, 10.0f);
	lfx_session_set_save_path(restored, path);
	lfx_session_set_wish(restored, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, FALSE, TRUE);
	g_assert_true(lfx_session_frame_loaded(restored, 1.0f / 60.0f) == restored);
	g_assert_no_error(error);
	g_assert_cmpstr(lfx_session_get_shot(restored), ==, "loaded");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(restored)), ==, "L1S1.rfl");
	g_assert_cmpfloat(lfx_session_get_health(restored), ==, 65.0f);
	g_assert_cmpstr(lfx_session_get_weapon(restored), ==, "Shotgun");
	g_assert_cmpfloat(lfx_session_hostile_life(restored, 0), ==, 0);
	g_assert_cmpfloat(lfx_session_hostile_life(restored, 1), ==, 83);
	g_assert_cmpuint(lfx_level_get_n_items(lfx_session_get_level(restored)), ==, lfx_level_get_n_items(level));
	g_assert_cmpstr(lfx_level_item_weapon(lfx_session_get_level(restored),
		lfx_level_get_n_items(level) - 2), ==, "Riot Stick");
	g_assert_false(lfx_level_take_item(lfx_session_get_level(restored), lfx_level_get_n_items(level) - 1));
	g_assert_false(lfx_level_take_item(lfx_session_get_level(restored), 0));
	lfx_session_damage(restored, 10);
	g_assert_cmpfloat(lfx_session_get_health(restored), ==, 50);
	{
		gfloat rx;
		gfloat ry;
		gfloat rz;

		lfx_session_get_feet(restored, &rx, &ry, &rz);
		g_assert_cmpfloat(fabsf(rx - x), <, 0.02f);
		g_assert_cmpfloat(fabsf(ry - y), <, 0.02f);
		g_assert_cmpfloat(fabsf(rz - z), <, 0.02f);
	}

	g_assert_false(lfx_session_in_vehicle(session));
	{
		gfloat vx;
		gfloat vy;
		gfloat vz;
		gfloat dx;
		gfloat dz;

		lfx_session_set_look(session, 0.0f, 0.0f);
		lfx_session_get_feet(session, &vx, &vy, &vz);
		lfx_session_enter_vehicle(session);
		g_assert_true(lfx_session_in_vehicle(session));
		/* Explicit placement exercises driving without a nearby vehicle. */
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f);
		lfx_session_get_feet(session, &x, &y, &z);
		dx = x - vx;
		dz = z - vz;
		g_assert_cmpfloat(dx * dx + dz * dz, >, 16.0f);
	}

	/*
	 * Use at the player start is not an exit.  The same tick finishes
	 * the map only after the capsule is inside an exit volume.
	 */
	{
		const gchar *file_name;

		file_name = lfx_level_get_file_name(lfx_session_get_level(session));
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
		g_assert_cmpstr(lfx_session_get_shot(session), ==, "no exit");
		g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, file_name);
	}
}

static void
test_use_finishes_exit(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	file = build_room();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	lfx_level_set_file_name(level, "L1S1.rfl");
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &x, &y, &z);
	lfx_level_add_trigger(level, x + 12.0f, y + 0.9f, z, 2.0f, TRUE, FALSE, TRUE, FALSE);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "no exit");

	lfx_level_add_trigger(level, x, y + 0.9f, z, 2.0f, TRUE, TRUE, TRUE, FALSE);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "need a vehicle");

	lfx_session_enter_vehicle(session);
	g_assert_true(lfx_session_in_vehicle(session));
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L1S2.rfl");
}

/*
 * A living character loaded with the level walks in and kills the
 * player.  The test never calls lfx_session_damage.  A tick that
 * does not step hostiles leaves health at 100 and fails.
 */
static void
test_hostile_kills(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat hx;
	gfloat hz;
	gint i;
	gfloat health;

	file = build_room();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &x, &y, &z);
	/*
	 * The room ends at z = 6.  A guard at z + 6 stands in the north
	 * wall and never reaches melee.  2 m north is inside the room.
	 */
	lfx_level_add_hostile(level, x, y, z + 2.0f, 80.0f);
	health = lfx_session_get_health(session);
	g_assert_cmpfloat(health, ==, 100.0f);
	/*
	 * 2 m at 3.5 m/s is under a second, then 100 HP at 15 HP/s is
	 * about seven more.  Ten seconds covers both.  A tick that
	 * never steps hostiles stays at 100 and fails.
	 */
	for (i = 0; i < 600 && !lfx_session_is_dead(session); i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_true(lfx_session_is_dead(session));
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 0.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "killed");
	lfx_session_hostile_position(session, 0, &hx, &y, &hz);
	g_assert_cmpfloat(fabsf(hx - x) + fabsf(hz - z), <, 3.0f);
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), ==, 80.0f);

	/*
	 * A dead character does not pursue.  Health stays where the
	 * kill left it, which is already zero, so this checks the
	 * position instead.
	 */
	lfx_level_damage_hostile(level, 0, 80.0f);
	lfx_level_place_hostile(level, 0, x + 8.0f, y, z);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f);
	lfx_session_hostile_position(session, 0, &hx, &y, &hz);
	g_assert_cmpfloat(fabsf(hx - (x + 8.0f)), <, 0.05f);
}

/*
 * A guard with a clear line of sight damages the player from outside
 * melee.  The same tick must not shoot or walk through a solid wall.
 * The test never calls lfx_session_damage.
 */
static void
test_hostile_ranged_blocked(void)
{
	g_autoptr(GByteArray) open_file = NULL;
	g_autoptr(GByteArray) wall_file = NULL;
	g_autoptr(LfxLevel) open = NULL;
	g_autoptr(LfxLevel) walled = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat hx;
	gfloat hy;
	gfloat hz;
	gfloat health;
	gint i;

	open_file = build_room();
	open = lfx_level_load(open_file->data, open_file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(open);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &x, &y, &z);
	/*
	 * 8 m is outside the 1.2 m melee.  One second of ranged fire
	 * is 8 HP.  A tick that only melees leaves health at 100.
	 */
	/*
	 * The room is 6 m.  2 m north of the start is still inside it,
	 * and outside the 1.2 m melee.  A walking tick clamps dt, so
	 * thirty frames is half a second: 4 HP if the shot lands, 0 if
	 * the tick only melees.
	 */
	lfx_level_add_hostile(open, x, y, z + 2.5f, 40.0f);
	for (i = 0; i < 8; i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_cmpfloat(lfx_session_get_health(session), <, 100.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "hurt");
	lfx_session_hostile_position(session, 0, &hx, &hy, &hz);
	g_assert_cmpfloat(fabsf(hz - z), >, 1.2f);
	g_assert_false(lfx_session_is_dead(session));

	g_clear_object(&session);
	wall_file = build_wall(0.0f, 4.0f);
	walled = lfx_level_load(wall_file->data, wall_file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(walled);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &x, &y, &z);
	/*
	 * The wall sits at z = 4.  The player starts at z = 2.  The
	 * guard is on the far side.  A shot or a slide through that
	 * face drops health or moves the guard south of the wall.
	 */
	lfx_level_add_hostile(walled, x, y, 8.0f, 40.0f);
	health = lfx_session_get_health(session);
	for (i = 0; i < 120; i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_cmpfloat(lfx_session_get_health(session), ==, health);
	lfx_session_hostile_position(session, 0, &hx, &hy, &hz);
	g_assert_cmpfloat(hz, >, 4.2f);
	g_assert_cmpfloat(fabsf(hx - x) + fabsf(hz - 8.0f), <, 0.5f);
}

/* Build a step across the room with optional overhead clearance limit. */
static GByteArray *
build_ledge(
	gfloat   height,
	gboolean ceiling
)
{
	GByteArray *file;
	GByteArray *geom;
	GByteArray *player;
	guint8 flags[8];
	gfloat verts[16][3];
	gint i;

	/* floor south of the ledge */
	verts[0][0] = 0.0f; verts[0][1] = 0.0f; verts[0][2] = 0.0f;
	verts[1][0] = 6.0f; verts[1][1] = 0.0f; verts[1][2] = 0.0f;
	verts[2][0] = 6.0f; verts[2][1] = 0.0f; verts[2][2] = 3.0f;
	verts[3][0] = 0.0f; verts[3][1] = 0.0f; verts[3][2] = 3.0f;
	/* ledge top, north of z = 3 */
	verts[4][0] = 0.0f; verts[4][1] = height; verts[4][2] = 3.0f;
	verts[5][0] = 6.0f; verts[5][1] = height; verts[5][2] = 3.0f;
	verts[6][0] = 6.0f; verts[6][1] = height; verts[6][2] = 8.0f;
	verts[7][0] = 0.0f; verts[7][1] = height; verts[7][2] = 8.0f;
	/* vertical face of the ledge */
	verts[8][0] = 0.0f; verts[8][1] = 0.0f; verts[8][2] = 3.0f;
	verts[9][0] = 6.0f; verts[9][1] = 0.0f; verts[9][2] = 3.0f;
	verts[10][0] = 6.0f; verts[10][1] = height; verts[10][2] = 3.0f;
	verts[11][0] = 0.0f; verts[11][1] = height; verts[11][2] = 3.0f;

	/* Cover both the approach and landing with a horizontal slab. */
	for (i = 0; i < 4; i++) {
		verts[12 + i][0] = verts[i][0];
		verts[12 + i][1] = 3.6f;
		verts[12 + i][2] = i < 2 ? 0.0f : 8.0f;
	}

	file = g_byte_array_new();
	put_i32(file, (gint32)0xD4BADA55);
	put_i32(file, 0xB4);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 2);
	put_i32(file, 0);
	put_vstr(file, "Ledge");
	put_vstr(file, "");

	geom = g_byte_array_new();
	put_vstr(geom, "");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_vstr(geom, "rock.tga");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_i32(geom, 1);
	put_zeros(geom, 24);
	memset(flags, 0, sizeof(flags));
	g_byte_array_append(geom, flags, 8);
	put_f32(geom, -1.0f);
	put_vstr(geom, "");
	put_i32(geom, 1);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, ceiling ? 16 : 12);
	for (i = 0; i < (ceiling ? 16 : 12); i++) {
		put_f32(geom, verts[i][0]);
		put_f32(geom, verts[i][1]);
		put_f32(geom, verts[i][2]);
	}
	put_i32(geom, ceiling ? 4 : 3);
	put_face(geom, 0, 1, 2, 3);
	put_face(geom, 4, 5, 6, 7);
	put_face(geom, 8, 9, 10, 11);
	if (ceiling) {
		put_face(geom, 15, 14, 13, 12);
	}

	player = g_byte_array_new();
	put_f32(player, 3.0f);
	put_f32(player, 0.0f);
	put_f32(player, 1.5f);
	for (i = 0; i < 9; i++) {
		put_f32(player, i == 4 ? 1.0f : 0.0f);
	}

	/* The synthetic faces have no lightmap surfaces. */
	put_i32(geom, 0);
	put_i32(file, 0x100);
	put_i32(file, (gint32)geom->len);
	g_byte_array_append(file, geom->data, geom->len);
	put_i32(file, 0x70000);
	put_i32(file, (gint32)player->len);
	g_byte_array_append(file, player->data, player->len);
	put_i32(file, 0);
	put_i32(file, 0);
	g_byte_array_unref(geom);
	g_byte_array_unref(player);
	return file;
}

/*
 * A floor with a wall across the middle that stops short of the
 * east edge.  The straight line is blocked.  The open side is the
 * only route to the player.
 */
static GByteArray *
build_bypass(void)
{
	GByteArray *file;
	GByteArray *geom;
	GByteArray *player;
	guint8 flags[8];
	gfloat verts[12][3];
	gint i;

	verts[0][0] = 0.0f; verts[0][1] = 0.0f; verts[0][2] = 0.0f;
	verts[1][0] = 10.0f; verts[1][1] = 0.0f; verts[1][2] = 0.0f;
	verts[2][0] = 10.0f; verts[2][1] = 0.0f; verts[2][2] = 12.0f;
	verts[3][0] = 0.0f; verts[3][1] = 0.0f; verts[3][2] = 12.0f;
	/* wall from x = 0 to 8 at z = 6, 2 m tall.  x = 8..10 is open. */
	verts[4][0] = 0.0f; verts[4][1] = 0.0f; verts[4][2] = 6.0f;
	verts[5][0] = 8.0f; verts[5][1] = 0.0f; verts[5][2] = 6.0f;
	verts[6][0] = 8.0f; verts[6][1] = 2.0f; verts[6][2] = 6.0f;
	verts[7][0] = 0.0f; verts[7][1] = 2.0f; verts[7][2] = 6.0f;
	/* return wing so the gap does not look back at the player */
	verts[8][0] = 8.0f; verts[8][1] = 0.0f; verts[8][2] = 6.0f;
	verts[9][0] = 8.0f; verts[9][1] = 0.0f; verts[9][2] = 3.5f;
	verts[10][0] = 8.0f; verts[10][1] = 2.0f; verts[10][2] = 3.5f;
	verts[11][0] = 8.0f; verts[11][1] = 2.0f; verts[11][2] = 6.0f;

	file = g_byte_array_new();
	put_i32(file, (gint32)0xD4BADA55);
	put_i32(file, 0xB4);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 2);
	put_i32(file, 0);
	put_vstr(file, "Bypass");
	put_vstr(file, "");

	geom = g_byte_array_new();
	put_vstr(geom, "");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_vstr(geom, "rock.tga");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_i32(geom, 1);
	put_zeros(geom, 24);
	memset(flags, 0, sizeof(flags));
	g_byte_array_append(geom, flags, 8);
	put_f32(geom, -1.0f);
	put_vstr(geom, "");
	put_i32(geom, 1);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 0);
	put_i32(geom, 12);
	for (i = 0; i < 12; i++) {
		put_f32(geom, verts[i][0]);
		put_f32(geom, verts[i][1]);
		put_f32(geom, verts[i][2]);
	}
	put_i32(geom, 3);
	put_face(geom, 0, 1, 2, 3);
	put_face(geom, 4, 5, 6, 7);
	put_face(geom, 8, 9, 10, 11);

	player = g_byte_array_new();
	put_f32(player, 2.0f);
	put_f32(player, 0.0f);
	put_f32(player, 2.0f);
	for (i = 0; i < 9; i++) {
		put_f32(player, i == 4 ? 1.0f : 0.0f);
	}

	/* The synthetic faces have no lightmap surfaces. */
	put_i32(geom, 0);
	put_i32(file, 0x100);
	put_i32(file, (gint32)geom->len);
	g_byte_array_append(file, geom->data, geom->len);
	put_i32(file, 0x70000);
	put_i32(file, (gint32)player->len);
	g_byte_array_append(file, player->data, player->len);
	put_i32(file, 0);
	put_i32(file, 0);
	g_byte_array_unref(geom);
	g_byte_array_unref(player);
	return file;
}

/*
 * The wall blocks the straight line.  The tick must route the guard
 * around the open end until melee lands.  A tick that only slides
 * into the wall leaves the guard north of z = 6 and the player alive.
 */
static void
test_hostile_routes_around(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat hx;
	gfloat hy;
	gfloat hz;
	gint i;
	gboolean went_east;

	file = build_bypass();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_false(lfx_level_sight_clear(level, x, y + 1.2f, z, x, y + 1.2f, 9.0f));
	lfx_level_add_hostile(level, x, y, 9.0f, 80.0f);
	went_east = FALSE;
	/*
	 * Around the wing is about 12 m.  At 3.5 m/s that is four
	 * seconds, then melee needs seven more.  Twenty seconds covers
	 * both.  A straight slide never goes east of the wall.
	 */
	for (i = 0; i < 1200 && !lfx_session_is_dead(session); i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		lfx_session_hostile_position(session, 0, &hx, &hy, &hz);
		if (hx > 8.2f) {
			went_east = TRUE;
		}
	}
	g_assert_true(went_east);
	g_assert_true(lfx_session_is_dead(session));
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "killed");
	lfx_session_hostile_position(session, 0, &hx, &hy, &hz);
	/*
	 * The open end is the only way south.  A guard that slid into
	 * the wall stays near x = 2.  Melee can land from the gap, so
	 * the feet need not be on the player.
	 */
	g_assert_cmpfloat(hx, >, 7.5f);
	g_assert_cmpfloat(hz, <, 7.0f);
}

/*
 * A walk into a 0.6 m ledge stops.  The same tick with Space clears
 * it and gravity puts the feet back on the high floor.  The test
 * never translates the capsule itself.
 */
static void
test_jump_clears_ledge(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat walked_z;
	gfloat jumped_y;
	gint i;

	file = build_ledge(0.6f, FALSE);
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	for (i = 0; i < 180; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &walked_z);
	g_assert_cmpfloat(walked_z, <, 3.0f);
	g_assert_cmpfloat(y, <, 0.3f);

	lfx_session_tick(
		session,
		LFX_MOVE_FORWARD | LFX_MOVE_JUMP,
		FALSE,
		FALSE,
		FALSE,
		FALSE,
		1.0f / 60.0f
	);
	jumped_y = 0.0f;
	z = walked_z;
	for (i = 0; i < 90 && z < 4.2f; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		lfx_session_get_feet(session, &x, &y, &z);
		if (y > jumped_y) {
			jumped_y = y;
		}
	}
	/*
	 * Stop on the high floor.  The ledge ends at z = 8, and a full
	 * second of walk falls off the far side.
	 */
	for (i = 0; i < 40; i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(jumped_y, >, 0.55f);
	g_assert_cmpfloat(z, >, 3.3f);
	g_assert_cmpfloat(z, <, 7.5f);
	g_assert_cmpfloat(fabsf(y - 0.6f), <, 0.2f);
}

/* Walking out through an unsealed edge must leave a route back.
 * Include jumps and rates where one step exceeds the capsule radius. */
static void
test_open_edge(void)
{
	const gint rates[] = { 12, 30, 60, 144 };
	guint i;

	for (i = 0; i < G_N_ELEMENTS(rates); i++) {
		g_autoptr(GByteArray) file = build_ledge(0.6f, FALSE);
		g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
		g_autoptr(LfxSession) session = lfx_session_new(level);
		gfloat y, z;
		gint j;

		g_assert_true(lfx_session_prepare(session, NULL));
		lfx_session_set_feet(session, 3, 0.61f, 6);
		lfx_session_set_look(session, 0, 0);
		for (j = 0; j < 4 * rates[i]; j++) {
			LfxMove move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;

			if (j == rates[i]) {
				move |= LFX_MOVE_JUMP;
			}
			lfx_session_move(session, move, 1.0f / rates[i]);
			lfx_session_get_feet(session, NULL, &y, &z);
			g_assert_cmpfloat(y, >, 0.5f);
			g_assert_false(lfx_session_is_dead(session));
		}
		g_assert_cmpfloat(z, <=, 8.01f);
		g_assert_cmpfloat(z, >, 7);
		for (j = 0; j < rates[i] / 2; j++) {
			lfx_session_move(session, LFX_MOVE_BACK, 1.0f / rates[i]);
		}
		lfx_session_get_feet(session, NULL, &y, &z);
		g_assert_cmpfloat(z, <, 6);
	}
}

/* A blast can cut the wall while leaving the only floor intact. */
static void
test_blast_support(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
	gint i, j;

	/* A wall with no room behind it needs a lining at every height,
	 * including across seams and after overlapping charge blasts. */
	for (i = 0; i < 2; i++) {
		gfloat z;

		g_assert_cmpuint(lfx_level_subtract_sphere(level, 3 + i, 1.5f, 6, 2.5f), >, 0);
		for (j = 1; j < 60; j++) {
			gint h;

			for (h = 1; h < 30; h++) {
				g_assert_true(lfx_level_raycast(level, j * 0.1f, h * 0.1f, 3,
					0, 0, 1, 6, NULL, NULL, &z, NULL));
				g_assert_cmpfloat(z, >=, 5.999f);
				g_assert_cmpfloat(z, <, 8.501f);
			}
		}
	}

	g_assert_cmpuint(lfx_level_subtract_sphere(level, 3, 0, 3, 6), >, 0);
	g_assert_true(lfx_level_raycast(level, 2, 1, 3, 0, -1, 0, 2, NULL, NULL, NULL, NULL));
	g_assert_true(lfx_level_raycast(level, 4, 1, 3, 0, -1, 0, 2, NULL, NULL, NULL, NULL));
}

/* The pull-up needs a reachable top and clearance for a standing body. */
static void
test_jump_reach(void)
{
	guint i;

	for (i = 0; i < 3; i++) {
		g_autoptr(GByteArray) file = build_ledge(i == 1 ? 4.0f : 3.0f, i == 2);
		g_autoptr(GError) error = NULL;
		g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, &error);
		g_autoptr(LfxSession) session = NULL;
		gfloat y;
		gfloat z;
		guint frame;

		g_assert_no_error(error);
		session = lfx_session_new(level);
		g_assert_true(lfx_session_prepare(session, &error));
		g_assert_no_error(error);
		lfx_session_set_look(session, 0.0f, 0.0f);
		for (frame = 0; frame < 110; frame++) {
			LfxMove move;

			move = frame >= 35 && frame < 65 ? LFX_MOVE_FORWARD : LFX_MOVE_NONE;
			if (frame == 20) {
				move |= LFX_MOVE_JUMP;
			}
			lfx_session_move(session, move, 1.0f / 60.0f);
		}
		lfx_session_get_feet(session, NULL, &y, &z);
		if (i == 0) {
			g_assert_cmpfloat(z, >, 3.0f);
			g_assert_cmpfloat_with_epsilon(y, 3.0f, 0.1f);
		} else {
			g_assert_cmpfloat(z, <, 3.0f);
			g_assert_cmpfloat_with_epsilon(y, 0.0f, 0.1f);
		}
	}
}

/*
 * The frame the run loop calls.  A wish that step_play ignores leaves
 * the level unblasted, the player on foot, and no save file.
 */
static void
test_frame_wires_keys(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxSession) menu = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	LfxSession *loaded;
	LfxSession *stepped;
	guint before;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat x1;
	gfloat y1;
	gfloat z1;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	menu = lfx_session_new_menu(install);
	g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 0, &error));
	g_assert_no_error(error);
	loaded = lfx_shell_session(lfx_session_get_shell(menu));
	g_assert_nonnull(loaded);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
	lfx_session_set_look(loaded, 0.0f, 0.0f);
	before = lfx_level_get_n_triangles(lfx_session_get_level(loaded));

	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_level_add_item(lfx_session_get_level(loaded), "Remote Charges", x, y + 0.9f, z, 1);
	lfx_session_set_wish(menu, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, FALSE, FALSE);
	stepped = lfx_session_frame_loaded(menu, 1.0f / 60.0f);
	g_assert_true(stepped == loaded);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
	g_assert_cmpstr(lfx_session_get_shot(loaded), !=, "next level");

	lfx_session_set_wish(menu, LFX_MOVE_NONE, FALSE, FALSE, TRUE, FALSE, FALSE, FALSE);
	stepped = lfx_session_frame_loaded(menu, 1.0f / 60.0f);
	g_assert_true(stepped == loaded);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "blast");
	g_assert_cmpuint(lfx_level_get_n_triangles(lfx_session_get_level(loaded)), >, before);

	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_session_set_wish(menu, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, TRUE, FALSE, FALSE);
	stepped = lfx_session_frame_loaded(menu, 1.0f);
	g_assert_false(lfx_session_in_vehicle(loaded));
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "no vehicle nearby");
	lfx_session_get_feet(loaded, &x1, &y1, &z1);
	g_assert_cmpfloat((x1 - x) * (x1 - x) + (z1 - z) * (z1 - z), <, 1.0f);

	path = g_build_filename(g_get_tmp_dir(), "librefaction-frame-save.txt", NULL);
	remove(path);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	lfx_session_set_save_path(loaded, path);
	lfx_session_set_wish(menu, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, TRUE, FALSE);
	stepped = lfx_session_frame_loaded(menu, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "saved");
	g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
}

/*
 * Holds the keys the window reads.  Does not call set_wish.  A frame
 * that only consumes a wish leaves the file at L1S1, the triangle
 * count unchanged, and no save file.
 */
static void
test_keys_drive_frame(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxSession) menu = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	LfxSession *loaded;
	guint before;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat x1;
	gfloat z1;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	menu = lfx_session_new_menu(install);
	g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 0, &error));
	g_assert_no_error(error);
	loaded = lfx_shell_session(lfx_session_get_shell(menu));
	lfx_session_set_look(loaded, 0.0f, 0.0f);
	before = lfx_level_get_n_triangles(lfx_session_get_level(loaded));

	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_level_add_item(lfx_session_get_level(loaded), "Remote Charges", x, y + 0.9f, z, 1);
	lfx_session_hold_key(GRL_KEY_E, TRUE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_E, FALSE);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
	g_assert_cmpstr(lfx_session_get_shot(loaded), !=, "next level");
	/* release the use latch the way a lifted key does */
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);

	lfx_session_hold_key(GRL_KEY_G, TRUE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_G, FALSE);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "blast");
	g_assert_cmpuint(lfx_level_get_n_triangles(lfx_session_get_level(loaded)), >, before);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);

	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_session_hold_key(GRL_KEY_V, TRUE);
	lfx_session_hold_key(GRL_KEY_W, TRUE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_V, FALSE);
	lfx_session_hold_key(GRL_KEY_W, FALSE);
	g_assert_false(lfx_session_in_vehicle(loaded));
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "no vehicle nearby");
	lfx_session_get_feet(loaded, &x1, &y, &z1);
	g_assert_cmpfloat((x1 - x) * (x1 - x) + (z1 - z) * (z1 - z), <, 1.0f);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);

	path = g_build_filename(g_get_tmp_dir(), "librefaction-key-save.txt", NULL);
	remove(path);
	lfx_session_set_save_path(loaded, path);
	lfx_session_hold_key(GRL_KEY_F5, TRUE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_F5, FALSE);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "saved");
	g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");

	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_level_add_trigger(
		lfx_session_get_level(loaded),
		x,
		y + 0.9f,
		z,
		2.0f,
		TRUE,
		FALSE,
		TRUE,
		FALSE
	);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_E, TRUE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_E, FALSE);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "next level");
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(lfx_session_get_shell(menu)))),
		==,
		"L1S2.rfl"
	);

	/* Reuse the path retained by F5 after the level transition. */
	lfx_session_hold_key(GRL_KEY_F9, TRUE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	lfx_session_hold_key(GRL_KEY_F9, FALSE);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "loaded");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
	lfx_session_get_feet(loaded, &x, &y, &z);
	g_assert_cmpfloat_with_epsilon(x, x1, 0.001f);
	g_assert_cmpfloat_with_epsilon(z, z1, 0.001f);
	remove(path);
}

static void
test_training_actions(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat start_z;
	gboolean door_closed;
	gint ammo;
	gint i;

	file = build_room();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	lfx_session_get_feet(session, &x, &y, &start_z);
	for (i = 0; i < 20; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(z, >, start_z + 0.5f);

	/*
	 * The door starts closed.  Use outside its volume does not open
	 * it.  Use inside the volume does.
	 */
	lfx_level_add_trigger(level, x, y + 0.9f, z + 8.0f, 2.0f, TRUE, FALSE, FALSE, TRUE);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "no exit");
	g_assert_false(lfx_level_door_is_open(level, 0));
	lfx_level_add_trigger(level, x, y + 0.9f, z, 2.0f, TRUE, FALSE, FALSE, TRUE);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_true(lfx_level_door_is_open(level, 1));
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "door open");
	(void)door_closed;

	lfx_level_add_hostile(level, 0.0f, 0.0f, 0.0f, 50.0f);
	lfx_session_get_feet(session, &x, &y, &z);
	/* The far wall at Z=6 shields an actor beyond the room. Move the
	 * target back inside before testing the unobstructed shot. */
	lfx_level_place_hostile(level, 0, x, y, 7.0f);
	ammo = lfx_session_get_ammo(session);
	g_assert_false(lfx_session_fire(session));
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), ==, 50.0f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo - 1);
	lfx_level_place_hostile(level, 0, x, y, (z + 6.0f) * 0.5f);
	ammo = lfx_session_get_ammo(session);
	g_assert_cmpuint(lfx_session_get_n_hostiles(session), >=, 1);
	lfx_session_tick(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "hostile hit");
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), <, 50.0f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo - 1);

	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, TRUE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "blast");
	g_assert_cmpuint(
		lfx_level_get_n_triangles(lfx_session_get_level(session)),
		>,
		10
	);
}

/* Check the edges of the body independently of session aim assist. */
static void
test_body_and_pickups(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	gfloat x, y, z;
	guint index;
	gint ammo;

	g_assert_true(lfx_session_prepare(session, NULL));
	lfx_session_get_feet(session, &x, &y, &z);
	lfx_level_add_hostile(level, x, y, z + 5, 50);
	g_assert_true(lfx_level_nearest_hostile(level, x, y + 0.05f, z, 0, 0, 1, 4.8f, &index));
	g_assert_false(lfx_level_nearest_hostile(level, x, y + 1, z, 0, 0, 1, 4, NULL));
	g_assert_false(lfx_level_nearest_hostile(level, x + 0.6f, y + 1, z, 0, 0, 1, 6, NULL));
	g_assert_true(lfx_level_nearest_hostile(level, x, y + 3, z + 5, 0, -1, 0, 2, NULL));
	lfx_level_damage_hostile(level, index, 100);

	/* A kit at full health must neither vanish nor mask a nearby box. */
	ammo = lfx_session_get_ammo(session);
	lfx_level_add_item(level, "Medical Kit", x, y + 0.9f, z, 25);
	lfx_level_add_item(level, "ammo", x, y + 0.9f, z + 0.1f, 5);
	lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 0.016f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo + 5);
	lfx_session_set_health(session, 50);
	lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 0.016f);
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 75);
	lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 0.016f);
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 75);
	lfx_level_add_item(level, "Suit Repair", x, y + 0.9f, z, 25);
	lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 0.016f);
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 75);
	lfx_session_damage(session, 10);
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 70);
	{
		g_autofree gchar *save = lfx_session_save(session, "room");
		g_autoptr(LfxSession) restored = lfx_session_new(level);

		g_assert_true(lfx_session_load_save(restored, save, NULL, NULL));
		lfx_session_damage(restored, 50);
		g_assert_cmpfloat(lfx_session_get_health(restored), ==, 40);
	}
}

static void
test_fight_to_death(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gint ammo;
	gint i;
	gfloat x;
	gfloat y;
	gfloat z;

	file = build_room();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 100.0f);
	g_assert_false(lfx_session_is_dead(session));
	ammo = lfx_session_get_ammo(session);
	g_assert_cmpint(ammo, >, 0);

	/*
	 * The fixture has no entity section.  The install test below is
	 * the one that damages a character the loader stored.
	 */
	lfx_level_add_hostile(level, 3.0f, 0.0f, 5.0f, 100.0f);
	g_assert_cmpuint(lfx_session_get_n_hostiles(session), >=, 1);
	lfx_session_tick(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "hostile hit");
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), <, 100.0f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo - 1);
	for (i = 0; i < 8 && lfx_session_hostile_life(session, 0) > 0.0f; i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), ==, 0.0f);

	/*
	 * The same tick that steps hostiles is what kills the player.
	 * A planted guard inside melee range deals the damage.  Calling
	 * lfx_session_damage here would stay green if that path died.
	 */
	lfx_session_get_feet(session, &x, &y, &z);
	lfx_level_add_hostile(level, x, y, z, 40.0f);
	for (i = 0; i < 480 && !lfx_session_is_dead(session); i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_true(lfx_session_is_dead(session));
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 0.0f);

	ammo = lfx_session_get_ammo(session);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, TRUE, FALSE, 1.0f / 60.0f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo);
}

/*
 * Opens L1S1 from the detected install.  The shot changes a character
 * the entity section stored, not a health value the test planted.
 */
static void
test_loaded_fight(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	gfloat life;
	gfloat fx;
	gfloat fy;
	gfloat fz;
	guint shots;
	gint ammo;
	gint i;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	g_assert_cmpuint(lfx_level_get_n_hostiles(level), >=, 2);
	g_assert_cmpfloat(lfx_level_hostile_life(level, 0), ==, 50.0f);

	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_look(session, 0.0f, 0.0f);
	lfx_session_get_feet(session, &fx, &fy, &fz);
	life = lfx_session_hostile_life(session, 0);
	g_assert_cmpfloat(life, ==, 50.0f);
	/*
	 * The first stored guard is the one the file placed.  Move that
	 * same record two metres ahead so the standing shot can reach it.
	 */
	lfx_level_place_hostile(level, 0, fx, fy, fz + 2.0f);
	g_assert_false(lfx_session_fire(session));
	lfx_level_add_item(level, "Handgun", fx, fy + 0.9f, fz, 16);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	ammo = lfx_session_get_ammo(session);
	lfx_session_tick(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "hostile hit");
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), <, life);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo - 1);
	shots = 0;
	while (lfx_session_hostile_life(session, 0) > 0.0f && shots < 40) {
		lfx_session_tick(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		shots++;
	}
	g_assert_cmpfloat(lfx_session_hostile_life(session, 0), ==, 0.0f);

	/*
	 * Place the same stored record on the player.  The tick's melee
	 * is what drops health to zero.
	 */
	lfx_session_get_feet(session, &fx, &fy, &fz);
	lfx_level_add_hostile(level, fx, fy, fz, 40.0f);
	for (i = 0; i < 480 && !lfx_session_is_dead(session); i++) {
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_true(lfx_session_is_dead(session));
	ammo = lfx_session_get_ammo(session);
	lfx_session_tick(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, ammo);
}

/* Standing short of a shutter, no movement or collision latch. The
 * first use must clear both the ray and the controller's path. */
static void
test_stationary_use(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint i;
	gfloat x;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("no Red Faction install");
		return;
	}
	/* This shutter's switch is offset from the corridor, so its
	 * broad face is in reach while the trigger centre is not. */
	level = lfx_level_load_named(install, "L3S1.rfl", NULL);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, NULL));
	lfx_session_set_feet(session, -34.5f, -3.99f, -21.75f);
	g_assert_false(lfx_level_trigger_at(level, -34.5f, -3.09f, -21.75f, FALSE, &i));
	g_assert_true(lfx_level_door_in_front(level, -34.5f, -2.79f, -21.75f, 1, 0, 0, &i));
	lfx_session_set_look(session, -G_PI_2, 0);
	lfx_session_tick(session, 0, FALSE, TRUE, FALSE, FALSE, 1.0f / 60);
	g_assert_false(lfx_level_door_is_open(level, i));
	lfx_session_set_look(session, G_PI_2, 0);
	lfx_session_tick(session, 0, FALSE, TRUE, FALSE, FALSE, 1.0f / 60);
	g_assert_true(lfx_level_door_is_open(level, i));
	g_assert_false(lfx_level_raycast(level, -34.5f, -2.79f, -21.75f, 1, 0, 0, 4, NULL, NULL, NULL, NULL));
	for (i = 0; i < 60; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	}
	lfx_session_get_feet(session, &x, NULL, NULL);
	g_assert_cmpfloat(x, >, -31);
}

/* Check the installed actors and collect both parts of the opening drop. */
static void
test_guard_drops(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint i, checked = 0;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("no Red Faction install");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, NULL));
	for (i = 0; i < lfx_level_get_n_hostiles(level); i++) {
		gint uid = lfx_level_hostile_uid(level, i);
		guint first = lfx_level_get_n_items(level);
		gboolean ammo = uid == 8324 || uid == 8326;

		if (!ammo && uid != 8462 && uid != 9377) {
			continue;
		}
		/* Repeat damage to ensure a corpse cannot dispense more loot. */
		lfx_level_damage_hostile(level, i, 10000);
		lfx_level_damage_hostile(level, i, 10000);
		g_assert_cmpuint(lfx_level_get_n_items(level), ==, first + 2);
		g_assert_cmpstr(lfx_level_item_kind(level, first), ==,
			ammo ? "12mm_ammo" : uid == 8462 ? "Medical Kit" : "Suit Repair");
		g_assert_cmpint(lfx_level_item_count(level, first), ==, ammo ? 32 : 25);
		g_assert_cmpstr(lfx_level_item_weapon(level, first + 1), ==, "12mm handgun");
		g_assert_cmpint(lfx_level_item_count(level, first + 1), ==, 16);
		if (uid == 8324) {
			gfloat x, y, z;
			g_autofree gchar *save = NULL;
			guint tick;

			lfx_level_hostile_position(level, i, &x, &y, &z);
			lfx_session_set_feet(session, x, y, z);
			for (tick = 0; tick < 2; tick++) {
				lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
			}
			save = lfx_session_save(session, "L1S1.rfl");
			g_assert_cmpstr(lfx_session_get_weapon(session), ==, "12mm handgun");
			g_assert_nonnull(strstr(save, "\nammo 16\nreserve 32\n"));
			/* A duplicate feeds the reserve without refilling the
			 * magazine. Excess rounds stop at the single-player cap. */
			(void)lfx_session_fire(session);
			lfx_level_add_item(level, "Handgun", x, y + 0.9f, z, 16);
			lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
			g_free(save);
			save = lfx_session_save(session, "L1S1.rfl");
			g_assert_nonnull(strstr(save, "\nammo 15\nreserve 48\n"));
			lfx_level_add_item(level, "12mm_ammo", x, y + 0.9f, z, 100);
			lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
			g_free(save);
			save = lfx_session_save(session, "L1S1.rfl");
			g_assert_nonnull(strstr(save, "\nammo 15\nreserve 125\n"));
			first = lfx_level_add_item(level, "12mm_ammo", x, y + 0.9f, z, 32);
			lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
			g_assert_true(lfx_level_take_item(level, first));
			/* The SMG has a 30-round single-player clip and shares
			 * pistol reserves. Its default 32 rounds leave two spare. */
			lfx_level_add_item(level, "Machine Pistol", x, y + 0.9f, z, 32);
			lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
			g_free(save);
			save = lfx_session_save(session, "L1S1.rfl");
			g_assert_nonnull(strstr(save, "\nammo 30\nreserve 127\n"));
			g_assert_true(lfx_session_load_save(session, save, NULL, NULL));
			lfx_session_hold_key(GRL_KEY_ONE, TRUE);
			lfx_session_frame_loaded(session, 1.0f / 60);
			lfx_session_hold_key(GRL_KEY_ONE, FALSE);
			g_free(save);
			save = lfx_session_save(session, "L1S1.rfl");
			g_assert_nonnull(strstr(save, "\nammo 15\nreserve 127\n"));
		}
		checked++;
	}
	g_assert_cmpuint(checked, ==, 4);
	/* Near capacity, a repair must not change life or spare ammo. */
	{
		gfloat x, y, z;
		g_autofree gchar *save = NULL;

		lfx_session_get_feet(session, &x, &y, &z);
		lfx_session_set_health(session, 90);
		lfx_level_add_item(level, "Suit Repair", x, y + 0.9f, z, 25);
		lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		g_assert_cmpfloat(lfx_session_get_health(session), ==, 90);
		lfx_level_add_item(level, "First Aid Kit", x, y + 0.9f, z, 25);
		lfx_session_tick(session, 0, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		g_assert_cmpfloat(lfx_session_get_health(session), ==, 100);
		save = lfx_session_save(session, "L1S1.rfl");
		g_assert_nonnull(strstr(save, "\nammo 15\nreserve 127\narmor 25.00\n"));
	}
}

/* Exercise pickups, When_Dead transitions and the last console through
 * the same tick the window calls. */
static void
test_pickup_and_credits(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxSession) menu = NULL;
	g_autoptr(GError) error = NULL;
	LfxSession *loaded;
	LfxLevel *level;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat health;
	gint ammo;
	gint shots;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	menu = lfx_session_new_menu(install);
	g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 0, &error));
	g_assert_no_error(error);
	loaded = lfx_shell_session(lfx_session_get_shell(menu));
	level = lfx_session_get_level(loaded);
	g_assert_cmpuint(lfx_level_get_n_items(level), >=, 1);
	lfx_session_set_look(loaded, 0.0f, 0.0f);
	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_session_set_health(loaded, 40.0f);
	lfx_level_add_item(level, "Medical Kit", x, y + 0.9f, z, 25);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "healed");
	g_assert_cmpfloat(lfx_session_get_health(loaded), >=, 65.0f);
	health = lfx_session_get_health(loaded);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpfloat(lfx_session_get_health(loaded), ==, health);

	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "");
	/* An empty inventory survives a save into a separate session. */
	{
		g_autofree gchar *empty = lfx_session_save(loaded, "L1S1.rfl");
		g_autoptr(LfxSession) restored = lfx_session_new(level);

		g_assert_true(lfx_session_load_save(restored, empty, NULL, &error));
		g_assert_no_error(error);
		g_assert_cmpstr(lfx_session_get_weapon(restored), ==, "");
		g_assert_false(lfx_session_fire(restored));
		g_assert_false(lfx_session_blast(restored));
		g_assert_cmpint(lfx_session_get_ammo(restored), ==, 0);
	}
	lfx_level_add_item(level, "Assault Rifle", x, y + 0.9f, z, 10);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	lfx_level_add_item(level, "Shotgun", x, y + 0.9f, z, 8);
	ammo = lfx_session_get_ammo(loaded);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Shotgun");
	g_assert_cmpint(ammo, ==, 10);
	g_assert_cmpint(lfx_session_get_ammo(loaded), ==, 8);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "pickup");

	/* A box of ammunition cannot become the held weapon. */
	lfx_level_add_item(level, "10gauge_ammo", x, y + 0.9f, z, 4);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Shotgun");
	g_assert_cmpint(lfx_session_get_ammo(loaded), ==, 8);
	{
		g_autofree gchar *save = lfx_session_save(loaded, "L1S1.rfl");

		g_assert_nonnull(strstr(save, "\nammo 8\nreserve 4\n"));
	}

	/* Switch back without spending a reload. Holding Q cycles once.
	 * A held shotgun trigger also consumes only one round. */
	lfx_session_hold_key(GRL_KEY_ONE, TRUE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_ONE, FALSE);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Assault Rifle");
	lfx_session_hold_key(GRL_KEY_Q, TRUE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_Q, FALSE);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Shotgun");
	ammo = lfx_session_get_ammo(loaded);
	lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, TRUE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, FALSE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	g_assert_cmpint(lfx_session_get_ammo(loaded), ==, ammo - 1);

	/* A melee swing cannot consume a cartridge. */
	lfx_level_add_item(level, "Riot Stick", x, y + 0.9f, z, 1);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Riot Stick");
	ammo = lfx_session_get_ammo(loaded);
	lfx_session_fire(loaded);
	g_assert_cmpint(lfx_session_get_ammo(loaded), ==, ammo);
	lfx_session_hold_key(GRL_KEY_ONE, TRUE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_ONE, FALSE);
	lfx_level_add_item(level, "Riot Stick", x, y + 0.9f, z, 1);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Assault Rifle");
	g_assert_cmpint(lfx_session_get_ammo(loaded), ==, 10);

	lfx_level_add_item(level, "Remote Charges", x, y + 0.9f, z, 3);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Remote Charges");
	g_assert_cmpint(lfx_session_get_rockets(loaded), >=, 3);

	/*
	 * A corpse already in the file must not skip the map.  A shot
	 * that kills a planted character does, through When_Dead.
	 */
	g_assert_cmpstr(lfx_level_get_file_name(level), ==, "L1S1.rfl");
	lfx_level_add_event(level, "When_Dead", "guard", "", 0.0f, 0.0f, 0.0f, -1);
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
	lfx_session_set_look(loaded, 0.0f, 0.0f);
	lfx_session_get_feet(loaded, &x, &y, &z);
	lfx_level_add_hostile(lfx_session_get_level(loaded), x, y, z + 2.0f, 15.0f);
	{
		gchar *held;

		held = g_strdup("Assault Rifle");
		/* A duplicate rifle adds reserve without changing weapons. */
		lfx_level_add_item(lfx_session_get_level(loaded), held, x, y + 0.9f, z, 10);
		g_free(held);
	}
	lfx_session_tick(loaded, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Remote Charges");
	lfx_session_hold_key(GRL_KEY_ONE, TRUE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_ONE, FALSE);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Assault Rifle");
	shots = 0;
	while (g_strcmp0(lfx_session_get_shot(loaded), "next level") != 0 && shots < 8) {
		lfx_session_tick(loaded, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		shots++;
	}
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S2.rfl");
	/* Entering the next map readies the rifle, but keeps the last pickup. */
	lfx_session_hold_key(GRL_KEY_Q, TRUE);
	lfx_session_frame_loaded(menu, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_Q, FALSE);
	g_assert_cmpstr(lfx_session_get_weapon(loaded), ==, "Remote Charges");

	/* Use only finishes the campaign inside the final console volume. */
	{
		g_autoptr(LfxLevel) last = NULL;
		g_autoptr(LfxSession) end = NULL;
		const gchar *last_name;

		last_name = "L20S3.rfl";
		last = lfx_level_load_named(install, last_name, &error);
		g_assert_no_error(error);
		g_assert_cmpuint(lfx_level_get_n_events(last), >=, 1);
		g_assert_cmpstr(lfx_level_event_kind(last, 0), ==, "Defuse_Nuke");
		end = lfx_session_new(last);
		lfx_session_set_install(end, install);
		g_assert_true(lfx_session_prepare(end, &error));
		g_assert_no_error(error);
		lfx_session_tick(end, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
		g_assert_false(lfx_session_credits_done(end));
		lfx_session_set_look(end, -0.2f, 0.0f);
		for (shots = 0; shots < 90; shots++) {
			gfloat px;
			gfloat py;
			gfloat pz;

			lfx_session_get_feet(end, &px, &py, &pz);
			if (lfx_level_trigger_at(last, px, py + 0.9f, pz, FALSE, NULL)) {
				break;
			}
			lfx_session_tick(end, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		}
		lfx_session_tick(end, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
		g_assert_cmpstr(lfx_session_get_shot(end), ==, "credits");
		g_assert_true(lfx_session_credits_done(end));
		g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(end)), ==, last_name);
	}
}

/* A reload takes simulation time and draws only from the saved reserve. */
static void
test_rifle_reload(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *blob = NULL;
	guint i;

	file = build_room();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_wish(session, LFX_MOVE_RELOAD, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE);
	lfx_session_frame_loaded(session, 1.0f / 60.0f);
	g_assert_false(lfx_session_fire(session));
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 30);
	/* A save halfway through reloading must retain the remaining wait. */
	for (i = 0; i < 40; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60);
	}
	{
		g_autofree gchar *pending = lfx_session_save(session, "room");

		g_assert_true(lfx_session_load_save(session, pending, NULL, &error));
		g_assert_false(lfx_session_fire(session));
		g_assert_false(lfx_session_load_save(session, "lfx-save 1\nlevel room\nfeet 0 0 0\n"
			"health 1\nammo 0\nactions 0 nan 0 0 0 0\n", NULL, &error));
		g_assert_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA);
		g_clear_error(&error);
		g_assert_false(lfx_session_load_save(session, "lfx-save 1\nlevel room\nfeet 0 0 0\n"
			"health 1\nammo 0\ntransition 99999 -1 1\n", NULL, &error));
		g_assert_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA);
		g_clear_error(&error);
		g_assert_cmpint(lfx_session_get_ammo(session), ==, 30);
	}
	for (i = 0; i < 42; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60.0f);
	}
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 42);
	/* Repeated wishes must observe the same ten-round-per-second
	 * cadence as a held mouse button, even without a desktop. */
	for (i = 0; i < 60; i++) {
		lfx_session_set_wish(session, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE, FALSE, FALSE);
		lfx_session_frame_loaded(session, 1.0f / 60);
	}
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 32);
	lfx_session_frame_loaded(session, 1.0f / 60);
	blob = lfx_session_save(session, "room");
	g_assert_nonnull(strstr(blob, "reserve 188\n"));
	g_assert_true(lfx_session_load_save(session, "lfx-save 1\nlevel room\nfeet 0 0 0\nhealth 100\nammo 0\nreserve 3\n", NULL, &error));
	/* A truncated checkpoint must leave the current session intact. */
	g_assert_false(lfx_session_load_save(session, "lfx-save 1\nlevel room\nfeet 0 0 0\nhealth 1\nammo 10\nreserve 3\nstate (", NULL, &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	g_assert_cmpfloat(lfx_session_get_health(session), ==, 100);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 0);
	g_assert_no_error(error);
	for (i = 0; i < 180; i++) {
		lfx_session_tick(session, LFX_MOVE_RELOAD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 3);
	/* A held mouse button repeats without another input edge. */
	lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, TRUE);
	for (i = 0; i < 10; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60.0f);
	}
	lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, FALSE);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 1);
	/* Drive alternate fire through the same edge latch as the window.
	 * A held button must not remove the suppressor after the clip. */
	{
		g_autofree gchar *saved = NULL;
		g_autofree gchar *armed = NULL;
		g_autofree gchar *spent = NULL;

		g_assert_true(lfx_session_load_save(session, "lfx-save 1\nlevel room\nfeet 0 0 0\nhealth 100\nammo 2\nreserve 3\nstate (0.0, 0.0, 1, 1, 0, [b'12mm handgun', b'Remote Charges'], [], ([], [], [], []))", NULL, &error));
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_RIGHT, TRUE);
		for (i = 0; i < 150; i++) {
			/* Neither shooting nor reloading may overlap the handoff. */
			if (i == 10) {
				lfx_session_set_wish(session, LFX_MOVE_RELOAD, TRUE, FALSE, FALSE, FALSE, FALSE, FALSE);
				g_assert_false(lfx_session_blast(session));
			}
			lfx_session_frame_loaded(session, 1.0f / 60);
		}
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_RIGHT, FALSE);
		saved = lfx_session_save(session, "room");
		g_assert_nonnull(strstr(saved, "\nsuppressed 1\n"));
		g_assert_cmpint(lfx_session_get_ammo(session), ==, 2);
		lfx_session_hold_key(GRL_KEY_Q, TRUE);
		lfx_session_frame_loaded(session, 1.0f / 60);
		lfx_session_hold_key(GRL_KEY_Q, FALSE);
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, TRUE);
		lfx_session_frame_loaded(session, 1.0f / 60);
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, FALSE);
		g_assert_cmpint(lfx_session_get_rockets(session), ==, 0);
		g_assert_cmpint(lfx_session_get_ammo(session), ==, 0);
		armed = lfx_session_save(session, "room");
		g_assert_nonnull(strstr(armed, "\ncharge "));
		g_assert_true(lfx_session_load_save(session, armed, NULL, &error));
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_RIGHT, TRUE);
		lfx_session_frame_loaded(session, 1.0f / 60);
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_RIGHT, FALSE);
		spent = lfx_session_save(session, "room");
		g_assert_null(strstr(spent, "\ncharge "));
		g_assert_cmpfloat(lfx_session_get_health(session), <, 100);
	}
}

/* Alternate direction every quarter second on a flat floor. Verify
 * every step, including those following a long presentation frame. */
static void
test_sustained_walk(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	const gint rates[] = { 60, 144, 24, 12 };
	gfloat y, z, floor_y, previous;
	guint i;

	g_assert_true(lfx_session_prepare(session, NULL));
	lfx_session_set_look(session, 0, 0);
	for (i = 0; i < 120; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60);
	}
	lfx_session_set_feet(session, 3, 0, 3);
	lfx_session_frame_loaded(session, 1.0f / 60);
	lfx_session_get_feet(session, NULL, &floor_y, &previous);
	lfx_session_hold_key(GRL_KEY_W, TRUE);
	for (i = 0; i < 320; i++) {
		gint rate = rates[i % G_N_ELEMENTS(rates)];
		gint j;

		lfx_session_set_look(session, i % 2 ? G_PI : 0, 0);
		for (j = 0; j < rate / 4; j++) {
			lfx_session_frame_loaded(session, 1.0f / rate);
			lfx_session_get_feet(session, NULL, &y, &z);
			g_assert_cmpfloat_with_epsilon(y, floor_y, 0.002f);
			g_assert_cmpfloat_with_epsilon(z - previous, (i % 2 ? -4.5f : 4.5f) / rate, 0.001f);
			previous = z;
		}
	}
	lfx_session_hold_key(GRL_KEY_W, FALSE);
}

/* At yaw zero the right edge of the image is positive X. */
static void
test_camera_strafe(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, &error);
	g_autoptr(LfxSession) session = NULL;
	gfloat x, y, z, start_x, start_z;

	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &start_x, &y, &start_z);
	lfx_session_set_look(session, 0, 0);
	lfx_session_hold_key(GRL_KEY_A, TRUE);
	lfx_session_frame_loaded(session, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_A, FALSE);
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(x, <, start_x);
	g_assert_cmpfloat_with_epsilon(z, start_z, 0.001f);

	lfx_session_set_look(session, G_PI_2, 0);
	lfx_session_hold_key(GRL_KEY_D, TRUE);
	lfx_session_frame_loaded(session, 1.0f / 60);
	lfx_session_hold_key(GRL_KEY_D, FALSE);
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(z, <, start_z);
}

/* The vendored raylib automation ABI drives the same state graylib
 * polls. No window, uinput permissions or physical pad is required. */
enum {
	PAD_CONNECT = 9,
	PAD_DISCONNECT,
	PAD_UP,
	PAD_DOWN,
	PAD_AXIS
};

static void
pad_event(gint slot, guint type, gint control, gint value)
{
	AutomationEvent event = { 0 };

	event.type = type;
	event.params[0] = slot;
	event.params[1] = control;
	event.params[2] = value;
	PlayAutomationEvent(event);
}

/* Test all four slots, direction-preserving stick response, menu
 * thresholds, independent trigger axes and release on unplug. */
static void
test_pad_axes(void)
{
	LfxPad pad = { 0 };
	gint i;

	pad_event(0, PAD_CONNECT, 0, 0);
	for (i = 0; i < 4; i++) {
		pad_event(i, PAD_CONNECT, 0, 0);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_X, 3000);
		lfx_pad_poll(&pad);
		g_assert_cmpfloat(pad.side, ==, 0);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_X, 32767);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, -32768);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_RIGHT_Y, 16384);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_TRIGGER, 20000);
		lfx_pad_poll(&pad);
		g_assert_cmpuint(pad.slot, ==, i + 1);
		g_assert_cmpfloat_with_epsilon(pad.side, 0.7071f, 0.001f);
		g_assert_cmpfloat_with_epsilon(pad.forward, 0.7071f, 0.001f);
		g_assert_cmpfloat(pad.pitch, <, 0);
		g_assert_cmpint(pad.navigation, ==, -1);
		g_assert_true(LFX_PAD_PRESS(&pad, LEFT_TRIGGER_2));
		g_assert_false(LFX_PAD_HELD(&pad, RIGHT_TRIGGER_2));
		lfx_pad_poll(&pad);
		g_assert_cmpuint(pad.pressed, ==, 0);
		g_assert_cmpint(pad.navigation, ==, 0);
		pad_event(i, PAD_DISCONNECT, 0, 0);
		lfx_pad_poll(&pad);
		g_assert_cmpuint(pad.held, ==, 0);
		g_assert_cmpfloat(pad.forward, ==, 0);
		pad_event(i, PAD_CONNECT, 0, 0);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_X, 0);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, 0);
		pad_event(i, PAD_AXIS, GAMEPAD_AXIS_RIGHT_Y, 0);
	}
	for (i = 0; i < 4; i++) {
		pad_event(i, PAD_DISCONNECT, 0, 0);
	}
}

/* Exercise the controller through the gameplay frame, including held
 * fire, holster, crouch at rest and fractional walking speed. */
static void
test_pad_play(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	gfloat x, y, z, start_z, jump_y;
	guint i;

	g_assert_true(lfx_session_prepare(session, NULL));
	lfx_session_set_look(session, 0, 0);
	lfx_session_get_feet(session, &x, &y, &start_z);
	pad_event(2, PAD_CONNECT, 0, 0);
	pad_event(2, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, -16384);
	pad_event(2, PAD_AXIS, GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
	for (i = 0; i < 12; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat_with_epsilon(z - start_z, 0.3512f, 0.01f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 28);
	pad_event(2, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, 0);
	pad_event(2, PAD_AXIS, GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
	pad_event(2, PAD_DOWN, GAMEPAD_BUTTON_LEFT_TRIGGER_1, 0);
	pad_event(2, PAD_DOWN, GAMEPAD_BUTTON_LEFT_FACE_LEFT, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_cmpfloat_with_epsilon(lfx_session_eye_y(session), y + 0.9f, 0.01f);
	pad_event(2, PAD_UP, GAMEPAD_BUTTON_LEFT_TRIGGER_1, 0);
	pad_event(2, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_TRIGGER_2, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_cmpfloat_with_epsilon(lfx_session_eye_y(session), y + 1.6f, 0.01f);
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 28);
	pad_event(2, PAD_UP, GAMEPAD_BUTTON_LEFT_FACE_LEFT, 0);
	pad_event(2, PAD_UP, GAMEPAD_BUTTON_RIGHT_TRIGGER_2, 0);
	pad_event(2, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_TRIGGER_1, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	lfx_session_get_feet(session, &x, &jump_y, &z);
	g_assert_cmpfloat(jump_y, >, y);
	pad_event(2, PAD_UP, GAMEPAD_BUTTON_RIGHT_TRIGGER_1, 0);
	pad_event(2, PAD_DISCONNECT, 0, 0);
}

/* A right-stick turn must have the same result across frame rates.
 * Verify the direction with actual vehicle motion, then dismount. */
static void
test_pad_steering(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	gfloat x, y, z, start_x, start_z;
	gint rate, i;

	g_assert_true(lfx_session_prepare(session, NULL));
	pad_event(3, PAD_CONNECT, 0, 0);
	lfx_session_enter_vehicle(session);
	for (rate = 30; rate <= 120; rate *= 2) {
		lfx_session_set_look(session, 0, 0);
		pad_event(3, PAD_AXIS, GAMEPAD_AXIS_RIGHT_X, 32767);
		for (i = 0; i < rate / 2; i++) {
			lfx_session_frame_loaded(session, 1.0f / rate);
		}
		pad_event(3, PAD_AXIS, GAMEPAD_AXIS_RIGHT_X, 0);
		pad_event(3, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, -32768);
		lfx_session_get_feet(session, &start_x, &y, &start_z);
		lfx_session_frame_loaded(session, 0.05f);
		lfx_session_get_feet(session, &x, &y, &z);
		g_assert_cmpfloat_with_epsilon(x - start_x, 0.4f * sinf(1.8f), 0.001f);
		g_assert_cmpfloat_with_epsilon(z - start_z, 0.4f * cosf(1.8f), 0.001f);
		pad_event(3, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, 0);
	}
	/* Free-flight placement has no ground vehicle to dismount. Board
	 * a parked APC through the actual vehicle button instead. */
	g_assert_true(lfx_session_load_save(session,
		"lfx-save 1\nlevel room\nfeet 0 0 0\nhealth 100\nammo 0\nreserve 3\n"
		"vehicle apc 1 4294967295 100 100 20 0 0 0 0\n", NULL, NULL));
	g_assert_false(lfx_session_in_vehicle(session));
	pad_event(3, PAD_DOWN, GAMEPAD_BUTTON_MIDDLE_LEFT, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_true(lfx_session_in_vehicle(session));
	pad_event(3, PAD_UP, GAMEPAD_BUTTON_MIDDLE_LEFT, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	pad_event(3, PAD_DOWN, GAMEPAD_BUTTON_MIDDLE_LEFT, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_false(lfx_session_in_vehicle(session));
	pad_event(3, PAD_UP, GAMEPAD_BUTTON_MIDDLE_LEFT, 0);
	pad_event(3, PAD_DISCONNECT, 0, 0);
}

/* Both directions use the real inventory.
 * Holding alternate fire through the animation must not toggle twice. */
static void
test_pad_weapons(void)
{
	g_autoptr(GByteArray) file = build_room();
	g_autoptr(LfxLevel) level = lfx_level_load(file->data, file->len, NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	g_autofree gchar *blob = NULL;
	gfloat x, y, z;
	gint i;

	g_assert_true(lfx_session_prepare(session, NULL));
	pad_event(0, PAD_CONNECT, 0, 0);
	pad_event(0, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_UP, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	pad_event(0, PAD_UP, GAMEPAD_BUTTON_RIGHT_FACE_UP, 0);
	for (i = 0; i < 82; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60);
	}
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 42);
	lfx_session_get_feet(session, &x, &y, &z);
	lfx_level_add_item(level, "12mm handgun", x, y + 0.9f, z, 16);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_cmpstr(lfx_session_get_weapon(session), ==, "12mm handgun");
	pad_event(0, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_LEFT, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_cmpstr(lfx_session_get_weapon(session), ==, "Assault Rifle");
	pad_event(0, PAD_UP, GAMEPAD_BUTTON_RIGHT_FACE_LEFT, 0);
	pad_event(0, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, 0);
	lfx_session_frame_loaded(session, 1.0f / 60);
	g_assert_cmpstr(lfx_session_get_weapon(session), ==, "12mm handgun");
	pad_event(0, PAD_UP, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, 0);
	pad_event(0, PAD_AXIS, GAMEPAD_AXIS_LEFT_TRIGGER, 32767);
	for (i = 0; i < 150; i++) {
		lfx_session_frame_loaded(session, 1.0f / 60);
	}
	blob = lfx_session_save(session, "room");
	g_assert_nonnull(strstr(blob, "\nsuppressed 1\n"));
	pad_event(0, PAD_AXIS, GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
	pad_event(0, PAD_DISCONNECT, 0, 0);
}

/* A held confirm cannot also select the default difficulty. */
static void
test_pad_menu(void)
{
	g_autoptr(LfxShell) shell = g_object_new(LFX_TYPE_SHELL, NULL);

	pad_event(1, PAD_CONNECT, 0, 0);
	pad_event(1, PAD_DOWN, GAMEPAD_BUTTON_LEFT_FACE_DOWN, 0);
	lfx_shell_input(shell);
	lfx_shell_input(shell);
	g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 1);
	pad_event(1, PAD_UP, GAMEPAD_BUTTON_LEFT_FACE_DOWN, 0);
	pad_event(1, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, -32768);
	lfx_shell_input(shell);
	g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 0);
	pad_event(1, PAD_AXIS, GAMEPAD_AXIS_LEFT_Y, 0);
	pad_event(1, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_DOWN, 0);
	lfx_shell_input(shell);
	lfx_shell_input(shell);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_DIFFICULTY);
	g_assert_false(lfx_shell_has_pending_start(shell));
	pad_event(1, PAD_UP, GAMEPAD_BUTTON_RIGHT_FACE_DOWN, 0);
	pad_event(1, PAD_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_UP, 0);
	lfx_shell_input(shell);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_MENU);
	pad_event(1, PAD_UP, GAMEPAD_BUTTON_RIGHT_FACE_UP, 0);
	pad_event(1, PAD_DISCONNECT, 0, 0);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/pad/axes", test_pad_axes);
	g_test_add_func("/pad/play", test_pad_play);
	g_test_add_func("/pad/weapons", test_pad_weapons);
	g_test_add_func("/pad/steering", test_pad_steering);
	g_test_add_func("/pad/menu", test_pad_menu);
	g_test_add_func("/play/camera-strafe", test_camera_strafe);
	g_test_add_func("/play/sustained-walk", test_sustained_walk);
	g_test_add_func("/play/geomod-hole", test_geomod_hole);
	g_test_add_func("/play/sprint-slope", test_sprint_slope);
	g_test_add_func("/play/walk-and-hitscan", test_walk_and_hitscan);
	g_test_add_func("/play/fight-to-death", test_fight_to_death);
	g_test_add_func("/play/loaded-fight", test_loaded_fight);
	g_test_add_func("/play/training-actions", test_training_actions);
	g_test_add_func("/play/rifle-reload", test_rifle_reload);
	g_test_add_func("/play/save-and-vehicle", test_save_and_vehicle);
	g_test_add_func("/play/use-finishes-exit", test_use_finishes_exit);
	g_test_add_func("/play/hostile-kills", test_hostile_kills);
	g_test_add_func("/play/hostile-ranged-blocked", test_hostile_ranged_blocked);
	g_test_add_func("/play/jump-reach", test_jump_reach);
	g_test_add_func("/play/jump-clears-ledge", test_jump_clears_ledge);
	g_test_add_func("/play/open-edge", test_open_edge);
	g_test_add_func("/play/blast-support", test_blast_support);
	g_test_add_func("/play/hostile-routes-around", test_hostile_routes_around);
	g_test_add_func("/play/frame-wires-keys", test_frame_wires_keys);
	g_test_add_func("/play/keys-drive-frame", test_keys_drive_frame);
	g_test_add_func("/play/pickup-and-credits", test_pickup_and_credits);
	g_test_add_func("/play/guard-drops", test_guard_drops);
	g_test_add_func("/play/stationary-use", test_stationary_use);
	g_test_add_func("/play/body-and-pickups", test_body_and_pickups);
	return g_test_run();
}
