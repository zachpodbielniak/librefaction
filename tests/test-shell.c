/*
 * test-shell.c - the front menu starts a campaign and advances
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

static void
test_menu_starts_and_advances(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxShell) shell = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) names = NULL;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	g_assert_no_error(error);
	shell = lfx_shell_new(install);
	g_assert_cmpuint(lfx_shell_n_entries(shell), >=, 5);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_MENU);
	g_assert_true(lfx_shell_select(shell, 0, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_CAMPAIGN);
	names = lfx_campaign_level_names(install);
	g_assert_true(lfx_shell_advance(shell, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_CAMPAIGN);
	g_assert_cmpuint(names->len, >=, 2);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(shell))), ==, "L1S2.rfl");
}

static void
test_menu_moves_and_starts(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxShell) shell = NULL;
	g_autoptr(GError) error = NULL;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	shell = lfx_shell_new(install);
	g_assert_cmpstr(lfx_shell_entry_label(shell, 0), ==, "New Game");
	g_assert_cmpstr(lfx_shell_entry_label(shell, 1), ==, "Training");
	g_assert_cmpstr(lfx_shell_entry_label(shell, 2), ==, "Deathmatch");
	g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 0);
	lfx_shell_move_cursor(shell, 1);
	g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 1);
	g_assert_true(lfx_shell_activate(shell, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_TRAINING);
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(shell))),
		==,
		"train01.rfl"
	);

	lfx_shell_move_cursor(shell, 1);
	g_assert_true(lfx_shell_select(shell, 2, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_DEATHMATCH);
	g_assert_true(g_str_has_prefix(
		lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(shell))),
		"dm"
	));
	g_assert_nonnull(lfx_shell_server(shell));
	g_assert_true(g_str_has_prefix(lfx_server_get_map(lfx_shell_server(shell)), "dm"));
}

/*
 * The menu session has no level.  After New Game the run loop must
 * step the loaded campaign session.  Stepping the menu session would
 * leave the campaign feet where they started.
 */
static void
test_new_game_steps_loaded(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxSession) menu = NULL;
	g_autoptr(GError) error = NULL;
	LfxSession *stepped;
	LfxSession *loaded;
	gfloat x0;
	gfloat y0;
	gfloat z0;
	gfloat x1;
	gfloat y1;
	gfloat z1;
	const gchar *before;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	menu = lfx_session_new_menu(install);
	g_assert_null(lfx_session_get_level(menu));
	g_assert_null(lfx_session_step_loaded(
		menu,
		LFX_MOVE_FORWARD,
		FALSE,
		TRUE,
		TRUE,
		FALSE,
		FALSE,
		FALSE,
		1.0f / 60.0f
	));
	g_assert_true(lfx_shell_activate(lfx_session_get_shell(menu), &error));
	g_assert_no_error(error);
	loaded = lfx_shell_session(lfx_session_get_shell(menu));
	g_assert_nonnull(loaded);
	g_assert_true(loaded != menu);
	before = lfx_level_get_file_name(lfx_session_get_level(loaded));
	g_assert_cmpstr(before, ==, "L1S1.rfl");
	lfx_session_set_look(loaded, 0.0f, 0.0f);
	lfx_session_get_feet(loaded, &x0, &y0, &z0);
	{
		gint i;

		stepped = NULL;
		for (i = 0; i < 30; i++) {
			lfx_session_set_wish(
				menu,
				LFX_MOVE_FORWARD,
				FALSE,
				i == 0,
				FALSE,
				FALSE,
				FALSE,
				FALSE
			);
			stepped = lfx_session_frame_loaded(menu, 1.0f / 60.0f);
		}
	}
	g_assert_true(stepped == loaded);
	lfx_session_get_feet(loaded, &x1, &y1, &z1);
	g_assert_cmpfloat(fabsf(x1 - x0) + fabsf(z1 - z0), >, 0.5f);
	/*
	 * Use on the first step must not skip the campaign file.  The
	 * start room is not an exit volume.
	 */
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, before);
	g_assert_cmpstr(lfx_session_get_shot(loaded), !=, "next level");
	g_assert_null(lfx_session_get_level(menu));
}

/*
 * E at the start does not advance the shell.  E inside an exit volume
 * does, through the frame the run loop calls.  lfx_shell_advance is
 * not the path under test.
 */
static void
test_use_advances_shell(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxSession) menu = NULL;
	g_autoptr(GError) error = NULL;
	LfxSession *loaded;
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
	menu = lfx_session_new_menu(install);
	g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 0, &error));
	g_assert_no_error(error);
	loaded = lfx_shell_session(lfx_session_get_shell(menu));
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");

	lfx_session_set_wish(menu, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, FALSE, FALSE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(loaded)), ==, "L1S1.rfl");
	/*
	 * A held use is one edge.  Release it before the exit press or
	 * the latch swallows the second E.
	 */
	lfx_session_set_wish(menu, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);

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
	lfx_session_set_wish(menu, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, FALSE, FALSE);
	g_assert_true(lfx_session_frame_loaded(menu, 1.0f / 60.0f) == loaded);
	g_assert_cmpstr(lfx_session_get_shot(loaded), ==, "next level");
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(lfx_session_get_shell(menu)))),
		==,
		"L1S2.rfl"
	);
}

/*
 * Deathmatch from the menu hosts.  A second client scores only when
 * the host's stored positions are inside the hit radius.
 */
static void
test_menu_hosts_deathmatch(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxSession) menu = NULL;
	g_autoptr(LfxClient) other = NULL;
	g_autoptr(GError) error = NULL;
	LfxServer *server;
	LfxClient *local;
	gint before;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	menu = lfx_session_new_menu(install);
	g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 2, &error));
	g_assert_no_error(error);
	server = lfx_shell_server(lfx_session_get_shell(menu));
	g_assert_nonnull(server);
	local = lfx_shell_local(lfx_session_get_shell(menu));
	g_assert_nonnull(local);
	g_assert_true(local == lfx_server_get_local(server));
	other = lfx_client_join(server, "blue", &error);
	g_assert_no_error(error);
	before = lfx_server_get_score(server, 0);
	g_assert_false(lfx_client_kill(local, other));
	g_assert_cmpint(lfx_server_get_score(server, 0), ==, before);
	lfx_client_set_position(other, 1.0f, 0.0f, 0.0f);
	lfx_client_set_position(local, 1.4f, 0.0f, 0.0f);
	g_assert_true(lfx_client_kill(local, other));
	g_assert_cmpint(lfx_server_get_score(server, 0), ==, before + 1);
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/shell/menu-starts-and-advances", test_menu_starts_and_advances);
	g_test_add_func("/shell/menu-moves-and-starts", test_menu_moves_and_starts);
	g_test_add_func("/shell/new-game-steps-loaded", test_new_game_steps_loaded);
	g_test_add_func("/shell/use-advances-shell", test_use_advances_shell);
	g_test_add_func("/shell/menu-hosts-deathmatch", test_menu_hosts_deathmatch);
	return g_test_run();
}
