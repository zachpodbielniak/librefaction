/* Map-local encounter state. SPDX-License-Identifier: AGPL-3.0-or-later */

/* Keep item order so the original consumed-index list still applies.
 * Store map identifiers and clocks only; paths and clips remain borrowed
 * from the freshly loaded level. */
#define LFX_ACTOR_ROW "(i(dddddd)(iiibbb)(ayubbbbbddd))"
#define LFX_ENCOUNTER "(a" LFX_ACTOR_ROW "a(ayiddd)a(id)a(ibb))"

static const gchar *
path_name(LfxLevel *self, GArray *path)
{
	GHashTableIter iter;
	gpointer key, value;

	if (path && self->paths) {
		g_hash_table_iter_init(&iter, self->paths);
		while (g_hash_table_iter_next(&iter, &key, &value)) {
			if (value == path) {
				return key;
			}
		}
	}
	return "";
}

gchar *
lfx_level_save_encounter(LfxLevel *self)
{
	GVariantBuilder actors, items, events, triggers;
	g_autoptr(GVariant) state = NULL;
	g_autoptr(GString) crossings = g_string_new(NULL);
	guint i;

	g_variant_builder_init(&actors, G_VARIANT_TYPE("a" LFX_ACTOR_ROW));
	g_variant_builder_init(&items, G_VARIANT_TYPE("a(ayiddd)"));
	g_variant_builder_init(&events, G_VARIANT_TYPE("a(id)"));
	g_variant_builder_init(&triggers, G_VARIANT_TYPE("a(ibb)"));
	for (i = 0; i < self->actors->len; i++) {
		LfxActor *a = &g_array_index(self->actors, LfxActor, i);

		g_variant_builder_add(&actors, "(i(dddddd)(iiibbb)(^ayubbbbbddd))",
			a->uid, a->x, a->y, a->z, a->life, a->yaw, a->phase,
			a->friendliness, a->look_uid, a->clip_left > 0 ? a->clip_uid : 0,
			a->armed, a->hidden, a->alert, path_name(self, a->path), a->waypoint,
			a->going, a->following, a->loop, a->ping_pong, a->reverse,
			a->goal[0], a->goal[1], a->goal[2]);
	}
	for (i = 0; i < self->items->len; i++) {
		LfxItem *item = &g_array_index(self->items, LfxItem, i);

		if (item->spawned) {
			g_variant_builder_add(&items, "(^ayiddd)", item->kind, item->count, item->x, item->y, item->z);
		}
	}
	for (i = 0; i < self->events->len; i++) {
		LfxEvent *event = &g_array_index(self->events, LfxEvent, i);

		if (event->pending && !event->fired) {
			g_variant_builder_add(&events, "(id)", event->uid, (gdouble)MAX(0.0f, event->remaining));
		}
	}
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);

		g_variant_builder_add(&triggers, "(ibb)", trigger->uid, trigger->enabled, trigger->scripted);
		/* Preserve the distinction between spawning inside a return
		 * volume and waiting inside an objective-gated crossing. */
		if (trigger->walk_exit && trigger->outside) {
			g_string_append_printf(crossings, "\ncrossing %d", trigger->uid);
		}
	}
	state = g_variant_ref_sink(g_variant_new(LFX_ENCOUNTER, &actors, &items, &events, &triggers));
	{
		g_autofree gchar *text = g_variant_print(state, FALSE);

		return g_strconcat(text, crossings->str, NULL);
	}
}

/* Only called on the staged map. Reject malformed values before swapping
 * it into the running session. Skip stale IDs from other map revisions. */
static gboolean
valid_position(gdouble x, gdouble y, gdouble z)
{
	return fabs(x) <= 100000 && fabs(y) <= 100000 && fabs(z) <= 100000;
}

gboolean
lfx_level_load_encounter(LfxLevel *self, const gchar *blob, GError **error)
{
	const gchar *line = strstr(blob, "\nencounter ");
	const gchar *end, *name;
	g_autoptr(GVariant) state = NULL;
	g_autoptr(GVariantIter) actors = NULL, items = NULL, events = NULL, triggers = NULL;
	gint uid, count;
	guint i;
	gdouble x, y, z, remaining;
	gboolean enabled, scripted;

	if (!line) {
		return TRUE;
	}
	line += 11;
	end = strchr(line, '\n');
	state = g_variant_parse(G_VARIANT_TYPE(LFX_ENCOUNTER), line, end, NULL, error);
	if (!state) {
		return FALSE;
	}
	g_variant_get(state, LFX_ENCOUNTER, &actors, &items, &events, &triggers);
	if (g_variant_iter_n_children(items) > 10000 ||
		g_variant_iter_n_children(events) > self->events->len) {
		goto invalid;
	}
	for (i = 0; i < self->actors->len && i < g_variant_iter_n_children(actors); i++) {
		LfxActor *a = &g_array_index(self->actors, LfxActor, i);
		gdouble life, yaw, phase, gx, gy, gz;
		gint friendliness, look, clip;
		gboolean armed, hidden, alert, going, following, loop, ping_pong, reverse;
		guint waypoint;

		g_variant_iter_next(actors, "(i(dddddd)(iiibbb)(^&ayubbbbbddd))",
			&uid, &x, &y, &z, &life, &yaw, &phase, &friendliness, &look, &clip,
			&armed, &hidden, &alert, &name, &waypoint, &going, &following,
			&loop, &ping_pong, &reverse, &gx, &gy, &gz);
		if (uid != a->uid) {
			continue;
		}
		if (!valid_position(x, y, z) || !valid_position(gx, gy, gz) ||
			!(life >= 0 && life <= G_MAXFLOAT && fabs(yaw) <= G_MAXFLOAT &&
			phase >= 0 && phase <= G_MAXFLOAT)) {
			goto invalid;
		}
		a->x = x;
		a->y = y;
		a->z = z;
		a->yaw = yaw;
		a->life = life;
		a->dead = life == 0 || a->death_pose != NULL;
		a->friendliness = friendliness;
		a->look_uid = look;
		a->armed = armed && a->weapon;
		a->melee_only |= a->human && !a->armed;
		a->hidden = hidden;
		a->alert = alert;
		a->path = *name && self->paths ? g_hash_table_lookup(self->paths, name) : NULL;
		a->waypoint = waypoint;
		a->going = going && (!*name || (a->path && waypoint < a->path->len));
		a->following = following;
		a->loop = loop;
		a->ping_pong = ping_pong;
		a->reverse = reverse;
		a->goal[0] = gx;
		a->goal[1] = gy;
		a->goal[2] = gz;
		if (clip && !a->dead) {
			gint index = lfx_level_event_for_uid(self, clip);

			if (index >= 0) {
				LfxEvent *event = &g_array_index(self->events, LfxEvent, index);

				scene_animation(self, a, event->animation);
				a->clip_uid = clip;
				a->clip_left = MAX(0.0, a->clip_left - phase);
			}
		}
		a->phase = phase;
	}
	while (g_variant_iter_next(items, "(^&ayiddd)", &name, &count, &x, &y, &z)) {
		if (!valid_position(x, y, z) || !*name || strlen(name) > 255 || count <= 0 || count > 1000000) {
			goto invalid;
		}
		lfx_level_add_item(self, name, x, y, z, count);
	}
	while (g_variant_iter_next(events, "(id)", &uid, &remaining)) {
		gint index = lfx_level_event_for_uid(self, uid);

		if (!(remaining >= 0 && remaining <= G_MAXFLOAT)) {
			goto invalid;
		}
		if (index >= 0) {
			LfxEvent *event = &g_array_index(self->events, LfxEvent, index);

			event->pending = TRUE;
			event->remaining = remaining;
		}
	}
	for (i = 0; i < self->triggers->len && g_variant_iter_next(triggers, "(ibb)", &uid, &enabled, &scripted); i++) {
		LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);

		if (uid == trigger->uid) {
			/* Old hangar saves predate the missing attendant fallback. */
			trigger->enabled = enabled || (uid == 3691 && !g_strcmp0(self->file_name, "L7S2.rfl"));
			trigger->scripted = scripted;
		}
	}
	while ((line = strstr(line, "\ncrossing "))) {
		line += 10;
		if (sscanf(line, "%d", &uid) != 1) {
			goto invalid;
		}
		for (i = 0; i < self->triggers->len; i++) {
			LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);

			if (trigger->walk_exit && trigger->uid == uid) {
				trigger->outside = TRUE;
			}
		}
	}
	return TRUE;

invalid:
	g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid saved encounter");
	return FALSE;
}
