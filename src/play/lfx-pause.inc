/* The window retains the active session while the simulation is paused.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
static Rectangle
pause_button(LfxSession *play, gint row)
{
	gint h = CLAMP(play->ran_height / 10, 24, 52);
	gint w = MIN(320, play->ran_width - 16);

	return (Rectangle){ (play->ran_width - w) / 2, play->ran_height / 2 + (row - 2) * h, w, h - 3 };
}

static void
draw_pause(LfxSession *play)
{
	const gchar *rows[] = { "Resume", "Save Game", "Load Game", play->menu_play ? "Main Menu" : "Quit" };
	gint i;
	Rectangle box = pause_button(play, 0);
	gint font = MIN(24, (gint)box.height - 6);

	DrawRectangle(0, 0, play->ran_width, play->ran_height, (Color){ 0, 0, 0, 170 });
	DrawText("PAUSED", box.x, box.y - font - 10, font, WHITE);
	for (i = 0; i < 4; i++) {
		box = pause_button(play, i);
		DrawRectangleRec(box, i == play->pause_row ? (Color){ 154, 42, 24, 255 } : (Color){ 40, 36, 34, 255 });
		DrawText(rows[i], box.x + 14, box.y + (box.height - font) / 2, font,
			i == 1 && play->dead ? GRAY : WHITE);
	}
	DrawText(play->pause_status, box.x, box.y + box.height + 8, 16, WHITE);
}

/* Keyboard, pointer and playtest commands share the same actions. */
static gboolean
pause_input(LfxSession *play, const gchar *command)
{
	g_autoptr(GError) error = NULL;
	gboolean activate = IsKeyPressed(KEY_ENTER);
	gint i;

	if (IsKeyPressed(KEY_ESCAPE) || !strcmp(command, "pause")) {
		play->paused = !play->paused;
		play->pause_row = 0;
		play->pause_status[0] = 0;
		return FALSE;
	}
	if (!play->paused) {
		return FALSE;
	}
	if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S) || !strcmp(command, "down")) {
		play->pause_row = (play->pause_row + 1) % 4;
	} else if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W) || !strcmp(command, "up")) {
		play->pause_row = (play->pause_row + 3) % 4;
	}
	if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || GetMouseDelta().x || GetMouseDelta().y) {
		for (i = 0; i < 4; i++) {
			if (CheckCollisionPointRec(GetMousePosition(), pause_button(play, i))) {
				play->pause_row = i;
				activate = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
			}
		}
	}
	if (!activate && strcmp(command, "enter")) {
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
	default:
		return TRUE;
	}
	if (error) {
		g_printerr("%s\n", error->message);
		g_strlcpy(play->pause_status, "Failed: see error log", sizeof(play->pause_status));
	}
	return FALSE;
}
