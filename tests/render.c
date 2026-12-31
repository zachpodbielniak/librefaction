/* Offscreen installed-data checks. SPDX-License-Identifier: AGPL-3.0-or-later */
#include <librefaction.h>
#include "formats/lfx-level-private.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <rlgl.h>
#include <math.h>

static void
count_shot(const gchar *weapon, gpointer data)
{
	guint *count = data;

	g_assert_nonnull(weapon);
	(*count)++;
}

/* Check clip resolution without opening an audio device. */
static void
count_line(LfxLevel *level, const gchar *name, gpointer data)
{
	guint *count = data;
	gsize size;
	const guint8 *bytes = lfx_level_resolve_member(level, "audio.vpp", name, &size);

	g_assert_nonnull(bytes);
	g_assert_cmpuint(size, >, 44);
	g_assert_cmpmem(bytes, 4, "RIFF", 4);
	(*count)++;
}

/* Cross the opening path trigger and let the miner walk into the scene. */
static void
test_scene(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = lfx_install_locator_resolve(locator, NULL);
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	gfloat feet[] = { -117.57f, 0.25f, 58.08f };
	gfloat x, y, z;
	guint i, miner, guard, target, lines = 0;
	guint facing = 0, shots = 0;

	g_assert_nonnull(level);
	for (miner = 0; miner < lfx_level_get_n_hostiles(level); miner++) {
		if (lfx_level_hostile_uid(level, miner) == 8322) {
			break;
		}
	}
	for (guard = 0; guard < lfx_level_get_n_hostiles(level); guard++) {
		if (lfx_level_hostile_uid(level, guard) == 8323) {
			break;
		}
	}
	g_assert_cmpuint(miner, <, lfx_level_get_n_hostiles(level));
	g_assert_cmpuint(guard, <, lfx_level_get_n_hostiles(level));
	lfx_level_hostile_position(level, guard, &x, &y, &z);
	g_assert_true(lfx_level_nearest_hostile(level, x, y + 1, z + 2, 0, 0, -1, 2.5f, &target));
	g_assert_cmpuint(target, ==, guard);
	for (i = 0; i < 1500; i++) {
		if (i == 60) {
			/* Stand on the actual sloping floor. The box centre is
			 * over two metres above it and would hide swapped axes. */
			feet[0] = -90.47f;
			feet[2] = 48.37f;
			g_assert_true(lfx_level_raycast(level, feet[0], -2, feet[2],
				0, -1, 0, 8, NULL, &feet[1], NULL, NULL));
			g_assert_cmpfloat(feet[1], <, -5);
		}
		lfx_level_step_scripts(level, feet, FALSE, FALSE, 1.0f / 60, count_line, &lines);
		/* Resume once on the approach and once partway through the
		 * conversation. The delayed weapon drop must still occur. */
		if (i == 220 || i == 800) {
			g_autoptr(LfxLevel) fresh = lfx_level_load_named(install, "L1S1.rfl", NULL);
			g_autoptr(GVariant) world = g_variant_ref_sink(lfx_level_checkpoint(level));
			g_autofree gchar *state = lfx_level_save_encounter(level);
			g_autofree gchar *blob = g_strdup_printf("\nencounter %s\n", state);

			g_assert_true(lfx_level_load_encounter(fresh, blob, NULL));
			lfx_level_restore_checkpoint(fresh, world);
			g_set_object(&level, fresh);
		}
		/* Stand close enough to trigger incidental bystander tracking
		 * without advancing the next scripted item trigger. */
		if (i >= 660) {
			lfx_level_step_combat(level, -75.54f, -8.76f, 30.94f, 1.0f / 60, NULL, count_shot, &shots);
		} else {
			lfx_level_step_hostiles(level, feet[0], feet[1], feet[2], 1.0f / 60, NULL);
		}
		if (lfx_level_event_fired(level, lfx_level_event_for_uid(level, 8647)) &&
			!lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9494)) &&
			!lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9802)) && ++facing > 120) {
			gfloat mx, mz, heading;

			lfx_level_hostile_position(level, miner, &mx, NULL, &mz);
			lfx_level_hostile_position(level, guard, &x, &y, &z);
			heading = atan2f(x - mx, z - mz);
			g_assert_cmpfloat(cosf(lfx_level_draw_yaw(level, miner) - heading), >, 0.95f);
			g_assert_cmpfloat(cosf(lfx_level_draw_yaw(level, guard) - heading), <, -0.95f);
		}
	}
	g_test_message("Facing ticks %u, shots %u", facing, shots);
	g_assert_cmpuint(facing, >, 120);
	g_assert_cmpuint(shots, >, 0);
	g_assert_cmpuint(shots, <, 40);
	lfx_level_hostile_position(level, miner, &x, &y, &z);
	g_test_message("Miner at %.2f %.2f %.2f, %u clips", x, y, z, lines);
	g_assert_cmpfloat(z, <, 29);
	g_assert_cmpuint(lines, >=, 6);
	g_assert_true(lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9494)));
	/* Other casualties can leave supplies after the disarm. */
	for (i = 0; i < lfx_level_get_n_items(level); i++) {
		if (!g_strcmp0(lfx_level_item_weapon(level, i), "Riot Stick")) {
			break;
		}
	}
	g_assert_cmpuint(i, <, lfx_level_get_n_items(level));
	g_assert_cmpfloat(lfx_level_hostile_life(level, miner), ==, 0);
	/* Enabling the item volume must not grant it remotely. */
	i = lfx_level_event_for_uid(level, 9870);
	g_assert_cmpuint(i, <, lfx_level_get_n_events(level));
	g_assert_false(lfx_level_event_fired(level, i));
	feet[0] = -75.54f;
	feet[1] = -8.76f;
	feet[2] = 27.94f;
	lfx_level_step_scripts(level, feet, FALSE, FALSE, 1.0f / 60, count_line, &lines);
	g_assert_true(lfx_level_event_fired(level, i));
	/* A ray from the actual camera must also make it through the
	 * world trace and reduce the surviving guard's hit points. */
	{
		g_autoptr(LfxSession) session = lfx_session_new(level);
		gfloat before = lfx_level_hostile_life(level, guard);

		g_assert_true(lfx_session_prepare(session, NULL));
		g_assert_cmpstr(lfx_session_get_weapon(session), ==, "");
		g_assert_false(lfx_session_fire(session));
		lfx_session_set_feet(session, -74.3f, -9.0f, 28);
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		g_assert_cmpstr(lfx_session_get_weapon(session), ==, "Riot Stick");
		g_assert_cmpint(lfx_session_get_ammo(session), ==, 0);
		lfx_level_hostile_position(level, guard, &x, &y, &z);
		lfx_session_set_feet(session, x, y, z + 1.5f);
		lfx_session_set_look(session, (gfloat)G_PI, -0.25f);
		g_assert_true(lfx_session_fire(session));
		g_assert_cmpfloat(lfx_level_hostile_life(level, guard), <, before);
		for (i = 0; i < 3; i++) {
			g_assert_true(lfx_session_fire(session));
		}
		g_assert_cmpfloat(lfx_level_hostile_life(level, guard), ==, 0);
	}
	/* Use a fresh map before scripted deaths can activate the monitor.
	 * The movement commands precede both watched actors in the list. */
	g_clear_object(&level);
	level = lfx_level_load_named(install, "L1S1.rfl", NULL);
	g_assert_nonnull(level);
	/* The unarmed guard in the next scripted encounter used to be
	 * transparent to bullets. Placed casualties must stay down. */
	{
		g_autoptr(LfxSession) session = lfx_session_new(level);
		guint checked = 0;

		g_assert_true(lfx_session_prepare(session, NULL));
		lfx_session_get_feet(session, &x, &y, &z);
		lfx_level_add_item(level, "Handgun", x, y + 0.9f, z, 16);
		lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60);
		g_assert_cmpstr(lfx_session_get_weapon(session), ==, "12mm handgun");
		for (i = 0; i < lfx_level_get_n_hostiles(level); i++) {
			gint uid = lfx_level_hostile_uid(level, i);

			if (uid == 9423 || uid == 9462) {
				g_assert_cmpfloat(lfx_level_hostile_life(level, i), ==, 0);
				checked++;
			} else if (uid == 8336 || uid == 8324) {
				guint rounds;

				lfx_level_hostile_position(level, i, &x, &y, &z);
				lfx_session_set_feet(session, x, y, z + 1);
				lfx_session_set_look(session, (gfloat)G_PI, -0.3f);
				g_assert_cmpfloat(lfx_level_hostile_life(level, i), >, 0);
				for (rounds = 0; rounds < 3 && lfx_level_hostile_life(level, i) > 0; rounds++) {
					g_assert_true(lfx_session_fire(session));
				}
				g_assert_cmpfloat(lfx_level_hostile_life(level, i), ==, 0);
				checked++;
			}
		}
		g_assert_cmpuint(checked, ==, 4);
	}
	for (i = 0; i < lfx_level_get_n_hostiles(level); i++) {
		if (lfx_level_hostile_uid(level, i) == 8432) {
			break;
		}
	}
	g_assert_cmpuint(i, <, lfx_level_get_n_hostiles(level));
	g_assert_false(lfx_level_event_fired(level, lfx_level_event_for_uid(level, 8436)));
	lfx_level_damage_hostile(level, i, 1);
	lfx_level_step_scripts(level, feet, FALSE, FALSE, 1.0f / 60, NULL, NULL);
	lfx_level_step_scripts(level, feet, FALSE, FALSE, 1.0f / 60, NULL, NULL);
	g_assert_true(lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9360)));
	g_assert_true(lfx_level_event_fired(level, lfx_level_event_for_uid(level, 9363)));
}

/* Placed routes must advance without the player crossing a trigger.
 * Both a technician and a guard have independent patrols in this map. */
static void
test_patrols(void)
{
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(LfxInstall) install = lfx_install_locator_resolve(locator, NULL);
	g_autoptr(LfxLevel) level = lfx_level_load_named(install, "L5S2.rfl", NULL);
	const gint ids[] = { 3933, 4173, 4333, 4347, 4422 };
	guint i, frame, moved = 0;
	gfloat start[G_N_ELEMENTS(ids)][3];
	guint indices[G_N_ELEMENTS(ids)];

	g_assert_nonnull(level);
	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		guint a;

		for (a = 0; a < lfx_level_get_n_hostiles(level); a++) {
			if (lfx_level_hostile_uid(level, a) == ids[i]) {
				break;
			}
		}
		g_assert_cmpuint(a, <, lfx_level_get_n_hostiles(level));
		indices[i] = a;
		lfx_level_hostile_position(level, a, &start[i][0], &start[i][1], &start[i][2]);
	}
	for (frame = 0; frame < 120; frame++) {
		lfx_level_step_hostiles(level, 1000, 0, 1000, 1.0f / 60, NULL);
	}
	for (i = 0; i < G_N_ELEMENTS(ids); i++) {
		gfloat x, y, z, distance;

		lfx_level_hostile_position(level, indices[i], &x, &y, &z);
		distance = hypotf(x - start[i][0], z - start[i][2]);
		g_test_message("Patrol %d moved %.2f m", ids[i], distance);
		if (distance > 0.5f) {
			moved++;
		}
	}
	g_assert_cmpuint(moved, ==, G_N_ELEMENTS(ids));
}

/* Count changed pixels against black and compare successive poses without
 * keeping snapshots of the player's installed artwork. */
static guint
capture(
	guint *coverage
){
	static guint8 pixels[500 * 800 * 3];
	guint i, hash;

	rlDrawRenderBatchActive();
	glReadPixels(0, 0, 800, 500, GL_RGB, GL_UNSIGNED_BYTE, pixels);
	g_assert_cmpint(glGetError(), ==, GL_NO_ERROR);
	hash = 0;
	*coverage = 0;
	for (i = 0; i < sizeof(pixels); i += 3) {
		if (pixels[i] || pixels[i + 1] || pixels[i + 2]) {
			(*coverage)++;
			hash = hash * 33 + i + pixels[i];
		}
	}
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	return hash;
}

/* Use the same mesh, skinning and draw paths as the game. Keep the
 * character away from level geometry so no world pixels mask failure. */
static void
test_models(void)
{
	static const gchar *weapons[] = {
		"Remote Charge", "Remote Charge Detonator", "Riot Stick", "12mm handgun", "Shotgun",
		"Sniper Rifle", "Rocket Launcher", "Machine Pistol", "Grenade",
		"flamethrower", "riot shield", "rail_gun", "heavy_machine_gun",
		"scope_assault_rifle", "shoulder_cannon"
	};
	g_autoptr(LfxInstallLocator) locator = lfx_install_locator_new(NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(LfxInstall) install = lfx_install_locator_resolve(locator, &error);
	g_autoptr(LfxLevel) level = NULL;
	guint idle, moving, coverage, i;
	gfloat x, y, z, after, damage;

	g_assert_no_error(error);
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	g_assert_true(lfx_level_draw_weapon(level, "Assault Rifle", "idle", 0, 0, 0, 0, 0, 0));
	idle = capture(&coverage);
	g_assert_cmpuint(coverage, >, 1000);
	g_assert_cmpuint(coverage, <, 200000);
	g_assert_true(lfx_level_draw_weapon(level, "Assault Rifle", "run", 0.15f, 0, 0, 0, 0, 0));
	moving = capture(&coverage);
	g_assert_cmpuint(coverage, >, 1000);
	g_assert_cmpuint(moving, !=, idle);
	g_assert_true(lfx_level_draw_weapon(level, "12mm handgun", "idle", 0, 0, 0, 0, 0, 0));
	idle = capture(&coverage);
	g_assert_true(lfx_level_draw_weapon(level, "Silenced 12mm Handgun", "idle", 0, 0, 0, 0, 0, 0));
	g_assert_cmpuint(capture(&coverage), !=, idle);
	/* During the transition the clip owns the handoff regardless of
	 * which inventory state the input handler has already committed. */
	for (i = 0; i < 2; i++) {
		const gchar *action = i ? "custom_leave" : "custom_start";
		guint frame;

		for (frame = 0; frame < (i ? 134u : 110u); frame++) {
			gfloat t = frame / 60.0f;

			g_assert_true(lfx_level_draw_weapon(level, "12mm handgun", action, t, 0, 0, 0, 0, 0));
			moving = capture(&coverage);
			g_assert_cmpuint(coverage, >, 5000);
			g_assert_true(lfx_level_draw_weapon(level, "Silenced 12mm Handgun", action, t, 0, 0, 0, 0, 0));
			g_assert_cmpuint(capture(&coverage), ==, moving);
		}
	}

	/* Include both clip revisions and catch successful lookups that
	 * nevertheless leave the view empty. */
	for (i = 0; i < G_N_ELEMENTS(weapons); i++) {
		g_test_message("Drawing %s", weapons[i]);
		g_assert_true(lfx_level_draw_weapon(level, weapons[i], "idle", 0, 0, 0, 0, 0, 0));
		capture(&coverage);
		if (g_str_equal(weapons[i], "Remote Charge")) {
			/* The glove alone passed the generic weapon coverage test. */
			g_test_message("Charge coverage %u", coverage);
			g_assert_cmpuint(coverage, >, 25000);
		}
		g_assert_cmpuint(coverage, >, 5000);
		g_assert_cmpuint(coverage, <, 240000);
	}

	/* The stick guard pursues at ten metres and strikes up close. */
	lfx_level_hostile_position(level, 0, &x, &y, &z);
	/* This instance used to hover almost half a metre above the ramp. */
	g_assert_true(lfx_level_raycast(level, x, y + 0.45f, z, 0, -1, 0,
		1.45f, NULL, &after, NULL, NULL));
	g_assert_cmpfloat_with_epsilon(after, y, 0.001f);
	for (i = 0; i < 40; i++) {
		lfx_level_step_hostiles(level, x, y, z + 10, 1.0f / 60, &damage);
		if (i == 0) {
			g_assert_cmpfloat(damage, ==, 0);
		}
	}
	lfx_level_hostile_position(level, 0, NULL, NULL, &after);
	g_assert_cmpfloat(after, >, z + 1);
	g_assert_cmpfloat(damage, ==, 0);
	lfx_level_hostile_position(level, 0, &x, &y, &z);
	lfx_level_step_hostiles(level, x, y, z + 0.8f, 1.0f / 60, &damage);
	g_assert_cmpfloat(damage, >, 0);

	/* Isolate the actor beyond the room bounds, including large
	 * triangles that cross the origin with all vertices far away. */
	rlPushMatrix();
	rlTranslatef(-1000, 0, 0);
	lfx_level_place_hostile(level, 0, 1000, -0.9f, 2);
	lfx_level_step_hostiles(level, 1000, -0.9f, 6, 0.2f, NULL);
	lfx_level_draw_nearby(level, 1000, 0, 0, 3);
	idle = capture(&coverage);
	g_assert_cmpuint(coverage, >, 5000);
	g_assert_cmpuint(coverage, <, 200000);
	lfx_level_damage_hostile(level, 0, 1);
	lfx_level_step_hostiles(level, 1000, -0.9f, 8, 0.1f, NULL);
	lfx_level_draw_nearby(level, 1000, 0, 0, 3);
	moving = capture(&coverage);
	g_assert_cmpuint(coverage, >, 5000);
	g_assert_cmpuint(moving, !=, idle);
	/* A lethal hit stops AI immediately, but its animation must
	 * still draw once and must finish instead of looping. */
	lfx_level_damage_hostile(level, 0, 10000);
	g_assert_cmpfloat(lfx_level_hostile_life(level, 0), ==, 0);
	lfx_level_step_hostiles(level, 1000, -0.9f, 6, 0.3f, NULL);
	lfx_level_draw_nearby(level, 1000, 0, 0, 3);
	g_assert_cmpuint(capture(&coverage), !=, moving);
	g_assert_cmpuint(coverage, >, 1000);
	lfx_level_step_hostiles(level, 1000, -0.9f, 6, 3.0f, NULL);
	lfx_level_draw_nearby(level, 1000, 0, 0, 3);
	capture(&coverage);
	/* Only the dropped weapon should remain after the death clip. */
	g_assert_cmpuint(coverage, >, 0);
	i = lfx_level_get_n_items(level) - 1;
	g_assert_cmpstr(lfx_level_item_weapon(level, i), ==, "Riot Stick");
	g_assert_true(lfx_level_take_item(level, i));
	lfx_level_draw_nearby(level, 1000, 0, 0, 3);
	capture(&coverage);
	g_assert_cmpuint(coverage, ==, 0);
	rlPopMatrix();

	/* A nearby wall crosses this volume without a nearby corner. */
	lfx_level_draw_nearby(level, 0, 0, 0, 3);
	capture(&coverage);
	g_assert_cmpuint(coverage, >, 1000);
}

/* A surfaceless EGL display never opens a desktop window. */
int
main(
	int    argc,
	char **argv
){
	const EGLint attributes[] = {
		EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_DEPTH_SIZE, 24, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE
	};
	const EGLint size[] = { EGL_WIDTH, 800, EGL_HEIGHT, 500, EGL_NONE };
	EGLDisplay display;
	EGLConfig config;
	EGLint count;
	EGLSurface surface;
	EGLContext context;
	gint result;

	g_test_init(&argc, &argv, NULL);
	display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
	g_assert_true(eglInitialize(display, NULL, NULL));
	g_assert_true(eglBindAPI(EGL_OPENGL_API));
	g_assert_true(eglChooseConfig(display, attributes, &config, 1, &count));
	g_assert_cmpint(count, ==, 1);
	surface = eglCreatePbufferSurface(display, config, size);
	context = eglCreateContext(display, config, EGL_NO_CONTEXT, NULL);
	g_assert_true(eglMakeCurrent(display, surface, surface, context));
	rlLoadExtensions((void *)eglGetProcAddress);
	rlglInit(800, 500);
	rlViewport(0, 0, 800, 500);
	rlMatrixMode(RL_PROJECTION);
	rlLoadIdentity();
	rlFrustum(-0.061, 0.061, -0.038, 0.038, 0.05, 200);
	rlMatrixMode(RL_MODELVIEW);
	rlLoadIdentity();
	rlRotatef(180, 0, 1, 0);
	rlEnableDepthTest();
	rlDisableBackfaceCulling();
	g_test_add_func("/render/models", test_models);
	g_test_add_func("/render/scene", test_scene);
	g_test_add_func("/render/patrols", test_patrols);
	result = g_test_run();
	rlglClose();
	eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(display, context);
	eglDestroySurface(display, surface);
	eglTerminate(display);
	return result;
}
