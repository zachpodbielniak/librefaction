/* Opt-in campaign controller. The route supplies locomotion; the model
 * decides when to engage a contact and when to use the final console.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdio.h>

static LrgDecider *pilot;
static guint visit, resume_at, judgments, fired, advanced;
static gint last_contact = -1;
static gboolean engage;
static gfloat reconsider;

static void
pilot_done(GObject *source, GAsyncResult *result, gpointer data)
{
	GAsyncResult **pending = data;

	(void)source;
	*pending = g_object_ref(result);
}

/* No silent local substitute on a provider failure. Simulation ticks
 * stop while the judgment is outstanding. */
static gboolean
pilot_choice(const gchar *state, const gchar *question, const gchar *yes, const gchar *no)
{
	const gchar *options[] = { yes, no, NULL };
	g_autoptr(LrgDecisionRequest) request = lrg_decision_request_new();
	g_autoptr(GError) error = NULL;
	guint attempt;

	lrg_decision_request_set_state_text(request, state);
	g_assert_true(lrg_decision_request_add_choice(request, "action", question, options, NULL, &error));
	for (attempt = 0; attempt < 3; attempt++) {
		g_autoptr(LrgJudgments) result = NULL;
		GAsyncResult *pending = NULL;
		const gchar *choice;

		lrg_decider_decide_async(pilot, request, NULL, pilot_done, &pending);
		while (!pending) {
			g_main_context_iteration(NULL, TRUE);
		}
		result = lrg_decider_decide_finish(pilot, pending, &error);
		g_object_unref(pending);
		choice = result ? lrg_judgments_get_choice(result, "action") : NULL;
		if (choice && g_strv_contains(options, choice)) {
			judgments++;
			g_print("Jev %u %s -> %s\n", judgments, state, choice);
			return g_str_equal(choice, yes);
		}
		g_printerr("Jev request failed: %s\n", error ? error->message : "missing action");
		g_clear_error(&error);
	}
	g_error("No judgment; resume from visit %u", visit);
}

/* Commit to an attack until contact breaks. Reassess an approach when
 * the distance closes, without querying the provider at frame rate. */
static gboolean
pilot_attack(LfxSession *session, guint actor, gfloat range)
{
	LfxLevel *level = lfx_session_get_level(session);
	gint uid = lfx_level_hostile_uid(level, actor);
	g_autofree gchar *state = NULL;

	if (last_contact == uid && (engage || range > reconsider)) {
		return engage;
	}
	state = g_strdup_printf("map=%s health=%.0f weapon=%s rounds=%d hostile=%d life=%.0f distance=%.1fm clear_shot=yes",
		lfx_level_get_file_name(level), lfx_session_get_health(session), lfx_session_get_weapon(session),
		lfx_session_get_ammo(session), uid, lfx_level_hostile_life(level, actor), range);
	engage = pilot_choice(state,
		"Cross the map alive. Fire on a hostile with a clear shot before it damages you, or advance under fire to close the distance if outside effective weapon range. Rifles reach 40m, shotgun 30m, stick 2.5m.",
		"fire", "advance");
	last_contact = uid;
	reconsider = range * 0.65f;
	if (engage) {
		fired++;
	} else {
		advanced++;
	}
	return engage;
}

/* Visits, not map names, distinguish both directions through a hub.
 * Only resume by loading the real slot, never by planting the player. */
static gboolean
pilot_enter(LfxSession *session, const gchar *map)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;

	if (!pilot) {
		return TRUE;
	}
	visit++;
	if (visit < resume_at) {
		return FALSE;
	}
	path = g_strdup_printf("visit-%03u.save", visit);
	if (visit == resume_at) {
		if (!lfx_session_read_save(session, path, &error)) {
			g_error("Loading %s: %s", path, error->message);
		}
		g_print("Loaded %s\n", path);
	}
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, map);
	if (visit != resume_at && !lfx_session_write_save(session, path, &error)) {
		g_error("Saving %s: %s", path, error->message);
	}
	last_contact = -1;
	g_print("Checkpoint %u %s health=%.1f ammo=%d mounted=%d\n", visit, map,
		lfx_session_get_health(session), lfx_session_get_ammo(session), lfx_session_in_vehicle(session));
	fflush(stdout);
	return TRUE;
}
