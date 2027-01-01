/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "librefaction.h"
#include "play/lfx-options-private.h"
#include "formats/lfx-level-private.h"
#include <glib/gstdio.h>
#include <math.h>

/* Exercise persistence without reading or modifying the player's file. */
static void
test_preferences(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_dir_make_tmp("lfx-options-XXXXXX", &error);
	g_autofree gchar *path = NULL;
	LfxOptions original, loaded;

	g_assert_no_error(error);
	path = g_build_filename(dir, "options.ini", NULL);
	lfx_options_load(&original, path);
	g_assert_cmpint(original.value[LFX_CINEMATICS], ==, 1);
	original.value[LFX_BRIGHTNESS] = 135;
	original.value[LFX_VOLUME] = 0;
	g_assert_true(lfx_options_save(&original, path, &error));
	g_assert_no_error(error);
	lfx_options_load(&loaded, path);
	g_assert_cmpmem(&original, sizeof(original), &loaded, sizeof(loaded));
	g_assert_true(g_file_set_contents(path, "[options]\nbrightness=0\ncontrast=120\nvolume=x\n", -1, &error));
	lfx_options_load(&loaded, path);
	g_assert_cmpint(loaded.value[LFX_BRIGHTNESS], ==, 100);
	g_assert_cmpint(loaded.value[LFX_CONTRAST], ==, 120);
	g_assert_cmpint(loaded.value[LFX_VOLUME], ==, 100);
	g_assert_cmpint(g_remove(path), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* Decode both streams in memory without opening an audio device. */
static void
test_movies(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	const gchar *movies[] = { "intro.bik", "end.bik" };
	guint i;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("No PC installation");
		return;
	}
	for (i = 0; i < G_N_ELEMENTS(movies); i++) {
		g_autoptr(LrgVideoPlayer) player = lrg_video_player_new();
		g_autofree gchar *path = g_build_filename(lfx_install_get_path(install), "data", "movies", movies[i], NULL);
		gint16 pcm[4096];
		gsize size;

		if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
			g_test_skip("Optional movies missing");
			return;
		}
		lrg_video_player_set_audio_enabled(player, TRUE);
		g_assert_true(lrg_video_player_open(player, path, NULL));
		lrg_video_player_play(player);
		lrg_video_player_update(player, 0.1);
		g_assert_nonnull(lrg_video_texture_get_data(lrg_video_player_get_texture(player), &size));
		g_assert_cmpuint(size, ==, 640 * 480 * 4);
		g_assert_cmpuint(lrg_video_player_get_audio_channels(player), ==, 2);
		g_assert_cmpuint(lrg_video_player_get_audio_sample_rate(player), ==, 44100);
		/* Exercise partial reads and multiple refills without a mixer. */
		{
			guint tick, frames = 0;
			gboolean audible = FALSE;

			for (tick = 0; tick < 300; tick++) {
				guint j, got;

				lrg_video_player_update(player, 1.0 / 60);
				got = lrg_video_player_read_audio(player, pcm, 2048);
				frames += got;
				for (j = 0; j < got * 2; j++) {
					if (pcm[j]) {
						audible = TRUE;
					}
				}
			}
			g_assert_true(audible);
			g_assert_cmpuint(frames, >, 4 * 44100);
			g_assert_cmpuint(frames, <, 6 * 44100);
		}
	}
}

/* Reach each scene through its volume, actor monitor or both. */
static void
trigger_scene(LfxLevel *level, gint uid)
{
	static const struct {
		gint scene, actor;
		gfloat feet[3];
	} triggers[] = {
		{ 3696, -1, { 3.27f, -4.5f, -19.21f } },
		{ 5495, -1, { 12.21f, -2.81f, 12.45f } },
		{ 4948, -1, { 3.62f, 3.04f, 19.37f } },
		{ 7886, 3959, { 273.41f, 2.01f, -68.86f } },
		{ 10562, 10696, { 0 } },
		{ 6816, 10357, { 0 } },
		{ 10626, 4938, { 0 } },
		{ 8771, -1, { 1.56f, 11.4f, 16.26f } },
		{ 9618, 9607, { -574.95f, -3.4f, -93.95f } },
		{ 9613, -1, { -153.51f, -1.94f, 39.5f } },
		{ 18248, -1, { 0 } },
		{ 18355, 4801, { 0 } }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(triggers); i++) {
		guint j;

		if (triggers[i].scene != uid) {
			continue;
		}
		/* Reproduce the reinforcements' activation before attacking.
		 * The arena uses a death monitor; the other two use volumes. */
		if (uid == 10626) {
			lfx_level_mark_event(level, lfx_level_event_for_uid(level, 12067));
		} else if (uid == 9618 || uid == 18355) {
			const gfloat station[] = { -576.52f, -2.91f, -127.65f };
			const gfloat hangar[] = { 330, -1.05f, -364.55f };

			lfx_level_step_scripts(level, uid == 9618 ? station : hangar, TRUE, FALSE, 0.1f, NULL, NULL);
		}
		for (j = 0; j < lfx_level_get_n_hostiles(level); j++) {
			if (lfx_level_hostile_uid(level, j) == triggers[i].actor && triggers[i].actor >= 0) {
				lfx_level_damage_hostile(level, j, 100000);
			}
		}
		for (j = 0; j < 360 && !lfx_level_camera(level, NULL); j++) {
			lfx_level_step_scripts(level, triggers[i].feet, TRUE, FALSE, 1.0f / 60, NULL, NULL);
		}
		return;
	}
}

/* Save away from the volume with three ticks left on a delayed load.
 * A fresh level must re-arm the trigger without restarting its timer. */
static void
test_pending_load(LfxInstall *install, LfxLevel *level, gint trigger)
{
	g_autoptr(LfxSession) session = lfx_session_new(level);
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = g_dir_make_tmp("lfx-exit-XXXXXX", &error);
	g_autofree gchar *path = NULL;
	g_autofree gchar *blob = g_strdup_printf("lfx-save 1\nlevel L15S4.rfl\nfeet 0 0 0\n"
		"health 100\nammo 30\ntransition %d -1 0.045\n", trigger);
	guint i;

	g_assert_no_error(error);
	path = g_build_filename(dir, "pending.save", NULL);
	lfx_session_set_install(session, install);
	g_assert_true(lfx_session_load_save(session, blob, NULL, &error));
	g_assert_true(lfx_session_write_save(session, path, &error));
	g_assert_true(lfx_session_read_save(session, path, &error));
	g_assert_no_error(error);
	g_assert_cmpint(g_remove(path), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
	for (i = 0; i < 3; i++) {
		g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L15S4.rfl");
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
	}
	g_assert_cmpstr(lfx_level_get_file_name(lfx_session_get_level(session)), ==, "L17S1.rfl");
}

/* Resolve every campaign camera table, sample a moving shot and consume
 * each timeline once. The delayed map change must keep its full timer. */
static void
test_cameras(void)
{
	static const struct { const gchar *map; gint uid; } scenes[] = {
		{ "L6S3", 3696 }, { "L7S1", 5495 }, { "L7S2", 4948 }, { "L7S3", 7886 },
		{ "L7S4", 10562 }, { "L8S4", 6816 }, { "L11S3", 10626 }, { "L13S3", 8771 },
		{ "L14S3", 9618 }, { "L15S4", 9613 }, { "L17S4", 18248 }, { "L20S2", 18355 }
	};
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	guint i;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("No PC installation");
		return;
	}
	for (i = 0; i < G_N_ELEMENTS(scenes); i++) {
		g_autofree gchar *name = g_strconcat(scenes[i].map, ".rfl", NULL);
		g_autoptr(LfxLevel) level = lfx_level_load_named(install, name, NULL);
		LfxCameraPose pose;

		g_test_message("%s", name);
		g_assert_nonnull(level);
		g_assert_false(lfx_level_cinema_start(level, scenes[i].uid));
		lfx_level_cinema_enable(level, TRUE);
		trigger_scene(level, scenes[i].uid);
		if (scenes[i].uid == 18248 || scenes[i].uid == 9613) {
			g_assert_cmpint(lfx_level_cinema_exit(level), >=, 0);
		}
		g_assert_true(lfx_level_camera(level, &pose));
		g_assert_true(isfinite(pose.eye[0]));
		if (scenes[i].uid == 9613) {
			gfloat delay;

			g_assert_cmpint(lfx_level_exit_event(level, 9712, &delay), >=, 0);
			g_assert_cmpfloat(delay, ==, 12);
			test_pending_load(install, level, lfx_level_cinema_exit(level));
		}
		if (scenes[i].uid == 18248) {
			gfloat x = pose.eye[0];

			lfx_level_cinema_step(level, 6);
			g_assert_true(lfx_level_camera(level, &pose));
			g_assert_cmpfloat(pose.eye[0], !=, x);
		}
		g_assert_cmpfloat(lfx_level_cinema_step(level, 600), >, 0);
		g_assert_false(lfx_level_camera(level, NULL));
		g_assert_false(lfx_level_cinema_start(level, scenes[i].uid));
	}
}

/* Independent switches append their parts in activation order. Compare
 * complete oriented triangles independent of that submission order. */
static gint
compare_triangles(gconstpointer left, gconstpointer right)
{
	const gfloat *a = left, *b = right;
	guint i;

	for (i = 0; i < 9; i++) {
		if (a[i] != b[i]) {
			return a[i] < b[i] ? -1 : 1;
		}
	}
	return 0;
}

/* Exercise the real station switch and a shaft call, then load a new
 * map from disk. Compare vertices as well as the next active station. */
static void
test_platforms(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *dir = NULL;
	g_autofree gchar *path = NULL;
	const gchar *maps[] = { "L14S2.rfl", "L1S3.rfl" };
	guint i;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("No PC installation");
		return;
	}
	dir = g_dir_make_tmp("lfx-platform-XXXXXX", &error);
	g_assert_no_error(error);
	path = g_build_filename(dir, "travel.save", NULL);
	for (i = 0; i < G_N_ELEMENTS(maps); i++) {
		g_autoptr(LfxLevel) level = lfx_level_load_named(install, maps[i], &error);
		g_autoptr(LfxSession) session = NULL;
		LfxLevel *loaded;
		guint lift = 0;
		g_autofree gfloat *before = NULL, *after = NULL;
		const gfloat *vertices;
		gsize n, count;
		guint j;

		g_assert_no_error(error);
		session = lfx_session_new(level);
		lfx_session_set_install(session, install);
		g_assert_true(lfx_session_prepare(session, &error));
		if (!i) {
			gint stop = lfx_level_train_stop(level), event;
			gfloat feet[3], radius;

			g_assert_cmpint(stop, >=, 0);
			lfx_level_trigger_position(level, stop, feet, feet + 1, feet + 2, &radius);
			feet[1] -= 0.9f;
			g_assert_true(lfx_level_train_use(level, stop, feet, &event));
			g_assert_cmpint(lfx_level_train_stop(level), !=, stop);
		} else {
			gfloat rise = 0;

			for (j = 0; j < lfx_level_get_n_triggers(level); j++) {
				if (lfx_level_slide_linked(level, j, &rise, NULL, NULL) && fabsf(rise) >= 4) {
					lift = j;
					break;
				}
			}
			g_assert_cmpfloat(fabsf(rise), >=, 4);
		}
		g_assert_true(lfx_session_write_save(session, path, &error));
		g_assert_true(lfx_session_read_save(session, path, &error));
		g_assert_no_error(error);
		loaded = lfx_session_get_level(session);
		g_assert_true(loaded != level);
		g_assert_cmpint(lfx_level_train_stop(loaded), ==, lfx_level_train_stop(level));
		vertices = lrg_mesh_data_get_positions(lfx_level_mesh(level), &n);
		before = g_memdup2(vertices, n * sizeof(gfloat));
		vertices = lrg_mesh_data_get_positions(lfx_level_mesh(loaded), &count);
		after = g_memdup2(vertices, count * sizeof(gfloat));
		g_assert_cmpuint(n, ==, count);
		qsort(before, n / 9, 9 * sizeof(gfloat), compare_triangles);
		qsort(after, count / 9, 9 * sizeof(gfloat), compare_triangles);
		for (j = 0; j < n; j++) {
			g_assert_cmpfloat_with_epsilon(before[j], after[j], 0.0002f);
		}
		if (i) {
			gfloat up, down;

			g_assert_true(lfx_level_slide_linked(loaded, lift, &up, NULL, NULL));
			g_assert_true(lfx_level_slide_linked(loaded, lift, &down, NULL, NULL));
			g_assert_cmpfloat(up, >, 4);
			g_assert_cmpfloat_with_epsilon(up, -down, 0.5f);
		}
	}
	g_assert_cmpint(g_remove(path), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* Approach both mine gates off centre, outside the four metre Use
 * sphere. Verify the collision of each leaf, not just the open flag. */
static void
test_mine_gates(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;
	guint i;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("No PC installation");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	session = lfx_session_new(level);
	g_assert_true(lfx_session_prepare(session, NULL));
	for (i = 0; i < 2; i++) {
		gfloat x, y, z, r, end_x, end_z;
		gfloat dx = i ? 0.375f : 0.966f;
		gfloat dz = i ? -0.927f : 0.259f;
		gint side;

		lfx_level_trigger_position(level, i, &x, &y, &z, &r);
		g_assert_false(lfx_level_door_is_open(level, i));
		for (side = -1; side <= 1; side += 2) {
			g_assert_false(lfx_level_sight_clear(level, x - dx * 2 + dz * side, y, z - dz * 2 - dx * side,
				x + dx * 2 + dz * side, y, z + dz * 2 - dx * side));
		}
		lfx_session_set_feet(session, x - 5 * dx, y - 1, z - 5 * dz);
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		g_assert_true(lfx_level_door_is_open(level, i));
		for (side = -1; side <= 1; side += 2) {
			g_assert_true(lfx_level_sight_clear(level, x - dx * 2 + dz * side, y, z - dz * 2 - dx * side,
				x + dx * 2 + dz * side, y, z + dz * 2 - dx * side));
		}
		lfx_session_set_look(session, atan2f(dx, dz), 0);
		for (side = 0; side < 75; side++) {
			lfx_session_tick(session, LFX_MOVE_FORWARD | LFX_MOVE_SPRINT,
				FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		}
		lfx_session_get_feet(session, &end_x, NULL, &end_z);
		g_assert_cmpfloat((end_x - x) * dx + (end_z - z) * dz, >, 1);
	}
}

/* Compare a fan of rays from a real mine corridor before and after a
 * charge. Any previously solid direction must still hit the shell. */
static void
test_mine_charge(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	gfloat x = -119.2f, y = 1, z = 59.4f, hx, hy, hz;
	gboolean blocked[3][360];
	gint i, pass, band;

	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, NULL);
	if (!install) {
		g_test_skip("No PC installation");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	g_assert_true(lfx_level_raycast(level, x, y, z, -1, 0, 0, 50, &hx, &hy, &hz, NULL));
	for (pass = 0; pass < 2; pass++) {
		if (pass) {
			g_assert_cmpuint(lfx_level_subtract_sphere(level, hx, hy, hz, 5), >, 0);
		}
		for (band = 0; band < 3; band++) {
			gfloat pitch = (band - 1) * G_PI / 6;

			for (i = 0; i < 360; i++) {
				gfloat angle = i * G_PI / 180;
				gboolean hit = lfx_level_raycast(level, x, y, z, cosf(angle) * cosf(pitch),
					sinf(pitch), sinf(angle) * cosf(pitch), 1000, NULL, NULL, NULL, NULL);

				if (!pass) {
					blocked[band][i] = hit;
				} else if (blocked[band][i] && !hit) {
					g_test_message("Missing shell at %d degrees, pitch %d after impact %.3f %.3f %.3f",
						i, (band - 1) * 30, hx, hy, hz);
					g_assert_true(hit);
				}
			}
		}
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/options/persistence", test_preferences);
	if (g_getenv("LIBREFACTION_TEST_MEDIA")) {
		g_test_add_func("/options/movies", test_movies);
		g_test_add_func("/options/cameras", test_cameras);
		g_test_add_func("/options/platforms", test_platforms);
		g_test_add_func("/options/mine-gates", test_mine_gates);
		g_test_add_func("/options/mine-charge", test_mine_charge);
	}
	return g_test_run();
}
