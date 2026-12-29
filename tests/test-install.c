/*
 * test-install.c - locator against a fixture home
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

static void
touch(
	const gchar *dir,
	const gchar *name
){
	g_autofree gchar *path = NULL;

	path = g_build_filename(dir, name, NULL);
	g_assert_true(g_file_set_contents(path, "x", 1, NULL));
}

static void
test_explicit_and_steam(void)
{
	g_autofree gchar *home = NULL;
	g_autofree gchar *game = NULL;
	g_autofree gchar *steamapps = NULL;
	g_autofree gchar *manifest = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) listed = NULL;

	home = g_dir_make_tmp("lfx-home-XXXXXX", &error);
	g_assert_no_error(error);
	steamapps = g_build_filename(home, ".local/share/Steam/steamapps", NULL);
	game = g_build_filename(steamapps, "common/Red Faction", NULL);
	g_assert_cmpint(g_mkdir_with_parents(game, 0700), ==, 0);
	touch(game, "RF.exe");
	touch(game, "levels1.vpp");
	manifest = g_strdup_printf(
		"\"AppState\"\n{\n\t\"appid\"\t\t\"20530\"\n\t\"installdir\"\t\t\"Red Faction\"\n}\n"
	);
	{
		g_autofree gchar *acf = NULL;

		acf = g_build_filename(steamapps, "appmanifest_20530.acf", NULL);
		g_assert_true(g_file_set_contents(acf, manifest, -1, NULL));
	}

	locator = lfx_install_locator_new(home);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	g_assert_no_error(error);
	g_assert_nonnull(install);
	g_assert_cmpint(lfx_install_get_source(install), ==, LFX_INSTALL_SOURCE_STEAM);
	g_assert_true(g_str_has_suffix(lfx_install_get_path(install), "Red Faction"));

	lfx_install_locator_set_explicit(locator, "/no/such/game");
	g_clear_object(&install);
	g_clear_error(&error);
	install = lfx_install_locator_resolve(locator, &error);
	g_assert_null(install);
	g_assert_error(error, LFX_ERROR, LFX_ERROR_INSTALL_INCOMPLETE);

	g_clear_error(&error);
	lfx_install_locator_set_explicit(locator, NULL);
	listed = lfx_install_locator_list(locator);
	g_assert_cmpuint(listed->len, >=, 1);
}

static void
test_missing(void)
{
	g_autofree gchar *home = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxInstallLocator) locator = NULL;

	home = g_dir_make_tmp("lfx-empty-XXXXXX", &error);
	g_assert_no_error(error);
	locator = lfx_install_locator_new(home);
	g_assert_null(lfx_install_locator_resolve(locator, &error));
	g_assert_error(error, LFX_ERROR, LFX_ERROR_INSTALL_NOT_FOUND);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/install/steam-and-explicit", test_explicit_and_steam);
	g_test_add_func("/install/missing", test_missing);
	return g_test_run();
}
