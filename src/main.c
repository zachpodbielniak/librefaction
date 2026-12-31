/*
 * main.c - librefaction command line
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Finds the original game, lists it, or opens one level in a window at
 * the current monitor size.
 */

#include "librefaction.h"
#include "play/lfx-window-private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static gboolean list_installs = FALSE;
static gchar *game_path = NULL;
static gchar *level_name = NULL;
static gint window_width = 0;
static gint window_height = 0;
static gint frame_cap = 0;
static gchar *screenshot_path = NULL;
static gboolean no_sound;
static gchar *control;
static gchar *brain;

static const gchar *license_text =
	"librefaction " LFX_VERSION_STRING "\n"
	"Copyright (C) 2026 Zach Podbielniak\n"
	"\n"
	"This program is free software: you can redistribute it and/or modify\n"
	"it under the terms of the GNU Affero General Public License as\n"
	"published by the Free Software Foundation, either version 3 of the\n"
	"License, or (at your option) any later version.\n"
	"\n"
	"You should have received a copy of the GNU Affero General Public License\n"
	"along with this program.  If not, see <https://www.gnu.org/licenses/>.\n";

static GOptionEntry entries[] = {
	{
		"list-installs", 'L', 0, G_OPTION_ARG_NONE, &list_installs,
		"Print every detected game directory and exit", NULL
	},
	{
		"game", 'g', 0, G_OPTION_ARG_FILENAME, &game_path,
		"Game directory (overrides autodetection; does not fall through)", "DIR"
	},
	{
		"level", 'l', 0, G_OPTION_ARG_STRING, &level_name,
		"Level file to load (omit to open the front menu)", "NAME"
	},
	{
		"width", 'w', 0, G_OPTION_ARG_INT, &window_width,
		"Window width (0 uses the current monitor)", "PX"
	},
	{
		"height", 'H', 0, G_OPTION_ARG_INT, &window_height,
		"Window height (0 uses the current monitor)", "PX"
	},
	{
		"frames", 'f', 0, G_OPTION_ARG_INT, &frame_cap,
		"Exit after N frames (0 runs until the window closes)", "N"
	},
	{
		"screenshot", 0, 0, G_OPTION_ARG_FILENAME, &screenshot_path,
		"Write a PNG of the first presented frame", "PATH"
	},
	{
		"license", 0, 0, G_OPTION_ARG_NONE, NULL,
		"Print the AGPLv3 license notice and exit", NULL
	},
	{ "no-sound", 0, 0, G_OPTION_ARG_NONE, &no_sound, "Skip audio initialization", NULL },
	{ "control", 0, 0, G_OPTION_ARG_FILENAME, &control, "Read playtest commands from file, FIFO or -", "PATH" },
	{ "brain", 0, 0, G_OPTION_ARG_STRING, &brain, "Bounded self-play: local, jev or ollama (requires --frames)", "PROVIDER" },
	{ NULL, 0, 0, 0, NULL, NULL, NULL }
};

static gint
print_installs(LfxInstallLocator *locator)
{
	g_autoptr(GPtrArray) installs = NULL;
	guint i;

	installs = lfx_install_locator_list(locator);
	if (installs->len == 0) {
		g_printerr("no Red Faction install found\n");
		return 1;
	}
	for (i = 0; i < installs->len; i++) {
		g_autofree gchar *line = NULL;

		line = lfx_install_describe(g_ptr_array_index(installs, i));
		g_print("%s\n", line);
	}
	return 0;
}

int
main(
	int    argc,
	char **argv
){
	g_autoptr(GOptionContext) context = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	gboolean want_license;

	want_license = FALSE;
	entries[7].arg_data = &want_license;
	context = g_option_context_new("- play Red Faction from your own install");
	g_option_context_add_main_entries(context, entries, NULL);
	g_option_context_set_summary(context,
		"librefaction reads the VPP packs of a Red Faction 1.20 install and "
		"opens the front menu in a native window.  Assets stay in the install.");
	g_option_context_set_description(context,
		"Examples:\n"
		"  librefaction --list-installs\n"
		"  librefaction\n"
		"  librefaction --level L1S1.rfl\n"
		"  librefaction --level L1S1.rfl --no-sound --brain local --frames 240\n"
		"  librefaction --level L1S1.rfl --no-sound --control - --screenshot frame.png\n"
		"  librefaction --game \"$HOME/Games/Red Faction\" --width 1920 --height 1080\n"
		"  LIBREFACTION_GAME=/path/to/Red\\ Faction librefaction --frames 3\n"
		"\n"
		"Steam (native and Flatpak), Lutris Wine prefixes and Heroic are scanned\n"
		"unless LIBREFACTION_NO_AUTODETECT is set.");
	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		g_printerr("%s\n", error->message);
		return 1;
	}
	if (want_license) {
		g_print("%s", license_text);
		return 0;
	}

	locator = lfx_install_locator_new(NULL);
	if (game_path != NULL) {
		lfx_install_locator_set_explicit(locator, game_path);
	}
	if (list_installs) {
		return print_installs(locator);
	}

	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_printerr("%s\n", error->message);
		return 1;
	}
	if (window_width > 0 && window_height > 0) {
		g_print("screen %dx%d\n", window_width, window_height);
	}
	if (level_name == NULL) {
		g_print("menu\n");
		session = lfx_session_new_menu(install);
	} else {
		level = lfx_level_load_named(install, level_name, &error);
		if (level == NULL) {
			g_printerr("%s\n", error->message);
			return 1;
		}
		g_print(
			"loaded %s (%u triangles)\n",
			lfx_level_get_name(level),
			lfx_level_get_n_triangles(level)
		);
		session = lfx_session_new(level);
	}
	lfx_session_set_size(session, window_width, window_height);
	lfx_session_set_frames(session, frame_cap);
	lfx_session_set_screenshot(session, screenshot_path);
	if ((brain && (control || frame_cap <= 0 || (strcmp(brain, "local") &&
		strcmp(brain, "jev") && strcmp(brain, "ollama")))) ||
		((brain || control) && !level && !g_getenv("LIBREFACTION_START"))) {
		g_printerr("Use --level NAME or LIBREFACTION_START=medium with either --control PATH or --brain PROVIDER --frames N\n");
		return 2;
	}
	if (!lfx_window_run(session, no_sound, control, brain, &error)) {
		g_printerr("%s\n", error->message);
		return 1;
	}
	return 0;
}
