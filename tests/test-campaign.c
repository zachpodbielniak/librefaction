/*
 * test-campaign.c - every campaign map the install ships
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * make tests sets LIBREFACTION_NO_AUTODETECT.  This file turns
 * autodetection back on and reads the detected 1.20 packs.  Assets
 * stay in the install.
 */

#include "librefaction.h"
#include "formats/lfx-level-private.h"
#include "play/lfx-window-private.h"

#include <math.h>
#include <string.h>
#include <glib/gstdio.h>

extern void SetTraceLogLevel(int log_level);
#include "jev-campaign.inc"

/* Feed the same key and button state the window samples. Release after
 * each sample to leave the input arrays clean for unrelated tests.
 * Consecutive samples still see the session's latches and fire timer. */
static LfxSession *
player_frame(
	LfxSession *menu,
	LfxMove     move,
	gboolean    fire,
	gboolean    use,
	gboolean    blast,
	gboolean    vehicle
){
	gint keys[10];
	guint n, i;
	LfxSession *result;
	gboolean primary = TRUE;

	n = 0;
	/* Aiming in place with a semi-automatic requires a separate release
	 * sample. Keep the route's movement and jump cadence independent. */
	if (fire && move == LFX_MOVE_NONE && lfx_session_get_shell(menu)) {
		LfxSession *active = lfx_shell_session(lfx_session_get_shell(menu));

		if (active && !g_ascii_strcasecmp(lfx_session_get_weapon(active), "heavy_machine_gun")) {
			primary = FALSE;
		}

		if (active && !lfx_session_in_vehicle(active) &&
			g_ascii_strcasecmp(lfx_session_get_weapon(active), "Assault Rifle") &&
			g_ascii_strcasecmp(lfx_session_get_weapon(active), "Riot Stick")) {
			lfx_session_frame_loaded(menu, 1.0f / 60);
		}
	}
	if (move & LFX_MOVE_FORWARD) {
		keys[n++] = GRL_KEY_W;
	}
	if (move & LFX_MOVE_BACK) {
		keys[n++] = GRL_KEY_S;
	}
	if (move & LFX_MOVE_LEFT) {
		keys[n++] = GRL_KEY_A;
	}
	if (move & LFX_MOVE_RIGHT) {
		keys[n++] = GRL_KEY_D;
	}
	if (move & LFX_MOVE_SPRINT) {
		keys[n++] = GRL_KEY_LEFT_SHIFT;
	}
	if (move & LFX_MOVE_JUMP) {
		keys[n++] = GRL_KEY_SPACE;
	}
	if (move & LFX_MOVE_RELOAD) {
		keys[n++] = GRL_KEY_R;
	}
	if (use) {
		keys[n++] = GRL_KEY_E;
	}
	if (blast) {
		keys[n++] = GRL_KEY_G;
	}
	if (vehicle) {
		keys[n++] = GRL_KEY_V;
	}
	for (i = 0; i < n; i++) {
		lfx_session_hold_key(keys[i], TRUE);
	}
	if (fire) {
		/* Prefer a collected firearm once one is available. */
		lfx_session_hold_key(GRL_KEY_ONE, primary);
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, TRUE);
	}
	result = lfx_session_frame_loaded(menu, 1.0f / 60.0f);
	if (fire) {
		lfx_session_hold_mouse(GRL_MOUSE_BUTTON_LEFT, FALSE);
		lfx_session_hold_key(GRL_KEY_ONE, FALSE);
	}
	for (i = 0; i < n; i++) {
		lfx_session_hold_key(keys[i], FALSE);
	}
	return result;
}

static void test_mover_door_walk(void);
static void test_l7s1_walked_exit(void);
static void test_l1s2_vehicle_drive(void);
static void test_campaign_reached(void);
static void test_l2s1_walked_exit(void);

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
	g_assert_nonnull(install);
	return install;
}

static void
assert_playable(LfxLevel *level)
{
	gfloat x;
	gfloat y;
	gfloat z;

	g_assert_nonnull(level);
	g_assert_cmpuint(lfx_level_get_n_triangles(level), >, 0);
	g_assert_cmpuint(lfx_level_get_n_entities(level), >, 0);
	g_assert_cmpuint(lfx_level_get_n_triggers(level), >, 0);
	lfx_level_get_player_start(level, &x, &y, &z);
	g_assert_true(x == x && y == y && z == z);
}

/* Two adjoining wall triangles in the mine tunnel previously vanished
 * during portal filtering. The outside of this bend has no floor. */
static void
test_tunnel_wall(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	gfloat x, y, z, distance;
	gint i;

	g_assert_true(lfx_session_prepare(session, NULL));
	for (i = 0; i < 5; i++) {
		g_assert_true(lfx_level_raycast(level, -34, -4.8f + i * 0.4f, -34,
			0.5f, 0, 0.866f, 3, NULL, NULL, NULL, &distance));
		g_assert_cmpfloat_with_epsilon(distance, 1.85f, 0.05f);
	}
	lfx_session_set_feet(session, -34, -5.9f, -34);
	lfx_session_set_look(session, G_PI / 6, 0);
	for (i = 0; i < 180; i++) {
		lfx_session_move(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, 1.0f / 60);
		lfx_session_get_feet(session, &x, &y, &z);
		g_assert_cmpfloat((x + 34) * 0.5f + (z + 34) * 0.866f, <, 1.85f);
		g_assert_cmpfloat(y, >, -7);
		g_assert_false(lfx_session_is_dead(session));
	}
}

static void
test_every_campaign_level(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	guint i;

	install = open_install();
	names = lfx_campaign_level_names(install);
	g_assert_cmpuint(names->len, >=, 60);
	for (i = 0; i < names->len; i++) {
		const gchar *name;
		g_autoptr(GError) error = NULL;
		g_autoptr(LfxLevel) level = NULL;

		name = g_ptr_array_index(names, i);
		level = lfx_level_load_named(install, name, &error);
		g_assert_no_error(error);
		g_assert_cmpstr(lfx_level_get_file_name(level), ==, name);
		assert_playable(level);
	}
}

/*
 * A checkpoint Load_Level names an earlier file.  The exit that
 * finishes the map names a later file in the campaign order.
 */
static gint
campaign_index_of(
	GPtrArray   *names,
	const gchar *text
){
	gchar *base;
	gchar *dot;
	guint i;

	if (text == NULL || text[0] == '\0') {
		return -1;
	}
	base = g_strdup(text);
	dot = g_strrstr(base, ".");
	if (dot != NULL && (
		g_ascii_strcasecmp(dot, ".rfl") == 0
		|| g_ascii_strcasecmp(dot, ".d4l") == 0
	)) {
		*dot = '\0';
	}
	for (i = 0; i < names->len; i++) {
		const gchar *file;
		gsize stem;

		file = g_ptr_array_index(names, i);
		stem = strlen(file);
		if (stem > 4 && g_ascii_strcasecmp(file + stem - 4, ".rfl") == 0) {
			stem -= 4;
		}
		if (strlen(base) == stem && g_ascii_strncasecmp(file, base, stem) == 0) {
			g_free(base);
			return (gint)i;
		}
	}
	g_free(base);
	return -1;
}

/*
 * Find a stored Load_Level link to the requested file. Without a target,
 * choose the earliest later campaign entry for the assisted traversal.
 */
static gboolean
stored_exit(
	LfxLevel    *level,
	GPtrArray   *names,
	gint         here,
	const gchar *target,
	guint       *index,
	gfloat      *x,
	gfloat      *y,
	gfloat      *z
){
	guint i;
	gint best_trigger;
	gint best_dest;

	best_trigger = -1;
	best_dest = G_MAXINT;
	for (i = 0; i < lfx_level_get_n_triggers(level); i++) {
		{
			gint n_links;
			gint nth;
			gint event_index;
			gint dest;
			const gchar *kind;
			const gchar *text;

			n_links = lfx_level_trigger_n_links(level, i);
			for (nth = 0; nth < n_links; nth++) {
				event_index = lfx_level_exit_event(
					level,
					lfx_level_trigger_link_at(level, i, nth), NULL
				);
				if (event_index < 0) {
					continue;
				}
				kind = lfx_level_event_kind(level, (guint)event_index);
				text = lfx_level_event_text(level, (guint)event_index);
				if (kind == NULL || g_ascii_strcasecmp(kind, "Load_Level") != 0) {
					continue;
				}
				dest = campaign_index_of(names, text);
				if (dest < 0 || (dest >= best_dest && !(target != NULL && dest < here)) || (target != NULL
					? dest != campaign_index_of(names, target)
					: dest <= here)) {
					continue;
				}
				best_dest = dest;
				best_trigger = (gint)i;
			}
		}
	}
	if (best_trigger < 0) {
		best_trigger = lfx_level_train_stop(level);
	}
	if (best_trigger < 0) {
		return FALSE;
	}
	*index = (guint)best_trigger;
	lfx_level_trigger_position(level, *index, x, y, z, NULL);
	return TRUE;
}

/* Use at spawn must fail. Walk to the linked console and press again. */
static void
finish_campaign(
	LfxSession *menu,
	LfxSession *session
){
	LfxLevel *level;
	gfloat tx;
	gfloat tz;
	guint frame;

	g_assert_true(pilot_enter(session, "L20S3.rfl"));
	level = lfx_session_get_level(session);
	g_assert_cmpstr(lfx_level_get_file_name(level), ==, "L20S3.rfl");
	lfx_level_trigger_position(level, 0, &tx, NULL, &tz, NULL);
	for (frame = 0; frame < 120 && !lfx_session_credits_done(session); frame++) {
		gfloat x;
		gfloat y;
		gfloat z;
		gboolean use;

		lfx_session_get_feet(session, &x, &y, &z);
		use = frame == 0 || lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, NULL);
		if (pilot && use) {
			g_autofree gchar *state = g_strdup_printf("Final console distance=%.2fm inside_use_volume=%s",
				hypotf(tx - x, tz - z), lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, NULL) ? "yes" : "no");

			use = pilot_choice(state, "Finish the campaign. The console works only inside its use volume.",
				"use_console", "approach");
		}
		lfx_session_set_look(session, atan2f(tx - x, tz - z), 0.0f);
		player_frame(menu, use ? LFX_MOVE_NONE : LFX_MOVE_FORWARD,
			FALSE, use, FALSE, FALSE);
		if (frame == 0) {
			g_assert_false(lfx_session_credits_done(session));
		}
	}
	g_assert_true(lfx_session_credits_done(session));
	g_assert_true(lfx_level_event_fired(level, 0));
	g_assert_false(lfx_session_is_dead(session));
}

/* Enter the junction from the shaft, then verify that a retry
 * preserves that entrance rather than using the unrelated default. */
static void
test_retry_entry(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(GPtrArray) names = lfx_campaign_level_names(install);
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L4S3.rfl", &error);
	g_autoptr(LfxSession) session = NULL;
	guint index;
	gfloat x, y, z, initial[3];
	guint attempt;

	g_assert_no_error(error);
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	g_assert_true(stored_exit(level, names, campaign_index_of(names, "L4S3.rfl"),
		"L4S5.rfl", &index, &x, &y, &z));
	player_frame(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE);
	lfx_session_set_feet(session, x, y - 0.9f, z);
	player_frame(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L4S5.rfl");
	lfx_session_get_feet(session, &initial[0], &initial[1], &initial[2]);
	g_assert_cmpfloat(hypotf(initial[0] - 116.5f, initial[2] + 37.0f), <, 4.0f);

	for (attempt = 0; attempt < 2; attempt++) {
		g_autoptr(LfxLevel) previous = g_object_ref(lfx_session_get_level(session));

		if (attempt == 0) {
			lfx_session_set_feet(session, 0, lfx_level_floor_min(previous) - 25, 0);
			player_frame(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE);
		} else {
			lfx_session_damage(session, 500);
		}
		g_assert_true(lfx_session_is_dead(session));
		lfx_session_hold_key(GRL_KEY_ENTER, TRUE);
		lfx_session_frame_loaded(session, 1.0f / 60);
		lfx_session_hold_key(GRL_KEY_ENTER, FALSE);
		g_assert_false(lfx_session_is_dead(session));
		g_assert_true(lfx_session_get_level(session) != previous);
		g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L4S5.rfl");
		lfx_session_get_feet(session, &x, &y, &z);
		g_assert_cmpfloat_with_epsilon(x, initial[0], 0.001f);
		g_assert_cmpfloat_with_epsilon(y, initial[1], 0.001f);
		g_assert_cmpfloat_with_epsilon(z, initial[2], 0.001f);
	}
}

/* Inventory the links independently of the route picker. This includes
 * alternate branches, reverse crossings, and vehicle-only boundaries.
 * These are trigger probes, separate from the walked campaign. */
static void
test_loading_zones(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(GPtrArray) maps = lfx_campaign_level_names(install);
	guint m, i, manual = 0, crossing = 0, locked = 0, vehicles = 0;

	for (m = 0; m < maps->len; m++) {
		const gchar *name = maps->pdata[m];
		g_autoptr(LfxLevel) level = lfx_level_load_named(install, name, NULL);

		for (i = 0; i < lfx_level_get_n_triggers(level); i++) {
			gint j;

			for (j = 0; j < lfx_level_trigger_n_links(level, i); j++) {
				gint uid = lfx_level_trigger_link_at(level, i, j);
				gint event = lfx_level_exit_event(level, uid, NULL);
				gint dest;
				g_autoptr(LfxSession) play = NULL;
				gfloat x, y, z;
				guint wait;

				if (event < 0 || g_strcmp0(lfx_level_event_kind(level, event), "Load_Level")) {
					continue;
				}
				dest = campaign_index_of(maps, lfx_level_event_text(level, event));
				g_assert_cmpint(dest, >=, 0);
				if ((guint)dest == m) {
					g_assert_false(lfx_level_walk_exit(level, i));
					continue;
				}
				g_test_message("%s trigger %u -> %s", name, i, (gchar *)maps->pdata[dest]);
				play = lfx_session_new(level);
				lfx_session_set_install(play, install);
				g_assert_true(lfx_session_prepare(play, NULL));
				lfx_level_trigger_position(level, i, &x, &y, &z, NULL);
				lfx_session_set_feet(play, x, y + 30, z);
				lfx_session_tick(play, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
				g_assert_true(lfx_session_get_level(play) == level);
				lfx_session_set_feet(play, x, y - 0.9f, z);
				if (lfx_level_trigger_needs_use(level, i)) {
					g_assert_false(lfx_level_walk_exit(level, i));
					lfx_session_tick(play, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
					g_assert_true(lfx_session_get_level(play) == level);
					g_assert_cmpstr(lfx_session_get_shot(play), !=, "exit pending");
					manual++;
					continue;
				}
				g_assert_true(lfx_level_walk_exit(level, i));
				if (lfx_level_trigger_needs_vehicle(level, i)) {
					lfx_session_tick(play, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
					g_assert_true(lfx_session_get_level(play) == level);
					lfx_session_enter_vehicle(play);
					vehicles++;
				}
				lfx_session_tick(play, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
				/* Both must stay locked until their scripts enable them.
				 * The full campaign checks the subsequent crossing. */
				if ((!strcmp(name, "L5S4.rfl") && i == 28) || (!strcmp(name, "L19S3.rfl") && i == 7)) {
					g_assert_true(lfx_session_get_level(play) == level);
					locked++;
					continue;
				}
				if (!g_strcmp0(lfx_session_get_shot(play), "exit pending")) {
					for (wait = 0; wait < 1800 && lfx_session_get_level(play) == level; wait++) {
						lfx_session_tick(play, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
					}
				}
				g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(play)), ==, (gchar *)maps->pdata[dest]);
				/* The arrival marker must not bounce the player back. */
				for (wait = 0; wait < 10; wait++) {
					lfx_session_tick(play, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
					g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(play)), ==, (gchar *)maps->pdata[dest]);
				}
				crossing++;
			}
		}
	}
	g_test_message("Crossed %u (%u vehicle), locked %u, manual %u", crossing, vehicles, locked, manual);
	g_assert_cmpuint(crossing, ==, 100);
	g_assert_cmpuint(vehicles, ==, 4);
	g_assert_cmpuint(locked, ==, 2);
	g_assert_cmpuint(manual, ==, 28);
}

static void
test_stored_exits_chain(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxSession) session = NULL;
	g_autoptr(LfxLevel) first = NULL;
	guint advanced;
	guint locked = 0;
	gboolean returned = FALSE;
	gboolean station_return = FALSE;
	guint i;
	const gchar *start_name;

	install = open_install();
	names = lfx_campaign_level_names(install);
	g_assert_cmpuint(names->len, >=, 2);
	start_name = g_ptr_array_index(names, 0);
	first = lfx_level_load_named(install, start_name, &error);
	g_assert_no_error(error);
	session = lfx_session_new(first);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	advanced = 0;
	for (i = 0; i <= names->len + 1; i++) {
		LfxLevel *level;
		guint index;
		gfloat x;
		gfloat y;
		gfloat z;
		g_autofree gchar *before = NULL;
		gint here;

		level = lfx_session_get_level(session);
		g_assert_nonnull(level);
		before = g_strdup(lfx_level_get_file_name(level));
		here = campaign_index_of(names, before);
		if (g_strcmp0(before, "L20S3.rfl") == 0) {
			finish_campaign(session, session);
			break;
		}
		if (g_str_equal(before, "L7S3.rfl") || g_str_equal(before, "L14S2.rfl")) {
			/* A remote Use cannot start a countdown or call the train. */
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
			g_assert_true(lfx_session_get_level(session) == level);
		}
		if (stored_exit(level, names, here,
			g_str_equal(before, "L17S2.rfl") ? "L17S1.rfl" :
			(station_return && g_str_equal(before, "L17S1.rfl")) ? "L17S3.rfl" :
			g_str_equal(before, "L12S2.rfl") ? "L12S1.rfl" :
			(returned && g_str_equal(before, "L12S1.rfl") ? "L13S1.rfl" : NULL), &index, &x, &y, &z)) {
			lfx_session_set_feet(session, x + 40.0f, y - 0.9f, z);
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
			lfx_session_set_feet(session, x, y - 0.9f, z);
			if (lfx_level_trigger_needs_vehicle(level, index)) {
				lfx_session_enter_vehicle(session);
			}
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, !lfx_level_walk_exit(level, index),
				FALSE, FALSE, 1.0f / 60.0f);
			/* The structural probe has no objective history. Check
			 * that Use cannot bypass either lock, then start a new
			 * segment. /campaign/reached must walk both boundaries. */
			if (g_str_equal(before, "L5S4.rfl") || g_str_equal(before, "L19S3.rfl")) {
				g_assert_true(lfx_session_get_level(session) == level);
				lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60);
				g_assert_true(lfx_session_get_level(session) == level);
				g_assert_true(lfx_session_load_level(session, install, names->pdata[here + 1], &error));
				g_assert_no_error(error);
				locked++;
				continue;
			}
			while (lfx_session_get_level(session) == level
				&& g_strcmp0(lfx_session_get_shot(session), "train moved") == 0) {
				gint stop;

				stop = lfx_level_train_stop(level);
				g_assert_cmpint(stop, >=, 0);
				lfx_level_trigger_position(level, stop, &x, &y, &z, NULL);
				lfx_session_set_feet(session, x, y - 0.9f, z);
				lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
			}
			if (g_str_equal(before, "L7S3.rfl")) {
				g_assert_cmpstr(lfx_session_get_shot(session), ==, "exit pending");
			}
			if (g_strcmp0(lfx_session_get_shot(session), "exit pending") == 0) {
				guint wait;

				for (wait = 0; wait < 1800 && lfx_session_get_level(session) == level; wait++) {
					lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
				}
				if (g_str_equal(before, "L15S4.rfl")) {
					g_assert_cmpuint(wait, >=, 600);
				}
				if (g_str_equal(before, "L7S3.rfl")) {
					/* The stored 1.3 second delay must elapse in game time. */
					g_assert_cmpuint(wait, >=, 77);
					g_assert_cmpuint(wait, <=, 79);
				}
			}
			if (g_strcmp0(lfx_session_get_shot(session), "next level") != 0) {
				g_test_message("%s use at stored exit shot %s", before, lfx_session_get_shot(session));
				break;
			}
		} else {
			g_error("Missing stored exit from %s", before);
		}
		if (g_str_equal(before, "L17S2.rfl")) {
			g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L17S1.rfl");
			g_assert_false(station_return);
			station_return = TRUE;
			continue;
		}
		if (g_str_equal(before, "L12S2.rfl")) {
			g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L12S1.rfl");
			g_assert_false(returned);
			returned = TRUE;
			continue;
		}
		g_assert_cmpint(
			campaign_index_of(names, lfx_level_get_file_name(lfx_session_get_level(session))),
			>,
			here
		);
		assert_playable(lfx_session_get_level(session));
		advanced++;
	}
	g_test_message("stored exits advanced %u of %u, credits %d, now %s",
		advanced,
		names->len,
		lfx_session_credits_done(session),
		lfx_level_get_file_name(lfx_session_get_level(session)));
	g_assert_cmpuint(locked, ==, 2);
	g_assert_cmpuint(advanced, ==, names->len - 1 - locked);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L20S3.rfl");
	g_assert_true(lfx_session_credits_done(session));
}

static void
test_exit_advances(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) first = NULL;
	g_autoptr(LfxSession) session = NULL;
	const gchar *expected;
	gfloat x;
	gfloat y;
	gfloat z;

	install = open_install();
	names = lfx_campaign_level_names(install);
	g_assert_cmpuint(names->len, >=, 2);
	first = lfx_level_load_named(install, g_ptr_array_index(names, 0), &error);
	g_assert_no_error(error);
	session = lfx_session_new(first);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_get_feet(session, &x, &y, &z);
	lfx_level_add_trigger(first, x, y + 0.9f, z, 3.0f, TRUE, FALSE, TRUE, FALSE);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_no_error(error);
	expected = g_ptr_array_index(names, 1);
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(session)),
		==,
		expected
	);
	assert_playable(lfx_session_get_level(session));
}

static void
test_vehicle_exit(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint i;
	const gchar *name;
	gfloat x;
	gfloat y;
	gfloat z;

	install = open_install();
	names = lfx_campaign_level_names(install);
	name = g_ptr_array_index(names, 0);
	level = lfx_level_load_named(install, name, &error);
	g_assert_no_error(error);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	lfx_session_set_install(session, install);
	(void)i;
	lfx_session_set_look(session, 0.0f, 0.0f);
	lfx_session_get_feet(session, &x, &y, &z);
	lfx_level_add_trigger(level, x, y + 0.9f, z, 3.0f, TRUE, TRUE, TRUE, FALSE);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "need a vehicle");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, name);
	lfx_session_enter_vehicle(session);
	g_assert_true(lfx_session_in_vehicle(session));
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_no_error(error);
	g_assert_cmpstr(
		lfx_level_get_file_name(lfx_session_get_level(session)),
		!=,
		name
	);
}

/*
 * Walk from the player start toward the stored return exit.  No
 * teleport.  The session tick is the only mover.  A door in the way
 * is opened with use.  L4S4's return to L4S5 is in the start room, so the walk
 * reaches it.  Use there loads the next file through the same tick.
 */
static void
test_walked_exit(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint index;
	gfloat ex;
	gfloat ey;
	gfloat ez;
	gfloat x;
	gfloat y;
	gfloat z;
	gint frames;
	gboolean reached;

	install = open_install();
	names = lfx_campaign_level_names(install);
	level = lfx_level_load_named(install, "L4S4.rfl", &error);
	g_assert_no_error(error);
	g_assert_true(stored_exit(
		level,
		names,
		campaign_index_of(names, "L4S4.rfl"),
		"L4S5.rfl",
		&index,
		&ex,
		&ey,
		&ez
	));
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	reached = FALSE;
	for (frames = 0; frames < 1800 && !reached; frames++) {
		gfloat dx;
		gfloat dz;
		gfloat yaw;
		guint door;

		lfx_session_get_feet(session, &x, &y, &z);
		dx = ex - x;
		dz = ez - z;
		yaw = atan2f(dx, dz);
		lfx_session_set_look(session, yaw, 0.0f);
		if (lfx_level_trigger_at(lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &door)
			&& lfx_level_trigger_is_door(lfx_session_get_level(session), door)
			&& !lfx_level_door_is_open(lfx_session_get_level(session), door)) {
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
		} else {
			lfx_session_tick(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		}
		reached = lfx_session_get_level(session) != level;
	}
	g_assert_true(reached);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L4S5.rfl");
	(void)ey;
}

/*
 * Nearest living hostile in front of the look.  The walk aims at
 * that body and fires through the shipped tick.  A hostile behind a
 * wall is not a target: the rifle still spends a round, but the
 * route corner is the wish until the line is clear.
 */
static gboolean
hostile_in_front(
	LfxSession *session,
	gfloat     *yaw_out
){
	LfxLevel *level;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat best;
	gboolean found;
	guint i;

	level = lfx_session_get_level(session);
	if (level == NULL) {
		return FALSE;
	}
	lfx_session_get_feet(session, &x, &y, &z);
	best = 18.0f * 18.0f;
	found = FALSE;
	for (i = 0; i < lfx_level_get_n_hostiles(level); i++) {
		gfloat hx;
		gfloat hy;
		gfloat hz;
		gfloat dx;
		gfloat dz;
		gfloat d2;

		if (lfx_level_hostile_life(level, i) <= 0.0f) {
			continue;
		}
		lfx_level_hostile_position(level, i, &hx, &hy, &hz);
		dx = hx - x;
		dz = hz - z;
		d2 = dx * dx + dz * dz;
		if (d2 > best || d2 < 0.04f) {
			continue;
		}
		if (!lfx_level_sight_clear(level, x, y + 1.6f, z, hx, hy + 1.0f, hz)) {
			continue;
		}
		best = d2;
		*yaw_out = atan2f(dx, dz);
		found = TRUE;
	}
	return found;
}

static gboolean aim_at_enemy(LfxSession *session);

/*
 * L1S1's stored exit is not in the start room.  The walk follows the
 * floor route, opens a closed door with use, and shoots a hostile
 * the eye can see.  Use
 * inside the stored exit loads the next file.  No teleport and no
 * planted trigger.
 */
static LfxSession *
walk_from_new_game(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxSession) menu = NULL;
	LfxLevel *level;
	LfxSession *session;
	guint index;
	gfloat ex;
	gfloat ey;
	gfloat ez;
	gfloat x;
	gfloat y;
	gfloat z;
	gint frames;
	gboolean reached;
	LfxMove move;
	gboolean saw_drop = FALSE;
	gboolean took_pistol = FALSE;

	install = open_install();
	names = lfx_campaign_level_names(install);
	menu = lfx_session_new_menu(install);
	g_assert_true(lfx_shell_choose_front(lfx_session_get_shell(menu), 0, &error));
	g_assert_no_error(error);
	g_assert_true(lfx_shell_choose_sub(lfx_session_get_shell(menu), 1, &error));
	session = lfx_shell_session(lfx_session_get_shell(menu));
	if (!pilot_enter(session, "L1S1.rfl")) {
		return g_steal_pointer(&menu);
	}
	level = lfx_session_get_level(session);
	g_assert_cmpstr(lfx_level_get_file_name(level), ==, "L1S1.rfl");
	g_assert_cmpstr(lfx_session_get_weapon(session), ==, "");
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 0);
	g_assert_cmpint(lfx_session_get_rockets(session), ==, 0);
	g_assert_no_error(error);
	g_assert_cmpuint(lfx_level_get_n_movers(level), >, 0);
	g_assert_true(stored_exit(
		level,
		names,
		campaign_index_of(names, "L1S1.rfl"),
		NULL,
		&index,
		&ex,
		&ey,
		&ez
	));
	reached = FALSE;
	for (frames = 0; frames < 12000 && !reached; frames++) {
		gfloat wx;
		gfloat wz;
		gfloat dx;
		gfloat dz;
		gfloat yaw;
		guint door;
		gboolean fire;
		gboolean use;

		if (lfx_session_is_dead(session)) {
			break;
		}
		level = lfx_session_get_level(session);
		lfx_session_get_feet(session, &x, &y, &z);
		/* Follow the ordinary route down the ramp. Steering through
		 * trigger centres here would mask missed crossings. */
		if (!saw_drop && !*lfx_session_get_weapon(session) && x < -70) {
			if (z < 30 && z > 23 && x > -81) {
				gfloat distance = hypotf(-73.94f - x, 27.97f - z);
				gboolean dropped = lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9494));

				g_assert_true(lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9646)));
				lfx_session_set_look(session, atan2f(-73.94f - x, 27.97f - z), -0.15f);
				player_frame(menu, dropped && distance > 0.4f ? LFX_MOVE_FORWARD : LFX_MOVE_NONE,
					FALSE, FALSE, FALSE, FALSE);
				continue;
			}
		}
		if (!saw_drop && *lfx_session_get_weapon(session)) {
			g_assert_cmpstr(lfx_session_get_weapon(session), ==, "Riot Stick");
			g_assert_cmpint(lfx_session_get_ammo(session), ==, 0);
			saw_drop = TRUE;
		}
		/* Close with the pistol guard, swing, then walk over his gun.
		 * The movement and button edges go through the window path. */
		if (saw_drop && !took_pistol && !g_ascii_strcasecmp(lfx_session_get_weapon(session), "Riot Stick")) {
			guint a;

			for (a = 0; a < lfx_level_get_n_hostiles(level); a++) {
				gfloat ax, ay, az, distance;

				if (lfx_level_hostile_uid(level, a) != 8324) {
					continue;
				}
				lfx_level_hostile_position(level, a, &ax, &ay, &az);
				distance = hypotf(ax - x, az - z);
				lfx_session_set_look(session, atan2f(ax - x, az - z), atan2f(ay - y - 0.5f, distance));
				player_frame(menu, distance > 1.8f || !lfx_level_hostile_life(level, a) ?
					LFX_MOVE_FORWARD | LFX_MOVE_SPRINT : LFX_MOVE_NONE,
					distance < 2.3f && frames % 15 == 0, FALSE, FALSE, FALSE);
				break;
			}
			continue;
		}
		if (saw_drop && !took_pistol) {
			g_assert_cmpstr(lfx_session_get_weapon(session), ==, "12mm handgun");
			g_assert_cmpint(lfx_session_get_ammo(session), ==, 16);
			took_pistol = TRUE;
		}
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door) && door == index) {
			reached = TRUE;
			break;
		}
		fire = FALSE;
		use = FALSE;
		if (lfx_level_route_corner(level, x, y + 1.2f, z, ex, ey, ez, &wx, &wz)) {
			dx = wx - x;
			dz = wz - z;
		} else {
			dx = ex - x;
			dz = ez - z;
		}
		yaw = atan2f(dx, dz);
		lfx_session_set_look(session, yaw, 0.0f);
		/* Scripted guards approach from the side. Stop to aim so
		 * the turn does not steer the walk off the route. */
		fire = aim_at_enemy(session);
		/* The rescue gate must clear before the interaction sphere.
		 * Never supply a Use edge to either proximity gate. */
		if (hypotf(x + 49.64f, z + 18.60f) < 4) {
			g_assert_true(lfx_level_door_is_open(level, 1));
		}
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& door > 1
			&& lfx_level_trigger_is_door(level, door)
			&& !lfx_level_door_is_open(level, door)) {
			use = TRUE;
		}
		/* Queue the same movement and action edges consumed by the window. */
		move = use || fire ? LFX_MOVE_NONE : (LFX_MOVE_FORWARD | LFX_MOVE_SPRINT);
		if (!lfx_session_get_ammo(session)) {
			move |= LFX_MOVE_RELOAD;
		}
		if (!use && lfx_level_route_above(level, x, y, z)) {
			move |= LFX_MOVE_JUMP;
		}
		g_assert_true(player_frame(menu, move, fire && frames % 6 == 0, use, FALSE, FALSE) == session);
	}
	g_assert_true(saw_drop);
	g_assert_true(took_pistol);
	g_test_message(
		"frames %d dead %d feet %.1f %.1f %.1f health %.1f",
		frames,
		lfx_session_is_dead(session),
		x,
		y,
		z,
		lfx_session_get_health(session)
	);
	g_assert_false(lfx_session_is_dead(session));
	g_assert_true(reached);
	g_assert_true(lfx_level_trigger_armed(level, index));
	/* The interaction radius starts before the actual loading plane.
	 * Keep walking toward the gate without touching Use. */
	lfx_session_set_look(session, atan2f(ex - x, ez - z), 0);
	for (frames = 0; frames < 120 && lfx_session_get_level(session) == level; frames++) {
		g_assert_true(player_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE) == session);
	}
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L1S2.rfl");
	return g_steal_pointer(&menu);
}

/* Stop after the first transition for a focused movement regression. */
static void
test_l1s1_walked_exit(void)
{
	g_autoptr(LfxSession) menu = walk_from_new_game();

	g_assert_nonnull(menu);
}

/* Old saves can be past the loading plane, facing the static copy of
 * the gate. Walk through both maps using only the forward key. */
static void
test_mine_boundary_save(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	g_autoptr(LfxSession) session = lfx_session_new(level);
	g_autofree gchar *dir = g_dir_make_tmp("lfx-gate-XXXXXX", NULL);
	g_autofree gchar *path = NULL;
	gfloat x, y, z;
	guint i;

	g_assert_nonnull(dir);
	path = g_build_filename(dir, "gate.save", NULL);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, NULL));
	/* The approach and nearby return marker must not load early. */
	lfx_session_set_feet(session, 109.2f, 18, -48);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	g_assert_true(lfx_session_get_level(session) == level);
	lfx_session_set_feet(session, 117.4f, 18, -48);
	lfx_session_set_look(session, G_PI_2, 0);
	g_assert_true(lfx_session_write_save(session, path, NULL));
	g_assert_true(lfx_session_read_save(session, path, NULL));
	g_assert_cmpint(g_remove(path), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
	lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L1S2.rfl");
	for (i = 0; i < 175; i++) {
		lfx_session_tick(session, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_test_message("Beyond gate: %.2f %.2f %.2f", x, y, z);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L1S2.rfl");
	g_assert_cmpfloat(x, >, -25);
}

/* Aim at a visible target only if the normal weapon ray can hit it. */
static gboolean
aim_at_enemy(LfxSession *session)
{
	LfxLevel *level;
	gfloat x;
	gfloat y;
	gfloat z;
	guint i;

	if (lfx_session_get_ammo(session) <= 0) {
		return FALSE;
	}
	level = lfx_session_get_level(session);
	lfx_session_get_feet(session, &x, &y, &z);
	y = lfx_session_eye_y(session);
	for (i = 0; i < lfx_level_get_n_hostiles(level); i++) {
		gfloat hx;
		gfloat hy;
		gfloat hz;
		gfloat range;
		guint hit;

		if (lfx_level_hostile_life(level, i) <= 0.0f) {
			continue;
		}
		/* Bypass the heavy target above the gallery. Spending
		 * the rifle reserves here leaves the split gate impassable. */
		if ((g_str_equal(lfx_level_get_file_name(level), "L3S3.rfl") ||
			g_str_equal(lfx_level_get_file_name(level), "L3S4.rfl")) &&
			lfx_level_hostile_life(level, i) >= 700.0f) {
			continue;
		}
		/* Do not provoke neutral actors while following the route. */
		if (!lfx_level_actor_is_threat(level, i)) {
			continue;
		}
		/* Parked transports are needed for the upcoming crossing. */
		if (g_strcmp0(lfx_level_entity_class(level, i), "Driller01") == 0
			|| g_strcmp0(lfx_level_entity_class(level, i), "APC") == 0
			|| g_strcmp0(lfx_level_entity_class(level, i), "Jeep01") == 0) {
			continue;
		}
		if (g_str_equal(lfx_level_get_file_name(level), "L12S1.rfl")
			&& (!lfx_session_in_vehicle(session) || i == 0)) {
			continue;
		}
		/* Reserve the magazine for the armed patrols on the road. */
		if (g_str_equal(lfx_level_get_file_name(level), "L10S1.rfl")
			|| g_str_equal(lfx_level_get_file_name(level), "L10S2.rfl")) {
			const gchar *klass;

			if (!lfx_level_actor_pose(level, i, &klass, NULL, NULL, NULL)
				|| g_strcmp0(klass, "env_guard") != 0) {
				continue;
			}
		}
		lfx_level_hostile_position(level, i, &hx, &hy, &hz);
		hy += 1.6f;
		range = hypotf(hx - x, hz - z);
		/* Keep the last magazine for guards blocking the airlock. */
		if ((g_str_equal(lfx_level_get_file_name(level), "L13S1.rfl") ||
			g_str_equal(lfx_level_get_file_name(level), "L14S2.rfl")) && range > 12) {
			continue;
		}
		if (range > 40.0f || !lfx_level_sight_clear(level, x, y, z, hx, hy, hz)) {
			continue;
		}
		if (lfx_level_nearest_hostile(level, x, y, z, hx - x, hy - y, hz - z, 42.0f, &hit)
			&& hit == i) {
			/* Clear the shaft before climbing. On the exposed road,
			 * break off an approach once the patrol starts hitting us. */
			if (pilot && !g_str_equal(lfx_level_get_file_name(level), "L2S3.rfl")
				&& !(g_str_equal(lfx_level_get_file_name(level), "L11S3.rfl") && i == 0)
				&& !(g_str_has_prefix(lfx_level_get_file_name(level), "L10S")
					&& lfx_session_get_health(session) < 99.0f)
				&& !pilot_attack(session, i, range)) {
				return FALSE;
			}
			lfx_session_set_look(session, atan2f(hx - x, hz - z), atan2f(hy - y, range));
			return TRUE;
		}
	}
	return FALSE;
}

/* Use the frame input latches for every movement and interaction. */
static void
control_frame(
	LfxSession *menu,
	LfxMove     move,
	gboolean    fire,
	gboolean    use
){
	g_assert_nonnull(player_frame(menu, move, fire, use, FALSE, FALSE));
}

/* The shaft has a broken ladder. Cross to the intact one at the walkway. */
static const gfloat shaft[][2] = {
	{ 67, 77.5f }, { 69, 85 }, { 100.7f, 85 }, { 101.65f, 66.7f },
	{ 100, 64.5f }, { 100, 61 }, { 96.7f, 61.5f }, { 97, 63.7f },
	{ 101.85f, 63.7f }, { 101.85f, 60.1f }, { 105.65f, 60.1f },
	{ 105.65f, 63.7f }, { 110.75f, 63.7f }, { 110.78f, 61.52f },
	{ 108, 55 }, { 108, 41 }
};

/* Looking up engages a climb. Release the ladder at the chosen landing. */
static gboolean
climb_shaft(
	LfxSession *menu,
	LfxSession *session,
	guint      *corner,
	gfloat      x,
	gfloat      y,
	gfloat      z
){
	if (x > 109.0f && z > 61.4f && y >= 68.2f) {
		lfx_session_set_look(session, -2.75f, 0.0f);
		control_frame(menu, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT | LFX_MOVE_JUMP, FALSE, FALSE);
		return TRUE;
	}
	if (*corner == 6 && y >= 35.4f) {
		(*corner)++;
		lfx_session_set_look(session, 0.0f, 0.0f);
		/* Jump clear of the shaft before gravity pulls us back in. */
		control_frame(menu, LFX_MOVE_FORWARD | LFX_MOVE_JUMP, FALSE, FALSE);
		return TRUE;
	}
	if (lfx_level_climb_axis(lfx_session_get_level(session), x, y + 0.9f, z, NULL, NULL, NULL)
		&& ((x > 101.0f && x < 102.3f && z > 65.0f && z < 68.0f && y < 3.2f)
			|| (x > 109.0f && z < 61.7f && y < 68.2f)
			|| (*corner == 6 && x < 98.0f && z < 63.0f))) {
		lfx_session_set_look(session, 0.0f, 1.2f);
		control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
		return TRUE;
	}
	return FALSE;
}

/*
 * Drive a stored exit with movement and action input. The optional route
 * supplies steering targets through disconnected rooms. Only the trigger
 * reached by the capsule may change the level.
 */
static void
walk_to_exit(
	LfxSession  *menu,
	GPtrArray   *names,
	const gchar *from,
	const gchar *to,
	const gfloat (*route)[2],
	guint        count
){
	LfxSession *session;
	guint corner = 0;
	gfloat last_x = 0.0f;
	gfloat last_z = 0.0f;
	LfxLevel *level;
	guint index;
	gfloat ex;
	gfloat ey;
	gfloat ez;
	gfloat x;
	gfloat y;
	gfloat z;
	gint frames;
	gboolean reached;
	gfloat radius;
	gboolean hangar;
	gint jump_phase;
	gboolean station;
	gboolean lake;
	gboolean pool;
	gboolean catwalk;
	gboolean ward;
	gboolean exhausted = FALSE;
	gboolean top_up = FALSE;
	const gfloat (*dive)[3] = NULL;
	guint steps = 0;
	guint point = 0;

	if (!pilot_enter(lfx_shell_session(lfx_session_get_shell(menu)), from)) {
		return;
	}
	catwalk = g_str_equal(from, "L12S2.rfl");
	ward = g_str_equal(from, "L8S1.rfl");
	top_up = catwalk && lfx_session_get_ammo(lfx_shell_session(lfx_session_get_shell(menu))) >= 15;
	pool = g_str_equal(from, "L10S2.rfl");
	lake = g_str_equal(from, "L9S2.rfl");
	station = g_str_equal(from, "L5S4.rfl");
	if (g_str_equal(from, "L5S3.rfl")) {
		static const gfloat descent[][3] = {
			{ 96, 60.1, 18 }, { 76, 55, 8 }, { 74, 55, 6 },
			{ 64, 55, 4 }, { 52, 53, 2 }, { 26, 43, -2 },
			{ 16, 35, -2 }, { 8, 9, 0 }, { 6, 5, 0 },
			{ -12, -9, 2 }, { -16, -13, 2 }, { -36, -15, -2 },
			{ -44, -15, -2 }, { -52, -17, -2 }, { -64, -23, -4 },
			{ -66, -23, -4 }, { -78, -17, -10 }, { -86, -17, -16 },
			{ -96, -19, -20 }, { -100, -23, -22 }, { -111, -35, -24 }
		};

		dive = descent;
		steps = G_N_ELEMENTS(descent);
	} else if (station) {
		static const gfloat inlet[][3] = {
			{ 85, 17, 28 }, { 59, -1, 16 }, { 47, -9, 12 },
			{ 37, -13, 6 }, { -3, -17, -6 }, { -27, -26, -21 },
			{ -41, -27, -25 }, { -44, -27, -25 }, { -48, -26, -23 },
			{ -48, -24.6, -22 }
		};

		dive = inlet;
		steps = G_N_ELEMENTS(inlet);
	} else if (lake) {
		static const gfloat crossing[][3] = {
			{ 79, -7, 6 }, { 82, -7, -5 }, { 86, -9, -11 },
			{ 95, -13, -14 }, { 95, -13, -30 }, { 95, -13, -43 },
			{ 103, -13, -60 }, { 103, -13, -72 }, { 103, -12.9, -76 },
			{ 94, -14, -85 }, { 91, -16, -89 }, { 89, -16, -92 },
			{ 87, -16, -96 }, { 86, -17, -103 }, { 87, -17, -107 },
			{ 89, -18, -109 }, { 93, -18, -112 }, { 94, -18, -112 },
			{ 120, -19, -105 }, { 123, -22, -105 }, { 128, -22, -104 },
			{ 131, -23, -101 }, { 132, -22, -100 }, { 138, -19, -97 },
			{ 141, -16, -94 }, { 143, -16, -90 }, { 145, -14, -86 },
			{ 147, -13, -79 }, { 147, -12, -72 }, { 145, -12, -66 },
			{ 142, -12, -60 }
		};

		dive = crossing;
		steps = G_N_ELEMENTS(crossing);
	} else if (pool) {
		static const gfloat west[][3] = {
			{ -25, 11, 13 }, { -22, 4, 14 }, { -22, 1, 14 },
			{ -21, -3, 15 }, { -19, -7, 16 }, { -4, -20, 18 },
			{ 2, -22, 20 }, { 14, -30, 23 }
		};

		dive = west;
		steps = G_N_ELEMENTS(west);
	} else if (g_str_equal(from, "L10S3.rfl")) {
		static const gfloat trench[][3] = {
			{ 415, -63, 102 }, { 421, -69, 106 }, { 429, -75, 114 },
			{ 453, -75, 132 }, { 463, -79, 132 }, { 471, -85, 138 },
			{ 471, -99, 152 }, { 475, -127, 162 }, { 479, -127, 162 },
			{ 505, -127, 164 }, { 507, -125, 164 }, { 507, -115, 166 },
			{ 509, -101, 170 }, { 515, -87, 180 }, { 511, -73, 196 },
			{ 509, -67, 204 }, { 503, -59, 216 }
		};

		dive = trench;
		steps = G_N_ELEMENTS(trench);
	} else if (g_str_equal(from, "L10S4.rfl")) {
		static const gfloat surface[][3] = {
			{ 497, -61, 221 }, { 488, -56, 222 }, { 485, -56, 221 },
			{ 483, -55, 220 }, { 475, -43, 214 }
		};

		dive = surface;
		steps = G_N_ELEMENTS(surface);
	}

	/* Stagger jumps to clear the lip of each approach. */
	jump_phase = 0;
	if (g_str_equal(from, "L14S2.rfl")) {
		jump_phase = 4;
	} else if (route == shaft || pool) {
		jump_phase = 15;
	} else if (g_str_equal(from, "L3S4.rfl") || g_str_equal(from, "L15S4.rfl") ||
		g_str_equal(from, "L9S3.rfl")) {
		jump_phase = 30;
	} else if (g_str_equal(from, "L4S3.rfl") || g_str_equal(from, "L4S1a.rfl")) {
		jump_phase = 45;
	}
	g_test_message("crossing %s", from);
	hangar = g_str_equal(from, "L7S2.rfl");
	session = lfx_session_frame_loaded(menu, 1.0f / 60.0f);
	if (g_str_equal(from, "L15S4.rfl") && lfx_session_in_vehicle(session)) {
		g_assert_true(player_frame(menu, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE) == session);
		g_assert_false(lfx_session_in_vehicle(session));
	}
	level = lfx_session_get_level(session);
	g_assert_cmpstr(lfx_level_get_file_name(level), ==, from);
	g_assert_true(stored_exit(
		level,
		names,
		campaign_index_of(names, from),
		to,
		&index,
		&ex,
		&ey,
		&ez
	));
	/* The parallel vehicle boundary starts before the foot door. */
	if (g_str_equal(from, "L15S1.rfl") || g_str_equal(from, "L15S2.rfl")) {
		guint i;

		for (i = 0; i < lfx_level_get_n_triggers(level); i++) {
			gfloat tx;
			gfloat tz;

			lfx_level_trigger_position(level, i, &tx, NULL, &tz, NULL);
			if (lfx_level_trigger_needs_vehicle(level, i) && hypotf(tx - ex, tz - ez) < 3.0f) {
				index = i;
				break;
			}
		}
	}
	lfx_level_trigger_position(level, index, &ex, &ey, &ez, &radius);
	g_test_message("Exit %u: %s", index, lfx_level_walk_exit(level, index) ? "crossing" : "switch");
	reached = FALSE;
	for (frames = 0; frames < 8000 && !reached; frames++) {
		gfloat wx;
		gfloat wz;
		gfloat dx;
		gfloat dz;
		gfloat yaw;
		LfxMove move;
		guint door;
		gboolean fire;
		gboolean use;

		if (lfx_session_is_dead(session)) {
			break;
		}
		if (lfx_session_get_level(session) != level) {
			g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, to);
			return;
		}
		if (!g_strcmp0(lfx_session_get_shot(session), "exit pending")) {
			break;
		}
		g_assert_cmpstr(lfx_level_get_file_name(level), ==, from);
		lfx_session_get_feet(session, &x, &y, &z);
		if (pilot && frames && frames % 1000 == 0) {
			g_print("Progress %s tick=%d corner=%u feet=%.2f,%.2f,%.2f\n", from, frames, corner, x, y, z);
		}
		if (g_str_equal(from, "L11S3.rfl") && x > 70.0f) {
			g_assert_cmpfloat(lfx_level_hostile_life(level, 0), <=, 0.0f);
			g_assert_cmpfloat(y, >, -78.0f);
		}
		if (g_str_equal(from, "L12S1.rfl") && g_str_equal(to, "L12S2.rfl")) {
			gboolean mounted;

			g_assert_cmpfloat(y, >, -55.0f);
			mounted = lfx_session_in_vehicle(session);
			if ((!mounted && hypotf(x + 40.51f, z + 229.65f) < 1.6f)
				|| (mounted && z > 159.0f)) {
				if (mounted) {
					g_assert_cmpint(lfx_session_get_ammo(session), <, 999);
				}
				g_assert_true(player_frame(menu, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE) == session);
				g_assert_true(lfx_session_in_vehicle(session) != mounted);
				if (!mounted) {
					g_assert_cmpint(lfx_session_get_ammo(session), ==, 999);
				}
				continue;
			}
		}
		if (g_str_equal(from, "L15S2.rfl")) {
			g_assert_true(lfx_session_in_vehicle(session));
			g_assert_cmpstr(lfx_session_get_weapon(session), ==, "APC Minigun");
			g_assert_cmpfloat(y, >, -56.0f);
			if (z > 100.0f) {
				g_assert_cmpint(lfx_session_get_ammo(session), <, 999);
			}
		}
		if (g_str_equal(from, "L15S1.rfl") && !lfx_session_in_vehicle(session)
			&& hypotf(x - 173.53f, z - 36.55f) < 2.0f) {
			g_assert_true(player_frame(menu, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE) == session);
			g_assert_cmpstr(lfx_session_get_weapon(session), ==, "APC Minigun");
			continue;
		}
		/* Hold the ladder until the top landing clears the capsule. */
		if (g_str_equal(from, "L17S1.rfl") && g_str_equal(to, "L17S2.rfl")
			&& x < -32.65f && y < 22.65f
			&& lfx_level_climb_axis(level, x, y + 0.9f, z, NULL, NULL, NULL)) {
			lfx_session_set_look(session, 0.0f, 1.0f);
			control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
			continue;
		}
		/* Descend past the intermediate landing to the lower iris. */
		if (g_str_equal(from, "L17S1.rfl") && g_str_equal(to, "L17S3.rfl")
			&& x < -32.65f && y > -30.4f
			&& lfx_level_climb_axis(level, x, y + 0.9f, z, NULL, NULL, NULL)) {
			lfx_session_set_look(session, 0.0f, -1.0f);
			control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
			continue;
		}
		/* Climb to the station controls, then reverse down the
		 * same ladder once the door objective has fired. */
		if (g_str_equal(from, "L17S2.rfl")) {
			if (x > -7.0f && corner > 8) {
				g_assert_true(lfx_level_event_fired(level, 13));
			}
			if (((corner < 2 && y < -1.35f) || (corner > 7 && x > -1.0f && y > -43.9f))
				&& lfx_level_climb_axis(level, x, y + 0.9f, z, NULL, NULL, NULL)) {
				lfx_session_set_look(session, 0.0f, corner < 2 ? 1.0f : -1.0f);
				control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
				continue;
			}
		}
		if (g_str_equal(from, "L17S3.rfl") && y > -6.4f
			&& lfx_level_climb_axis(level, x, y + 0.9f, z, NULL, NULL, NULL)) {
			lfx_session_set_look(session, 0.0f, -1.0f);
			control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
			continue;
		}
		/* Line up beneath the small opening before looking up. */
		if (catwalk && z < 67.6f && x < 79.33f && y < -3.5f
			&& lfx_level_climb_axis(level, x, y + 0.9f, z, NULL, NULL, NULL)) {
			lfx_session_set_look(session, 0.0f, 1.0f);
			control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
			continue;
		}
		/* Start the empty train, then walk to the boarding point.
		 * The terminal event only runs after riding the last leg. */
		if (lfx_level_train_stop(level) >= 0 && hypotf(x - ex, z - ez) < 1.4f && fabsf(y + 0.9f - ey) < 3.5f) {
			gint stop;

			control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
			control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
			if (lfx_session_get_level(session) != level) {
				g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, to);
				return;
			}
			if (g_strcmp0(lfx_session_get_shot(session), "exit pending") == 0) {
				break;
			}
			g_assert_cmpstr(lfx_session_get_shot(session), ==, "train moved");
			stop = lfx_level_train_stop(level);
			g_assert_cmpint(stop, >=, 0);
			g_assert_cmpint(stop, !=, (gint)index);
			index = (guint)stop;
			lfx_level_trigger_position(level, index, &ex, &ey, &ez, &radius);
			continue;
		}
		if (lfx_session_get_ammo(session) > 0) {
			exhausted = FALSE;
		}
		/* Reload before crossing the broken catwalk if the first
		 * magazine lasted through the approach. */
		if ((top_up && corner >= 12) || ((g_str_has_prefix(from, "L20") || g_str_equal(from, "L18S1.rfl")
			|| g_str_equal(from, "L15S4.rfl") || g_str_has_prefix(from, "L11") || g_str_equal(from, "L6S3.rfl"))
			&& frames == 0) || (!exhausted && !lfx_session_in_vehicle(session) && lfx_session_get_ammo(session) <= 0)) {
			guint wait;

			top_up = FALSE;
			/* Keep the belt-fed gun equipped during a reload on the
			 * final approach. Selecting primary would draw the pistol. */
			lfx_session_hold_key(GRL_KEY_ONE, !g_str_has_prefix(from, "L20") ||
				g_ascii_strcasecmp(lfx_session_get_weapon(session), "heavy_machine_gun") != 0);
			control_frame(menu, LFX_MOVE_RELOAD, FALSE, FALSE);
			lfx_session_hold_key(GRL_KEY_ONE, FALSE);
			for (wait = 0; wait < 82; wait++) {
				control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
			}
			/* Equip a ranged weapon before leaving cover on the descent. */
			if (frames == 0 && (g_str_equal(from, "L18S1.rfl") || g_str_equal(from, "L15S4.rfl") ||
				g_str_has_prefix(from, "L20")) &&
				g_ascii_strcasecmp(lfx_session_get_weapon(session), "heavy_machine_gun")) {
				guint cycle;

				for (cycle = 0; cycle < 12; cycle++) {
					lfx_session_hold_key(GRL_KEY_Q, TRUE);
					control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
					lfx_session_hold_key(GRL_KEY_Q, FALSE);
					for (wait = 0; wait < 45; wait++) {
						control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
					}
					if (!g_ascii_strcasecmp(lfx_session_get_weapon(session), "heavy_machine_gun")) {
						/* Top up before both final encounters while the
						 * player still has cover and a full reserve. */
						if (!lfx_session_get_ammo(session) || g_str_has_prefix(from, "L20")) {
							control_frame(menu, LFX_MOVE_RELOAD, FALSE, FALSE);
							for (wait = 0; wait < 82; wait++) {
								control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
							}
						}
						if (lfx_session_get_ammo(session) > 0) {
							break;
						}
					}
				}
			}
			/* Keep moving toward pickups when the entire inventory runs dry. */
			exhausted = lfx_session_get_ammo(session) <= 0;
			continue;
		}
		/* Walk beyond the first of the paired door leaves at the lab. */
		if (!lfx_level_walk_exit(level, index) &&
			lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door) && door == index
			&& (!g_str_equal(from, "L17S4.rfl") || lfx_level_trigger_armed(level, index))
			&& lfx_level_train_stop(level) < 0
			&& (!(catwalk || g_str_equal(from, "L3S2.rfl") || g_str_equal(from, "L3S4.rfl") || g_str_equal(from, "L8S4.rfl") ||
				g_str_equal(from, "L9S1.rfl") || g_str_equal(from, "L10S1.rfl") || g_str_equal(from, "L11S1.rfl"))
				|| hypotf(x - ex, z - ez) < 1.5f)) {
			reached = TRUE;
			break;
		}
		/* Board only beside the hangar fighter, then hold Space. Use
		 * the hatch switch on ascent before reaching the boundary. */
		if (hangar && (lfx_session_in_vehicle(session)
			|| (hypotf(x - ex, z - ez) < 0.15f && y < -33.0f))) {
			g_assert_true(player_frame(menu, LFX_MOVE_JUMP, FALSE,
				y > -19.0f && y < -16.0f, FALSE,
				!lfx_session_in_vehicle(session)) == session);
			continue;
		}
		use = FALSE;
		if (frames == 0 && g_str_equal(from, "L4S5.rfl")) {
			/* The other branch's default start is over 30 m away. */
			g_assert_cmpfloat(hypotf(x - 116.5f, z + 37.0f), <, 4.0f);
		}
		if (frames == 0 && g_str_equal(from, "L5S4.rfl")) {
			/* This passage moves with the map origin. */
			g_assert_cmpfloat(hypotf(x - 85.0f, z - 28.0f), <, 4.0f);
		}
		/* Pitch down through the flooded passages. Save the magazine
		 * for close combat at the far end of the crossing. */
		if (lake) {
			/* Falling under the shoreline must fail immediately. */
			g_assert_cmpfloat(y, >, -25.0f);
		}
		if (pool && corner < count && hypotf(route[corner][0] - x, route[corner][1] - z) < 1.1f) {
			corner++;
		}
		if (point < steps && (!pool || corner == count)) {
			gfloat dy;

			dx = dive[point][0] - x;
			dy = dive[point][1] - y;
			dz = dive[point][2] - z;
			if (lake && point < 8 ? hypotf(dx, dz) < 1.1f : hypotf(hypotf(dx, dz), dy) < 0.32f) {
				point++;
				frames--;
				continue;
			}
			lfx_session_set_look(session, atan2f(dx, dz), atan2f(dy, hypotf(dx, dz)));
			fire = (lake || pool || x < -45.0f || y < -110.0f) && aim_at_enemy(session);
			control_frame(menu, fire ? LFX_MOVE_NONE : LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, fire, FALSE);
			continue;
		}
		/* A recalled car used to launch the player above this shaft. */
		if (g_str_equal(from, "L4S1a.rfl")) {
			g_assert_cmpfloat(y, <, 80.0f);
			g_assert_cmpfloat(y, >, -50.0f);
			if (corner == 1 && y < 0 &&
				lfx_level_climb_axis(level, x, y + 0.9f, z, NULL, NULL, NULL)) {
				if (y < -30.4f) {
					/* Jump off the ladder onto the landing before
					 * the shaft narrows below the lower doorway. */
					corner++;
					lfx_session_set_look(session, 2.85f, 0);
					control_frame(menu, LFX_MOVE_FORWARD | LFX_MOVE_JUMP | LFX_MOVE_SPRINT, FALSE, FALSE);
					continue;
				}
				lfx_session_set_look(session, 1.57f, -1.2f);
				control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
				continue;
			}
		}
		if (route == shaft && climb_shaft(menu, session, &corner, x, y, z)) {
			continue;
		}
		while (corner < count && hypotf(route[corner][0] - x, route[corner][1] - z)
			< (ward && corner < 6 ? 0.25f : catwalk && z < 73.0f && y < -6.0f ? 0.16f : route == shaft && corner >= 6 ? 0.30f : 1.1f)) {
			/* Centre the body before turning into the narrow drain. */
			if (g_str_equal(from, "L17S2.rfl") && corner == 4 && x > -18.5f) {
				break;
			}
			if (g_str_equal(from, "L19S3.rfl") && (corner == 5 || corner == 7)) {
				if (hypotf(x - 37.5f, z - 95) > 0.18f) {
					break;
				}
				if (corner == 5 ? y > 10.5f : y < 19.85f) {
					lfx_session_set_look(session, 0, corner == 5 ? -1.2f : 1.2f);
					control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
					lfx_session_get_feet(session, &x, &y, &z);
					break;
				}
			}
			if (g_str_equal(from, "L19S3.rfl") && corner == 6) {
				control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
			}
			if (catwalk && corner == 28 && hypotf(route[corner][0] - x, route[corner][1] - z) >= 0.16f) {
				break;
			}
			if (g_str_equal(from, "L2S2a.rfl") && corner == 2 && hypotf(x - 9.24f, z - 1.93f) > 0.45f) {
				break;
			}
			/* Reaching the ladder in XZ is not reaching its landing. */
			if (g_str_equal(from, "L4S1a.rfl") && corner == 1) {
				break;
			}
			if (route == shaft && corner == 6 && y < 35.4f) {
				break;
			}
			/* Line up with the hatch and descend before turning. */
			if (station && corner == 4 && (y > -37.0f
				|| hypotf(route[corner][0] - x, route[corner][1] - z) >= 0.12f)) {
				break;
			}
			corner++;
		}
		if (route != NULL) {
			dx = (corner < count ? route[corner][0] : ex) - x;
			dz = (corner < count ? route[corner][1] : ez) - z;
		} else if (lfx_level_route_corner(level, x, y + 1.2f, z, ex, ey, ez, &wx, &wz)) {
			dx = wx - x;
			dz = wz - z;
		} else {
			dx = ex - x;
			dz = ez - z;
		}
		yaw = atan2f(dx, dz);

		lfx_session_set_look(session, yaw, station && corner == 4 && hypotf(dx, dz) < 0.2f ? -1.55f : 0.0f);
		if (g_str_equal(from, "L11S3.rfl")) {
			/* Fire through the observation pane, then track the boss
			 * while crossing the ramp. */
			fire = aim_at_enemy(session);
			if (!fire && z < -137.0f && z > -141.0f && frames % 10 == 0
				&& lfx_session_get_ammo(session) > 0) {
				lfx_session_set_look(session, (gfloat)G_PI, -0.3f);
				fire = TRUE;
			}
		} else if (route == shaft && corner == 7) {
			/* Finish the jump before stopping to aim or reload. */
			fire = FALSE;
		} else {
			fire = aim_at_enemy(session);
		}
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& lfx_level_trigger_is_door(level, door)
			&& (lfx_level_switch_available(level, door, lfx_session_in_vehicle(session)) || door == index)
			&& !lfx_level_door_is_open(level, door)) {
			use = TRUE;
		}
		/* A sensor can be closer than the manual airlock it overlaps.
		 * Face the closed leaves and press Use, releasing between presses. */
		if (!fire && frames % 15 == 0 &&
			lfx_level_door_in_front(level, x, y + 1.2f, z, sinf(yaw), 0, cosf(yaw), &door) &&
			lfx_level_trigger_needs_use(level, door) &&
			lfx_level_switch_available(level, door, lfx_session_in_vehicle(session))) {
			use = TRUE;
		}
		if (lfx_level_train_stop(level) >= 0 && hypotf(x - ex, z - ez) < 5.0f) {
			use = FALSE;
		}
		if (g_str_equal(from, "L15S4.rfl")
			&& ((z > 65 && z < 74 && y > -4.5f && x < -159)
				|| (z < 34 && y > 0.0f))) {
			use = FALSE;
		}
		if (g_str_equal(from, "L17S1.rfl") && frames % 30 == 0
			&& lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& ((door >= 22 && door <= 25) || door == 10)) {
			use = TRUE;
		}
		if (g_str_equal(from, "L17S2.rfl") && frames % 30 == 0
			&& lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door) && door >= 35) {
			use = TRUE;
		}
		if (g_str_equal(from, "L17S3.rfl") && frames % 30 == 0
			&& lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& (door == 31 || door == 22 || door == 32)) {
			use = TRUE;
		}
		/* Call the car from its boarding apron. */
		if (g_str_equal(from, "L12S1.rfl") && g_str_equal(to, "L13S1.rfl")) {
			if (x < 0.0f && x > -50.0f) {
				g_assert_cmpfloat(y, >, 10.0f);
			}
			if (hypotf(x - 62.5f, z - 26.0f) < 1.0f && y > 0.0f && y < 0.5f) {
				use = TRUE;
			}
		}
		/* Crawl under the lip at the bottom of the shaft. */
		if (g_str_equal(from, "L7S4.rfl") && z > 5.9f && x > 74) {
			lfx_session_hold_key(GRL_KEY_C, TRUE);
			control_frame(menu, y > -36 ? LFX_MOVE_NONE : LFX_MOVE_FORWARD, FALSE, FALSE);
			lfx_session_hold_key(GRL_KEY_C, FALSE);
			continue;
		}
		/* Cover the escort while reinforcements arrive. */
		if (g_str_equal(from, "L19S3.rfl") && corner == 12 && frames < 4100) {
			control_frame(menu, LFX_MOVE_NONE, fire, FALSE);
			continue;
		}
		/* Try a blast when the player has spent two seconds against a panel. */
		if (frames % 120 == 0) {
			last_x = x;
			last_z = z;
		} else if (!fire && (!ward || corner >= 6) && route != NULL && frames % 120 == 119 &&
			!(g_str_equal(from, "L19S3.rfl") && corner >= 11) &&
			(!lfx_level_walk_exit(level, index) || hypotf(x - ex, z - ez) > 4 ||
				g_str_equal(from, "L3S2.rfl")) &&
			!(route == shaft && corner >= 6 && corner <= 9) &&
			!(g_str_equal(from, "L4S1a.rfl") && (corner == 1 || corner == 6)) && hypotf(x - last_x, z - last_z) < 2.0f) {
			/* Clear the overhead panel from inside the return duct. */
			if (catwalk && corner == 43 && lfx_session_eye_y(session) < y) {
				lfx_session_set_look(session, yaw, 1.2f);
			}
			g_assert_true(player_frame(menu, LFX_MOVE_NONE, FALSE, FALSE, TRUE, FALSE) == session);
			continue;
		}
		move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;
		if (g_str_equal(from, "L12S1.rfl") && corner == 8 && x > 60 && z > 20) {
			/* Land before operating the car. */
			move = LFX_MOVE_FORWARD;
		} else if (g_str_equal(from, "L15S4.rfl") && corner >= 19 && z > 34) {
			/* Drop through the split hatch before leaving the shaft. */
			move = z > 37 && z < 38.5f && y > -1 ? LFX_MOVE_NONE : LFX_MOVE_FORWARD;
		} else if (g_str_equal(from, "L3S2.rfl") && corner == count && z < -50) {
			/* Stay on the landing under the low exit lintel. */
			move = LFX_MOVE_FORWARD;
		} else if (g_str_equal(from, "L3S3.rfl") && corner == 4 && y > 26) {
			/* Break the glass walkway and drop into the conveyor hall. */
			lfx_session_set_look(session, yaw, -1.55f);
			g_assert_true(player_frame(menu, LFX_MOVE_NONE, FALSE, FALSE,
				frames % 30 == 0 && y > 38, FALSE) == session);
			continue;
		} else if (g_str_equal(from, "L19S3.rfl") && corner >= 4 && corner <= 7) {
			if ((corner == 5 || corner == 7) && hypotf(x - 37.5f, z - 95) <= 0.18f) {
				continue;
			}
			move = LFX_MOVE_FORWARD;
		} else if (g_str_equal(from, "L19S3.rfl") && corner >= 8 && corner <= 10) {
			/* Take off at the last grating, independent of reload timing. */
			if (x > 46.5f) {
				move |= LFX_MOVE_JUMP;
			}
		} else if (g_str_equal(from, "L12S1.rfl") && x > 74 && z > 160) {
			move = LFX_MOVE_FORWARD;
		} else if (ward && ((corner == 6 && y > -5.9f && z > 79.4f) ||
			(corner == 4 && z > 69.75f && z < 70.7f && y > -2.0f) ||
			(corner == 0 && y > 1.0f))) {
			/* Finish dropping through the hatch before walking sideways. */
			move = LFX_MOVE_NONE;
		} else if (g_str_equal(from, "L2S2a.rfl") && corner <= 4) {
			move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;
		} else if (ward) {
			move = LFX_MOVE_FORWARD;
		} else if (g_str_equal(from, "L20S2.rfl") && x < 380.0f) {
			/* Stay low beneath the ductwork. */
			move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;
		} else if (g_str_equal(from, "L3S4.rfl") && x > 8 && z < -22 && x < 27) {
			/* Combat changes the arrival time at the broken floor. */
			if (x > 14) {
				move |= LFX_MOVE_JUMP;
			}
		} else if (route == shaft && (corner == 5 || corner == 6)) {
			/* Approach the narrow ladder squarely on foot. */
			move = LFX_MOVE_FORWARD;
		} else if (catwalk && corner >= 28 && corner <= 35) {
			/* Stay on the narrow return path instead of jumping off its edge. */
			move = LFX_MOVE_FORWARD;
		} else if (catwalk && corner <= 3 && z < 161 && y < -41) {
			move |= LFX_MOVE_JUMP;
		} else if (catwalk && frames >= 840 && frames < 1100) {
			if (z < 136.4f && z > 135.7f && y < -27.9f) {
				move |= LFX_MOVE_JUMP;
			}
		} else if ((g_str_equal(from, "L13S1.rfl") && z > -3 && z < 12) ||
			(g_str_equal(from, "L15S1.rfl") && x < 205 && x > 190)) {
			move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;
		} else if (g_str_equal(from, "L10S4.rfl") && corner >= 21) {
			/* Drop below the ice shelf before turning into the tunnel. */
			move = corner == 27 && y > -111 ? LFX_MOVE_NONE : LFX_MOVE_FORWARD;
		} else if (g_str_equal(from, "L10S4.rfl") && x > 450.0f && y < -41.65f) {
			move |= LFX_MOVE_JUMP;
		} else if (g_str_equal(from, "L8S4.rfl") && z < 134 && z > 115) {
			/* Use the walkway edges: reloads shift the arrival frame. */
			if ((z < 128 && z > 126.8f) || (z < 121.66f && z > 120.5f)) {
				move |= LFX_MOVE_JUMP;
			}
		} else if (g_str_equal(from, "L8S4.rfl") && frames >= 420) {
			if (frames % 60 == 33) {
				move |= LFX_MOVE_JUMP;
			}
		} else if (g_str_equal(from, "L4S5.rfl") && frames >= 350) {
			/* Jump from the rim before the drop, even when the
			 * approach around the support costs an extra frame. */
			if ((corner == 4 && x > 122) || (corner > 4 && frames % 60 == 3)) {
				move |= LFX_MOVE_JUMP;
			}
		} else if (!(station && corner == 4 && hypotf(dx, dz) < 1.1f) && (route != shaft || corner < 6)
			&& !(g_str_equal(from, "L17S2.rfl") && corner == count)
			&& frames % 60 == jump_phase) {
			move |= LFX_MOVE_JUMP;
		}
		/* These call switches are separate from the moving door slabs. */
		if (route == shaft && frames % 30 == 0
			&& lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door) && door <= 2) {
			use = TRUE;
		}
		/* The split gate has a separate wall switch. */
		if (g_str_equal(from, "L18S3.rfl") && hypotf(x + 196.85f, z - 350.47f) < 2 &&
			frames % 6 == 0 && !lfx_level_door_is_open(level, 1)) {
			use = TRUE;
		}
		if ((g_str_equal(from, "L9S4.rfl") || g_str_equal(from, "L2S1.rfl")) && frames % 30 == 0
			&& lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door) && door == 1) {
			use = TRUE;
		}
		if (g_str_equal(from, "L4S1a.rfl")) {
			if (corner == 1 && x < 29 && y > 70) {
				use = FALSE;
				move = LFX_MOVE_FORWARD;
			}
			/* Operate the timed gate from inside the switch volume.
			 * Keep the ammunition while its two delays count down. */
			if (corner == 4 && hypotf(x - 35.26f, z - 76.62f) < 2 && frames % 6 == 0) {
				use = TRUE;
			}
		}
		/* Stand in the hangar car until the departure timer fires. */
		if (hangar && y > 0 && hypotf(x - 43.62f, z - 14.56f) < 0.7f) {
			move = LFX_MOVE_NONE;
			use = FALSE;
		}
		/* Walk off the descending lift without recalling it. */
		if (hangar && x > 40.0f && y < -5.0f) {
			use = FALSE;
			move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;
		}
		if (use && lfx_level_trigger_at(level, x, y + 0.9f, z, lfx_session_in_vehicle(session), &door)
			&& lfx_level_walk_exit(level, door)) {
			use = FALSE;
		}
		control_frame(menu, (use || fire) ? LFX_MOVE_NONE : move, fire, use);
		/* A facing door can win over a closer switch in the same volume.
		 * Check the last position before dereferencing any old map data. */
		if (lfx_session_get_level(session) != level) {
			g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
			g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, to);
			return;
		}
	}
	g_test_message(
		"frames %d dead %d feet %.1f %.1f %.1f health %.1f",
		frames,
		lfx_session_is_dead(session),
		x,
		y,
		z,
		lfx_session_get_health(session)
	);
	g_assert_false(lfx_session_is_dead(session));
	if (frames >= 8000) {
		gfloat fx = (corner < count ? route[corner][0] : ex) - x;
		gfloat fz = (corner < count ? route[corner][1] : ez) - z;
		gfloat d;
		guint t;

		if (lfx_level_raycast(level, x, y + 1, z, fx, 0, fz, 5, NULL, NULL, NULL, &d)) {
			g_test_message("Blocked at corner %u, obstruction %.2f m ahead", corner, d);
		}
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &t)) {
			g_test_message("Trigger %u, open %d", t, lfx_level_door_is_open(level, t));
		}
	}
	if (g_strcmp0(lfx_session_get_shot(session), "exit pending") != 0) {
		g_assert_true(reached);
		g_assert_true(lfx_level_trigger_armed(level, index));
		/* Release Use after a door switch so the boundary receives
		 * a fresh press, even when both volumes overlap. */
		if (g_str_equal(from, "L6S3.rfl") || g_str_equal(from, "L5S2.rfl") ||
			g_str_equal(from, "L9S4.rfl")) {
			lfx_session_set_look(session, atan2f(ex - x, ez - z), 0);
			control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
		}
		control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
		/* A nearby door can consume the first press at the boundary. */
		if (lfx_session_get_level(session) == level &&
			!g_strcmp0(lfx_session_get_shot(session), "door open")) {
			control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
			control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
		}
	}
	/* A delayed boundary needs simulation time after the Use press. */
	if (g_strcmp0(lfx_session_get_shot(session), "exit pending") == 0) {
		for (frames = 0; frames < 1800 && lfx_session_get_level(session) == level; frames++) {
			control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
		}
	}
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, to);

}

/* Follow the flight corridor at varying altitudes. The same movement
 * flags as the window drive the aircraft, including the shaft hatch. */
static void
fly_canyon(
	LfxSession *menu,
	LfxSession *session
){
	static const gfloat course[][3] = {
		{ -195, -21, 63 }, { -147, -21, 51 }, { -127, -21, 39 }, { -103, -25, 15 },
		{ -83, -21, -9 }, { -71, -9, -21 }, { -55, -9, -17 }, { -39, -9, -5 },
		{ 1, -13, -5 }, { 41, 7, 7 }, { 53, 15, 7 }, { 85, 15, -5 },
		{ 89, 15, -9 }, { 153, 11, 7 }, { 177, 7, 11 }, { 205, 23, 19 },
		{ 209, 19, 19 }, { 229, 23, 19 }, { 233, 19, 19 }, { 273, 11, -21 },
		{ 277, 15, -25 }, { 281, 3, -65 }, { 290, 2, -68 }, { 299.3, 1, -68.5 }
	};
	LfxLevel *level;
	guint target;
	guint frames;
	guint near;

	level = lfx_session_get_level(session);
	g_assert_cmpstr(lfx_level_get_file_name(level), ==, "L7S3.rfl");
	g_assert_true(lfx_session_in_vehicle(session));
	g_assert_cmpint(lfx_session_get_ammo(session), ==, 900);
	target = 0;
	for (frames = 0; frames < 6000; frames++) {
		gfloat x, y, z;
		gfloat dx, dy, dz;
		gboolean hatch;

		g_assert_false(lfx_session_is_dead(session));
		g_assert_true(lfx_session_get_level(session) == level);
		lfx_session_get_feet(session, &x, &y, &z);
		hatch = lfx_level_trigger_at(level, x, y + 0.9f, z, TRUE, &near) && near == 2;
		dx = course[target][0] - x;
		dy = course[target][1] - y;
		dz = course[target][2] - z;
		if (hypotf(hypotf(dx, dz), dy) < 0.17f) {
			target++;
			if (target == G_N_ELEMENTS(course)) {
				break;
			}
			dx = course[target][0] - x;
			dy = course[target][1] - y;
			dz = course[target][2] - z;
		}
		lfx_session_set_look(session, atan2f(dx, dz), atan2f(dy, hypotf(dx, dz)));
		if (aim_at_enemy(session)) {
			control_frame(menu, LFX_MOVE_NONE, TRUE, FALSE);
			continue;
		}
		control_frame(menu, frames < 115 ? LFX_MOVE_JUMP : LFX_MOVE_FORWARD,
			FALSE, hatch && frames % 15 == 0);
	}
	g_assert_cmpuint(target, ==, G_N_ELEMENTS(course));
	g_assert_cmpint(lfx_session_get_ammo(session), <, 900);
	control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "exit pending");
	for (frames = 0; frames < 90 && lfx_session_get_level(session) == level; frames++) {
		control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
	}
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L7S4.rfl");
	g_assert_false(lfx_session_in_vehicle(session));
}

/* Both pairs of blades in the passage must clear the player's path. */
static void
walk_split_gate(
	LfxSession *menu,
	GPtrArray  *names
){
	static const gfloat cave[][2] = {
		{ -96, -5 }, { -91, 2 }, { -79, 2 }, { -74, -6 }, { -70, -6 },
		{ -60, -6 }, { -60, 10 }, { -53, 19 }, { -50, 26 }, { -49, 31 },
		{ -42, 36 }, { -30, 36 }, { -25, 33 }, { -16, 33 }, { -10, 40 },
		{ -1, 42 }, { 19, 43 }, { 28, 39 }, { 34, 41 }, { 42, 37 },
		{ 46, 32 }, { 47, 17 }, { 52, 8 }
	};

	walk_to_exit(menu, names, "L9S4.rfl", "L10S1.rfl", cave, G_N_ELEMENTS(cave));
}

/* Follow both passages from the lake to the next complex. */
static void
walk_caverns(
	LfxSession *session,
	GPtrArray  *names
){
	static const gfloat tunnel[][2] = {
		{ -13, 7 }, { -12, 17 }, { 2, 19 }, { 3, 21 }, { 7, 23.5f },
		{ 11, 23.8f }, { 15, 22 }, { 18.5f, 19 }, { 19, 10 }, { 19, 4 },
		{ 24, 1 }, { 35, 1 }
	};

	walk_to_exit(session, names, "L9S3.rfl", "L9S4.rfl", tunnel, G_N_ELEMENTS(tunnel));
	walk_split_gate(session, names);
}

/* A single round must clear both sides of the pane. The adjoining
 * frame remains solid even when a second shot hits it directly. */
static void
test_window_shot(void)
{
	const gfloat origin[] = { 55.4f, -64.8f, -138.0f };
	const gfloat frame[] = { 55.4f, -63.25f, -138.0f };
	const gfloat dir[] = { 0.0f, 0.0f, -1.0f };
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L11S3.rfl", &error);
	g_autoptr(LfxSession) play = lfx_session_new(level);
	gfloat before;
	gfloat after;

	g_assert_no_error(error);
	/* The blast shutters cover the glass until the player enters
	 * the control room and operates the door. */
	g_assert_true(lfx_session_prepare(play, NULL));
	lfx_session_set_feet(play, 54.34f, -65.9f, -136.68f);
	lfx_session_set_look(play, G_PI, 0);
	lfx_session_tick(play, 0, FALSE, TRUE, FALSE, FALSE, 1.0f / 60);
	g_assert_true(lfx_level_door_is_open(level, 2));
	g_assert_true(lfx_level_raycast(level, frame[0], frame[1], frame[2], 0, 0, -1,
		4, NULL, NULL, NULL, &before));
	g_assert_false(lfx_level_shatter_window(level, origin, dir, 1.0f));
	g_assert_true(lfx_level_shatter_window(level, origin, dir, 4.0f));
	g_assert_false(lfx_level_raycast(level, origin[0], origin[1], origin[2], 0, 0, -1,
		4, NULL, NULL, NULL, NULL));
	g_assert_false(lfx_level_shatter_window(level, frame, dir, 4.0f));
	g_assert_true(lfx_level_raycast(level, frame[0], frame[1], frame[2], 0, 0, -1,
		4, NULL, NULL, NULL, &after));
	g_assert_cmpfloat_with_epsilon(before, after, 0.001f);
}

/* Exercise the two caverns from a fresh session as a gate regression. */
static void
test_split_gate(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(GPtrArray) names = lfx_campaign_level_names(install);
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L9S3.rfl", &error);
	g_autoptr(LfxSession) session = NULL;

	g_assert_no_error(error);
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	walk_caverns(session, names);
}

/* Visit the control between the two gates before crossing the right
 * opening. Closed leaves now span the entire doorway. */
static const gfloat mine_gates[][2] = {
	{ 58, -88 }, { 52, -81 }, { 44, -66 }, { 49, -58 }, { 47.7f, -46.48f },
	{ 49, -50 }, { 53.5f, -49 }, { 53.5f, -43 }, { 53.5f, -38 }, { 53.5f, -33 }, { 47, -24 },
	{ 47, -17 }, { 45.5f, -9.5f }
};

/* Run the same walk in isolation for faster diagnosis. */
static void
test_l2s1_walked_exit(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(GPtrArray) names = lfx_campaign_level_names(install);
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L2S1.rfl", &error);
	g_autoptr(LfxSession) session = NULL;

	g_assert_no_error(error);
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	walk_to_exit(session, names, "L2S1.rfl", "L2S2a.rfl", mine_gates, G_N_ELEMENTS(mine_gates));
}

/*
 * L7S1's later Load_Level is t10, not the checkpoint door that
 * reloads L6S3.  The walk starts at the player start, follows the
 * floor route, and uses that volume.  No teleport.
 */
static void
test_l7s1_walked_exit(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint index;
	gfloat ex;
	gfloat ey;
	gfloat ez;
	gfloat x;
	gfloat y;
	gfloat z;
	gint frames;
	gboolean reached;
	const gchar *before;

	install = open_install();
	names = lfx_campaign_level_names(install);
	level = lfx_level_load_named(install, "L7S1.rfl", &error);
	g_assert_no_error(error);
	g_assert_true(stored_exit(
		level,
		names,
		campaign_index_of(names, "L7S1.rfl"),
		"L7S2.rfl",
		&index,
		&ex,
		&ey,
		&ez
	));
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	before = lfx_level_get_file_name(lfx_session_get_level(session));
	reached = FALSE;
	for (frames = 0; frames < 12000 && !reached; frames++) {
		gfloat wx;
		gfloat wz;
		gfloat dx;
		gfloat dz;
		gfloat yaw;
		gfloat threat;
		guint door;
		gboolean fire;
		gboolean use;

		if (lfx_session_is_dead(session)) {
			break;
		}
		level = lfx_session_get_level(session);
		lfx_session_get_feet(session, &x, &y, &z);
		fire = FALSE;
		use = FALSE;
		/* Clear the rock corner before turning east. The direct route
		 * clips the wall that used to vanish on trigger activation. */
		if (x < 15.0f && z < 17.25f) {
			dx = 14.0f - x;
			dz = 18.0f - z;
		} else if (x < 24.0f) {
			dx = 24.0f - x;
			dz = 18.0f - z;
		} else if (lfx_level_route_corner(level, x, y + 1.2f, z, ex, ey, ez, &wx, &wz)) {
			dx = wx - x;
			dz = wz - z;
		} else {
			dx = ex - x;
			dz = ez - z;
		}
		yaw = atan2f(dx, dz);
		lfx_session_set_look(session, yaw, 0.0f);
		/*
		 * Fire only when the route look already faces a hostile.
		 * Turning toward one spends the step off the corridor.
		 */
		if (lfx_session_get_ammo(session) > 0 && hostile_in_front(session, &threat)) {
			gfloat gap;

			gap = threat - yaw;
			while (gap > 3.14159265f) {
				gap -= 6.2831853f;
			}
			while (gap < -3.14159265f) {
				gap += 6.2831853f;
			}
			if (gap < 0.4f && gap > -0.4f) {
				fire = TRUE;
			}
		}
		/*
		 * A door the capsule is already inside opens.  Opening
		 * every overlapping volume cuts the floor under the
		 * route, which is how door 48 dropped this walk.
		 */
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& lfx_level_trigger_is_door(level, door)
			&& !lfx_level_door_is_open(level, door)
			&& door != index) {
			gfloat tx;
			gfloat ty;
			gfloat tz;
			gfloat radius;
			gfloat len;

			lfx_level_trigger_position(level, door, &tx, &ty, &tz, &radius);
			len = sqrtf(dx * dx + dz * dz);
			/*
			 * A floor ray is a hit on every step.  The door
			 * centre has to sit on the wish, or a volume the
			 * route walks through opens and cuts the floor.
			 */
			if (len > 0.2f
				&& ((tx - x) * dx + (tz - z) * dz) / len > 0.3f
				&& lfx_level_raycast(
				level,
				x,
				y + 1.0f,
				z,
				dx / len,
				0.0f,
				dz / len,
				1.4f,
				NULL,
				NULL,
				NULL,
				&ty
			) && ty < 1.1f) {
				use = TRUE;
			}
			(void)radius;
		}
		lfx_session_tick(
			session,
			use ? LFX_MOVE_NONE : (LFX_MOVE_FORWARD | LFX_MOVE_SPRINT),
			fire,
			use,
			FALSE,
			FALSE,
			1.0f / 60.0f
		);
		reached = lfx_session_get_level(session) != level;
	}
	g_test_message(
		"frames %d dead %d feet %.1f %.1f %.1f health %.1f",
		frames,
		lfx_session_is_dead(session),
		x,
		y,
		z,
		lfx_session_get_health(session)
	);
	g_assert_false(lfx_session_is_dead(session));
	g_assert_true(reached);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L7S2.rfl");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), !=, before);
	(void)ey;
}

/* Reproduce the two above-ceiling saves from the visual campaign.
 * The weapon ray must start in the same enclosed space as the camera. */
static void
test_campaign_camera(void)
{
	static const struct {
		const gchar *map;
		gfloat x, y, z, yaw, floor, roof;
	} cases[] = {
		{ "L3S2.rfl", -8.3616f, 33.6395f, -48.9866f, 1.581f, 30.63f, 33.63f },
		{ "L8S1.rfl", 5.7084f, 3.36f, 61.6096f, -0.049f, 0.875f, 2.375f }
	};
	g_autoptr(LfxInstall) install = open_install();
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(LfxLevel) level = lfx_level_load_named_file(install, cases[i].map, NULL);
		g_autoptr(LfxSession) session = lfx_session_new(level);
		gfloat eye, distance;

		if (i == 1) {
			guint count;

			/* Trigger 1 covers the duct bend. Trigger 0 overlaps the
			 * corridor corner on the far side of the hatch. */
			lfx_level_open_door(level, 1);
			g_assert_true(lfx_level_door_is_open(level, 1));
			count = lfx_level_get_n_triangles(level);
			g_assert_false(lfx_level_door_cut(level, 1));
			g_assert_false(lfx_level_door_cut(level, 0));
			g_assert_cmpuint(lfx_level_get_n_triangles(level), ==, count);
		}
		g_assert_true(lfx_session_prepare(session, NULL));
		lfx_session_set_feet(session, cases[i].x, cases[i].y, cases[i].z);
		lfx_session_set_look(session, cases[i].yaw, 0);
		eye = lfx_session_eye_y(session);
		g_assert_cmpfloat(eye, >, cases[i].floor + 0.5f);
		g_assert_cmpfloat(eye, <, cases[i].roof - 0.1f);
		g_assert_true(lfx_session_hitscan(session, &distance));
		g_assert_cmpfloat(distance, <, 4.0f);
	}
}

/* A use at the entry must leave the staircase and ward walls intact. */
static void
test_entry_walls(void)
{
	static const gchar *maps[] = { "L2S3.rfl", "L8S2.rfl" };
	g_autoptr(LfxInstall) install = open_install();
	guint i;

	for (i = 0; i < G_N_ELEMENTS(maps); i++) {
		g_autoptr(LfxLevel) level = lfx_level_load_named_file(install, maps[i], NULL);
		gfloat x, y, z;
		guint door, count;

		lfx_level_get_player_start(level, &x, &y, &z);
		g_assert_true(lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door));
		g_assert_true(lfx_level_trigger_is_door(level, door));
		lfx_level_open_door(level, door);
		count = lfx_level_get_n_triangles(level);
		g_assert_false(lfx_level_door_cut(level, door));
		g_assert_cmpuint(lfx_level_get_n_triangles(level), ==, count);
	}
}

/* Sample the moving tram ceiling. A fallback colour has neither a
 * material name nor a UV area, even if the geometry is still solid. */
static void
test_tram_material(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(LfxLevel) level = lfx_level_load_named_file(install, "L14S3.rfl", NULL);
	const gfloat start[] = { -536.83f, -1.7f, -166.02f };
	const gfloat up[] = { 0, 1, 0 };
	LrgCollisionHit hit;
	const gchar *name = NULL;
	gfloat a, b, c, d, e, f;

	g_assert_true(lrg_collision_mesh_raycast(lfx_level_collision(level, NULL), start, up, 2, &hit));
	g_assert_true(lfx_level_face_texture(level, hit.triangle, &name, &a, &b, &c, &d, &e, &f));
	g_assert_nonnull(name);
	g_assert_cmpfloat(fabsf((c-a)*(f-b) - (e-a)*(d-b)), >, 0.0001f);
}

static void
test_vehicle_controls(void)
{
	static const struct {
		const gchar *map;
		guint actor;
		const gchar *weapon;
	} cases[] = {
		{ "L1S2.rfl", 0, "Driller" },
		{ "L7S2.rfl", 2, "Fighter Minigun" },
		{ "L10S1.rfl", 1, "Jeep Gun" },
		{ "L15S1.rfl", 0, "APC Minigun" },
		{ "train02.rfl", 1, "Submarine Cannon" },
		{ "L10S2.rfl", 3, NULL }
	};
	g_autoptr(LfxInstall) install = open_install();
	guint i;

	/* Isolate the boarding and save paths from navigation. Each class
	 * also has a walked approach in training or the campaign. */
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(LfxSession) play = lfx_session_new_menu(install);
		g_autoptr(GFileIOStream) stream = NULL;
		g_autoptr(GFile) slot = NULL;
		g_autofree gchar *path = NULL;
		gfloat x, y, z, hull;
		gint ammo;
		guint tick;

		g_test_message("Boarding %s actor %u", cases[i].map, cases[i].actor);
		g_assert_true(lfx_session_load_level(play, install, cases[i].map, NULL));
		lfx_level_hostile_position(lfx_session_get_level(play), cases[i].actor, &x, &y, &z);
		lfx_session_set_feet(play, x, y, z);
		player_frame(play, 0, FALSE, FALSE, FALSE, TRUE);
		if (!cases[i].weapon) {
			g_assert_false(lfx_session_in_vehicle(play));
			continue;
		}
		g_assert_true(lfx_session_in_vehicle(play));
		g_assert_cmpstr(lfx_session_get_weapon(play), ==, cases[i].weapon);
		ammo = lfx_session_get_ammo(play);
		for (tick = 0; tick < 12; tick++) {
			player_frame(play, LFX_MOVE_FORWARD, TRUE, FALSE, FALSE, FALSE);
		}
		if (ammo) {
			g_assert_cmpint(lfx_session_get_ammo(play), <, ammo);
		}
		ammo = lfx_session_get_ammo(play);
		lfx_session_damage(play, 20);
		hull = lfx_session_get_health(play);
		g_assert_cmpfloat(hull, <, 100);
		player_frame(play, 0, FALSE, FALSE, FALSE, TRUE);
		g_assert_false(lfx_session_in_vehicle(play));
		slot = g_file_new_tmp("lfx-parked-XXXXXX", &stream, NULL);
		g_assert_true(g_io_stream_close(G_IO_STREAM(stream), NULL, NULL));
		path = g_file_get_path(slot);
		g_assert_true(lfx_session_write_save(play, path, NULL));
		g_assert_true(lfx_session_read_save(play, path, NULL));
		g_assert_true(g_file_delete(slot, NULL, NULL));
		player_frame(play, 0, FALSE, FALSE, FALSE, FALSE);
		player_frame(play, 0, FALSE, FALSE, FALSE, TRUE);
		g_assert_true(lfx_session_in_vehicle(play));
		g_assert_cmpstr(lfx_session_get_weapon(play), ==, cases[i].weapon);
		g_assert_cmpint(lfx_session_get_ammo(play), ==, ammo);
		g_assert_cmpfloat_with_epsilon(lfx_session_get_health(play), hull, 0.01f);
		lfx_session_damage(play, 10000);
		g_assert_true(lfx_session_is_dead(play));
	}
}

/* Compare the actual collision vertices, including lid edges. A saved
 * open flag alone previously passed even when nothing moved. */
static GArray *
part_vertices(LfxLevel *level, gint part)
{
	GArray *points = g_array_new(FALSE, FALSE, sizeof(gfloat));
	guint i;

	for (i = 0; i < lfx_level_get_n_triangles(level); i++) {
		gfloat v[9];

		if (lfx_level_face_mover(level, i) == part) {
			g_assert_true(lfx_level_collision_triangle(level, i, v, v+1, v+2, v+3, v+4, v+5, v+6, v+7, v+8));
			g_array_append_vals(points, v, 9);
		}
	}
	return points;
}

/* Measure the closed collision faces against the doorway, independently
 * of the brush transform. A sideways leaf can still pass a Use test. */
static void
test_brush_orientation(void)
{
	static const struct {
		const gchar *map;
		guint part;
		gfloat width_x, width_z;
	} cases[] = {
		{ "train01.rfl", 0, 4, 3 },
		{ "train01.rfl", 1, 1.125f, 0.125f },
		{ "train01.rfl", 9, 0.125f, 1.125f },
		{ "L1S2.rfl", 3, 0.25f, 2.5f },
		{ "L1S2.rfl", 17, 1.75f, 0.75f },
		{ "L2S1.rfl", 3, 5.438f, 0.6f },
		{ "L10S4.rfl", 0, 6.75f, 7 },
		{ "L11S3.rfl", 4, 6, 2.25f }
	};
	g_autoptr(LfxInstall) install = open_install();
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(LfxLevel) level = lfx_level_load_named(install, cases[i].map, NULL);
		g_autoptr(GArray) vertices = part_vertices(level, cases[i].part);
		gfloat x0 = G_MAXFLOAT, z0 = G_MAXFLOAT, x1 = -G_MAXFLOAT, z1 = -G_MAXFLOAT;
		guint j;

		g_test_message("%s part %u", cases[i].map, cases[i].part);
		g_assert_cmpuint(vertices->len, >, 0);
		for (j = 0; j < vertices->len; j += 3) {
			const gfloat *v = &g_array_index(vertices, gfloat, j);

			x0 = MIN(x0, v[0]);
			x1 = MAX(x1, v[0]);
			z0 = MIN(z0, v[2]);
			z1 = MAX(z1, v[2]);
		}
		g_assert_cmpfloat_with_epsilon(x1 - x0, cases[i].width_x, 0.005f);
		g_assert_cmpfloat_with_epsilon(z1 - z0, cases[i].width_z, 0.005f);
	}
}

/* Walk across the threshold without a weapon, Use or terrain cuts. */
static void
test_threshold_doors(void)
{
	static const struct {
		const gchar *map;
		guint trigger;
		gfloat x, y, z, direction;
	} cases[] = {
		{ "L2S2a.rfl", 33, 2, -4.99f, 10.25f, 1 },
		{ "L3S3.rfl", 20, 69, 25.01f, -102.75f, -1 }
	};
	g_autoptr(LfxInstall) install = open_install();
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(LfxLevel) level = lfx_level_load_named(install, cases[i].map, NULL);
		g_autoptr(LfxSession) play = lfx_session_new(level);
		gfloat z, sign = cases[i].direction;
		guint tick;

		g_assert_true(lfx_session_prepare(play, NULL));
		lfx_session_set_feet(play, cases[i].x, cases[i].y, cases[i].z - sign * 3);
		lfx_session_set_look(play, sign > 0 ? 0 : G_PI, 0);
		g_assert_false(lfx_level_door_is_open(level, cases[i].trigger));
		for (tick = 0; tick < 70; tick++) {
			lfx_session_tick(play, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		}
		g_assert_true(lfx_level_door_is_open(level, cases[i].trigger));
		lfx_session_get_feet(play, NULL, NULL, &z);
		g_assert_cmpfloat((z - cases[i].z) * sign, >, 1);
	}
}

static gboolean
check_hinge(LfxLevel *map, LfxLevel *level, LfxLevel *restored, gint part)
{
	g_autoptr(GArray) before = part_vertices(map, part);
	g_autoptr(GArray) after = part_vertices(level, part);
	g_autoptr(GArray) loaded = part_vertices(restored, part);
	gfloat x, y, z, high = 0, radius = 0, motion = 0, height = 0;
	guint i;

	g_assert_cmpuint(before->len, >, 0);
	g_assert_cmpuint(before->len, ==, after->len);
	g_assert_cmpmem(after->data, after->len * sizeof(gfloat), loaded->data, loaded->len * sizeof(gfloat));
	lfx_level_mover_travel(map, part, &x, &y, &z, NULL, NULL, NULL);
	for (i = 0; i < before->len; i += 3) {
		const gfloat *a = &g_array_index(before, gfloat, i);
		const gfloat *b = &g_array_index(after, gfloat, i);

		height = MAX(height, fabsf(a[1] - y));
		radius = MAX(radius, hypotf(a[0] - x, a[2] - z));
		high = MAX(high, b[1] - y);
		motion = MAX(motion, hypotf(a[0] - b[0], a[2] - b[2]));
	}
	g_assert_cmpfloat(motion, >, 0.1f);
	/* Both supply box sizes are 75 cm deep. The full width must
	 * remain horizontal when the short dimension swings upright. */
	if (height < 0.09f && radius < 1) {
		g_assert_cmpfloat_with_epsilon(high, 0.68f, 0.06f);
		g_assert_cmpfloat(motion, <, 1);
		return TRUE;
	}
	return FALSE;
}

static void
test_switch_links(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(GPtrArray) maps = lfx_campaign_level_names(install);
	g_autoptr(GPtrArray) training = lfx_campaign_training_names(install);
	guint m, checked = 0, lids = 0;

	/* Structural coverage: isolate each button on a fresh map. The
	 * walked tests separately cover reaching and unlocking controls. */
	for (m = 0; m < maps->len + training->len; m++) {
		const gchar *name = m < maps->len ? maps->pdata[m] : training->pdata[m - maps->len];
		g_autoptr(LfxLevel) map = lfx_level_load_named(install, name, NULL);
		guint i;

		for (i = 0; i < lfx_level_get_n_triggers(map); i++) {
			g_autoptr(LfxLevel) level = NULL;
			g_autoptr(LfxSession) play = NULL;
			g_autoptr(GString) state = g_string_new("\n");
			gint j;

			if (!lfx_level_trigger_needs_use(map, i) || !lfx_level_switch_available(map, i, FALSE)) {
				continue;
			}
			for (j = 0; j < lfx_level_trigger_n_links(map, i); j++) {
				gint k = lfx_level_switch_part(map, i, j);

				if (k >= 0) {
					g_autofree gchar *record = NULL;

					if (!play) {
						gfloat x, y, z;
						guint tick;

						level = lfx_level_load_named(install, name, NULL);
						play = lfx_session_new(level);
						g_assert_true(lfx_session_prepare(play, NULL));
						lfx_level_trigger_position(level, i, &x, &y, &z, NULL);
						lfx_session_set_feet(play, x, y - 0.9f, z);
						for (tick = 0; tick < 4; tick++) {
							lfx_session_tick(play, 0, FALSE, tick == 0, FALSE, FALSE, 1.0f / 60);
						}
						lfx_level_save_platforms(level, state);
					}
					record = g_strdup_printf("platform %d ", k);
					if (!strstr(state->str, record)) {
						g_error("%s switch %u did not move part %d", name, i, k);
					}
					if (lfx_level_mover_key(map, k, 0) >= 0 && lfx_level_mover_key(map, k, 1) < 0) {
						g_autoptr(LfxLevel) restored = lfx_level_load_named(install, name, NULL);

						g_assert_true(lfx_level_load_platforms(restored, state->str, NULL));
						lids += check_hinge(map, level, restored, k);
					}
					checked++;
				}
			}
		}
	}
	g_test_message("Checked %u manual mover links", checked);
	g_assert_cmpuint(lids, ==, 61);
	g_assert_cmpuint(checked, ==, 344);
}

static void
test_training_sub(void)
{
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(LfxSession) menu = lfx_session_new_menu(install);
	g_autoptr(GFileIOStream) stream = NULL;
	g_autoptr(GFile) slot = g_file_new_tmp("lfx-sub-XXXXXX", &stream, NULL);
	g_autofree gchar *path = g_file_get_path(slot);
	LfxSession *play;
	gfloat x, y, z, depth;
	gint ammo;
	guint tick;

	/* Walk off the dock and board from the surface. */
	g_assert_true(g_io_stream_close(G_IO_STREAM(stream), NULL, NULL));
	g_assert_true(lfx_shell_choose_front(lfx_session_get_shell(menu), 3, NULL));
	g_assert_true(lfx_shell_take_pending_start(lfx_session_get_shell(menu)));
	g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 1, NULL));
	play = lfx_shell_session(lfx_session_get_shell(menu));
	g_assert_true(lfx_session_load_level(play, install, "train02.rfl", NULL));
	{
		const guint8 *model;
		gsize size;

		/* An invisible marker can still be boarded. Check the same
		 * model lookup that the on-foot renderer uses. */
		model = lfx_level_actor_model(lfx_session_get_level(play), 1, &size);
		g_assert_nonnull(model);
		g_assert_cmpuint(lfx_level_submesh_count(model, size), >, 0);
	}
	lfx_session_set_look(play, G_PI_2, 0);
	for (tick = 0; tick < 320; tick++) {
		player_frame(menu, LFX_MOVE_FORWARD, FALSE, tick == 125, FALSE, FALSE);
	}
	/* Dive on foot first: boarding alone also worked on solid water. */
	lfx_session_get_feet(play, &x, &depth, &z);
	g_assert_cmpfloat(depth, <, -6.1f);
	lfx_session_set_look(play, G_PI_2, -1.2f);
	for (tick = 0; tick < 16; tick++) {
		player_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE);
	}
	lfx_session_get_feet(play, &x, &y, &z);
	g_assert_cmpfloat(y, <, depth - 0.8f);
	g_assert_true(lfx_level_liquid_surface(lfx_session_get_level(play), x, lfx_session_eye_y(play), z, NULL));
	player_frame(menu, 0, FALSE, FALSE, FALSE, TRUE);
	g_assert_true(lfx_session_in_vehicle(play));
	g_assert_cmpstr(lfx_session_get_weapon(play), ==, "Submarine Cannon");
	lfx_session_get_feet(play, &x, &depth, &z);
	ammo = lfx_session_get_ammo(play);
	lfx_session_set_look(play, G_PI_2, -1.2f);
	for (tick = 0; tick < 12; tick++) {
		player_frame(menu, LFX_MOVE_FORWARD, TRUE, FALSE, FALSE, FALSE);
	}
	lfx_session_get_feet(play, &x, &y, &z);
	g_assert_cmpfloat(y, <, depth - 0.5f);
	g_assert_cmpint(lfx_session_get_ammo(play), <, ammo);
	ammo = lfx_session_get_ammo(play);
	g_assert_true(lfx_session_write_save(play, path, NULL));
	g_assert_true(lfx_session_read_save(play, path, NULL));
	g_assert_true(g_file_delete(slot, NULL, NULL));
	g_assert_cmpstr(lfx_session_get_weapon(play), ==, "Submarine Cannon");
	for (tick = 0; tick < 12; tick++) {
		player_frame(menu, LFX_MOVE_JUMP, FALSE, FALSE, FALSE, FALSE);
	}
	lfx_session_get_feet(play, &x, &depth, &z);
	g_assert_cmpfloat(depth, >, y + 0.5f);
	player_frame(menu, 0, FALSE, FALSE, FALSE, TRUE);
	g_assert_false(lfx_session_in_vehicle(play));
	player_frame(menu, 0, FALSE, FALSE, FALSE, FALSE);
	player_frame(menu, 0, FALSE, FALSE, FALSE, TRUE);
	g_assert_true(lfx_session_in_vehicle(play));
	g_assert_cmpint(lfx_session_get_ammo(play), ==, ammo);
}

/* Isolate the ladder and fence grips, starting on the approach side
 * of each surface. Sweep the view while holding W, then let go. */
static void
test_training_climb(void)
{
	static const gfloat grips[][2] = { { 12.69f, -64.62f }, { 12.75f, -59.61f } };
	g_autoptr(LfxInstall) install = open_install();
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "train01.rfl", NULL);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(grips); i++) {
		g_autoptr(LfxSession) play = lfx_session_new(level);
		gfloat y;
		guint tick;

		g_assert_true(lfx_session_prepare(play, NULL));
		lfx_session_set_feet(play, grips[i][0], -7.85f, grips[i][1]);
		for (tick = 0; tick < 55; tick++) {
			lfx_session_set_look(play, tick * 0.1f, tick < 8 ? 0.55f : -0.6f);
			lfx_session_move(play, LFX_MOVE_FORWARD, 1.0f / 60);
		}
		lfx_session_get_feet(play, NULL, &y, NULL);
		g_assert_cmpfloat(y, >, -4);
	}
}

static void
test_training_maps(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GPtrArray) names = NULL;
	guint i;

	install = open_install();
	names = lfx_campaign_training_names(install);
	g_assert_cmpuint(names->len, ==, 2);
	for (i = 0; i < names->len; i++) {
		g_autoptr(GError) error = NULL;
		g_autoptr(LfxLevel) level = NULL;

		level = lfx_level_load_named(install, g_ptr_array_index(names, i), &error);
		g_assert_no_error(error);
		assert_playable(level);
		if (!g_ascii_strcasecmp(names->pdata[i], "train01.rfl")) {
			g_autoptr(LfxSession) menu = lfx_session_new_menu(install);
			LfxSession *play;
			gfloat x, y, z;
			gfloat button_y, start_y;
			guint tick;

			/* Facing is the first vector, not the X component of
			 * each vector. The lift starts facing diagonally. */
			lfx_level_get_player_facing(level, &x, &y, &z);
			g_assert_cmpfloat_with_epsilon(x, 0.798f, 0.001f);
			g_assert_cmpfloat_with_epsilon(y, 0, 0.001f);
			g_assert_cmpfloat_with_epsilon(z, -0.603f, 0.001f);

			/* Wait at spawn for the delayed car, then walk past the split doors. */
			g_assert_true(lfx_shell_choose_front(lfx_session_get_shell(menu), 3, NULL));
			g_assert_true(lfx_shell_take_pending_start(lfx_session_get_shell(menu)));
			g_assert_true(lfx_shell_select(lfx_session_get_shell(menu), 1, NULL));
			play = lfx_shell_session(lfx_session_get_shell(menu));
			lfx_session_get_feet(play, &x, &y, &z);
			g_assert_cmpfloat(y, >, 17);
			start_y = y;
			for (tick = 0; tick < 120; tick++) {
				player_frame(menu, 0, FALSE, FALSE, FALSE, FALSE);
			}
			lfx_session_get_feet(play, &x, &y, &z);
			g_assert_cmpfloat(y, >, 6);
			g_assert_cmpfloat(y, <, 17);
			/* The car's switch is a separate model attached by UID. */
			g_assert_true(lfx_level_clutter_at(lfx_session_get_level(play), 0,
				NULL, NULL, NULL, &button_y, NULL));
			g_assert_cmpfloat_with_epsilon(button_y - y, 18.91f - start_y, 0.15f);
			for (; tick < 420; tick++) {
				player_frame(menu, 0, FALSE, FALSE, FALSE, FALSE);
			}
			lfx_session_get_feet(play, &x, &y, &z);
			g_assert_cmpfloat_with_epsilon(y, -8.0f, 0.2f);
			lfx_session_set_look(play, G_PI, 0);
			for (tick = 0; tick < 120; tick++) {
				player_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE);
			}
			lfx_session_get_feet(play, &x, &y, &z);
			g_assert_cmpfloat(z, <, -4.0f);
			g_assert_false(lfx_session_is_dead(play));
			/* Walk up to the next split gate. Only E should move it. */
			for (tick = 0; tick < 310; tick++) {
				player_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE);
			}
			lfx_session_get_feet(play, &x, &y, &z);
			g_assert_cmpfloat(z, <, -25);
			g_assert_cmpfloat(z, >, -28.2f);
			player_frame(menu, 0, FALSE, TRUE, FALSE, FALSE);
			for (tick = 0; tick < 60; tick++) {
				player_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE, FALSE, FALSE);
			}
			lfx_session_get_feet(play, &x, &y, &z);
			g_assert_cmpfloat(z, <, -30);
		}
	}
}

int
main(
	int    argc,
	char **argv
){
	/* Suppress the per-key automation trace, retaining warnings. */
	SetTraceLogLevel(4);
	if (argc >= 3 && !strcmp(argv[1], "--jev") && !strcmp(argv[2], "--no-sound")) {
		g_autoptr(GError) error = NULL;
		g_autoptr(LrgDecider) judge = lrg_decider_new("jev", &error);

		if (!judge) {
			g_printerr("%s\n", error->message);
			return 1;
		}
		if (argc == 4) {
			guint64 slot;

			if (!g_ascii_string_to_unsigned(argv[3], 10, 1, 100, &slot, NULL)) {
				return 2;
			}
			resume_at = slot;
		} else if (argc != 3) {
			return 2;
		}
		lrg_decider_set_timeout_ms(judge, 10000);
		pilot = judge;
		test_campaign_reached();
		g_print("Complete visits=%u judgments=%u fire=%u advance=%u resumed=%u\n",
			visit, judgments, fired, advanced, resume_at);
		return 0;
	}
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/campaign/every-level", test_every_campaign_level);
	g_test_add_func("/campaign/camera-clearance", test_campaign_camera);
	g_test_add_func("/campaign/entry-walls", test_entry_walls);
	g_test_add_func("/campaign/tram-material", test_tram_material);
	g_test_add_func("/campaign/exit-advances", test_exit_advances);
	g_test_add_func("/campaign/retry-entry", test_retry_entry);
	g_test_add_func("/campaign/stored-exits-chain", test_stored_exits_chain);
	g_test_add_func("/campaign/loading-zones", test_loading_zones);
	g_test_add_func("/campaign/vehicle-exit", test_vehicle_exit);
	g_test_add_func("/campaign/training", test_training_maps);
	g_test_add_func("/campaign/training-climb", test_training_climb);
	g_test_add_func("/campaign/training-sub", test_training_sub);
	g_test_add_func("/campaign/switch-links", test_switch_links);
	g_test_add_func("/campaign/brush-orientation", test_brush_orientation);
	g_test_add_func("/campaign/threshold-doors", test_threshold_doors);
	g_test_add_func("/campaign/vehicle-controls", test_vehicle_controls);
	g_test_add_func("/campaign/walked-exit", test_walked_exit);
	g_test_add_func("/campaign/l1s1-walked-exit", test_l1s1_walked_exit);
	g_test_add_func("/campaign/mine-boundary-save", test_mine_boundary_save);
	g_test_add_func("/campaign/l2s1-walked-exit", test_l2s1_walked_exit);
	g_test_add_func("/campaign/window-shot", test_window_shot);
	g_test_add_func("/campaign/split-gate", test_split_gate);
	g_test_add_func("/campaign/l7s1-walked-exit", test_l7s1_walked_exit);
	g_test_add_func("/campaign/l1s2-vehicle-drive", test_l1s2_vehicle_drive);
	g_test_add_func("/campaign/reached", test_campaign_reached);
	g_test_add_func("/campaign/tunnel-wall", test_tunnel_wall);
	g_test_add_func("/campaign/mover-door-walk", test_mover_door_walk);
	return g_test_run();
}

/*
 * L1S2's stored Driller01 is the vehicle.  Drive it with the shipped
 * tick into the stored vehicle volume.  A wall stops the capsule, so
 * the aim is the volume the file stored, not a teleport.  Use there
 * loads the next campaign file.
 */
static void
test_l1s2_vehicle_drive(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint i;
	guint n;
	gboolean found;
	gfloat vx;
	gfloat vy;
	gfloat vz;
	gfloat tx;
	gfloat ty;
	gfloat tz;
	gfloat radius;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat start_x;
	gint frames;
	gboolean reached;
	const gchar *before;

	install = open_install();
	level = lfx_level_load_named(install, "L1S2.rfl", &error);
	g_assert_no_error(error);
	found = FALSE;
	vx = 0.0f;
	vy = 0.0f;
	vz = 0.0f;
	n = lfx_level_get_n_hostiles(level);
	for (i = 0; i < n; i++) {
		const gchar *klass;

		klass = lfx_level_entity_class(level, i);
		if (klass != NULL && g_ascii_strcasecmp(klass, "Driller01") == 0) {
			lfx_level_hostile_position(level, i, &vx, &vy, &vz);
			found = TRUE;
			break;
		}
	}
	g_assert_true(found);
	found = FALSE;
	tx = 0.0f;
	ty = 0.0f;
	tz = 0.0f;
	radius = 0.0f;
	n = lfx_level_get_n_triggers(level);
	for (i = 0; i < n; i++) {
		gfloat dx;
		gfloat dz;

		if (!lfx_level_trigger_needs_vehicle(level, i)) {
			continue;
		}
		lfx_level_trigger_position(level, i, &tx, &ty, &tz, &radius);
		dx = tx - vx;
		dz = tz - vz;
		if (dx * dx + dz * dz < 40.0f * 40.0f) {
			found = TRUE;
			break;
		}
	}
	g_assert_true(found);
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	before = lfx_level_get_file_name(level);
	lfx_session_set_feet(session, vx, vy, vz);
	player_frame(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE);
	g_assert_true(lfx_session_in_vehicle(session));
	/* Loading a mounted save must rebuild the wider driving capsule
	 * and retain the vehicle's own position and remaining hull. */
	{
		g_autoptr(LfxSession) restored = lfx_session_new_menu(install);
		g_autoptr(GFileIOStream) stream = NULL;
		g_autoptr(GFile) slot = g_file_new_tmp("lfx-vehicle-XXXXXX", &stream, &error);
		g_autofree gchar *path = NULL;

		g_assert_no_error(error);
		g_assert_true(g_io_stream_close(G_IO_STREAM(stream), NULL, &error));
		path = g_file_get_path(slot);
		lfx_session_damage(session, 10);
		g_assert_true(lfx_session_write_save(session, path, &error));
		g_assert_true(lfx_session_read_save(restored, path, &error));
		g_assert_true(g_file_delete(slot, NULL, &error));
		g_assert_no_error(error);
		g_assert_true(lfx_session_in_vehicle(restored));
		g_assert_cmpstr(lfx_session_get_weapon(restored), ==, "Driller");
		g_assert_cmpint(lfx_session_get_ammo(restored), ==, 0);
		g_assert_cmpfloat(lfx_session_get_health(restored), ==, lfx_session_get_health(session));
		lfx_session_get_feet(restored, &x, &y, &z);
		g_assert_cmpfloat_with_epsilon(x, vx, 0.001f);
		g_assert_cmpfloat_with_epsilon(z, vz, 0.001f);
	}
	lfx_session_get_feet(session, &start_x, &y, &z);
	/*
	 * Aim at a wall beside the vehicle.  The sweep must stop the
	 * step.  An unblocked add would cross that gap.
	 */
	lfx_session_set_look(session, -1.5707963f, 0.0f);
	for (frames = 0; frames < 40; frames++) {
		lfx_session_tick(
			session,
			LFX_MOVE_FORWARD,
			FALSE,
			FALSE,
			FALSE,
			FALSE,
			1.0f / 60.0f
		);
	}
	lfx_session_get_feet(session, &x, &y, &z);
	g_assert_cmpfloat(fabsf(x - start_x), <, 8.0f);
	lfx_session_set_feet(session, vx, vy, vz);
	reached = FALSE;
	for (frames = 0; frames < 400; frames++) {
		gfloat yaw;
		gfloat dx;
		gfloat dz;

		lfx_session_get_feet(session, &x, &y, &z);
		dx = tx - x;
		dz = tz - z;
		/*
		 * The session tests the point a metre above the feet.
		 * An XZ-only check stops short of that volume.
		 */
		if (lfx_level_trigger_at(lfx_session_get_level(session), x, y + 0.9f, z, TRUE, NULL)) {
			guint inside;

			if (lfx_level_trigger_at(
				lfx_session_get_level(session),
				x, y + 0.9f, z, TRUE, &inside
			) && lfx_level_trigger_needs_vehicle(lfx_session_get_level(session), inside)) {
				reached = TRUE;
				break;
			}
		}
		yaw = atan2f(dx, dz);
		lfx_session_set_look(session, yaw, 0.0f);
		lfx_session_tick(
			session,
			LFX_MOVE_FORWARD,
			FALSE,
			FALSE,
			FALSE,
			FALSE,
			1.0f / 60.0f
		);
	}
	g_assert_true(reached);
	lfx_session_get_feet(session, &x, &y, &z);
	g_test_message(
		"reached feet %.2f %.2f %.2f volume %.2f %.2f %.2f r %.2f veh %d",
		x, y, z, tx, ty, tz, radius,
		lfx_session_in_vehicle(session) ? 1 : 0
	);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), !=, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, before);
}

/*
 * Continue in the session opened by New Game. Walk up to the stored
 * vehicle before pressing V so that the entire approach uses collision.
 */
static void
test_campaign_reached(void)
{
	g_autoptr(LfxSession) menu = NULL;
	LfxSession *session;
	guint index;
	gfloat ex;
	gfloat ez;
	gfloat x;
	gfloat y;
	gfloat z;
	gint frames;
	const gchar *file;

	menu = walk_from_new_game();
	session = lfx_shell_session(lfx_session_get_shell(menu));
	/*
	 * L1S2 is left by the stored driller, not by the player start.
	 * Drive through the yard and tunnel to the actual load boundary.
	 */
	if (pilot_enter(session, "L1S2.rfl")) {
		guint i;
		guint n;
		gboolean found;
		gfloat vx;
		gfloat vy;
		gfloat vz;
		gfloat tx;
		gfloat tz;
		guint corner = 0;
		static const gfloat route[][2] = {
			{ -25, -96 }, { -15, -102 }, { -6, -110 }, { 1, -111 },
			{ 6, -110 }, { 12, -109 }, { 13, -100 }, { 18, -99 }, { 32, -96 }, { 39, -88 },
			{ 50, -73 }, { 61, -65 }, { 86, -63 }, { 110, -63 },
			{ 124, -57 }, { 131, -43 }, { 132, -14 }
		};

		found = FALSE;
		vx = 0.0f;
		vy = 0.0f;
		vz = 0.0f;
		n = lfx_level_get_n_hostiles(lfx_session_get_level(session));
		for (i = 0; i < n; i++) {
			const gchar *klass;

			klass = lfx_level_entity_class(lfx_session_get_level(session), i);
			if (klass != NULL && g_ascii_strcasecmp(klass, "Driller01") == 0) {
				lfx_level_hostile_position(lfx_session_get_level(session), i, &vx, &vy, &vz);
				found = TRUE;
				break;
			}
		}
		g_assert_true(found);
		/* Steering targets trace the north rim of the pit and the outer ramp.
		 * Only look and movement input can change the player's position. */
		for (frames = 0; frames < 6000; frames++) {
			gfloat wx;
			gfloat wz;
			LfxLevel *level;
			LfxMove move;
			gboolean use;
			guint door;

			level = lfx_session_get_level(session);
			g_assert_cmpstr(lfx_level_get_file_name(level), ==, "L1S2.rfl");
			lfx_session_get_feet(session, &x, &y, &z);
			if (!lfx_session_get_ammo(session)) {
				control_frame(menu, LFX_MOVE_RELOAD, FALSE, FALSE);
			}

			if (hypotf(vx - x, vz - z) < 2.0f && fabsf(vy - y) < 2.0f) {
				break;
			}
			g_assert_false(lfx_session_is_dead(session));
			if (aim_at_enemy(session)) {
				player_frame(menu, LFX_MOVE_NONE, TRUE, FALSE, FALSE, FALSE);
				continue;
			}
			while (corner < G_N_ELEMENTS(route)
				&& hypotf(route[corner][0] - x, route[corner][1] - z) < 1.0f) {
				corner++;
			}
			wx = corner < G_N_ELEMENTS(route) ? route[corner][0] : vx;
			wz = corner < G_N_ELEMENTS(route) ? route[corner][1] : vz;
			lfx_session_set_look(session, atan2f(wx - x, wz - z), 0.0f);
			move = LFX_MOVE_FORWARD | LFX_MOVE_SPRINT;
			if (frames % 60 == 25) {
				move |= LFX_MOVE_JUMP;
			}
			use = lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
				&& lfx_level_trigger_is_door(level, door) && !lfx_level_door_is_open(level, door);
			player_frame(menu, move, FALSE, use, FALSE, FALSE);
		}
		g_test_message("Driller approach corner %u feet %.2f %.2f %.2f", corner, x, y, z);
		g_assert_cmpint(frames, <, 6000);
		player_frame(menu, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE);
		g_assert_true(lfx_session_in_vehicle(session));
		{
			static const gfloat haul[][2] = {
				{ 131, -10 }, { 131, 16 }, { 128, 30 }, { 120, 42 },
				{ 109, 52 }, { 93, 61 }, { 70, 62 }, { 52, 62 }, { 48, 66 },
				{ 51, 76 }, { 55, 86 }, { 58, 96 }
			};

			corner = 0;
			for (frames = 0; frames < 2100; frames++) {
				guint inside;
				LfxLevel *level;
				gboolean use;

				level = lfx_session_get_level(session);
				lfx_session_get_feet(session, &x, &y, &z);
				g_assert_false(lfx_session_is_dead(session));
				while (corner + 1 < G_N_ELEMENTS(haul)
					&& hypotf(haul[corner][0] - x, haul[corner][1] - z) < 1.0f) {
					corner++;
				}
				tx = haul[corner][0];
				tz = haul[corner][1];
				lfx_session_set_look(session, atan2f(tx - x, tz - z), 0.0f);
				use = lfx_level_trigger_at(level, x, y + 0.9f, z, TRUE, &inside)
					&& lfx_level_trigger_is_door(level, inside)
					&& !lfx_level_door_is_open(level, inside);
				control_frame(menu, LFX_MOVE_FORWARD, FALSE, use);
				if (lfx_session_get_level(session) != level) {
					g_assert_false(use);
					break;
				}
			}
			g_assert_cmpint(frames, <, 2100);
		}
		g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
		file = lfx_level_get_file_name(lfx_session_get_level(session));
		g_assert_cmpstr(file, ==, "L1S3.rfl");
	}
	/*
	 * L1S3's later exit sits on a floor the start cannot walk to.
	 * The long vertical mover is the shaft.  Its call is the linked
	 * volume at the open pose, beside the platform.  Use there drops
	 * the car.  Use again rides it.  The walk then enters the later
	 * Load_Level.  No feet are planted after the player start.
	 */
	if (pilot_enter(session, "L1S3.rfl")) {
		guint mi;
		gint key;
		gfloat span;
		gfloat best_span;
		gfloat mx;
		gfloat my;
		gfloat mz;
		gfloat mdx;
		gfloat mdy;
		gfloat mdz;
		gfloat cx;
		gfloat cy;
		gfloat cz;
		gfloat open_y;
		gboolean found;
		gboolean called;
		gboolean rode;

		best_span = 0.0f;
		key = -1;
		mi = 0;
		found = FALSE;
		for (index = 0; index < lfx_level_get_n_movers(lfx_session_get_level(session)); index++) {
			if (!lfx_level_mover_span(lfx_session_get_level(session), index, &span)) {
				continue;
			}
			if (!lfx_level_mover_travel(
				lfx_session_get_level(session), index, &mx, &my, &mz, &mdx, &mdy, &mdz
			)) {
				continue;
			}
			if (fabsf(span) < 8.0f || fabsf(mdx) > 0.5f || fabsf(mdz) > 0.5f) {
				continue;
			}
			if (fabsf(span) <= best_span) {
				continue;
			}
			best_span = fabsf(span);
			mi = index;
			key = lfx_level_mover_key(lfx_session_get_level(session), index, 0);
			found = TRUE;
		}
		g_assert_true(found);
		g_assert_true(lfx_level_mover_travel(
			lfx_session_get_level(session), mi, &mx, &my, &mz, &mdx, &mdy, &mdz
		));
		g_assert_true(lfx_level_mover_span(lfx_session_get_level(session), mi, &span));
		open_y = my + span;
		found = FALSE;
		cx = 0.0f;
		cy = 0.0f;
		cz = 0.0f;
		lfx_session_get_feet(session, &x, &y, &z);
		for (index = 0; index < lfx_level_get_n_triggers(lfx_session_get_level(session)); index++) {
			gint nth;
			gint nk;
			gboolean linked;
			gfloat tx;
			gfloat ty;
			gfloat tz;
			gfloat radius;
			gfloat flat;
			gfloat d2;

			if (lfx_level_trigger_is_door(lfx_session_get_level(session), index)) {
				continue;
			}
			nk = lfx_level_trigger_n_links(lfx_session_get_level(session), index);
			linked = FALSE;
			for (nth = 0; nth < nk; nth++) {
				if (lfx_level_trigger_link_at(lfx_session_get_level(session), index, nth) == key) {
					linked = TRUE;
					break;
				}
			}
			if (!linked) {
				continue;
			}
			lfx_level_trigger_position(lfx_session_get_level(session), index, &tx, &ty, &tz, &radius);
			if (fabsf(ty - open_y) > 8.0f) {
				continue;
			}
			flat = (tx - mx) * (tx - mx) + (tz - mz) * (tz - mz);
			if (flat > 16.0f * 16.0f) {
				continue;
			}
			d2 = (tx - x) * (tx - x) + (tz - z) * (tz - z);
			if (!found || d2 < (cx - x) * (cx - x) + (cz - z) * (cz - z)) {
				cx = tx;
				cy = ty;
				cz = tz;
				found = TRUE;
			}
			(void)radius;
		}
		g_assert_true(found);
		called = FALSE;
		for (frames = 0; frames < 8000 && !called; frames++) {
			gfloat wx;
			gfloat wz;
			gfloat dx;
			gfloat dz;
			gfloat yaw;
			gboolean use;
			guint inside;

			g_assert_false(lfx_session_is_dead(session));
			lfx_session_get_feet(session, &x, &y, &z);
			use = FALSE;
			if ((x - cx) * (x - cx) + (z - cz) * (z - cz) < 16.0f
				&& lfx_level_trigger_at(
					lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &inside
				)) {
				gint nth;
				gint nk;

				nk = lfx_level_trigger_n_links(lfx_session_get_level(session), inside);
				for (nth = 0; nth < nk; nth++) {
					if (lfx_level_trigger_link_at(
						lfx_session_get_level(session), inside, nth
					) == key) {
						use = TRUE;
						break;
					}
				}
			}
			if (use) {
				gfloat before_y;

				before_y = y;
				control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
				control_frame(menu, LFX_MOVE_NONE, FALSE, FALSE);
				control_frame(menu, LFX_MOVE_NONE, FALSE, TRUE);
				lfx_session_get_feet(session, &x, &y, &z);
				g_assert_cmpfloat(y, >, before_y + 2.0f);
				called = TRUE;
				break;
			}
			if (lfx_level_route_corner(
				lfx_session_get_level(session),
				x, y + 1.2f, z, cx, cy, cz, &wx, &wz
			)) {
				dx = wx - x;
				dz = wz - z;
			} else {
				dx = cx - x;
				dz = cz - z;
			}
			yaw = atan2f(dx, dz);
			lfx_session_set_look(session, yaw, 0.0f);
			control_frame(menu, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, FALSE, FALSE);
		}
		g_assert_true(called);
		{
			gfloat best_d;
			gboolean have_exit;

			have_exit = FALSE;
			best_d = 0.0f;
			ex = 0.0f;
			ez = 0.0f;
			lfx_session_get_feet(session, &x, &y, &z);
			for (index = 0; index < lfx_level_get_n_triggers(lfx_session_get_level(session)); index++) {
				gint nth;
				gint nk;
				gfloat tx;
				gfloat ty;
				gfloat tz;
				gfloat radius;
				gfloat d2;

				nk = lfx_level_trigger_n_links(lfx_session_get_level(session), index);
				for (nth = 0; nth < nk; nth++) {
					gint event_index;
					const gchar *kind;
					const gchar *text;

					event_index = lfx_level_event_for_uid(
						lfx_session_get_level(session),
						lfx_level_trigger_link_at(lfx_session_get_level(session), index, nth)
					);
					if (event_index < 0) {
						continue;
					}
					kind = lfx_level_event_kind(lfx_session_get_level(session), (guint)event_index);
					text = lfx_level_event_text(lfx_session_get_level(session), (guint)event_index);
					if (kind == NULL || g_ascii_strcasecmp(kind, "Load_Level") != 0) {
						continue;
					}
					if (text == NULL
						|| g_ascii_strcasecmp(text, "L1S3") == 0
						|| g_ascii_strcasecmp(text, "L1S3.rfl") == 0) {
						continue;
					}
					lfx_level_trigger_position(
						lfx_session_get_level(session), index, &tx, &ty, &tz, &radius
					);
					if (fabsf(ty - y) > 8.0f) {
						continue;
					}
					d2 = (tx - x) * (tx - x) + (tz - z) * (tz - z);
					if (!have_exit || d2 < best_d) {
						ex = tx;
						ez = tz;
						best_d = d2;
						have_exit = TRUE;
					}
					(void)radius;
				}
			}
			g_assert_true(have_exit);
		}
		rode = FALSE;
		for (frames = 0; frames < 800 && !rode; frames++) {
			gfloat dx;
			gfloat dz;
			gfloat yaw;

			lfx_session_get_feet(session, &x, &y, &z);
			dx = ex - x;
			dz = ez - z;
			if (dx * dx + dz * dz < 0.01f) {
				dx = -1.0f;
				dz = 0.0f;
			}
			yaw = atan2f(dx, dz);
			lfx_session_set_look(session, yaw, 0.0f);
			control_frame(menu, LFX_MOVE_FORWARD, FALSE, FALSE);
			rode = !g_strcmp0(lfx_session_get_shot(session), "next level");
		}
		g_assert_true(rode);
		g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
		file = lfx_level_get_file_name(lfx_session_get_level(session));
		g_assert_cmpstr(file, ==, "L2S1.rfl");
		lfx_session_get_feet(session, &x, &y, &z);
		g_test_message(
			"arrived L2S1 feet %.1f %.1f %.1f health %.1f ammo %d weapon %s",
			x, y, z,
			lfx_session_get_health(session),
			lfx_session_get_ammo(session),
			lfx_session_get_weapon(session)
		);
	}
	{
		g_autoptr(LfxInstall) install = open_install();
		g_autoptr(GPtrArray) names = lfx_campaign_level_names(install);

		static const gfloat passage[][2] = {
			/* Pick up the handgun through the side airlock. */
			{ 2, 3.3f }, { 6, 3.3f }, { 9.24f, 1.93f }, { 6, 3.3f }, { 2, 3.3f },
			{ 2, 8 }, { 2, 14 }, { 14, 14 }, { 27, 18 }, { 27, 28 },
			/* Follow the corridor through both threshold doors rather
			 * than relying on ammunition to breach the partition. */
			{ 50, 28 }, { 50, 38.5f }, { 44, 38.5f }, { 35, 46.5f },
			{ 12, 46.5f }, { 12, 51.5 }, { 3.75, 51.5 }, { 3.75, 56 }, { -3.25, 56 }
		};

		/* Circle the pit and take the ramp up to the far doorway. */
		static const gfloat ramp[][2] = {
			{ -44, -19 }, { -32, -22 }, { -22, -22 }, { -21, -6 }, { -13.5f, -7.6f },
			{ -12, -6 }, { -4, -5 }, { -4, 4 }, { -6, 10 }, { 7, 10 }, { 12, 9 },
			{ 12, -6 }, { 12, -17 }, { 19, -17 }
		};

		/* The call switch also operates the landing gates. */
		static const gfloat lift_hall[][2] = {
			{ -24, 14 }, { 0, 14 }, { 0, -8 }, { -22, -8 }, { -22, -15 },
			{ -23, -26 }, { -23, -43 }, { -21, -49 }, { -12, -49 }, { -7, -49 }
		};

		/* Cross the upper gallery before descending to the exit. */
		static const gfloat gallery[][2] = {
			{ 50, -92 }, { 60, -92 }, { 60, -77 }, { 75, -77 },
			{ 75, -98 }, { 69, -98 }, { 69, -111 }
		};

		/* Follow the connecting hall and turn toward the last gate. */
		static const gfloat lower_hall[][2] = {
			{ -29, -26 }, { -19, -26 }, { -19, -9 }, { -18, 27 }, { 8, 28 },
			{ 8, -26 }, { 30, -26 }, { 30, -37 }, { 47, -37 }, { 47, -44 }, { 47, -54 }
		};

		/* Ride the descending platform and leave at the intermediate landing. */
		static const gfloat descent[][2] = {
			{ 25, 107 }, { 32, 106.9f }, { 32, 103 }, { 44, 99 }, { 35, 77 }, { 41, 76 },
			{ 41, 69 }, { 57, 34 }, { 62, 29 }
		};

		/* Cross the lower valley, double back along the ramp and follow the ridge. */
		static const gfloat ridge[][2] = {
			{ 64, 28 }, { 68, 22 }, { 55, 14 }, { 43, 9 }, { 39, 0 },
			{ 41, -7 }, { 47, -6 }, { 51, -3 }, { 56.5, 0 }, { 56.5, -3 },
			{ 53, -5 }, { 51, -7 }, { 45, -12 }, { 39, -18 }, { 34, -23 },
			{ 30, -31 }, { 34, -39 }, { 43, -48 }
		};

		/* Stay on the catwalk as it turns alongside the shaft. */
		static const gfloat catwalk[][2] = {
			{ 58, -58 }, { 65, -59 }, { 76, -59 }, { 79, -58 }, { 79, -48 },
			{ 85, -48 }, { 90.7, -47 }, { 90.7, -40 }, { 93, -39 }, { 101, -39 },
			{ 101, -45 }
		};

		/* Jump for the beam and follow it to the upper tunnel. */
		static const gfloat bridge[][2] = {
			{ 100, -81 }, { 107, -82 }, { 112, -84 }, { 121, -85 }, { 122, -75 },
			{ 115, -75 }, { 115, -71 }, { 117, -71 }, { 117, -65 }, { 114, -64 },
			{ 114, -60 }, { 115, -53 }, { 116, -38 }
		};

		/* Take the shared entrance across the shaft to the far passage. */
		static const gfloat junction[][2] = {
			{ 117, -24 }, { 118, -15 }, { 118, -8 }, { 123.5f, -6.8f }, { 127, -3 }, { 124, 1 },
			{ 128, 4 }, { 140, 1 }, { 140, -20 }
		};

		/* Follow the walkway around the pit to the linked door. */
		static const gfloat plant[][2] = {
			{ 140, -31 }, { 146, -43 }, { 150, -52 }, { 156, -56 }, { 175, -56 },
			{ 187, -56 }, { 194, -62 }, { 194, -86 }, { 189, -93 }, { 192, -98 },
			{ 194, -105 }, { 201, -111 }, { 210, -113 }, { 222, -113 }, { 222, -125 }
		};

		/* Take the level side of the gate beside the raised divider. */
		static const gfloat gates[][2] = {
			{ -4, -7 }, { 17, -7 }, { 17, -62 }, { 13, -64 }, { 13, -70 },
			{ 14, -72 }, { 14, -87 }
		};

		/* Follow the switchback down to the lower exit. */
		static const gfloat switchback[][2] = {
			{ -3, 16 }, { -12, 15 }, { -12, 3 }, { -39, 3 }, { -39, -28 },
			{ -44, -28 }, { -44, -9 }, { -52, -9 }
		};

		/* Descend through the hatch at the fourth turn before heading
		 * along the lower corridor to the track. */
		static const gfloat tram[][2] = {
			{ -44.6, -20 }, { -45, -22 }, { -55, -20 },
			{ -60, -20 }, { -63.3, -21.45 }, { -63, -32 }, { -70, -32 }, { -70, -26 },
			/* Visit the changing room before climbing to the timed exit. */
			{ -174, -26 }, { -179, -36 }, { -185.5, -36 }, { -185.5, -32 },
			{ -185.5, -36 }, { -183, -36 }, { -183, -27 }, { -185.5, -27 },
			{ -185, -34 }
		};

		/* Follow the long corridor past the overlapping door volumes. */
		static const gfloat corridor[][2] = {
			{ 11, -4.6 }, { 1, -4.6 }, { 1, 0.88 }, { 1, 3 }, { 1, 12 }, { 4, 27 }, { 45, 27 },
			{ 50, 35 }, { 57, 40 }, { 90, 44 }, { 99, 44 }
		};

		/* Use the lower hallway beneath the overhead walkway. */
		static const gfloat underpass[][2] = {
			{ -59, 9 }, { -58.6f, 11.5f }, { -54, 11.5f }, { -20, 9 }, { -12, 10 }, { -10, 0 },
			{ 6, 0 }, { 6, 10 }, { 65, 11 }, { 72, 21 }, { 85, 21 },
			{ 85, -5 }
		};

		/* Turn away from the checkpoint and follow the winding passage. */
		static const gfloat bend[][2] = {
			{ 12, 12 }, { 14, 18 }, { 24, 18 }, { 31, 12 }, { 32, 0 },
			{ 33, -8 }, { 40, -13 }, { 43, -18 }, { 51, -20 }
		};

		/* Walk under the ramp, descend to the hangar and approach the aircraft. */
		static const gfloat hangar[][2] = {
			{ -27, -36 }, { -17, -36 }, { -10, -34 }, { -10, -21 }, { -3, -21 },
			{ -1, -10 }, { -1, 0 }, { -4, 1 }, { -4, 14 }, { 2, 18 },
			{ 10, 15 }, { 15, 14.5 }, { 18, 14.5 }, { 43, 15 }, { 58, 15 }
		};

		/* Descend through the central opening to the lower passage. */
		static const gfloat pit[][2] = {
			{ 34, 24 }, { 34, 0 }, { 49, 0 }, { 58, 0 }, { 68, 0 },
			{ 76, 10 }
		};

		/* Follow the two perpendicular ward corridors. */
		static const gfloat ward[][2] = {
			{ 5.87, 60.8 }, { 6.7, 62 }, { 13.1, 62 }, { 14.15, 63.4 },
			{ 14.15, 79.7 }, { 12.1, 80 }, { 14.5, 80 }, { 14.5, 76 },
			{ 22, 76 }, { 22, 138 }, { 28, 138 }
		};

		/* Stay on the outside of the central rooms. */
		static const gfloat perimeter[][2] = {
			{ 42, 6 }, { 42, 37 }, { -6, 37 }
		};

		/* Go around the partition between the two doorways. */
		static const gfloat partition[][2] = {
			{ -25, 12 }, { -21, 8.6 }, { -15, 8.6 }, { -15, 16.5 }, { -10, 16.5 },
			{ -10, 5 }, { -13, 3 }, { -15, 0 }, { -21, -2 }
		};

		/* Take the raised walkway past the lab and through the paired doors. */
		static const gfloat lab[][2] = {
			{ -15, 153 }, { -27, 152 }, { -27, 131 }, { -28.5, 117 }, { -28.5, 110 },
			{ -40, 110 }, { -55, 108 }, { -65, 103 }, { -75, 98 }, { -79, 93 },
			{ -83, 95 }
		};

		/* Follow the rim around the ravine before turning back to the exit. */
		static const gfloat ravine[][2] = {
			{ -24, 53 }, { -30, 43 }, { -30, 36 }, { -22, 24 }, { -22, 21 },
			{ -26, 14 }, { -26, 10 }, { -26, -5 }, { -35, -10 }, { -36, -22 },
			{ -30, -32 }, { -16, -37 }, { -5, -36 }, { 8, -30 }, { 9, -22 },
			{ 2, -19 }, { 1, -9 }, { -4, 4 }, { -4, 24 }, { 18, 25 },
			{ 26, 17 }
		};

		/* Follow the bank around the bend to the narrow passage. */
		static const gfloat bank[][2] = {
			{ 139, -57 }, { 131, -55 }, { 124, -54 }, { 120, -52 }, { 114, -48 },
			{ 111, -46 }, { 112, -32 }, { 109, -20 }, { 110, -15 }, { 112, -12 },
			{ 114, -8 }, { 118, -5 }, { 127, 1 }, { 131, 6 }, { 134, 9 },
			{ 136.9, 10 }, { 136.9, 14 }, { 136, 15 }
		};

		/* Stay on the winding road past the parked vehicles. */
		static const gfloat pass[][2] = {
			{ -89, 14 }, { -78, 12 }, { -34, 12 }, { -27, 10 }, { -23, 6 },
			{ -22, -5 }, { -26, -16 }, { -26, -25 }, { -21, -36 }, { -12, -44 },
			{ -3, -49 }, { 5, -49 }, { 14, -36 }, { 12, -27 }, { 13, -12 },
			{ 18, 0 }, { 29, 8 }, { 50, 10 }, { 68, 12 }, { 82, 25 },
			{ 96, 28 }, { 113, 34 }, { 118, 47 }
		};

		/* Follow the high road to the west pool. */
		static const gfloat highway[][2] = {
			{ 105, -52 }, { 96, -43 }, { 83, -40 }, { 59, -40 }, { 44, -40 },
			{ 34, -44 }, { 30, -61 }, { 21, -65 }, { 8, -65 }, { -4, -58 },
			{ -18, -55 }, { -25, -48 }, { -28, -38 }, { -28, -13 }, { -27, -8 },
			{ -26, 3 }, { -25, 13 }
		};

		/* Surface at the bank and take the descending passage to the lower exit. */
		static const gfloat descent_road[][2] = {
			{ 463, 212 }, { 454, 209 }, { 447, 204 }, { 440, 196 }, { 445, 184 },
			{ 447, 166 }, { 439, 153 }, { 429, 157 }, { 419, 168 }, { 414, 183 },
			{ 410, 192 }, { 397, 197 }, { 380, 203 }, { 374, 205 }, { 372, 211 },
			{ 373, 217 }, { 377, 222 }, { 384, 225 }, { 392, 231 }, { 402, 233 },
			{ 409, 231 }, { 408, 222 }, { 408, 219 }, { 418, 215 },
			/* Open the split floor at its wall panel before diving. */
			{ 431, 217 }, { 433, 225 }, { 437, 217 },
			{ 429, 216 }, { 420, 210 }, { 412, 200 }, { 405, 194 }, { 396, 195 }, { 393, 205 },
			{ 396, 220 }, { 396, 233 }, { 403, 233 },
			{ 404, 242 }, { 415, 244 }
		};

		/* Use the two gates and the lift at the end of the road. */
		static const gfloat street[][2] = {
			{ -4, 42 }, { 11, 43 }, { 42, 43 }, { 61, 43 }, { 70, 43 },
			{ 83, 43 }, { 113, 43 }, { 128, 43 }, { 130, 34 }, { 130, 2 },
			{ 130, -6 }, { 130, -14 }, { 130, -22 }, { 121, -23 }
		};

		/* Take the ramp and keep enough rounds for the patrol by the delayed exit. */
		static const gfloat medical[][2] = {
			{ 112, -24 }, { 112, -58 }, { 110, -66 }, { 93, -66 }, { 93, -51 },
			{ 92, -46 }, { 69, -46 }, { 68, -54 }, { 68, -62 }, { 76, -61 },
			{ 86, -61 }, { 86, -66 }, { 68, -67 }, { 68, -73 }, { 68, -88 },
			{ 66, -97 }, { 64, -107 }, { 64, -117 }, { 64, -126 }
		};

		/* Break the observation window and take the east ramp past the arena. */
		static const gfloat arena[][2] = {
			{ 60.3, -123 }, { 61, -128 }, { 58, -128 }, { 54.7, -129.5 }, { 56, -134 }, { 55, -138 },
			{ 55, -143 }, { 61, -142 }, { 64, -141 }, { 64, -156 }, { 64, -160 },
			{ 70, -160 }, { 75, -160 }, { 80, -161 }, { 84, -171 }, { 90, -172 },
			{ 103, -172 }, { 109, -180 }, { 116, -181 }, { 121, -181 }
		};

		/* Follow the canyon road and leave the jeep before the steep bank. */
		static const gfloat drive_road[][2] = {
			{ -67, -250 }, { -62, -251 }, { -59, -254 }, { -55, -256 }, { -47, -255 },
			{ -44, -253 }, { -42, -251 }, { -40, -248 }, { -40, -230 }, { -36, -209 },
			{ -24, -184 }, { -18, -161 }, { -24, -147 }, { -56, -136 }, { -113, -111 },
			{ -124, -91 }, { -118, -67 }, { -100, -49 }, { -44, -46 }, { 3, -41 },
			{ 27, -28 }, { 31, -12 }, { 23, 6 }, { -7, 23 }, { -37, 34 },
			{ -71, 45 }, { -89, 60 }, { -89, 78 }, { -77, 92 }, { -47, 107 },
			{ 14, 130 }, { 37, 148 }, { 55, 171 }, { 66, 171 }, { 70, 168 }, { 75, 168 },
			{ 78, 170 }, { 82, 168 }, { 88, 168 }, { 96, 167 }
		};

		/* Jump the broken catwalk and climb to the upper return tunnel. */
		static const gfloat upper_tunnel[][2] = {
			{ 96, 166 }, { 99.5, 162 }, { 100, 158.5 }, { 96, 154.5 }, { 93.5, 148.5 },
			{ 93.5, 143 }, { 93.5, 137.5 }, { 93.5, 131 }, { 98, 132 }, { 96, 126 },
			{ 94, 126 }, { 90, 127 }, { 84, 134 }, { 82, 136 }, { 80, 140 },
			{ 78.5, 142.5 }, { 78, 147 }, { 78.5, 149 }, { 81.5, 152.5 }, { 88, 154.5 },
			{ 93, 150 }, { 94.5, 143.5 }, { 95.5, 138.5 }, { 96, 138 }, { 94, 138 },
			{ 94, 129 }, { 94, 126 }, { 87, 126 }, { 86.15, 126 }, { 86.15, 120.5 },
			{ 85.5, 118 }, { 83.5, 114.5 }, { 82, 110 }, { 82, 107.5 }, { 83, 106 },
			{ 87.5, 101 }, { 88, 95 }, { 86.5, 91 }, { 83.5, 87 }, { 81, 85 },
			{ 75.5, 81 }, { 75, 76.5 }, { 76, 74 }, { 78, 71 }, { 79, 67.3 },
			{ 78, 63 }, { 78, 56 }, { 84, 49 }
		};

		/* Approach the car from the east and leave along the far platform. */
		static const gfloat cable_car[][2] = {
			{ 84, 44 }, { 84, 37 }, { 78, 34 }, { 70, 31 }, { 69, 26 },
			{ 68, 22 }, { 67, 22 }, { 67, 26 }, { 62.5, 26 }, { -50, 27 },
			{ -53, 26 }, { -63, 26 }, { -84, 15 }, { -94, 17 }, { -94, 25 }
		};

		/* Use the right side of the lift and stay on the upper gallery. */
		static const gfloat west_gallery[][2] = {
			{ 4.4, -15 }, { 3, -15 }, { 3, -11 }, { 3, -5 }, { 9.6, 4 }, { 9, 10 },
			{ 9, 24 }, { 9, 32 }, { 9, 40 }, { 3, 45 }, { -5, 47 },
			{ -6, 50 }, { -20, 50 }, { -27, 59 }, { -27, 70 }, { -23, 74 },
			{ -18, 74 }, { -18, 81 }, { -18, 91 }, { -15, 97 }, { -10, 97 },
			{ -6, 97 }, { -6, 103 }
		};

		/* Cross the elevator deck before turning into the airlock. */
		static const gfloat tower_lift[][2] = {
			{ 0, 0 }, { 0, 4 }, { 4, 4 }, { 12, 1 }, { 20, 1 }
		};

		/* Follow the ramp down and turn east through the paired doors. */
		static const gfloat rail_approach[][2] = {
			{ 8, 3 }, { 8, 3 }, { 10, -2 }, { 16, -3 }, { 22, -3 },
			{ 28, -4 }, { 30, -6 }, { 34, -10 }, { 34, -13 }, { 34, -19 },
			{ 34, -25 }, { 34, -31 }, { 34, -37 }, { 34, -43 }, { 34, -49 },
			{ 34, -55 }, { 34, -61 }, { 34, -67 }, { 34, -73 }, { 34, -79 },
			{ 34, -85 }, { 32, -91 }, { 32, -97 }, { 32, -103 }, { 36, -108 },
			{ 36, -114 }, { 35, -120 }, { 35, -122 }, { 37, -126 }, { 39, -132 },
			{ 36, -138 }, { 35, -144 }, { 35, -150 }, { 35, -156 }, { 35, -162 },
			{ 36, -163 }, { 42, -163 }, { 48, -164 }
		};

		/* Call the train from the trackside switch before boarding. */
		static const gfloat station_entry[][2] = {
			{ -29, -764 }, { -14, -764 }, { -5, -764 }, { -5, -737 },
			/* Board from the platform beside the carriage. */
			{ -12.5f, -730 }, { -12.5f, -715 }
		};

		/* Enter the garage, board the APC and drive out through the vehicle boundary. */
		static const gfloat motor_pool[][2] = {
			{ 224, 42 }, { 224, 17 }, { 196.6, 13.9 }, { 194.8, 15.8 }, { 175, 17 }, { 173.5, 36.5 },
			{ 173.5, 17 }, { 163, 17 }
		};

		/* Follow the canyon road and approach the final gate on the left. */
		static const gfloat convoy[][2] = {
			{ 149, 17 }, { 139, 16 }, { 114, 17 }, { 97, 22 }, { 87, 32 },
			{ 85, 44 }, { 77, 57 }, { 69, 62 }, { 56, 64 }, { -52, 64 },
			{ -66, 75 }, { -72, 91 }, { -66, 123 }, { -63, 138 }, { -74, 148 },
			{ -98, 150 }, { -124, 148 }, { -140, 150 }, { -210, 150 }, { -227, 136 }, { -236, 116 },
			{ -231, 100 }, { -242, 78 }, { -260, 66 }, { -278, 67 }, { -302, 91 },
			{ -305, 122 }, { -307, 159 }, { -315, 176 }, { -329, 191 }, { -346, 197 },
			{ -365, 192 }, { -376, 178 }, { -380, 159 }, { -382, 132 }, { -382, 128 },
			{ -380, 121 }
		};

		/* Drop to the service walkway and take both short lifts to the control room. */
		static const gfloat control_room[][2] = {
			{ -107, 144 }, { -107, 124 }, { -102, 122 }, { -98, 122 }, { -88, 122 },
			{ -86, 114 }, { -98, 114 }, { -98, 105 }, { -126.5, 105 }, { -126.5, 85 },
			{ -155, 85 }, { -158, 78 }, { -161.5, 67 }, { -169, 67 }, { -169, 55 },
			{ -169, 28 }, { -165, 28 }, { -158, 28 }, { -154, 34 }, { -153.5, 43 }
		};

		/* Open the iris and climb the western ladder to the upper hatch. */
		static const gfloat station_ladder[][2] = {
			{ 0, 69 }, { 0, 60 }, { 0, 34 }, { 0, 14 }, { 0, 4 },
			{ 0, 0 }, { -5, 0 }, { -18, 0 }, { -32, 0 }, { -34, 0 },
			{ -31, 0 }, { -25, 0 }
		};

		/* Use the station switch, descend and return to the upper passage. */
		static const gfloat station_switch[][2] = {
			{ 0, 1.2 }, { -1, 0 }, { -5, 0 }, { -14, 0 }, { -18.6, -1 },
			{ -18.6, -12 }, { -10, -14 }, { -10, -15 }, { -18.6, -12 }, { -18.6, 0 },
			{ -5, 0 }, { 1.5, 0.5 }, { 0, 0 }, { -5, 0 }
		};

		/* Return to the station shaft and descend through the lower iris. */
		static const gfloat station_return_path[][2] = {
			{ -26, 0 }, { -32, 0.5 }, { -34, 0.5 }, { -31, 0 }, { -25, 0 }
		};

		/* Descend the centre shaft and cross the two lower doors to the pod. */
		static const gfloat escape_pod[][2] = {
			{ 1.5, 0 }, { 0, -4 }, { 0, -12 }, { 0, -16 }, { -7, -17 }
		};

		/* Leave and re-enter the pod boundary before using it. */
		static const gfloat pod_hatch[][2] = {
			{ 0, -17 }
		};

		/* Follow the downhill route in L18S1. */
		static const gfloat downhill[][2] = {
			{ 65, 63 }, { 65, 64 }, { 62, 70 }, { 59, 76 }, { 60, 82 },
			{ 66, 80 }, { 72, 79 }, { 78, 77 }, { 82, 73 }, { 80, 72 },
			{ 74, 72 }, { 68, 73 }, { 62, 75 }, { 57, 77 }, { 56, 79 },
			{ 58, 84 }, { 60, 90 }, { 64, 94 }, { 70, 92 }, { 76, 92 },
			{ 79, 95 }, { 81, 100 }, { 83, 106 }, { 83, 112 }, { 80, 117 },
			{ 79, 119 }, { 75, 124 }, { 72, 129 }, { 70, 135 }, { 71, 137 },
			{ 74, 142 }, { 78, 146 }, { 80, 152 }, { 81, 158 }, { 83, 164 },
			{ 85, 170 }, { 88, 175 }, { 90, 181 }, { 91, 187 }, { 91, 193 },
			{ 91, 199 }, { 93, 205 }, { 94, 211 }, { 96, 217 }, { 96, 223 },
			{ 96, 226 }, { 97, 232 }, { 99, 236 }, { 103, 241 }
		};

		/* Follow the outpost route in L18S2. */
		static const gfloat outpost[][2] = {
			{ -37, -64 }, { -39, -62 }, { -43, -58 }, { -46, -53 }, { -48, -47 },
			{ -49, -41 }, { -47, -35 }, { -44, -29 }, { -41, -23 }, { -37, -19 },
			{ -33, -14 }, { -31, -8 }, { -29, -5 }, { -25, 0 }, { -22, 5 },
			{ -19, 10 }, { -17, 16 }, { -17, 18 }, { -17, 24 }, { -18, 27 },
			{ -20, 33 }, { -24, 34 }, { -30, 34 }, { -36, 35 }, { -40, 40 },
			{ -40, 46 }, { -41, 48 }, { -45, 50 }, { -50, 50 }, { -56, 52 },
			{ -60, 57 }, { -64, 60 }, { -66, 66 }, { -65, 72 }, { -65, 74 },
			{ -67, 78 }, { -71, 76 }, { -74, 74 }, { -79, 70 }, { -83, 66 },
			{ -86, 61 }, { -87, 55 }, { -89, 49 }
		};

		/* Follow the particle switch route in L18S3. */
		static const gfloat particle_switch[][2] = {
			{ -16, 375 }, { -22, 375 }, { -28, 373 }, { -34, 373 }, { -40, 371 },
			{ -44, 366 }, { -48, 362 }, { -48, 360 }, { -49, 354 }, { -50, 353 },
			{ -50, 347 }, { -50, 341 }, { -50, 335 }, { -50, 329 }, { -50, 323 },
			{ -49, 317 }, { -49, 311 }, { -51, 305 }, { -52, 304 }, { -57, 301 },
			{ -63, 298 }, { -67, 299 }, { -73, 300 }, { -79, 299 }, { -81, 300 },
			{ -87, 303 }, { -91, 305 }, { -95, 308 }, { -99, 312 }, { -105, 313 },
			{ -109, 309 }, { -112, 309 }, { -114, 310 }, { -125, 305 }, { -139, 304 },
			{ -165, 305 }, { -165, 344 }, { -188, 346 }, { -196.85f, 350.47f }, { -196, 346 }, { -202, 346 }, { -207, 350 }
		};

		/* Follow the landing route in L19S1. */
		static const gfloat landing[][2] = {
			{ 0, -6 }, { 9, -9 }, { 10, -16 }
		};

		/* Follow the access ramp route in L19S2A. */
		static const gfloat access_ramp[][2] = {
			{ 8, -14 }, { 9, -12 }, { 9, -6 }, { 10, -3 }, { 9, 2 },
			{ 10, 8 }, { 12, 10 }, { 16, 14 }, { 22, 15 }, { 28, 15 },
			{ 34, 14 }, { 37, 14 }, { 43, 15 }, { 47, 16 }, { 49, 18 },
			{ 51, 24 }, { 51, 28 }, { 51, 34 }, { 52, 40 }, { 52, 44 },
			{ 52, 50 }
		};

		/* Follow the second gate route in L19S2B. */
		static const gfloat second_gate[][2] = {
			{ 38, -24 }, { 38, -20 }, { 38, -17 }, { 36, -12 }, { 36, -6 },
			{ 33, -2 }, { 29, -1 }, { 24, 0 }, { 18, 1 }, { 12, 1 },
			{ 9, 1 }, { 6, 1 }, { 6, 5 }
		};

		/* Follow the high bridge route in L19S3. */
		static const gfloat high_bridge[][2] = {
			{ 20, 71 }, { 28, 72 }, { 29, 74 }, { 29, 94 }, { 35, 93 },
			/* Descend to the escort switch and return to the bridge. */
			{ 37.5, 95 }, { 44.86, 93.36 }, { 37.5, 95 },
			{ 43, 93 }, { 46, 93 }, { 50, 93.5 }, { 52, 94 }, { 52, 98 },
			{ 52, 104 }, { 52, 110 }, { 52, 116 }, { 52, 122 }, { 52, 128 },
			{ 53, 134 }, { 54, 140 }, { 53, 146 }, { 52, 147 }, { 52, 151 },
			{ 56, 155 }, { 60, 160 }
		};

		/* Follow the hangar exit route in L20S1. */
		static const gfloat hangar_exit[][2] = {
			{ 16, -18 }, { 19, -19 }, { 22, -21 }, { 26, -25 }, { 30, -29 },
			{ 34, -33 }, { 38, -37 }, { 39, -38 }, { 43, -41 }, { 49, -41 },
			{ 52, -44 }, { 56, -48 }, { 56.5f, -52 }, { 56.5f, -58 }, { 56.5f, -62 },
			{ 61, -68 }, { 61, -74 }, { 61, -80 }, { 61, -86 }, { 62, -87 },
			{ 66, -87 }, { 72, -87 }, { 78, -88 }, { 82, -89 }, { 88, -90 },
			{ 94, -92 }, { 100, -94 }, { 106, -95 }, { 112, -97 }, { 118, -99 },
			{ 122, -99 }, { 128, -102 }
		};

		/* Follow the final approach route in L20S2. */
		static const gfloat final_approach[][2] = {
			{ 135, -102 }, { 137, -104 }, { 141, -108 }, { 144, -113 }, { 146, -116 },
			{ 146, -122 }, { 145, -128 }, { 144, -131 }, { 146, -134 }, { 146, -140 },
			{ 145, -146 }, { 141, -150 }, { 137, -154 }, { 133, -158 }, { 128, -162 },
			/* Collect the two belts and suit repair beside the bend. */
			{ 122, -163 }, { 121.6, -158.6 }, { 116, -161 }, { 113, -160 }, { 110, -163 }, { 104, -163 },
			{ 98, -161 }, { 95, -160 }, { 86, -161 }, { 86, -166 }, { 86, -172 },
			{ 90, -178 }, { 90, -184 }, { 89, -190 }, { 88, -193 }, { 90, -197 },
			{ 92, -199 }, { 96, -203 }, { 102, -206 }, { 106, -206 }, { 112, -205 },
			{ 115, -204 }, { 118, -206 }, { 124, -206 }, { 130, -205 }, { 133, -204 },
			{ 136, -206 }, { 142, -206 }, { 148, -205 }, { 151, -204 }, { 156, -206 },
			{ 162, -205 }, { 163, -205 }, { 164, -206 }, { 168, -210 }, { 172, -214 },
			{ 176, -218 }, { 180, -222 }, { 184, -226 }, { 188, -230 }, { 192, -234 },
			{ 196, -238 }, { 202, -241 }, { 205, -241 }, { 206, -242 }, { 212, -243 },
			{ 218, -243 }, { 224, -241 }, { 225, -241 }, { 229, -240 }, { 234, -240 },
			{ 234, -245 }, { 235, -249 }, { 238, -255 }, { 237, -261 }, { 236, -264 },
			{ 238, -267 }, { 238, -273 }, { 237, -279 }, { 236, -282 }, { 238, -285 },
			{ 238, -291 }, { 237, -297 }, { 236, -300 }, { 238, -304 }, { 240, -306 },
			{ 244, -310 }, { 248, -314 }, { 254, -314 }, { 260, -314 }, { 266, -312 },
			{ 269, -311 }, { 272, -314 }, { 278, -314 }, { 284, -314 }, { 290, -312 },
			{ 293, -311 }, { 298, -314 }, { 302, -318 }, { 306, -323 }, { 307, -329 },
			{ 307, -335 }, { 305, -341 }, { 304, -344 }, { 306, -348 }, { 310, -352 },
			{ 314, -356 }, { 320, -358 }, { 326, -357 }, { 327, -358 }, { 332, -362 },
			{ 333, -363 }, { 333, -365 }, { 334, -366 }, { 338, -370 }, { 342, -374 },
			{ 348, -376 }, { 353, -380 }, { 355, -382 }, { 361, -384 }, { 367, -386 },
			{ 373, -388 }, { 379, -390 }, { 385, -391 }, { 391, -393 }, { 397, -395 },
			{ 400, -405 }, { 404, -405 }, { 412, -412 }, { 424, -412 }, { 440, -412 },
			{ 454, -412 }
		};

		walk_to_exit(menu, names, "L2S1.rfl", "L2S2a.rfl", mine_gates, G_N_ELEMENTS(mine_gates));
		walk_to_exit(menu, names, "L2S2a.rfl", "L2S3.rfl", passage, G_N_ELEMENTS(passage));
		walk_to_exit(menu, names, "L2S3.rfl", "L3S1.rfl", shaft, G_N_ELEMENTS(shaft));
		walk_to_exit(menu, names, "L3S1.rfl", "L3S2.rfl", ramp, G_N_ELEMENTS(ramp));
		walk_to_exit(menu, names, "L3S2.rfl", "L3S3.rfl", lift_hall, G_N_ELEMENTS(lift_hall));
		walk_to_exit(menu, names, "L3S3.rfl", "L3S4.rfl", gallery, G_N_ELEMENTS(gallery));
		walk_to_exit(menu, names, "L3S4.rfl", "L4S1a.rfl", lower_hall, G_N_ELEMENTS(lower_hall));
		walk_to_exit(menu, names, "L4S1a.rfl", "L4S1b.rfl", descent, G_N_ELEMENTS(descent));
		walk_to_exit(menu, names, "L4S1b.rfl", "L4S2.rfl", ridge, G_N_ELEMENTS(ridge));
		walk_to_exit(menu, names, "L4S2.rfl", "L4S3.rfl", catwalk, G_N_ELEMENTS(catwalk));
		walk_to_exit(menu, names, "L4S3.rfl", "L4S5.rfl", bridge, G_N_ELEMENTS(bridge));
		walk_to_exit(menu, names, "L4S5.rfl", "L4S4.rfl", junction, G_N_ELEMENTS(junction));
		walk_to_exit(menu, names, "L4S4.rfl", "L5S1.rfl", plant, G_N_ELEMENTS(plant));
		walk_to_exit(menu, names, "L5S1.rfl", "L5S2.rfl", gates, G_N_ELEMENTS(gates));
		walk_to_exit(menu, names, "L5S2.rfl", "L5S3.rfl", switchback, G_N_ELEMENTS(switchback));
		walk_to_exit(menu, names, "L5S3.rfl", "L5S4.rfl", NULL, 0);
		walk_to_exit(menu, names, "L5S4.rfl", "L6S1.rfl", tram, G_N_ELEMENTS(tram));
		walk_to_exit(menu, names, "L6S1.rfl", "L6S2.rfl", corridor, G_N_ELEMENTS(corridor));
		walk_to_exit(menu, names, "L6S2.rfl", "L6S3.rfl", NULL, 0);
		walk_to_exit(menu, names, "L6S3.rfl", "L7S1.rfl", underpass, G_N_ELEMENTS(underpass));
		walk_to_exit(menu, names, "L7S1.rfl", "L7S2.rfl", bend, G_N_ELEMENTS(bend));
		walk_to_exit(menu, names, "L7S2.rfl", "L7S3.rfl", hangar, G_N_ELEMENTS(hangar));
		if (pilot_enter(session, "L7S3.rfl")) {
			g_assert_true(lfx_session_in_vehicle(session));
			lfx_session_get_feet(session, &x, &y, &z);
			g_assert_cmpfloat(hypotf(x + 195.1f, z - 62.6f), <, 1.0f);
			fly_canyon(menu, session);
		}
		walk_to_exit(menu, names, "L7S4.rfl", "L8S1.rfl", pit, G_N_ELEMENTS(pit));
		walk_to_exit(menu, names, "L8S1.rfl", "L8S2.rfl", ward, G_N_ELEMENTS(ward));
		walk_to_exit(menu, names, "L8S2.rfl", "L8S3.rfl", perimeter, G_N_ELEMENTS(perimeter));
		walk_to_exit(menu, names, "L8S3.rfl", "L8S4.rfl", partition, G_N_ELEMENTS(partition));
		walk_to_exit(menu, names, "L8S4.rfl", "L9S1.rfl", lab, G_N_ELEMENTS(lab));
		walk_to_exit(menu, names, "L9S1.rfl", "L9S2.rfl", ravine, G_N_ELEMENTS(ravine));
		walk_to_exit(menu, names, "L9S2.rfl", "L9S3.rfl", bank, G_N_ELEMENTS(bank));
		walk_caverns(menu, names);
		walk_to_exit(menu, names, "L10S1.rfl", "L10S2.rfl", pass, G_N_ELEMENTS(pass));
		walk_to_exit(menu, names, "L10S2.rfl", "L10S3.rfl", highway, G_N_ELEMENTS(highway));
		walk_to_exit(menu, names, "L10S3.rfl", "L10S4.rfl", NULL, 0);
		walk_to_exit(menu, names, "L10S4.rfl", "L11S1.rfl", descent_road, G_N_ELEMENTS(descent_road));
		walk_to_exit(menu, names, "L11S1.rfl", "L11S2.rfl", street, G_N_ELEMENTS(street));
		walk_to_exit(menu, names, "L11S2.rfl", "L11S3.rfl", medical, G_N_ELEMENTS(medical));
		walk_to_exit(menu, names, "L11S3.rfl", "L12S1.rfl", arena, G_N_ELEMENTS(arena));
		walk_to_exit(menu, names, "L12S1.rfl", "L12S2.rfl", drive_road, G_N_ELEMENTS(drive_road));
		walk_to_exit(menu, names, "L12S2.rfl", "L12S1.rfl", upper_tunnel, G_N_ELEMENTS(upper_tunnel));
		if (visit >= resume_at) {
			lfx_session_get_feet(session, &x, &y, &z);
			g_assert_cmpfloat(hypotf(x - 84.0f, z - 49.0f), <, 4.0f);
		}
		walk_to_exit(menu, names, "L12S1.rfl", "L13S1.rfl", cable_car, G_N_ELEMENTS(cable_car));
		walk_to_exit(menu, names, "L13S1.rfl", "L13S3.rfl", west_gallery, G_N_ELEMENTS(west_gallery));
		walk_to_exit(menu, names, "L13S3.rfl", "L14S1.rfl", tower_lift, G_N_ELEMENTS(tower_lift));
		walk_to_exit(menu, names, "L14S1.rfl", "L14S2.rfl", rail_approach, G_N_ELEMENTS(rail_approach));
		walk_to_exit(menu, names, "L14S2.rfl", "L14S3.rfl", station_entry, G_N_ELEMENTS(station_entry));
		walk_to_exit(menu, names, "L14S3.rfl", "L15S1.rfl", NULL, 0);
		walk_to_exit(menu, names, "L15S1.rfl", "L15S2.rfl", motor_pool, G_N_ELEMENTS(motor_pool));
		walk_to_exit(menu, names, "L15S2.rfl", "L15S4.rfl", convoy, G_N_ELEMENTS(convoy));
		walk_to_exit(menu, names, "L15S4.rfl", "L17S1.rfl", control_room, G_N_ELEMENTS(control_room));
		walk_to_exit(menu, names, "L17S1.rfl", "L17S2.rfl", station_ladder, G_N_ELEMENTS(station_ladder));
		walk_to_exit(menu, names, "L17S2.rfl", "L17S1.rfl", station_switch, G_N_ELEMENTS(station_switch));
		walk_to_exit(menu, names, "L17S1.rfl", "L17S3.rfl", station_return_path, G_N_ELEMENTS(station_return_path));
		walk_to_exit(menu, names, "L17S3.rfl", "L17S4.rfl", escape_pod, G_N_ELEMENTS(escape_pod));
		walk_to_exit(menu, names, "L17S4.rfl", "L18S1.rfl", pod_hatch, G_N_ELEMENTS(pod_hatch));
		walk_to_exit(menu, names, "L18S1.rfl", "L18S2.rfl", downhill, G_N_ELEMENTS(downhill));
		walk_to_exit(menu, names, "L18S2.rfl", "L18S3.rfl", outpost, G_N_ELEMENTS(outpost));
		walk_to_exit(menu, names, "L18S3.rfl", "L19S1.rfl", particle_switch, G_N_ELEMENTS(particle_switch));
		walk_to_exit(menu, names, "L19S1.rfl", "L19S2A.rfl", landing, G_N_ELEMENTS(landing));
		walk_to_exit(menu, names, "L19S2A.rfl", "L19S2B.rfl", access_ramp, G_N_ELEMENTS(access_ramp));
		walk_to_exit(menu, names, "L19S2B.rfl", "L19S3.rfl", second_gate, G_N_ELEMENTS(second_gate));
		walk_to_exit(menu, names, "L19S3.rfl", "L20S1.rfl", high_bridge, G_N_ELEMENTS(high_bridge));
		walk_to_exit(menu, names, "L20S1.rfl", "L20S2.rfl", hangar_exit, G_N_ELEMENTS(hangar_exit));
		walk_to_exit(menu, names, "L20S2.rfl", "L20S3.rfl", final_approach, G_N_ELEMENTS(final_approach));
		file = lfx_level_get_file_name(lfx_session_get_level(session));
	}
	if (visit >= resume_at) {
		g_test_message("campaign route reached %s", file);
		g_assert_cmpstr(file, ==, "L20S3.rfl");
	}
	finish_campaign(menu, session);
	if (pilot) {
		g_autoptr(LrgGrlWindow) window = lrg_grl_window_new(640, 400, "Campaign finish");

		g_assert_nonnull(window);
		lrg_window_begin_frame(LRG_WINDOW(window));
		lfx_session_present(session, window, "", 1.0f / 60);
		lrg_window_end_frame(LRG_WINDOW(window));
		g_assert_true(lfx_session_credits_done(session));
		g_print("Credits displayed\n");
	}
	/* The shell owns the last session until the player dismisses it. */
	lfx_session_hold_key(GRL_KEY_ENTER, TRUE);
	lfx_shell_input(lfx_session_get_shell(menu));
	lfx_session_hold_key(GRL_KEY_ENTER, FALSE);
	g_assert_cmpint(lfx_shell_get_mode(lfx_session_get_shell(menu)), ==, LFX_SHELL_MENU);
	g_assert_null(lfx_shell_session(lfx_session_get_shell(menu)));
}

static void
test_mover_door_walk(void)
{
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat r;
	gfloat tx;
	gfloat tz;
	gfloat door_x;
	gfloat door_z;
	gfloat closed_z;
	gfloat open_z;
	gint frames;
	guint door;

	install = open_install();
	level = lfx_level_load_named(install, "L7S1.rfl", &error);
	g_assert_no_error(error);
	g_assert_cmpuint(lfx_level_get_n_movers(level), >, 0);
	door = 54;
	g_assert_true(lfx_level_trigger_is_door(level, door));
	lfx_level_trigger_position(level, door, &x, &y, &z, &r);
	door_x = x;
	door_z = z;
	tx = x;
	tz = z - r - 2.0f;
	session = lfx_session_new(level);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_prepare(session, &error));
	g_assert_no_error(error);
	/*
	 * Stand on the start side of the slab.  The far side is a
	 * static ramp the capsule cannot climb, so a plant past the
	 * doorway never reaches the target.  set_feet does not move
	 * the controller, so the first ticks fall onto the floor.
	 */
	lfx_session_set_feet(session, x, y - 0.9f, z + 1.2f);
	for (frames = 0; frames < 180; frames++) {
		gfloat fx;
		gfloat fy;
		gfloat fz;
		gfloat dx;
		gfloat dz;

		lfx_session_get_feet(session, &fx, &fy, &fz);
		/*
		 * Stop on the start side.  Walking through the closed
		 * slab drops onto the far ramp, and that ramp is not
		 * the doorway the use has to open.
		 */
		if (fz < door_z + 0.8f && fy > y - 2.0f) {
			break;
		}
		dx = door_x - fx;
		dz = door_z - fz;
		lfx_session_set_look(session, atan2f(dx, dz), 0.0f);
		lfx_session_tick(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &closed_z);
	g_test_message("closed feet %.1f %.1f %.1f target z %.1f", x, y, closed_z, tz);
	g_assert_cmpfloat(closed_z, >, door_z - 1.0f);

	lfx_session_set_look(session, atan2f(0.0f, tz - closed_z), 0.0f);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_test_message("use shot %s door54 %d",
		lfx_session_get_shot(session),
		lfx_level_door_is_open(lfx_session_get_level(session), door));
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "door open");
	g_assert_true(lfx_level_door_is_open(lfx_session_get_level(session), door));
	g_assert_true(lfx_level_mover_moved(lfx_session_get_level(session)));
	for (frames = 0; frames < 180; frames++) {
		gfloat fx;
		gfloat fy;
		gfloat fz;
		gfloat dx;
		gfloat dz;

		lfx_session_get_feet(session, &fx, &fy, &fz);
		/*
		 * The stall is beside the slab, not on the line to the
		 * far target.  Look at the door centre until the capsule
		 * is through it, then at the target.
		 */
		if ((fx - door_x) * (fx - door_x) + (fz - door_z) * (fz - door_z) > 1.0f
			&& fz > tz) {
			dx = door_x - fx;
			dz = door_z - fz;
		} else {
			dx = tx - fx;
			dz = tz - fz;
		}
		if (fz <= tz + 0.5f) {
			break;
		}
		lfx_session_set_look(session, atan2f(dx, dz), 0.0f);
		lfx_session_tick(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
	}
	lfx_session_get_feet(session, &x, &y, &open_z);
	g_test_message("open feet %.1f %.1f %.1f", x, y, open_z);
	g_assert_cmpfloat(open_z, <, closed_z - 1.5f);
	g_assert_false(lfx_session_is_dead(session));
}
