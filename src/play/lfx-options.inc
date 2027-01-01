/* SPDX-License-Identifier: AGPL-3.0-or-later */
#define OPTION_ROWS (LFX_N_OPTIONS + 2)

extern void glCopyTexSubImage2D(LfxGlEnum target, int level, int xoffset, int yoffset,
	int x, int y, int width, int height);

/* Correct the scene before painting text. Neutral values avoid even the
 * framebuffer copy. Gamma lifts shadow detail without bleaching white. */
static void
grade_view(LfxOverlay *cache, LfxSession *play)
{
	static const gchar fragment[] =
		"#version 330\n"
		"in vec2 fragTexCoord; out vec4 finalColor;\n"
		"uniform sampler2D texture0; uniform vec2 correction;\n"
		"void main(){vec3 c=texture(texture0,fragTexCoord).rgb;"
		"c=pow(c,vec3(correction.x));"
		"finalColor=vec4(clamp((c-0.5)*correction.y+0.5,0.0,1.0),1.0);}";
	gfloat values[] = { 100.0f / play->options.value[LFX_BRIGHTNESS], play->options.value[LFX_CONTRAST] / 100.0f };
	gint w = cache->width, h = cache->height;

	if (values[0] == 1 && values[1] == 1) {
		return;
	}
	rlDrawRenderBatchActive();
	if (!cache->screen.id) {
		cache->grade = LoadShaderFromMemory(NULL, fragment);
		cache->screen = (Texture2D){ grl_rlgl_load_texture(NULL, w, h,
			GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1), w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
	}
	if (!cache->screen.id || !cache->grade.id) {
		return;
	}
	glBindTexture(LFX_GL_TEXTURE_2D, cache->screen.id);
	glCopyTexSubImage2D(LFX_GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
	glBindTexture(LFX_GL_TEXTURE_2D, 0);
	grl_rlgl_disable_depth_test();
	BeginShaderMode(cache->grade);
	SetShaderValue(cache->grade, GetShaderLocation(cache->grade, "correction"), values, SHADER_UNIFORM_VEC2);
	DrawTextureRec(cache->screen, (Rectangle){ 0, 0, w, -h }, (Vector2){ 0, 0 }, WHITE);
	EndShaderMode();
}

/* Use identical logical pixels for drawing and pointer input. */
static Rectangle
option_box(LfxSession *play, gint row)
{
	gint h = MAX(1, MIN(play->ran_height / 14, play->ran_width / 14));
	gint w = MIN(play->ran_width - 12, h * 14);

	return (Rectangle){ (play->ran_width - w) / 2, play->ran_height / 2 + (row - 5) * h, w, h };
}

static void
draw_options(LfxSession *play, GHashTable *labels)
{
	Rectangle box = option_box(play, 0);
	gint h = box.height, font = MAX(10, h / 2);
	gint i;

	DrawRectangle(box.x, box.y - h * 3 / 2, box.width, 13 * h, (Color){ 18, 20, 22, 244 });
	ui_text(labels, "OPTIONS", box.x + h / 2, box.y - h, font, ORANGE);
	for (i = 0; i < OPTION_ROWS; i++) {
		const gchar *name = i < LFX_N_OPTIONS ? lfx_settings[i].label :
			i == LFX_N_OPTIONS ? "Restore defaults" : "Back";
		gint y;

		box = option_box(play, i);
		y = box.y + (h - font) / 2;
		if (i == play->option_row) {
			DrawRectangleRec(box, (Color){ 154, 42, 24, 255 });
		}
		ui_text(labels, name, box.x + h / 2, y, font, WHITE);
		if (i < LFX_N_OPTIONS) {
			gint value = play->options.value[i];
			gint x = box.x + box.width - 5 * h;
			const gchar *display = lfx_settings[i].maximum == 1 ? (value ? "On" : "Off") :
				TextFormat("%d%s", value, i == LFX_FOV ? "°" : "%");

			ui_text(labels, "<", x, y, font, ORANGE);
			ui_text(labels, display, x + h, y, font, WHITE);
			ui_text(labels, ">", x + 4 * h, y, font, ORANGE);
		}
	}
	ui_text(labels, play->save_failed ? "Could not save preferences" : "Up / Down: Select     Left / Right: Adjust",
		box.x + h / 2, box.y + h * 3 / 2, MAX(10, h * 2 / 5), play->save_failed ? ORANGE : LIGHTGRAY);
}

/* Changes preview immediately, including while paused. Saving here
 * also preserves adjustments if the compositor closes the window. */
static void
options_input(LfxSession *play, const LfxPad *pad, const gchar *path)
{
	g_autoptr(GError) error = NULL;
	gboolean select = IsKeyPressed(KEY_ENTER) || LFX_PAD_PRESS(pad, RIGHT_FACE_DOWN);
	gint delta = (IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_D) || LFX_PAD_PRESS(pad, LEFT_FACE_RIGHT)) -
		(IsKeyPressed(KEY_LEFT) || IsKeyPressed(KEY_A) || LFX_PAD_PRESS(pad, LEFT_FACE_LEFT));
	gint row = play->option_row, i;

	if (IsKeyPressed(KEY_ESCAPE) || LFX_PAD_PRESS(pad, RIGHT_FACE_RIGHT) ||
		LFX_PAD_PRESS(pad, RIGHT_FACE_UP) || LFX_PAD_PRESS(pad, MIDDLE_RIGHT)) {
		play->editing_options = FALSE;
		return;
	}
	row += pad->navigation + (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S)) -
		(IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W));
	row = (row + OPTION_ROWS) % OPTION_ROWS;
	if (GetMouseDelta().x || GetMouseDelta().y || IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
		for (i = 0; i < OPTION_ROWS; i++) {
			Rectangle box = option_box(play, i);

			if (CheckCollisionPointRec(GetMousePosition(), box)) {
				row = i;
				if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
					select = TRUE;
					delta = GetMouseX() < box.x + box.width - 3 * box.height ? -1 : 1;
				}
			}
		}
	}
	play->option_row = row;
	if (row == LFX_N_OPTIONS + 1 && select) {
		play->editing_options = FALSE;
		return;
	}
	if (row == LFX_N_OPTIONS && select) {
		lfx_options_reset(&play->options);
	} else if (row < LFX_N_OPTIONS && (select || delta)) {
		const LfxSetting *s = &lfx_settings[row];
		gint *v = &play->options.value[row];

		*v = s->maximum == 1 ? !*v : CLAMP(*v + (delta ? delta : 1) * s->step, s->minimum, s->maximum);
	} else {
		return;
	}
	play->save_failed = !lfx_options_save(&play->options, path, &error);
	if (error) {
		g_printerr("Options: %s\n", error->message);
	}
	if (IsAudioDeviceReady()) {
		SetMasterVolume(play->options.value[LFX_VOLUME] / 100.0f);
	}
}
