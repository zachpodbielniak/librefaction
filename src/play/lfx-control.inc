/* Bounded playtest turns. Only the observer reads simulation state.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
typedef struct {
	FILE *input;
	LrgDecider *judge;
	gint remaining;
	gchar action[24];
	gboolean first;
} LfxControl;

static void
control_clear(LfxControl *control)
{
	if (control->input && control->input != stdin) {
		fclose(control->input);
	}
	g_clear_object(&control->judge);
}
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(LfxControl, control_clear)

/* Hold simulation time still until this turn's judgment arrives. */
static void
judge_done(GObject *source, GAsyncResult *result, gpointer data)
{
	GAsyncResult **pending = data;

	(void)source;
	*pending = g_object_ref(result);
}

static gboolean
judge_scene(LrgDecider *judge, const gchar *state, gchar **scene, GError **error)
{
	static const gchar * const labels[] = { "door", "obstacle", "target", "clear", NULL };
	g_autoptr(LrgDecisionRequest) request = lrg_decision_request_new();
	g_autoptr(LrgJudgments) result = NULL;
	GAsyncResult *pending = NULL;
	const gchar *label;

	lrg_decision_request_set_state_text(request, state);
	if (!lrg_decision_request_add_choice(request, "scene",
		"What is ahead? A reachable closed door takes priority, then a visible target, then an obstacle within 1 m, otherwise clear.",
		labels, NULL, error)) {
		return FALSE;
	}
	lrg_decider_decide_async(judge, request, NULL, judge_done, &pending);
	while (!pending) {
		g_main_context_iteration(NULL, TRUE);
	}
	result = lrg_decider_decide_finish(judge, pending, error);
	g_object_unref(pending);
	if (!result) {
		return FALSE;
	}
	label = lrg_judgments_get_choice(result, "scene");
	if (!label || !g_strv_contains(labels, label)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Missing scene judgment");
		return FALSE;
	}
	*scene = g_strdup(label);
	return TRUE;
}

/* Emit observations both before the first input and after each turn.
 * No file contents, screenshots or user identifiers go to the provider. */
static gchar *
observe_play(LfxSession *play, gint frame, const gchar **scene)
{
	gfloat x, y, z, dir[3], distance = 60;
	guint index, i, open = 0;
	gboolean door, target;

	lfx_session_get_feet(play, &x, &y, &z);
	look_vector(play, dir, dir + 1, dir + 2);
	lfx_level_raycast(play->level, x, lfx_session_eye_y(play), z, dir[0], dir[1], dir[2],
		60, NULL, NULL, NULL, &distance);
	door = lfx_level_door_in_front(play->level, x, y + 1.2f, z, dir[0], dir[1], dir[2], &index);
	target = lfx_level_nearest_hostile(play->level, x, lfx_session_eye_y(play), z,
		dir[0], dir[1], dir[2], distance, &index);
	for (i = 0; i < lfx_level_get_n_triggers(play->level); i++) {
		open += lfx_level_door_is_open(play->level, i);
	}
	*scene = door ? "door" : target ? "target" : distance < 1 || play->step_blocked ? "obstacle" : "clear";
	return g_strdup_printf("frame=%d map=%s feet=%.2f,%.2f,%.2f yaw=%.3f pitch=%.3f health=%.1f armor=%.1f "
		"weapon=\"%s\" ammo=%d reserve=%d deployed=%u wall_m=%.2f door=%d open=%u target=%d blocked=%d paused=%d row=%d",
		frame, lfx_level_get_file_name(play->level), x, y, z, play->yaw, play->pitch,
		play->health, play->armor, lfx_session_get_weapon(play),
		lfx_session_get_ammo(play), play->reserve, play->n_charges,
		distance, door, open, target, play->step_blocked, play->paused, play->pause_row);
}

/* One command: action [ticks [absolute yaw pitch]]. Reject unknown
 * commands rather than silently advancing a recorded playthrough. */
static gboolean
control_turn(LfxControl *ctl, LfxSession *play, const gchar *state, const gchar *scene, GError **error)
{
	static const gchar * const actions[] = { "forward", "back", "left", "right", "use", "jump",
		"fire", "alt", "reload", "cycle", "save", "load", "pause", "up", "down", "enter", "wait", NULL };
	g_autofree gchar *answer = NULL;

	ctl->first = TRUE;
	if (ctl->input) {
		gchar line[256], extra;
		gfloat yaw, pitch;
		gint n;

		if (!fgets(line, sizeof(line), ctl->input)) {
			if (ferror(ctl->input)) {
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Control read failed");
			}
			return FALSE;
		}
		ctl->remaining = 1;
		n = sscanf(line, "%23s %6d %f %f %c", ctl->action, &ctl->remaining, &yaw, &pitch, &extra);
		if ((!strchr(line, '\n') && !feof(ctl->input)) || (n != 1 && n != 2 && n != 4) ||
			ctl->remaining < 1 || ctl->remaining > 3600 ||
			!g_strv_contains(actions, ctl->action) || (n == 4 && (!isfinite(yaw) || !isfinite(pitch)))) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid control command");
			return FALSE;
		}
		if (n == 4) {
			lfx_session_set_look(play, yaw, pitch);
		}
	} else {
		const gchar *action;

		/* A positive slab intersection is definitive. Do not spend a
		 * model request rediscovering the use key or miss a doorway. */
		if (ctl->judge && strcmp(scene, "door")) {
			if (!judge_scene(ctl->judge, state, &answer, error)) {
				return FALSE;
			}
			g_print("judgment=%s\n", answer);
			if (strcmp(answer, "door") && (strcmp(answer, "target") || !strcmp(scene, "target"))) {
				scene = answer;
			}
		}
		action = "forward";
		if (!strcmp(scene, "door")) {
			action = "use";
		} else if (!strcmp(scene, "target") && play->weapon_name) {
			action = !lfx_session_get_ammo(play) && play->reserve && g_ascii_strcasecmp(play->weapon_name, "Riot Stick")
				? "reload" : "fire";
		} else if (!strcmp(scene, "obstacle")) {
			lfx_session_set_look(play, play->yaw + 1.1f, 0);
		}
		g_strlcpy(ctl->action, action, sizeof(ctl->action));
		ctl->remaining = 24;
		g_print("scene=%s action=%s\n", scene, action);
	}
	return TRUE;
}

static void
control_input(LfxSession *play, const gchar *action, gboolean first)
{
	LfxMove move = LFX_MOVE_NONE;

	if (!strcmp(action, "forward")) {
		move = LFX_MOVE_FORWARD;
	} else if (!strcmp(action, "back")) {
		move = LFX_MOVE_BACK;
	} else if (!strcmp(action, "left")) {
		move = LFX_MOVE_LEFT;
	} else if (!strcmp(action, "right")) {
		move = LFX_MOVE_RIGHT;
	} else if (!strcmp(action, "jump")) {
		move = LFX_MOVE_FORWARD | LFX_MOVE_JUMP;
	} else if (!strcmp(action, "reload")) {
		move = LFX_MOVE_RELOAD;
	}
	lfx_session_hold_key(GRL_KEY_Q, first && !strcmp(action, "cycle"));
	lfx_session_hold_mouse(GRL_MOUSE_BUTTON_RIGHT, first && !strcmp(action, "alt"));
	lfx_session_set_wish(play, move, !strcmp(action, "fire"), first && !strcmp(action, "use"),
		FALSE, FALSE, first && !strcmp(action, "save"), first && !strcmp(action, "load"));
}
