/* Animated PC scene props. SPDX-License-Identifier: AGPL-3.0-or-later */

/* SFXO stores either one quantized mesh with rigid transform keys, or
 * a sequence of quantized meshes. UVs follow the first mesh only. */
static void
draw_scene_part(LfxLevel *level, LfxClutter *prop, const guint8 *data, gsize size,
	const gchar **materials, gfloat time)
{
	const guint8 *p = data, *end = data + size, *faces, *uv, *slots, *frame;
	guint nv, nf, count, n_slots, n_links, i, j, key, rate, stride;
	gfloat start, stop, scale[3] = { 1, 1, 1 };
	LfxTransform transform;
	gboolean rigid;
	g_autofree gfloat *xyz = NULL;
	guint textures[64] = { 0 };

	/* Object name, parent name and flags. */
	for (i = 0; i < 2; i++) {
		p = memchr(p, 0, end - p);
		if (!p) {
			return;
		}
		p++;
	}
	if (end - p < 9) {
		return;
	}
	nv = mesh_u32(p + 1);
	nf = mesh_u32(p + 5);
	faces = p + 9;
	if (!nv || !nf || nv > 65535 || nf > 65535 || end - faces < 96 * nf + 20) {
		return;
	}
	p = faces + 96 * nf;
	rate = mesh_u32(p);
	start = mesh_f32(p + 4);
	stop = mesh_f32(p + 8);
	count = mesh_u32(p + 12);
	n_slots = mesh_u32(p + 16);
	slots = p + 20;
	if (!rate || rate > 240 || !isfinite(start) || !isfinite(stop) || start < 0 ||
		time < start || time > stop || !count || count > 65535 ||
		n_slots > G_N_ELEMENTS(textures) || end - slots < n_slots * 4 + 24) {
		return;
	}
	key = MIN((guint)((time - start) * rate), count - 1);
	p = slots + n_slots * 4 + 20;
	n_links = mesh_u32(p);
	p += 4;
	/* Skip vertex-to-face adjacency lists used for normal generation. */
	for (i = 0; i < n_links; i++) {
		guint n;

		if (end - p < 20 || (n = mesh_u32(p + 16)) > (gsize)(end - p - 20) / 4) {
			return;
		}
		p += 20 + n * 4;
	}
	stride = 24 + nv * 6;
	if (end - p < 1 + stride + nf * 24) {
		return;
	}
	frame = p + 1;
	uv = frame + stride;
	p = uv + nf * 24;
	rigid = (gsize)(end - p) == count * 40;
	if (rigid) {
		gfloat q[4], t[3];

		p += key * 40;
		for (i = 0; i < 3; i++) {
			t[i] = mesh_f32(p + 4*i);
			scale[i] = mesh_f32(p + 28 + 4*i);
		}
		for (i = 0; i < 4; i++) {
			q[i] = mesh_f32(p + 12 + 4*i);
		}
		if (!transform_init(&transform, q, t)) {
			return;
		}
	} else if (key) {
		if ((gsize)(end - p) / stride < key) {
			return;
		}
		frame = p + (gsize)(key - 1) * stride;
	}
	xyz = g_new(gfloat, nv * 3);
	for (i = 0; i < nv; i++) {
		gfloat v[3], local[3], *out = xyz + i * 3;

		for (j = 0; j < 3; j++) {
			gint16 sample = (gint16)mesh_u16(frame + 24 + i*6 + j*2);

			v[j] = scale[j] * (mesh_f32(frame + 4*j) + sample * mesh_f32(frame + 12 + 4*j));
		}
		for (j = 0; j < 3; j++) {
			const gfloat *m = transform.m[j];

			local[j] = rigid ? m[0]*v[0] + m[1]*v[1] + m[2]*v[2] + m[3] : v[j];
			if (!isfinite(local[j]) || fabsf(local[j]) > 10000) {
				return;
			}
		}
		place_point(prop->axes, 1, 0, 0, local[0], local[1], local[2], out, out + 1, out + 2);
		out[0] += prop->x;
		out[1] += prop->y;
		out[2] += prop->z;
	}
	for (i = 0; i < n_slots; i++) {
		guint id = mesh_u32(slots + i * 4);

		if (id < 256 && materials[id]) {
			textures[i] = gpu_for_name(level, materials[id]);
		}
	}
	for (i = 0; i < nf; i++, faces += 96, uv += 24) {
		guint slot = mesh_u32(faces + 76);
		guint a = mesh_u32(faces), b = mesh_u32(faces + 4), c = mesh_u32(faces + 8);

		if (slot >= n_slots || !textures[slot] || a >= nv || b >= nv || c >= nv) {
			continue;
		}
		emit_textured_tri(textures[slot], xyz[3*a], xyz[3*a+1], xyz[3*a+2],
			xyz[3*b], xyz[3*b+1], xyz[3*b+2], xyz[3*c], xyz[3*c+1], xyz[3*c+2],
			mesh_f32(uv), -mesh_f32(uv+4), mesh_f32(uv+8), -mesh_f32(uv+12),
			mesh_f32(uv+16), -mesh_f32(uv+20), 255,255,255, 255,255,255, 255,255,255);
	}
}

/* Material chunks follow their users. Their names borrow the pack mapping
 * for this draw only. Chunk lengths include the length word, not the tag. */
static void
draw_cinema_mesh(LfxLevel *level, LfxClutter *prop)
{
	g_autofree gchar *name = g_strconcat(prop->klass, ".vfx", NULL);
	gsize size, pos;
	const guint8 *data = lfx_level_resolve_member(level, "meshes.vpp", name, &size);
	const gchar *materials[256] = { NULL };
	gfloat time = level->shot_time;
	guint pass, i, material = 0;

	if (!data || size < 128 || memcmp(data, "VSFX", 4)) {
		return;
	}
	for (i = 0; i < level->shot_index; i++) {
		time += g_array_index(level->playing, LfxCut, i).seconds;
	}
	for (pass = 0; pass < 2; pass++) {
		for (pos = 128; size - pos >= 8;) {
			const guint8 *chunk = data + pos;
			guint len = mesh_u32(chunk + 4);

			if (len < 4 || len > size - pos - 4) {
				return;
			}
			if (!pass && !memcmp(chunk, "MATL", 4) && material < G_N_ELEMENTS(materials)) {
				if (len > 13 && memchr(chunk + 17, 0, len - 13)) {
					materials[material] = (const gchar *)chunk + 17;
				}
				material++;
			} else if (pass && !memcmp(chunk, "SFXO", 4)) {
				draw_scene_part(level, prop, chunk + 8, len - 4, materials, time);
			}
			pos += 4 + (gsize)len;
		}
	}
}
