/*
 * test-actors-hud.c - placed models and the HUD come from the install
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

#include <string.h>

/* The map contains seven records, including two coincident poles.
 * Check both the resolved install asset and what the GPU pass binds. */
static void
check_legacy_lights(LfxInstall *install)
{
	static const struct {
		const gchar *map;
		guint first, count;
		gboolean flare;
	} cases[] = {
		{ "L1S1.rfl", 168, 2, FALSE },
		{ "L4S2.rfl", 14, 2, FALSE },
		{ "L3S2.rfl", 0, 1, TRUE },
		{ "L13S3.rfl", 97, 2, TRUE }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(GError) error = NULL;
		g_autoptr(LfxLevel) level = lfx_level_load_named(install, cases[i].map, &error);
		guint j;

		g_assert_no_error(error);
		for (j = cases[i].first; j < cases[i].first + cases[i].count; j++) {
			const gchar *klass, *mesh, *expected;
			gfloat x, y, z;
			guint k;
			gboolean found = FALSE;

			g_test_message("%s clutter %u", cases[i].map, j);
			g_assert_true(lfx_level_clutter_at(level, j, &klass, &mesh, &x, &y, &z));
			if (cases[i].flare) {
				g_assert_cmpstr(klass, ==, "RedFlare01");
				expected = "Light_LilRedFlare01.tga";
				g_assert_cmpstr(lfx_level_clutter_skin(level, j), ==, expected);
			} else {
				gsize length;

				g_assert_cmpstr(klass, ==, "Pole Light 1");
				g_assert_cmpstr(mesh, ==, "PoleLight01_Dirty.v3m");
				g_assert_nonnull(lfx_level_resolve_member(level, "meshes.vpp", mesh, &length));
				expected = "PoleLight01_Parts01-Dirty.tga";
			}
			lfx_level_draw_nearby(level, x, y, z - 0.25f, 0.5f);
			for (k = 0; k < lfx_level_get_n_bound_skins(level); k++) {
				if (!g_ascii_strcasecmp(lfx_level_get_bound_skin(level, k), expected)) {
					found = TRUE;
				}
			}
			g_assert_true(found);
		}
	}
}

static void
test_placed_and_hud(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxShell) shell = NULL;
	g_autoptr(GError) error = NULL;
	const gchar *klass;
	const gchar *mesh;
	gfloat x;
	gfloat y;
	gfloat z;
	guint i;
	gboolean actor;
	gboolean item;
	gboolean clutter;
	const guint8 *model;
	gsize model_size;
	const guint8 *hud;
	gsize hud_size;
	gchar *path;
	g_autoptr(LfxVpp) ui = NULL;
	gint index;
	const guint8 *pack;
	gsize pack_size;
	gchar weapon[64];

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	actor = FALSE;
	for (i = 0; i < lfx_level_get_n_entities(level); i++) {
		if (!lfx_level_actor_pose(level, i, &klass, &x, &y, &z)) {
			continue;
		}
		if (klass == NULL) {
			continue;
		}
		g_snprintf(weapon, sizeof(weapon), "%s.v3c", klass);
		model = lfx_level_resolve_member(level, "meshes.vpp", weapon, &model_size);
		if (model == NULL || model_size < 4) {
			continue;
		}
		g_assert_cmpint(model[0], ==, 'M');
		actor = TRUE;
		break;
	}
	g_assert_true(actor);

	item = FALSE;
	for (i = 0; i < lfx_level_get_n_items(level); i++) {
		const gchar *item_mesh;

		lfx_level_item_position(level, i, &x, &y, &z);
		klass = lfx_level_item_kind(level, i);
		item_mesh = lfx_level_item_mesh(level, i);
		if (klass == NULL || item_mesh == NULL) {
			continue;
		}
		if (x == 0.0f && y == 0.0f && z == 0.0f) {
			continue;
		}
		model = lfx_level_resolve_member(level, "meshes.vpp", item_mesh, &model_size);
		if (model == NULL) {
			gchar *v3m;

			v3m = g_strdup(item_mesh);
			if (strlen(v3m) > 3) {
				memcpy(v3m + strlen(v3m) - 3, "v3m", 3);
			}
			model = lfx_level_resolve_member(level, "meshes.vpp", v3m, &model_size);
			g_free(v3m);
		}
		if (model != NULL && model_size > 4) {
			item = TRUE;
			break;
		}
	}
	g_assert_true(item);

	clutter = FALSE;
	for (i = 0; i < lfx_level_get_n_clutter(level); i++) {
		if (!lfx_level_clutter_at(level, i, &klass, &mesh, &x, &y, &z)) {
			continue;
		}
		if (mesh == NULL) {
			continue;
		}
		model = lfx_level_resolve_member(level, "meshes.vpp", mesh, &model_size);
		if (model == NULL) {
			gchar *v3m;

			v3m = g_strdup(mesh);
			if (g_str_has_suffix(v3m, ".V3D")) {
				memcpy(v3m + strlen(v3m) - 3, "v3m", 3);
			}
			model = lfx_level_resolve_member(level, "meshes.vpp", v3m, &model_size);
			g_free(v3m);
		}
		if (model != NULL && model_size > 4) {
			clutter = TRUE;
			break;
		}
	}
	g_assert_true(clutter);

	shell = lfx_shell_new(install);
	hud = lfx_shell_hud_art(shell, 100, 30, &hud_size);
	g_assert_nonnull(hud);
	path = lfx_install_pack_path(install, "ui.vpp");
	ui = lfx_vpp_open(path, &error);
	g_free(path);
	g_assert_no_error(error);
	index = lfx_vpp_find(ui, "health100_0.tga");
	g_assert_cmpint(index, >=, 0);
	pack = lfx_vpp_get_member(ui, index, &pack_size);
	g_assert_cmpuint(hud_size, ==, pack_size);
	g_assert_cmpint(memcmp(hud, pack, pack_size), ==, 0);
	hud = lfx_shell_hud_ammo_art(shell, 30, &hud_size);
	g_assert_nonnull(hud);
	index = lfx_vpp_find(ui, "ammo_bar_0.tga");
	g_assert_cmpint(index, >=, 0);
	pack = lfx_vpp_get_member(ui, index, &pack_size);
	g_assert_cmpuint(hud_size, ==, pack_size);
	g_assert_cmpint(memcmp(hud, pack, pack_size), ==, 0);
	/*
	 * Check the rifle icon independently of the starting inventory.  weapons.tbl names
	 * that frame in $Weapon Icon.  fifty_cal_0.tga is the ammo
	 * glyph, so the held icon must not be that member.
	 */
	hud = lfx_shell_hud_weapon_art(shell, "Assault Rifle", &hud_size);
	g_assert_nonnull(hud);
	/*
	 * $Weapon Icon for the assault rifle is ws_assault.tga.  That
	 * member lives in maps4.vpp, not ui.vpp.
	 */
	g_clear_object(&ui);
	path = lfx_install_pack_path(install, "maps4.vpp");
	ui = lfx_vpp_open(path, &error);
	g_free(path);
	g_assert_no_error(error);
	index = lfx_vpp_find(ui, "ws_assault.tga");
	g_assert_cmpint(index, >=, 0);
	pack = lfx_vpp_get_member(ui, index, &pack_size);
	g_assert_cmpuint(hud_size, ==, pack_size);
	g_assert_cmpint(memcmp(hud, pack, pack_size), ==, 0);
	g_clear_object(&ui);
	path = lfx_install_pack_path(install, "ui.vpp");
	ui = lfx_vpp_open(path, &error);
	g_free(path);
	g_assert_no_error(error);
	index = lfx_vpp_find(ui, "fifty_cal_0.tga");
	g_assert_cmpint(index, >=, 0);
	pack = lfx_vpp_get_member(ui, index, &pack_size);
	g_assert_false(hud_size == pack_size && memcmp(hud, pack, pack_size) == 0);
	/*
	 * A pickup replaces the held name.  The icon the HUD draws is
	 * the member that name selects, not the rifle frame.
	 */
	{
		g_autoptr(LfxSession) session = NULL;
		guint item_i;
		gboolean took;

		session = lfx_session_new(level);
		lfx_session_set_install(session, install);
		took = FALSE;
		for (item_i = 0; item_i < lfx_level_get_n_items(level); item_i++) {
			const gchar *kind;

			kind = lfx_level_item_kind(level, item_i);
			if (kind == NULL) {
				continue;
			}
			if (g_ascii_strcasecmp(kind, "Handgun") != 0
				&& g_ascii_strcasecmp(kind, "Riot Stick") != 0
				&& g_ascii_strcasecmp(kind, "rocket launcher") != 0) {
				continue;
			}
			lfx_level_item_position(level, item_i, &x, &y, &z);
			lfx_session_set_feet(session, x, y - 0.9f, z);
			lfx_session_tick(session, LFX_MOVE_NONE, FALSE, FALSE, FALSE, FALSE, 1.0f / 60.0f);
			if (!*lfx_session_get_weapon(session)) {
				continue;
			}
			hud = lfx_shell_hud_weapon_art(shell, lfx_session_get_weapon(session), &hud_size);
			g_assert_nonnull(hud);
			index = lfx_vpp_find(ui, "fifty_cal_0.tga");
			pack = lfx_vpp_get_member(ui, index, &pack_size);
			g_assert_false(hud_size == pack_size && memcmp(hud, pack, pack_size) == 0);
			{
				g_autoptr(LfxVpp) maps4 = NULL;
				gchar *maps4_path;

				maps4_path = lfx_install_pack_path(install, "maps4.vpp");
				maps4 = lfx_vpp_open(maps4_path, &error);
				g_free(maps4_path);
				g_assert_no_error(error);
				index = lfx_vpp_find(maps4, "ws_assault.tga");
				pack = lfx_vpp_get_member(maps4, index, &pack_size);
				g_assert_false(hud_size == pack_size && memcmp(hud, pack, pack_size) == 0);
			}
			took = TRUE;
			break;
		}
		g_assert_true(took);
	}

	/*
	 * Port_Light01 stores 0, 15, 30 before the first LOD header.
	 * The nearby draw uses this same pick, so a prop inside 15 m
	 * is LOD 0 and a prop past 15 m is not stacked on that mesh.
	 */
	model = lfx_level_resolve_member(level, "meshes.vpp", "Port_Light01.v3m", &model_size);
	g_assert_nonnull(model);
	g_assert_cmpuint(lfx_level_pick_lod(model, model_size, 4.6f), ==, 0);
	g_assert_cmpuint(lfx_level_pick_lod(model, model_size, 15.0f), ==, 1);
	g_assert_cmpuint(lfx_level_pick_lod(model, model_size, 30.0f), ==, 2);
	model = lfx_level_resolve_member(level, "meshes.vpp", "RunwayLight01_Larger.v3m", &model_size);
	g_assert_nonnull(model);
	g_assert_cmpuint(lfx_level_pick_lod(model, model_size, 40.0f), ==, 0);
	g_assert_cmpuint(lfx_level_submesh_count(model, model_size), ==, 1);
	/*
	 * barrel.v3m stores two parts.  The nearby draw walks both.
	 * Stopping after the first drops the second cylinder.
	 */
	model = lfx_level_resolve_member(level, "meshes.vpp", "barrel.v3m", &model_size);
	g_assert_nonnull(model);
	g_assert_cmpuint(lfx_level_submesh_count(model, model_size), ==, 2);
	/*
	 * The runway lamp 4.8 m from the start stores a non-identity
	 * facing and the skin label Yellowish.  Binding the install
	 * rewrites that label to the bitmap the class row names.  The
	 * nearby draw uses both.
	 */
	{
		gboolean found_lamp;
		gfloat fx;
		gfloat fy;
		gfloat fz;

		found_lamp = FALSE;
		for (i = 0; i < lfx_level_get_n_clutter(level); i++) {
			const gchar *skin_name;

			if (!lfx_level_clutter_at(level, i, &klass, &mesh, &x, &y, &z)) {
				continue;
			}
			if (klass == NULL || g_ascii_strcasecmp(klass, "RunwayLight01_Larger") != 0) {
				continue;
			}
			if (x < -114.6f || x > -114.3f || z < 60.2f || z > 60.5f) {
				continue;
			}
			g_assert_true(lfx_level_clutter_facing(level, i, &fx, &fy, &fz));
			/* The post extends 246 mm below the model origin. */
			{
				gfloat ground;

				g_assert_true(lfx_level_raycast(level, x, y, z, 0, -1, 0, 1, NULL, &ground, NULL, NULL));
				g_assert_cmpfloat_with_epsilon(y - ground, 0.246f, 0.002f);
			}
			/* The runway post's authored forward axis points up.
			 * Its renderer seating adjustment leaves the raw basis intact. */
			g_assert_cmpfloat_with_epsilon(fx, 0, 0.001f);
			g_assert_cmpfloat_with_epsilon(fy, 1, 0.001f);
			g_assert_cmpfloat_with_epsilon(fz, 0, 0.001f);
			skin_name = lfx_level_clutter_skin(level, i);
			g_assert_nonnull(skin_name);
			g_assert_cmpint(g_ascii_strcasecmp(skin_name, "RunwayLight01_P01_Yellowish.tga"), ==, 0);
			model = lfx_level_resolve_member(level, "maps_en.vpp", skin_name, &model_size);
			if (model == NULL) {
				model = lfx_level_resolve_member(level, "maps1.vpp", skin_name, &model_size);
			}
			if (model == NULL) {
				model = lfx_level_resolve_member(level, "maps2.vpp", skin_name, &model_size);
			}
			if (model == NULL) {
				model = lfx_level_resolve_member(level, "maps3.vpp", skin_name, &model_size);
			}
			if (model == NULL) {
				model = lfx_level_resolve_member(level, "maps4.vpp", skin_name, &model_size);
			}
			if (model == NULL) {
				model = lfx_level_resolve_member(level, "ui.vpp", skin_name, &model_size);
			}
			g_assert_nonnull(model);
			g_assert_cmpuint(model_size, >, 16);
			found_lamp = TRUE;
			break;
		}
		g_assert_true(found_lamp);
	}
	/*
	 * Envirosuit_Guard.v3c stores a texture index on each chunk.
	 * The nearby draw binds the record that index names.  Chunk 0
	 * is the limbs.  Chunks 1, 2, and 3 are chest, face, and glass.
	 * A scan that stops at the first ".tga" returns the limbs name
	 * for every chunk.
	 */
	{
		gchar *tex;

		model = lfx_level_resolve_member(level, "meshes.vpp", "Envirosuit_Guard.v3c", &model_size);
		g_assert_nonnull(model);
		tex = lfx_level_chunk_texture(model, model_size, 0, 4.0f);
		g_assert_nonnull(tex);
		g_assert_cmpint(g_ascii_strcasecmp(tex, "enviro_guard_limbs.tga"), ==, 0);
		g_free(tex);
		tex = lfx_level_chunk_texture(model, model_size, 1, 4.0f);
		g_assert_nonnull(tex);
		g_assert_cmpint(g_ascii_strcasecmp(tex, "enviro_guard_chest.tga"), ==, 0);
		g_free(tex);
		tex = lfx_level_chunk_texture(model, model_size, 2, 4.0f);
		g_assert_nonnull(tex);
		g_assert_cmpint(g_ascii_strcasecmp(tex, "enviro_guard_face.tga"), ==, 0);
		g_free(tex);
		tex = lfx_level_chunk_texture(model, model_size, 3, 4.0f);
		g_assert_nonnull(tex);
		g_assert_cmpint(g_ascii_strcasecmp(tex, "enviro_guard_glass.tga"), ==, 0);
		g_free(tex);
	}
	/*
	 * Port_Light01 stores no skin.  The nearby draw therefore binds
	 * each chunk's own record.  Chunk 0 is the wall.  Chunk 1 is
	 * DumpTruck_Parts08.  Passing chunk 0's name as the override
	 * would make every recorded bind the wall bitmap.
	 */
	{
		gboolean found_port;
		guint n_binds;
		gfloat eye_x;
		gfloat eye_y;
		gfloat eye_z;

		model = lfx_level_resolve_member(level, "meshes.vpp", "Port_Light01.v3m", &model_size);
		g_assert_nonnull(model);
		found_port = FALSE;
		eye_x = 0.0f;
		eye_y = 0.0f;
		eye_z = 0.0f;
		for (i = 0; i < lfx_level_get_n_clutter(level); i++) {
			const gchar *skin_name;

			if (!lfx_level_clutter_at(level, i, &klass, &mesh, &x, &y, &z)) {
				continue;
			}
			if (klass == NULL || g_ascii_strcasecmp(klass, "Port_Light01") != 0) {
				continue;
			}
			skin_name = lfx_level_clutter_skin(level, i);
			g_assert_true(skin_name == NULL || skin_name[0] == '\0'
				|| g_ascii_strcasecmp(skin_name, "-") == 0);
			eye_x = x;
			eye_y = y;
			eye_z = z;
			found_port = TRUE;
			break;
		}
		g_assert_true(found_port);
		/*
		 * Keep GL creation in the opt-in private compositor target.
		 */
		if (g_strcmp0(g_getenv("LIBREFACTION_TEST_WINDOW"), "1") != 0) {
			g_test_message("Run make test-window for the GPU skin binding checks");
			return;
		}
		/*
		 * The nearby draw uploads textures, so it needs a GL
		 * context.  A 1x1 window is that context.  The eye is
		 * the prop origin and the radius is under a metre, so
		 * only this empty-skin clutter is inside the walk.
		 * The first two recorded names are its two chunks.
		 */
		{
			g_autoptr(LrgGrlWindow) window = NULL;

			window = lrg_grl_window_new(1, 1, "librefaction-actors");
			g_assert_nonnull(window);
			lfx_level_draw_nearby(level, eye_x, eye_y, eye_z, 0.5f);
			check_legacy_lights(install);
		}
		n_binds = lfx_level_get_n_bound_skins(level);
		g_assert_cmpuint(n_binds, >=, 2);
		g_assert_cmpstr(lfx_level_get_bound_skin(level, 0), ==, "mtl_mechwall02_drt.tga");
		g_assert_cmpstr(lfx_level_get_bound_skin(level, 1), ==, "DumpTruck_Parts08.tga");
	}
}

int
main(int argc, char **argv)
{
	/*
	 * A private mutter session has no accessibility bus.  GTK
	 * aborts on that lookup when the nearby draw opens a window.
	 */
	g_setenv("NO_AT_BRIDGE", "1", TRUE);
	g_setenv("GTK_A11Y", "none", TRUE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/actors/placed-and-hud", test_placed_and_hud);
	return g_test_run();
}
