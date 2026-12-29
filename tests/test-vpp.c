/*
 * test-vpp.c - synthetic version-1 pack
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

#include <string.h>

static gchar *
write_pack(
	const gchar *dir,
	const gchar *member_name,
	const gchar *payload
){
	gchar *path;
	GByteArray *bytes;
	guint8 header[2048];
	guint8 entry[64];
	gsize payload_len;
	gsize pad;
	guint8 *zeros;
	guint32 size;

	path = g_build_filename(dir, "sample.vpp", NULL);
	payload_len = strlen(payload);
	memset(header, 0, sizeof(header));
	header[0] = 0xCE;
	header[1] = 0x0A;
	header[2] = 0x89;
	header[3] = 0x51;
	header[4] = 1;
	header[8] = 1;
	size = (guint32)(4096 + ((payload_len + 2047) & ~2047u));
	header[12] = (guint8)(size & 0xff);
	header[13] = (guint8)((size >> 8) & 0xff);
	header[14] = (guint8)((size >> 16) & 0xff);
	header[15] = (guint8)((size >> 24) & 0xff);

	memset(entry, 0, sizeof(entry));
	memcpy(entry, member_name, strlen(member_name));
	entry[60] = (guint8)(payload_len & 0xff);
	entry[61] = (guint8)((payload_len >> 8) & 0xff);

	bytes = g_byte_array_new();
	g_byte_array_append(bytes, header, sizeof(header));
	g_byte_array_append(bytes, entry, sizeof(entry));
	pad = 2048 - 64;
	zeros = g_malloc0(pad + 2048);
	g_byte_array_append(bytes, zeros, pad);
	g_byte_array_append(bytes, (const guint8 *)payload, payload_len);
	pad = (2048 - (payload_len % 2048)) % 2048;
	g_byte_array_append(bytes, zeros, pad);
	g_free(zeros);
	g_assert_cmpuint(bytes->len, ==, size);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes->data, bytes->len, NULL));
	g_byte_array_unref(bytes);
	return path;
}

static void
test_roundtrip(void)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(LfxVpp) pack = NULL;
	g_autoptr(GError) error = NULL;
	const guint8 *member;
	gsize size;

	dir = g_dir_make_tmp("lfx-vpp-XXXXXX", &error);
	g_assert_no_error(error);
	path = write_pack(dir, "hello.txt", "red-faction");
	pack = lfx_vpp_open(path, &error);
	g_assert_no_error(error);
	g_assert_nonnull(pack);
	g_assert_cmpint(lfx_vpp_get_n_files(pack), ==, 1);
	g_assert_cmpstr(lfx_vpp_get_name(pack, 0), ==, "hello.txt");
	g_assert_cmpint(lfx_vpp_find(pack, "HELLO.TXT"), ==, 0);
	member = lfx_vpp_get_member(pack, 0, &size);
	g_assert_cmpuint(size, ==, strlen("red-faction"));
	g_assert_cmpmem(member, size, "red-faction", size);
	g_assert_null(lfx_vpp_get_member(pack, 3, NULL));
}

static void
test_reject(void)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GError) error = NULL;
	gchar junk[16];

	dir = g_dir_make_tmp("lfx-vpp-bad-XXXXXX", &error);
	g_assert_no_error(error);
	path = g_build_filename(dir, "nope.vpp", NULL);
	memset(junk, 0, sizeof(junk));
	g_assert_true(g_file_set_contents(path, junk, sizeof(junk), NULL));
	g_assert_null(lfx_vpp_open(path, &error));
	g_assert_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/vpp/roundtrip", test_roundtrip);
	g_test_add_func("/vpp/reject", test_reject);
	return g_test_run();
}
