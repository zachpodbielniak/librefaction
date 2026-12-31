/* Installed model and state bindings. SPDX-License-Identifier: AGPL-3.0-or-later */
typedef struct {
	gchar *mesh;
	gint clip, reserve;
	gfloat damage;
	gboolean human;
	gfloat offset[3];
	GHashTable *clips;
} LfxMotionSet;

static void
motion_set_free(gpointer data)
{
	LfxMotionSet *set;

	set = data;
	g_free(set->mesh);
	g_hash_table_unref(set->clips);
	g_free(set);
}

/* Read the first binding for each state. Later weapon-specific
 * overrides may describe a different skeleton. Ignore commented rows. */
static void
motion_sets_load(
	GHashTable  *sets,
	LfxVpp      *tables,
	const gchar *table,
	const gchar *mesh_key
){
	const guint8 *bytes;
	gsize size;
	gint index;
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	guint i;
	LfxMotionSet *set;

	index = lfx_vpp_find(tables, table);
	if (index < 0) {
		return;
	}
	bytes = lfx_vpp_get_member(tables, index, &size);
	text = g_strndup((const gchar *)bytes, size);
	lines = g_strsplit(text, "\n", -1);
	set = NULL;
	for (i = 0; lines[i]; i++) {
		gchar *line, *key, *ext;
		g_auto(GStrv) fields = NULL;

		line = g_strstrip(lines[i]);
		if (*line != '$' && *line != '+') {
			continue;
		}
		/* The second number is for multiplayer. */
		if (set && g_str_has_prefix(line, "$Clip Size:")) {
			set->clip = CLAMP(g_ascii_strtoll(line + 11, NULL, 10), 0, 1000000);
		} else if (set && g_str_has_prefix(line, "$Max Ammo:")) {
			set->reserve = CLAMP(g_ascii_strtoll(line + 10, NULL, 10), 0, 1000000);
		} else if (set && g_str_has_prefix(line, "$Damage:")) {
			gdouble damage = g_ascii_strtod(line + 8, NULL);

			if (damage > 0 && damage <= 1000000) {
				set->damage = damage;
			}
		}
		/* Offsets are unquoted, in local right/up/forward order. */
		if (set && g_str_has_prefix(line, "$1st Person offset:")) {
			gchar *p;
			guint axis;

			p = strchr(line, '<');
			for (axis = 0; p && axis < 3; axis++) {
				gchar *end;
				gdouble value;

				value = g_ascii_strtod(p + 1, &end);
				if (end == p + 1 || !isfinite(value) || fabs(value) > 10) {
					break;
				}
				set->offset[axis] = value;
				p = strchr(end, ',');
			}
			continue;
		}
		fields = g_strsplit(line, "\"", 5);
		if (!fields[1] || !fields[2] || !*fields[1]) {
			continue;
		}
		key = g_strstrip(fields[0]);
		if (!g_ascii_strcasecmp(key, "$Name:")) {
			set = g_new0(LfxMotionSet, 1);
			set->clips = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
			g_hash_table_replace(sets, g_ascii_strdown(fields[1], -1), set);
		} else if (set && !g_ascii_strncasecmp(key, "$Flags:", 7) && strstr(line, "\"humanoid\"")) {
			set->human = TRUE;
		} else if (set && !g_ascii_strcasecmp(key, mesh_key) && !set->mesh) {
			ext = strrchr(fields[1], '.');
			if (ext) {
				*ext = 0;
				set->mesh = g_strconcat(fields[1], ".v3c", NULL);
			}
		} else if (set && fields[3] && fields[4]
			&& (!g_ascii_strcasecmp(key, "+State:") || !g_ascii_strcasecmp(key, "+Action:"))) {
			ext = strrchr(fields[3], '.');
			if (ext && !g_hash_table_contains(set->clips, fields[1])) {
				*ext = 0;
				g_hash_table_insert(set->clips, g_strdup(fields[1]), g_strconcat(fields[3], ".rfa", NULL));
			}
		}
	}
}

/* Aliases used by the pickup records differ from weapon table names. */
static LfxMotionSet *
motion_set_find(
	GHashTable  *sets,
	const gchar *name
){
	g_autofree gchar *key = NULL;

	if (!sets || !name) {
		return NULL;
	}
	if (!g_ascii_strcasecmp(name, "remote charges")) {
		name = "Remote Charge";
	} else if (!g_ascii_strcasecmp(name, "rail gun")) {
		name = "rail_gun";
	}
	key = g_ascii_strdown(name, -1);
	return g_hash_table_lookup(sets, key);
}

void
lfx_level_ammo_limits(LfxLevel *self, const gchar *weapon, gint *clip, gint *reserve)
{
	LfxMotionSet *set = motion_set_find(self->weapons, weapon);

	*clip = set ? set->clip : 42;
	*reserve = set ? set->reserve : 200;
}

gfloat
lfx_level_weapon_damage(LfxLevel *self, const gchar *weapon)
{
	LfxMotionSet *set = motion_set_find(self->weapons, weapon);

	return set && set->damage > 0 ? set->damage : 25.0f;
}
