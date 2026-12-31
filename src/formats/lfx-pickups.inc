/* Single-player item defaults. SPDX-License-Identifier: AGPL-3.0-or-later */
static void
pickup_free(gpointer data)
{
	LfxPickup *item = data;

	g_free(item->kind);
	g_free(item->weapon);
	g_free(item->ammo_for);
	g_free(item->sound);
	g_free(item);
}

/* Placed objects already carry the editor's count. Only generated drops
 * use the default, never the separate multiplayer override. */
static void
load_pickups(LfxLevel *self, LfxVpp *tables)
{
	gint index = lfx_vpp_find(tables, "items.tbl");
	gsize size;
	const guint8 *bytes;
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	LfxPickup *item = NULL;
	guint i;

	g_clear_pointer(&self->pickups, g_ptr_array_unref);
	self->pickups = g_ptr_array_new_with_free_func(pickup_free);
	if (index < 0) {
		return;
	}
	bytes = lfx_vpp_get_member(tables, index, &size);
	text = g_strndup((const gchar *)bytes, size);
	lines = g_strsplit(text, "\n", -1);
	for (i = 0; lines[i]; i++) {
		gchar *line = g_strstrip(lines[i]);
		g_auto(GStrv) fields = NULL;

		if (*line != '$') {
			continue;
		}
		if (item && g_str_has_prefix(line, "$Count:")) {
			item->count = CLAMP(g_ascii_strtoll(line + 7, NULL, 10), 1, 1000000);
			continue;
		}
		fields = g_strsplit(line, "\"", 3);
		if (!fields[1] || !fields[2]) {
			continue;
		}
		if (g_str_has_prefix(line, "$Class Name:")) {
			item = g_new0(LfxPickup, 1);
			item->kind = g_strdup(fields[1]);
			item->count = 1;
			g_ptr_array_add(self->pickups, item);
		} else if (item && g_str_has_prefix(line, "$Gives Weapon:")) {
			g_set_str(&item->weapon, fields[1]);
		} else if (item && g_str_has_prefix(line, "$Ammo For:")) {
			g_set_str(&item->ammo_for, fields[1]);
		} else if (item && g_str_has_prefix(line, "$Pickup Sound:")) {
			g_set_str(&item->sound, fields[1]);
		}
	}
}

const LfxPickup *
lfx_level_pickup(LfxLevel *self, const gchar *kind)
{
	guint i;

	for (i = 0; self->pickups && i < self->pickups->len; i++) {
		LfxPickup *item = self->pickups->pdata[i];

		if (!g_ascii_strcasecmp(kind, item->kind)) {
			return item;
		}
	}
	return NULL;
}

static void
spawn_pickup(LfxLevel *self, LfxActor *actor, const LfxPickup *item)
{
	if (item) {
		lfx_level_add_item(self, item->kind, actor->x, actor->y + 0.15f, actor->z, item->count);
	}
}
