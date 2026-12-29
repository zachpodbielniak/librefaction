/*
 * test-net.c - own-protocol deathmatch and capture-the-flag
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Two in-process clients.  No window.  Maps come from the install.
 */

#include "librefaction.h"

static LfxInstall *
open_install(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(GError) error = NULL;
	LfxInstall *install;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	g_assert_no_error(error);
	return install;
}

static void
test_deathmatch_kill(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxServer) server = NULL;
	g_autoptr(LfxClient) a = NULL;
	g_autoptr(LfxClient) b = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *map = NULL;
	gint before;

	install = open_install();
	map = lfx_campaign_deathmatch_name(install);
	g_assert_nonnull(map);
	server = lfx_server_new(install);
	g_assert_true(lfx_server_host(server, map, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(lfx_server_get_map(server), ==, map);
	a = lfx_client_join(server, "red", &error);
	b = lfx_client_join(server, "blue", &error);
	g_assert_no_error(error);
	g_assert_nonnull(a);
	g_assert_nonnull(b);
	before = lfx_server_get_score(server, 0);
	g_assert_false(lfx_client_kill(a, b));
	g_assert_cmpint(lfx_server_get_score(server, 0), ==, before);
	lfx_client_set_position(b, 0.0f, 0.0f, 0.0f);
	lfx_client_set_position(a, 0.5f, 0.0f, 0.0f);
	g_assert_true(lfx_client_kill(a, b));
	g_assert_cmpint(lfx_server_get_score(server, 0), ==, before + 1);
	g_assert_false(lfx_client_capture_flag(a));
	g_assert_nonnull(lfx_server_get_session(server));
}

static void
test_ctf_capture(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxServer) server = NULL;
	g_autoptr(LfxClient) a = NULL;
	g_autoptr(LfxClient) b = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *map = NULL;
	gint before;

	install = open_install();
	map = lfx_campaign_ctf_name(install);
	g_assert_nonnull(map);
	server = lfx_server_new(install);
	g_assert_true(lfx_server_host(server, map, &error));
	g_assert_no_error(error);
	a = lfx_client_join(server, "red", &error);
	b = lfx_client_join(server, "blue", &error);
	g_assert_no_error(error);
	before = lfx_server_get_score(server, 1);
	g_assert_false(lfx_client_capture_flag(b));
	g_assert_cmpint(lfx_server_get_score(server, 1), ==, before);
	{
		gfloat x;
		gfloat y;
		gfloat z;

		lfx_session_get_feet(lfx_server_get_session(server), &x, &y, &z);
		lfx_client_set_position(b, x, y, z + 8.0f);
		g_assert_false(lfx_client_capture_flag(b));
		lfx_client_set_position(b, x, y, z);
		g_assert_true(lfx_client_capture_flag(b));
	}
	g_assert_cmpint(lfx_server_get_score(server, 1), ==, before + 1);
	lfx_client_set_position(a, 0.0f, 0.0f, 0.0f);
	lfx_client_set_position(b, 0.4f, 0.0f, 0.0f);
	g_assert_true(lfx_client_kill(a, b));
	g_assert_cmpint(lfx_server_get_score(server, 0), ==, 1);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/net/deathmatch-kill", test_deathmatch_kill);
	g_test_add_func("/net/ctf-capture", test_ctf_capture);
	return g_test_run();
}
