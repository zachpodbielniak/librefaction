/*
 * test-textures.c - install textures stay on the drawn faces
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Loads L1S1 through the shipped level loader.  The texture names,
 * the face coordinates, and one sampled texel must match the member
 * in the install packs.  The member is not copied into the tree.
 */

#include "librefaction.h"

#include <string.h>

static void
test_l1s1_textures_match_pack(void)
{
	g_autoptr(LfxInstallLocator) locator = NULL;
	g_autoptr(LfxInstall) install = NULL;
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(GError) error = NULL;
	LrgMeshData *mesh;
	const gfloat *uvs;
	gsize n_uv;
	guint ntex;
	guint ntri;
	guint i;
	gboolean found;
	guint sample_tri;
	const gchar *name;
	gfloat u0;
	gfloat v0;
	gfloat u1;
	gfloat v1;
	gfloat u2;
	gfloat v2;
	guint8 got_r;
	guint8 got_g;
	guint8 got_b;
	guint8 exp_r;
	guint8 exp_g;
	guint8 exp_b;
	guint8 exp_a;
	gchar *path;
	g_autoptr(LfxVpp) pack = NULL;
	LfxVpp *maps[5];
	gint index;
	const guint8 *bytes;
	gsize size;
	gint width;
	gint height;
	g_autofree guint8 *rgba = NULL;
	gfloat cu;
	gfloat cv;
	gfloat su0;
	gfloat sv0;
	gfloat su1;
	gfloat sv1;
	gfloat su2;
	gfloat sv2;
	const gchar *packs[] = {
		"maps1.vpp", "maps2.vpp", "maps3.vpp", "maps4.vpp", "maps_en.vpp", NULL
	};

	locator = lfx_install_locator_new(NULL);
	lfx_install_locator_set_autodetect(locator, TRUE);
	install = lfx_install_locator_resolve(locator, &error);
	if (install == NULL) {
		g_test_skip("no Red Faction install");
		return;
	}
	level = lfx_level_load_named(install, "L1S1.rfl", &error);
	g_assert_no_error(error);
	ntex = lfx_level_get_n_textures(level);
	g_assert_cmpuint(ntex, >, 0);
	ntri = lfx_level_get_n_triangles(level);
	g_assert_cmpuint(ntri, >, 0);
	mesh = lfx_level_mesh(level);
	uvs = lrg_mesh_data_get_uvs(mesh, &n_uv);
	g_assert_nonnull(uvs);
	g_assert_cmpuint(n_uv, >=, 6);

	/*
	 * Every name a drawn face stores must be a member of maps*.vpp.
	 * Packs stay open for the sample below.  A missing name fails
	 * the test; a portal with no texture is not a drawn name.
	 */
	found = FALSE;
	sample_tri = 0;
	name = NULL;
	u0 = 0.0f;
	v0 = 0.0f;
	u1 = 0.0f;
	v1 = 0.0f;
	u2 = 0.0f;
	v2 = 0.0f;
	su0 = 0.0f;
	sv0 = 0.0f;
	su1 = 0.0f;
	sv1 = 0.0f;
	su2 = 0.0f;
	sv2 = 0.0f;
	pack = NULL;
	bytes = NULL;
	size = 0;
	memset(maps, 0, sizeof(maps));
	for (i = 0; packs[i] != NULL; i++) {
		path = lfx_install_pack_path(install, packs[i]);
		if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
			g_free(path);
			continue;
		}
		maps[i] = lfx_vpp_open(path, &error);
		g_free(path);
		g_assert_no_error(error);
	}
	for (i = 0; i < ntri; i++) {
		const gchar *face_name;
		gboolean resolved;
		guint p;

		if (!lfx_level_face_texture(level, i, &face_name, &u0, &v0, &u1, &v1, &u2, &v2)) {
			g_assert_true(FALSE);
		}
		/*
		 * RED stores USERBMAP on faces that never got a bitmap.
		 * That name is not a maps*.vpp member.  Every other
		 * stored name must resolve.
		 */
		if (face_name == NULL || face_name[0] == '\0' ||
		    g_ascii_strcasecmp(face_name, "USERBMAP") == 0) {
			continue;
		}
		resolved = FALSE;
		for (p = 0; packs[p] != NULL; p++) {
			if (maps[p] == NULL) {
				continue;
			}
			index = lfx_vpp_find(maps[p], face_name);
			if (index < 0) {
				continue;
			}
			resolved = TRUE;
			if (!found) {
				bytes = lfx_vpp_get_member(maps[p], index, &size);
				pack = g_object_ref(maps[p]);
				name = face_name;
				sample_tri = i;
				su0 = u0;
				sv0 = v0;
				su1 = u1;
				sv1 = v1;
				su2 = u2;
				sv2 = v2;
			}
			break;
		}
		g_assert_true(resolved);
		found = TRUE;
	}
	g_assert_true(found);
	g_assert_nonnull(pack);
	g_assert_nonnull(bytes);
	g_assert_cmpfloat(su0 * su0 + sv0 * sv0 + su1 * su1 + sv1 * sv1, >, 0.0f);
	rgba = lfx_image_decode_rgba(bytes, size, &width, &height, &error);
	g_assert_no_error(error);
	g_assert_nonnull(rgba);
	cu = (su0 + su1 + su2) / 3.0f;
	cv = (sv0 + sv1 + sv2) / 3.0f;
	lfx_image_sample(rgba, width, height, cu, cv, &exp_r, &exp_g, &exp_b, &exp_a);
	/*
	 * 0,0 is the shipped centroid path: member texel at the face
	 * UV centroid, times the lightmap at the lightmap centroid.
	 */
	g_assert_true(lfx_level_sample_face(level, sample_tri, 0.0f, 0.0f, &got_r, &got_g, &got_b));
	/*
	 * The draw path multiplies the member texel by the lightmap
	 * centroid and divides by 255.  Recompute that product from
	 * the shipped lightmap sample so a darker wrong colour fails.
	 */
	{
		gfloat lu0;
		gfloat lv0;
		gfloat lu1;
		gfloat lv1;
		gfloat lu2;
		gfloat lv2;
		guint8 lr;
		guint8 lg;
		guint8 lb;
		guint expect_r;
		guint expect_g;
		guint expect_b;

		lr = 255;
		lg = 255;
		lb = 255;
		if (lfx_level_face_lightmap(level, sample_tri, &lu0, &lv0, &lu1, &lv1, &lu2, &lv2)) {
			g_assert_true(lfx_level_sample_lightmap(
				level,
				sample_tri,
				(lu0 + lu1 + lu2) / 3.0f,
				(lv0 + lv1 + lv2) / 3.0f,
				&lr,
				&lg,
				&lb));
		}
		expect_r = ((guint)exp_r * (guint)lr) / 255u;
		expect_g = ((guint)exp_g * (guint)lg) / 255u;
		expect_b = ((guint)exp_b * (guint)lb) / 255u;
		g_assert_cmpuint(got_r, ==, expect_r);
		g_assert_cmpuint(got_g, ==, expect_g);
		g_assert_cmpuint(got_b, ==, expect_b);
	}
	(void)exp_a;
	(void)name;
	{
		guint p;

		for (p = 0; p < 5; p++) {
			g_clear_object(&maps[p]);
		}
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/textures/l1s1-matches-pack", test_l1s1_textures_match_pack);
	return g_test_run();
}
