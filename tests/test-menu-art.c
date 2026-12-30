/*
 * test-menu-art.c - the front page is the install's menu art
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"
#include <raylib.h>

#include <string.h>

static void
test_front_art_and_modes(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxShell) shell = NULL;
	g_autoptr(GError) error = NULL;
	gchar *path;
	g_autoptr(LfxVpp) ui = NULL;
	gint index;
	const guint8 *pack_bytes;
	const guint8 *drawn;
	gsize pack_size;
	gsize drawn_size;
	g_autofree gchar *load = NULL;
	g_autofree gchar *multi = NULL;
	g_autofree gchar *quit = NULL;
	const gchar *names[] = {
		"mars_background.tga",
		"main_title.vbm",
		"button.tga",
		"button_selected.tga",
		NULL
	};
	guint i;

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	shell = lfx_shell_new(install);
	/* A tiled client can be much shorter than the requested monitor.
	 * Exercise actual pointer input at the centres of the first two rows. */
	{
		AutomationEvent pointer = { 0 };

		pointer.type = 7; /* raylib INPUT_MOUSE_POSITION */
		/* No InitWindow in a hermetic input test. */
		SetMouseScale(1, 1);
		lfx_shell_set_size(shell, 1920, 1080);
		pointer.params[0] = 1150;
		pointer.params[1] = 401;
		PlayAutomationEvent(pointer);
		lfx_shell_input(shell);
		g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 1);
		lfx_shell_set_size(shell, 1920, 800);
		lfx_shell_input(shell);
		g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 2);
		lfx_shell_set_size(shell, 1280, 720);
		pointer.params[0] = 790;
		pointer.params[1] = 268;
		PlayAutomationEvent(pointer);
		lfx_shell_input(shell);
		g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 1);
		pointer.params[1] = 176;
		PlayAutomationEvent(pointer);
		lfx_shell_input(shell);
		g_assert_cmpint(lfx_shell_get_cursor(shell), ==, 0);
	}
	path = lfx_install_pack_path(install, "ui.vpp");
	ui = lfx_vpp_open(path, &error);
	g_free(path);
	g_assert_no_error(error);
	for (i = 0; names[i] != NULL; i++) {
		index = lfx_vpp_find(ui, names[i]);
		g_assert_cmpint(index, >=, 0);
		pack_bytes = lfx_vpp_get_member(ui, index, &pack_size);
		drawn = lfx_shell_menu_art(shell, names[i], &drawn_size);
		g_assert_nonnull(drawn);
		g_assert_cmpuint(drawn_size, ==, pack_size);
		g_assert_cmpint(memcmp(drawn, pack_bytes, pack_size), ==, 0);
	}
	load = lfx_shell_menu_label(shell, 986);
	multi = lfx_shell_menu_label(shell, 845);
	quit = lfx_shell_menu_label(shell, 791);
	g_assert_cmpstr(load, ==, "Load Game");
	g_assert_cmpstr(multi, ==, "Multiplayer");
	g_assert_cmpstr(quit, ==, "Quit Red Faction");

	g_assert_true(lfx_shell_choose_front(shell, 0, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_DIFFICULTY);
	g_assert_cmpint(lfx_shell_get_sub_cursor(shell), ==, 1);
	g_assert_true(lfx_shell_choose_sub(shell, 1, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_CAMPAIGN);
	g_assert_cmpint(lfx_shell_get_difficulty(shell), ==, LFX_DIFFICULTY_MEDIUM);
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(shell))),
		==,
		"L1S1.rfl"
	);

	g_assert_true(lfx_shell_choose_front(shell, 3, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_MENU);
	g_assert_cmpint(lfx_shell_get_pending_mode(shell), ==, LFX_SHELL_TRAINING);
	g_assert_true(lfx_shell_select(shell, 1, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(lfx_shell_session(shell))),
		==,
		"train01.rfl"
	);

	g_assert_true(lfx_shell_choose_front(shell, 2, &error));
	g_assert_true(lfx_shell_choose_sub(shell, 0, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_DEATHMATCH);

	g_assert_true(lfx_shell_choose_front(shell, 2, &error));
	g_assert_true(lfx_shell_choose_sub(shell, 1, &error));
	g_assert_no_error(error);
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_CTF);

	g_assert_true(lfx_shell_choose_front(shell, 1, &error));
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_LOAD);
	g_assert_true(lfx_shell_choose_front(shell, 4, &error));
	g_assert_true(lfx_shell_wants_quit(shell));
	g_assert_cmpint(lfx_shell_get_mode(shell), ==, LFX_SHELL_MENU);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/menu/front-art-and-modes", test_front_art_and_modes);
	return g_test_run();
}
