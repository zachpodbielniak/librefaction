/*
 * test-level.c - a synthetic PC level, version 0xB4
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The fixture is one room, one quad, and a player start.  It is not a
 * copy of a shipping level.
 */

#include "librefaction.h"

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

static GByteArray *
build_level(void)
{
	GByteArray *file;
	GByteArray *geom;
	GByteArray *player;
	guint8 flags[8];

	file = g_byte_array_new();
	put_i32(file, (gint32)0xD4BADA55);
	put_i32(file, 0xB4);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 0);
	put_i32(file, 3);
	put_i32(file, 0);
	put_vstr(file, "Fixture");
	put_vstr(file, "");

	geom = g_byte_array_new();
	put_vstr(geom, "");
	put_i32(geom, 0);
	put_i32(geom, 1);
	put_vstr(geom, "floor.tga");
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
	put_i32(geom, 4);
	put_f32(geom, 0.0f); put_f32(geom, 0.0f); put_f32(geom, 0.0f);
	put_f32(geom, 4.0f); put_f32(geom, 0.0f); put_f32(geom, 0.0f);
	put_f32(geom, 4.0f); put_f32(geom, 0.0f); put_f32(geom, 4.0f);
	put_f32(geom, 0.0f); put_f32(geom, 0.0f); put_f32(geom, 4.0f);
	put_i32(geom, 1);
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
	{
		gint i;
		gint order[4] = { 0, 1, 2, 3 };

		for (i = 0; i < 4; i++) {
			put_i32(geom, order[i]);
			put_f32(geom, 0.0f);
			put_f32(geom, 0.0f);
		}
	}

	player = g_byte_array_new();
	put_f32(player, 1.0f);
	put_f32(player, 2.0f);
	put_f32(player, 3.0f);
	{
		gint i;

		for (i = 0; i < 9; i++) {
			put_f32(player, i == 4 ? 1.0f : 0.0f);
		}
	}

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
test_load(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(GError) error = NULL;
	gfloat x;
	gfloat y;
	gfloat z;

	file = build_level();
	level = lfx_level_load(file->data, file->len, &error);
	g_assert_no_error(error);
	g_assert_nonnull(level);
	g_assert_cmpstr(lfx_level_get_name(level), ==, "Fixture");
	g_assert_cmpuint(lfx_level_get_n_triangles(level), ==, 2);
	lfx_level_get_player_start(level, &x, &y, &z);
	g_assert_cmpfloat(x, ==, 1.0f);
	g_assert_cmpfloat(y, ==, 2.0f);
	g_assert_cmpfloat(z, ==, 3.0f);
}

static void
test_reject_version(void)
{
	g_autoptr(GByteArray) file = NULL;
	g_autoptr(GError) error = NULL;
	guint8 *raw;

	file = build_level();
	raw = file->data;
	raw[4] = 0xC8;
	raw[5] = 0;
	raw[6] = 0;
	raw[7] = 0;
	g_assert_null(lfx_level_load(file->data, file->len, &error));
	g_assert_error(error, LFX_ERROR, LFX_ERROR_UNSUPPORTED);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/level/synthetic", test_load);
	g_test_add_func("/level/reject-version", test_reject_version);
	return g_test_run();
}
