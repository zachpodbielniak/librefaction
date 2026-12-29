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

#include <math.h>
#include <string.h>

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
 * Stand in a volume the loader stored, then tick use.  The volume's
 * linked Load_Level must name a later campaign file.  The last map
 * ends on Defuse_Nuke.  No trigger is planted.
 */
static gboolean
stored_forward_exit(
	LfxLevel  *level,
	GPtrArray *names,
	gint       here,
	guint     *index,
	gfloat    *x,
	gfloat    *y,
	gfloat    *z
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
				event_index = lfx_level_event_for_uid(
					level,
					lfx_level_trigger_link_at(level, i, nth)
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
				if (dest <= here || dest >= best_dest) {
					continue;
				}
				best_dest = dest;
				best_trigger = (gint)i;
			}
		}
	}
	if (best_trigger < 0) {
		return FALSE;
	}
	*index = (guint)best_trigger;
	lfx_level_trigger_position(level, *index, x, y, z, NULL);
	return TRUE;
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
	for (i = 0; i < names->len; i++) {
		LfxLevel *level;
		guint index;
		gfloat x;
		gfloat y;
		gfloat z;
		const gchar *before;
		gint here;
		g_autoptr(GError) step_error = NULL;

		level = lfx_session_get_level(session);
		g_assert_nonnull(level);
		before = lfx_level_get_file_name(level);
		here = campaign_index_of(names, before);
		if (g_strcmp0(before, "L20S3.rfl") == 0) {
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
			g_assert_cmpstr(lfx_session_get_shot(session), ==, "credits");
			g_assert_true(lfx_session_credits_done(session));
			break;
		}
		if (stored_forward_exit(level, names, here, &index, &x, &y, &z)) {
			lfx_session_set_feet(session, x + 40.0f, y - 0.9f, z);
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
			lfx_session_set_feet(session, x, y - 0.9f, z);
			lfx_level_trigger_arm(lfx_session_get_level(session), index);
			if (lfx_level_trigger_needs_vehicle(level, index)) {
				lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE, 1.0f / 60.0f);
			}
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
			if (g_strcmp0(lfx_session_get_shot(session), "next level") != 0) {
				g_test_message("%s use at stored exit shot %s", before, lfx_session_get_shot(session));
				break;
			}
		} else {
			/*
			 * No later Load_Level.  Use runs the file's own finish
			 * when it stores one, otherwise the campaign-order
			 * fallback inside apply_use.  No trigger is planted.
			 */
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
			if (g_strcmp0(lfx_session_get_shot(session), "credits") == 0) {
				g_assert_true(lfx_session_credits_done(session));
				break;
			}
			if (g_strcmp0(lfx_session_get_shot(session), "next level") != 0
				|| g_strcmp0(lfx_level_get_file_name(lfx_session_get_level(session)), before) == 0) {
				g_test_message("%s no stored forward exit, shot %s", before, lfx_session_get_shot(session));
				break;
			}
		}
		(void)step_error;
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
	/*
	 * Stored Load_Level links advance those maps.  A map with no
	 * later link advances by the shipped campaign-order fallback.
	 * The last map's Defuse_Nuke is the credits.  No trigger is planted.
	 */
	g_assert_cmpuint(advanced, >=, names->len - 2);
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
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE, 1.0f / 60.0f);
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
 * Walk from the player start toward the stored forward exit.  No
 * teleport.  The session tick is the only mover.  A door in the way
 * is opened with use.  L4S4's exit is in the start room, so the walk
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
	const gchar *before;

	install = open_install();
	names = lfx_campaign_level_names(install);
	level = lfx_level_load_named(install, "L4S4.rfl", &error);
	g_assert_no_error(error);
	g_assert_true(stored_forward_exit(
		level,
		names,
		campaign_index_of(names, "L4S4.rfl"),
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
	for (frames = 0; frames < 1800 && !reached; frames++) {
		gfloat dx;
		gfloat dz;
		gfloat dist;
		gfloat yaw;
		guint door;

		lfx_session_get_feet(session, &x, &y, &z);
		dx = ex - x;
		dz = ez - z;
		dist = sqrtf(dx * dx + dz * dz);
		if (lfx_level_trigger_at(lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &door)
			&& door == index) {
			reached = TRUE;
			break;
		}
		if (dist < 0.4f) {
			reached = TRUE;
			break;
		}
		(void)dist;
		yaw = atan2f(dx, dz);
		lfx_session_set_look(session, yaw, 0.0f);
		if (lfx_level_trigger_at(lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &door)
			&& lfx_level_trigger_is_door(lfx_session_get_level(session), door)
			&& !lfx_level_door_is_open(lfx_session_get_level(session), door)) {
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
		} else {
			lfx_session_tick(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
		}
	}
	g_assert_true(reached);
	lfx_session_get_feet(session, &x, &y, &z);
	{
		guint stood;

		g_test_message(
			"stood %.1f,%.1f,%.1f exit %u at %.1f,%.1f,%.1f inside=%d",
			x,
			y,
			z,
			index,
			ex,
			ey,
			ez,
			lfx_level_trigger_at(lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &stood)
		);
		if (lfx_level_trigger_at(lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &stood)) {
			g_test_message("nearest %u door=%d exit=%d",
				stood,
				lfx_level_trigger_is_door(lfx_session_get_level(session), stood),
				lfx_level_trigger_is_exit(lfx_session_get_level(session), stood));
		}
	}
	lfx_level_trigger_arm(lfx_session_get_level(session), index);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_test_message("shot %s", lfx_session_get_shot(session));
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), !=, before);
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

/*
 * L1S1's stored exit is not in the start room.  The walk follows the
 * floor route, opens a closed door with use, and shoots a hostile
 * the eye can see.  Hostiles stay where the loader put them.  Use
 * inside the stored exit loads the next file.  No teleport and no
 * planted trigger.
 */
static void
test_l1s1_walked_exit(void)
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
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	g_assert_cmpuint(lfx_level_get_n_movers(level), >, 0);
	g_assert_true(stored_forward_exit(
		level,
		names,
		campaign_index_of(names, "L1S1.rfl"),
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
		/*
		 * Fire only when the route look already faces a hostile.
		 * Turning toward one spends the step off the corridor and
		 * the magazine never finishes a 75-life guard.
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
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& lfx_level_trigger_is_door(level, door)
			&& !lfx_level_door_is_open(level, door)) {
			use = TRUE;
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
	lfx_level_trigger_arm(lfx_session_get_level(session), index);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), !=, before);
	(void)ey;
}

/*
 * L2S1's stored later exit is a door, not the start room.  The walk
 * follows the floor route, opens a closed door with use, and shoots
 * a hostile the eye can see.  Use inside that door loads the next
 * file.  No teleport.
 */
static void
test_l2s1_walked_exit(void)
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
	level = lfx_level_load_named(install, "L2S1.rfl", &error);
	g_assert_no_error(error);
	g_assert_true(stored_forward_exit(
		level,
		names,
		campaign_index_of(names, "L2S1.rfl"),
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
	for (frames = 0; frames < 8000 && !reached; frames++) {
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
		if (lfx_level_trigger_at(level, x, y + 0.9f, z, FALSE, &door)
			&& lfx_level_trigger_is_door(level, door)
			&& !lfx_level_door_is_open(level, door)) {
			use = TRUE;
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
	lfx_level_trigger_arm(lfx_session_get_level(session), index);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), !=, before);
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L2S2a.rfl");
	(void)ey;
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
	g_assert_true(stored_forward_exit(
		level,
		names,
		campaign_index_of(names, "L7S1.rfl"),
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
	lfx_level_trigger_arm(lfx_session_get_level(session), index);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L7S2.rfl");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), !=, before);
	(void)ey;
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
	}
}

int
main(
	int    argc,
	char **argv
){
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/campaign/every-level", test_every_campaign_level);
	g_test_add_func("/campaign/exit-advances", test_exit_advances);
	g_test_add_func("/campaign/stored-exits-chain", test_stored_exits_chain);
	g_test_add_func("/campaign/vehicle-exit", test_vehicle_exit);
	g_test_add_func("/campaign/training", test_training_maps);
	g_test_add_func("/campaign/walked-exit", test_walked_exit);
	g_test_add_func("/campaign/l1s1-walked-exit", test_l1s1_walked_exit);
	g_test_add_func("/campaign/l2s1-walked-exit", test_l2s1_walked_exit);
	g_test_add_func("/campaign/l7s1-walked-exit", test_l7s1_walked_exit);
	g_test_add_func("/campaign/l1s2-vehicle-drive", test_l1s2_vehicle_drive);
	g_test_add_func("/campaign/reached", test_campaign_reached);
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
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE, 1.0f / 60.0f);
	g_assert_true(lfx_session_in_vehicle(session));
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
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), !=, before);
}

/*
 * Walk L1S1 from its start into the stored exit, then drive L1S2
 * from the stored Driller01 into its vehicle volume.  The next map
 * is where this route stops.  No teleport, and no claim past that.
 */
static void
test_campaign_reached(void)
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
	const gchar *file;

	install = open_install();
	names = lfx_campaign_level_names(install);
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	g_assert_true(stored_forward_exit(
		level,
		names,
		campaign_index_of(names, "L1S1.rfl"),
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
		lfx_session_tick(
			session,
			LFX_MOVE_FORWARD | LFX_MOVE_SPRINT,
			fire,
			use,
			FALSE,
			FALSE,
			1.0f / 60.0f
		);
	}
	g_assert_false(lfx_session_is_dead(session));
	g_assert_true(reached);
	lfx_level_trigger_arm(lfx_session_get_level(session), index);
	lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
	g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
	file = lfx_level_get_file_name(lfx_session_get_level(session));
	g_assert_cmpstr(file, ==, "L1S2.rfl");
	/*
	 * L1S2 is left by the stored driller, not by the player start.
	 * Mount that entity and drive the vehicle volume it sits beside.
	 */
	{
		guint i;
		guint n;
		gboolean found;
		gfloat vx;
		gfloat vy;
		gfloat vz;
		gfloat tx;
		gfloat tz;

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
		found = FALSE;
		tx = 0.0f;
		tz = 0.0f;
		n = lfx_level_get_n_triggers(lfx_session_get_level(session));
		for (i = 0; i < n; i++) {
			gfloat ty;
			gfloat radius;
			gfloat dx;
			gfloat dz;

			if (!lfx_level_trigger_needs_vehicle(lfx_session_get_level(session), i)) {
				continue;
			}
			lfx_level_trigger_position(lfx_session_get_level(session), i, &tx, &ty, &tz, &radius);
			dx = tx - vx;
			dz = tz - vz;
			if (dx * dx + dz * dz < 40.0f * 40.0f) {
				found = TRUE;
				break;
			}
			(void)ty;
			(void)radius;
		}
		g_assert_true(found);
		lfx_session_set_feet(session, vx, vy, vz);
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, TRUE, 1.0f / 60.0f);
		g_assert_true(lfx_session_in_vehicle(session));
		reached = FALSE;
		for (frames = 0; frames < 400; frames++) {
			guint inside;
			gfloat yaw;
			gfloat dx;
			gfloat dz;

			lfx_session_get_feet(session, &x, &y, &z);
			if (lfx_level_trigger_at(
				lfx_session_get_level(session),
				x, y + 0.9f, z, TRUE, &inside
			) && lfx_level_trigger_needs_vehicle(lfx_session_get_level(session), inside)) {
				reached = TRUE;
				break;
			}
			dx = tx - x;
			dz = tz - z;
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
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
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
	{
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
				lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
				lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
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
			lfx_session_tick(
				session,
				LFX_MOVE_FORWARD | LFX_MOVE_SPRINT,
				FALSE,
				FALSE,
				FALSE,
				FALSE,
				1.0f / 60.0f
			);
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
			guint inside;
			gint nth;
			gint nk;

			lfx_session_get_feet(session, &x, &y, &z);
			if (lfx_level_trigger_at(
				lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &inside
			)) {
				nk = lfx_level_trigger_n_links(lfx_session_get_level(session), inside);
				for (nth = 0; nth < nk; nth++) {
					gint event_index;
					const gchar *kind;
					const gchar *text;

					event_index = lfx_level_event_for_uid(
						lfx_session_get_level(session),
						lfx_level_trigger_link_at(lfx_session_get_level(session), inside, nth)
					);
					if (event_index < 0) {
						continue;
					}
					kind = lfx_level_event_kind(lfx_session_get_level(session), (guint)event_index);
					text = lfx_level_event_text(lfx_session_get_level(session), (guint)event_index);
					if (kind != NULL && g_ascii_strcasecmp(kind, "Load_Level") == 0
						&& text != NULL
						&& g_ascii_strcasecmp(text, "L1S3") != 0
						&& g_ascii_strcasecmp(text, "L1S3.rfl") != 0) {
						rode = TRUE;
						break;
					}
				}
			}
			if (rode) {
				break;
			}
			dx = ex - x;
			dz = ez - z;
			if (dx * dx + dz * dz < 0.01f) {
				dx = -1.0f;
				dz = 0.0f;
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
		g_assert_true(rode);
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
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
	/*
	 * L2S1's later Load_Level is a door.  The walk starts at the
	 * player start, opens a closed door it is standing in, and
	 * fires only when the route look already faces a hostile.
	 * Use inside the later door loads the next file.
	 */
	{
		guint later;
		gfloat lx;
		gfloat ly;
		gfloat lz;
		gfloat radius;
		gboolean found;

		found = FALSE;
		later = 0;
		lx = 0.0f;
		ly = 0.0f;
		lz = 0.0f;
		lfx_session_get_feet(session, &x, &y, &z);
		for (index = 0; index < lfx_level_get_n_triggers(lfx_session_get_level(session)); index++) {
			gint nth;
			gint nk;
			gfloat tx;
			gfloat ty;
			gfloat tz;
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
					|| g_ascii_strcasecmp(text, "L2S1") == 0
					|| g_ascii_strcasecmp(text, "L2S1.rfl") == 0) {
					continue;
				}
				lfx_level_trigger_position(
					lfx_session_get_level(session), index, &tx, &ty, &tz, &radius
				);
				d2 = (tx - x) * (tx - x) + (tz - z) * (tz - z);
				if (!found || d2 < (lx - x) * (lx - x) + (lz - z) * (lz - z)) {
					later = index;
					lx = tx;
					ly = ty;
					lz = tz;
					found = TRUE;
				}
			}
		}
		g_assert_true(found);
		g_assert_true(lfx_level_trigger_is_door(lfx_session_get_level(session), later));
		reached = FALSE;
		for (frames = 0; frames < 8000 && !reached; frames++) {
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
				g_test_message(
					"died f%d feet %.1f %.1f %.1f health %.1f",
					frames, x, y, z, lfx_session_get_health(session)
				);
			}
			g_assert_false(lfx_session_is_dead(session));
			lfx_session_get_feet(session, &x, &y, &z);
			if (lfx_level_trigger_at(
				lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &door
			) && door == later) {
				reached = TRUE;
				break;
			}
			fire = FALSE;
			use = FALSE;
			if (lfx_level_route_corner(
				lfx_session_get_level(session), x, y + 1.2f, z, lx, ly, lz, &wx, &wz
			)) {
				dx = wx - x;
				dz = wz - z;
			} else {
				dx = lx - x;
				dz = lz - z;
			}
			yaw = atan2f(dx, dz);
			lfx_session_set_look(session, yaw, 0.0f);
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
			if (lfx_level_trigger_at(
				lfx_session_get_level(session), x, y + 0.9f, z, FALSE, &door
			) && lfx_level_trigger_is_door(lfx_session_get_level(session), door)
				&& !lfx_level_door_is_open(lfx_session_get_level(session), door)) {
				use = TRUE;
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
		}
		g_assert_true(reached);
		lfx_level_trigger_arm(lfx_session_get_level(session), later);
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, TRUE, FALSE, FALSE, 1.0f / 60.0f);
		g_assert_cmpstr(lfx_session_get_shot(session), ==, "next level");
		file = lfx_level_get_file_name(lfx_session_get_level(session));
		g_assert_cmpstr(file, ==, "L2S2a.rfl");
		(void)radius;
	}
	/*
	 * L2S2a is the first map this route does not leave.  The walk
	 * from L2S1 entered its stored later door.  A later map is
	 * not claimed.
	 */
	g_test_message("campaign route stops at %s", file);
	g_assert_cmpstr(file, ==, "L2S2a.rfl");
	(void)ey;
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
