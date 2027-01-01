/* The window retains the active session while the simulation is paused.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
static Rectangle
pause_button(LfxSession *play, gint row)
{
	gint h = CLAMP(play->ran_height / 10, 24, 52);
	gint w = MIN(320, play->ran_width - 16);

	return (Rectangle){ (play->ran_width - w) / 2, play->ran_height / 2 + (row - 2) * h, w, h - 3 };
}

/* Pair each action with the active device's printed button name. */
static void
draw_pad_help(LfxSession *play, GHashTable *labels)
{
	static const struct {
		GrlGamepadButton button;
		const gchar *action;
	} bindings[] = {
		{ GRL_GAMEPAD_BUTTON_RIGHT_TRIGGER_2, "Fire" },
		{ GRL_GAMEPAD_BUTTON_LEFT_TRIGGER_2, "Alternate fire" },
		{ GRL_GAMEPAD_BUTTON_RIGHT_TRIGGER_1, "Jump / ascend" },
		{ GRL_GAMEPAD_BUTTON_LEFT_TRIGGER_1, "Crouch / descend" },
		{ GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN, "Use" },
		{ GRL_GAMEPAD_BUTTON_RIGHT_FACE_UP, "Reload" },
		{ GRL_GAMEPAD_BUTTON_RIGHT_FACE_LEFT, "Previous weapon" },
		{ GRL_GAMEPAD_BUTTON_RIGHT_FACE_RIGHT, "Next weapon" },
		{ GRL_GAMEPAD_BUTTON_LEFT_FACE_UP, "Fine aim" },
		{ GRL_GAMEPAD_BUTTON_LEFT_FACE_DOWN, "Centre view" },
		{ GRL_GAMEPAD_BUTTON_LEFT_FACE_LEFT, "Holster" },
		{ GRL_GAMEPAD_BUTTON_LEFT_FACE_RIGHT, "Recent messages" },
		{ GRL_GAMEPAD_BUTTON_LEFT_THUMB, "Sprint" },
		{ GRL_GAMEPAD_BUTTON_RIGHT_THUMB, "Blast" },
		{ GRL_GAMEPAD_BUTTON_MIDDLE_LEFT, "Enter / exit vehicle" },
		{ GRL_GAMEPAD_BUTTON_MIDDLE_RIGHT, "Pause / resume" }
	};
	gint line = MIN(32, play->ran_height / 12);
	gint font = CLAMP(MIN(line - 5, play->ran_width / 43), 10, 21);
	gint column = MIN(430, play->ran_width / 2);
	gint left = play->ran_width / 2 - column + 10;
	gint top = play->ran_height / 2 - 5 * line;
	guint i;

	ui_text(labels, lrg_controller_family_get_display_name(play->family), left, top, font, WHITE);
	for (i = 0; i < G_N_ELEMENTS(bindings); i++) {
		gint x = left + (i / 8) * column;
		gint y = top + (i % 8 + 1) * line;
		const gchar *label = lrg_controller_get_button_glyph(play->family, bindings[i].button);

		ui_text(labels, label, x, y, font, ORANGE);
		ui_text(labels, bindings[i].action, x + column * 43 / 100, y, font, WHITE);
	}
	ui_text(labels, TextFormat("%s: Move    %s: Look    %s: Back",
		lrg_controller_get_axis_glyph(play->family, GRL_GAMEPAD_AXIS_LEFT_X),
		lrg_controller_get_axis_glyph(play->family, GRL_GAMEPAD_AXIS_RIGHT_X),
		lrg_controller_get_button_glyph(play->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)),
		left, top + 10 * line, font, WHITE);
}

static void
draw_pause(LfxSession *play, GHashTable *labels)
{
	const gchar *rows[] = { "Resume", "Save Game", "Load Game", "Options", play->menu_play ? "Main Menu" : "Quit" };
	gint i;
	Rectangle box = pause_button(play, 0);
	gint font = MIN(24, (gint)box.height - 6);

	if (play->editing_options) {
		draw_options(play, labels);
		return;
	}
	DrawRectangle(0, 0, play->ran_width, play->ran_height, (Color){ 0, 0, 0, play->pad_help ? 235 : 170 });
	if (play->pad_help && play->family) {
		draw_pad_help(play, labels);
		return;
	}
	ui_text(labels, play->slot_action ? rows[play->slot_action] : "PAUSED", box.x, box.y - font - 10, font, WHITE);
	for (i = 0; i < (play->interactive ? 5 : 4); i++) {
		g_autofree gchar *slot = play->slot_action ? lfx_slot_label(i) : NULL;

		box = pause_button(play, i);
		DrawRectangleRec(box, i == play->pause_row ? (Color){ 154, 42, 24, 255 } : (Color){ 40, 36, 34, 255 });
		ui_text(labels, slot ? slot : rows[!play->interactive && i == 3 ? 4 : i], box.x + 14, box.y + (box.height - font) / 2, font,
			!slot && i == 1 && play->dead ? GRAY : WHITE);
	}
	ui_text(labels, play->pause_status, box.x, box.y + box.height + 8, 16, WHITE);
	if (play->family) {
		ui_text(labels, TextFormat("%s: Controller layout",
			lrg_controller_get_button_glyph(play->family, GRL_GAMEPAD_BUTTON_MIDDLE_LEFT)),
			box.x, box.y + box.height + 30, 16, WHITE);
	}
}

/* Keyboard, pointer and playtest commands share the same actions. */
static gboolean
pause_input(LfxSession *play, const gchar *command)
{
	g_autoptr(GError) error = NULL;
	gboolean activate = IsKeyPressed(KEY_ENTER) || LFX_PAD_PRESS(&play->pad, RIGHT_FACE_DOWN);
	/* Preserve the four-row command protocol. Automated sessions do
	 * not load or write the player's preferences. */
	gint rows = play->interactive ? 5 : 4;
	gint i;

	if (play->paused && LFX_PAD_PRESS(&play->pad, MIDDLE_LEFT)) {
		play->pad_help = !play->pad_help;
		return FALSE;
	}
	if (play->paused && play->pad_help && play->family && !LFX_PAD_PRESS(&play->pad, MIDDLE_RIGHT)) {
		if (activate || IsKeyPressed(KEY_ESCAPE) || LFX_PAD_PRESS(&play->pad, RIGHT_FACE_RIGHT) ||
			LFX_PAD_PRESS(&play->pad, RIGHT_FACE_UP)) {
			play->pad_help = FALSE;
		}
		return FALSE;
	}
	play->pad_help = FALSE;
	if (IsKeyPressed(KEY_ESCAPE) || !strcmp(command, "pause") ||
		LFX_PAD_PRESS(&play->pad, MIDDLE_RIGHT) ||
		(play->paused && (LFX_PAD_PRESS(&play->pad, RIGHT_FACE_RIGHT) || LFX_PAD_PRESS(&play->pad, RIGHT_FACE_UP)))) {
		if (play->slot_action) {
			play->pause_row = play->slot_action;
			play->slot_action = 0;
			play->pause_status[0] = 0;
			return FALSE;
		}
		play->paused = !play->paused;
		play->pause_row = 0;
		play->pause_status[0] = 0;
		return FALSE;
	}
	if (!play->paused) {
		return FALSE;
	}
	if (play->pad.navigation > 0 || IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S) || !strcmp(command, "down")) {
		play->pause_row = (play->pause_row + 1) % rows;
	} else if (play->pad.navigation < 0 || IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W) || !strcmp(command, "up")) {
		play->pause_row = (play->pause_row + rows - 1) % rows;
	}
	if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || GetMouseDelta().x || GetMouseDelta().y) {
		for (i = 0; i < rows; i++) {
			if (CheckCollisionPointRec(GetMousePosition(), pause_button(play, i))) {
				play->pause_row = i;
				activate = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
			}
		}
	}
	if (!activate && strcmp(command, "enter")) {
		return FALSE;
	}
	if (play->slot_action) {
		const gchar *path = lfx_slot_path(play->pause_row);

		if (play->slot_action == 1 && !play->dead && lfx_session_write_save(play, path, &error)) {
			g_strlcpy(play->pause_status, "Game saved", sizeof(play->pause_status));
		} else if (play->slot_action == 2 && lfx_session_read_save(play, path, &error)) {
			lfx_session_set_save_path(play, path);
			play->paused = FALSE;
		}
		if (error) {
			g_strlcpy(play->pause_status, error->message, sizeof(play->pause_status));
		} else {
			play->pause_row = play->slot_action;
			play->slot_action = 0;
		}
		return FALSE;
	}
	if (play->interactive && (play->pause_row == 2 || (play->pause_row == 1 && !play->dead))) {
		play->slot_action = play->pause_row;
		play->pause_row = 0;
		play->pause_status[0] = 0;
		return FALSE;
	}
	switch (play->pause_row) {
	case 0:
		play->paused = FALSE;
		break;
	case 1:
		if (play->dead || !play->save_path) {
			g_strlcpy(play->pause_status, "Cannot save here", sizeof(play->pause_status));
		} else if (lfx_session_write_save(play, play->save_path, &error)) {
			g_strlcpy(play->pause_status, "Game saved", sizeof(play->pause_status));
		}
		break;
	case 2:
		if (play->save_path && lfx_session_read_save(play, play->save_path, &error)) {
			play->paused = FALSE;
		}
		break;
	case 3:
		if (!play->interactive) {
			return TRUE;
		}
		play->editing_options = TRUE;
		play->option_row = 0;
		break;
	default:
		return TRUE;
	}
	if (error) {
		g_printerr("%s\n", error->message);
		g_strlcpy(play->pause_status, "Failed: see error log", sizeof(play->pause_status));
	}
	return FALSE;
}
