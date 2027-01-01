/* SPDX-License-Identifier: AGPL-3.0-or-later */
typedef struct {
	LrgVideoPlayer *player;
	Texture2D picture;
	AudioStream audio;
	gint16 pcm[4096];
	guint buffered;
} LfxMovie;

static void
movie_clear(LfxMovie *movie)
{
	if (movie->audio.buffer) {
		UnloadAudioStream(movie->audio);
	}
	if (movie->picture.id) {
		UnloadTexture(movie->picture);
	}
	g_clear_object(&movie->player);
	memset(movie, 0, sizeof(*movie));
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(LfxMovie, movie_clear)

/* The PC movies live beside the packs, not inside them. Never block
 * entering a level on a missing or undecodable optional movie. */
static void
movie_open(LfxMovie *movie, LfxInstall *install, const gchar *name, gboolean audio)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(LrgVideoPlayer) player = lrg_video_player_new();
	const guint8 *pixels;
	Image image;

	if (!install) {
		return;
	}
	path = g_build_filename(lfx_install_get_path(install), "data", "movies", name, NULL);
	lrg_video_player_set_audio_enabled(player, audio);
	if (!lrg_video_player_open(player, path, &error) || lrg_video_player_get_duration(player) <= 0) {
		g_printerr("Skipping %s: %s\n", name, error ? error->message : "invalid duration");
		return;
	}
	pixels = lrg_video_texture_get_data(lrg_video_player_get_texture(player), NULL);
	if (!pixels) {
		return;
	}
	image = (Image){ (void *)pixels, lrg_video_player_get_width(player), lrg_video_player_get_height(player),
		1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
	movie->picture = LoadTextureFromImage(image);
	if (!movie->picture.id) {
		return;
	}
	SetTextureFilter(movie->picture, TEXTURE_FILTER_BILINEAR);
	if (audio && lrg_video_player_has_audio(player)) {
		SetAudioStreamBufferSizeDefault(2048);
		movie->audio = LoadAudioStream(lrg_video_player_get_audio_sample_rate(player), 16,
			lrg_video_player_get_audio_channels(player));
		SetAudioStreamBufferSizeDefault(0);
		if (IsAudioStreamValid(movie->audio)) {
			PlayAudioStream(movie->audio);
		}
	}
	lrg_video_player_play(player);
	movie->player = g_steal_pointer(&player);
	g_print("Playing %s\n", name);
}

/* Decode and feed PCM on the main thread. The mixer only consumes its
 * queued buffers; skipping can release both streams immediately. */
static void
movie_step(LfxMovie *movie, gfloat dt, gboolean skip)
{
	gint i;

	if (!skip) {
		lrg_video_player_update(movie->player, dt);
	}
	if (skip || lrg_video_player_get_state(movie->player) != LRG_VIDEO_STATE_PLAYING) {
		movie_clear(movie);
		return;
	}
	UpdateTexture(movie->picture, lrg_video_texture_get_data(lrg_video_player_get_texture(movie->player), NULL));
	for (i = 0; i < 2 && movie->audio.buffer && IsAudioStreamProcessed(movie->audio); i++) {
		guint channels = lrg_video_player_get_audio_channels(movie->player);

		/* The decoder limits its lead over video. Retain a partial block
		 * until the next tick instead of padding every short read. */
		movie->buffered += lrg_video_player_read_audio(movie->player,
			movie->pcm + movie->buffered * channels, 2048 - movie->buffered);
		if (movie->buffered < 2048) {
			break;
		}
		UpdateAudioStream(movie->audio, movie->pcm, movie->buffered);
		movie->buffered = 0;
	}
}

static gboolean
skip_pressed(const LfxPad *pad)
{
	return IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) ||
		IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || LFX_PAD_PRESS(pad, MIDDLE_RIGHT) ||
		LFX_PAD_PRESS(pad, RIGHT_FACE_DOWN) || LFX_PAD_PRESS(pad, RIGHT_FACE_RIGHT);
}
