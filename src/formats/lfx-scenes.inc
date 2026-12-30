/* PC level paths, timed actor commands and speech. SPDX-License-Identifier: AGPL-3.0-or-later */

/* Paths use indices into a separate, variable-length waypoint array. */
static void
read_paths(LfxLevel *self, Reader paths, Reader points)
{
	g_autoptr(GArray) positions = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	gint32 count, i;

	if (!read_i32(&points, &count)) {
		return;
	}
	for (i = 0; i < count; i++) {
		LfxVec3 pos;
		gint32 oriented, links;

		if (!skip(&points, 9) || !read_f32(&points, &pos.x) ||
			!read_f32(&points, &pos.y) || !read_f32(&points, &pos.z) ||
			!skip(&points, 8) || !read_i32(&points, &oriented) ||
			(oriented && !skip(&points, 36)) || !skip(&points, 4) ||
			!read_i32(&points, &links) || links < 0 || !skip(&points, (gsize)links * 4)) {
			return;
		}
		g_array_append_val(positions, pos);
	}
	self->paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_array_unref);
	if (!read_i32(&paths, &count)) {
		return;
	}
	for (i = 0; i < count; i++) {
		g_autofree gchar *name = NULL;
		g_autoptr(GArray) path = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
		gint32 n, j, index;

		if (!read_vstr(&paths, &name) || !read_i32(&paths, &n)) {
			return;
		}
		for (j = 0; j < n; j++) {
			if (!read_i32(&paths, &index) || index < 0 || (guint)index >= positions->len) {
				return;
			}
			g_array_append_val(path, g_array_index(positions, LfxVec3, index));
		}
		g_hash_table_replace(self->paths, g_steal_pointer(&name), g_steal_pointer(&path));
	}
}

/* Message numbers are local to the map. Only keep the WAV member names. */
static void
read_voices(LfxLevel *self, LfxVpp *pack, const gchar *name)
{
	g_autofree gchar *stem = g_strdup(name);
	g_autofree gchar *member = NULL;
	g_autofree gchar *table = NULL;
	g_auto(GStrv) lines = NULL;
	gchar *dot = strrchr(stem, '.');
	const guint8 *bytes;
	gsize size;
	gint index, i;

	if (dot) {
		*dot = '\0';
	}
	member = g_strconcat(stem, "_text.tbl", NULL);
	index = lfx_vpp_find(pack, member);
	if (index < 0 || !(bytes = lfx_vpp_get_member(pack, index, &size))) {
		return;
	}
	self->voices = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
	table = g_strndup((const gchar *)bytes, size);
	lines = g_strsplit(table, "\n", -1);
	for (i = 0; lines[i]; i++) {
		gchar *end, *last;
		gchar *line = g_strstrip(lines[i]);
		gint64 id = g_ascii_strtoll(line, &end, 10);

		if (end == line || id < 0 || id > G_MAXINT) {
			continue;
		}
		end = g_strstrip(end);
		if (*end == '"' && (last = strchr(end + 1, '"')) && last > end + 1) {
			g_hash_table_replace(self->voices, GINT_TO_POINTER((gint)id), g_strndup(end + 1, last - end - 1));
		}
	}
}

/* Queue once, including for graphs that link back to an earlier delay. */
static void
queue_scene_link(LfxLevel *self, gint32 uid)
{
	gint index = lfx_level_event_for_uid(self, uid);
	guint i;

	if (index >= 0) {
		LfxEvent *event = &g_array_index(self->events, LfxEvent, index);

		if (!event->pending && !event->fired) {
			event->pending = TRUE;
			event->remaining = event->delay;
		}
		return;
	}
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);

		if (trigger->uid == uid) {
			trigger->enabled = TRUE;
		}
	}
}

/* Unlike use-key reach, scripted crossings need the oriented box. */
static gboolean
scene_inside(LfxTrigger *trigger, gfloat x, gfloat y, gfloat z)
{
	gint i;

	x -= trigger->x;
	y -= trigger->y;
	z -= trigger->z;
	if (!trigger->size[0]) {
		return x * x + y * y + z * z <= trigger->radius * trigger->radius;
	}
	for (i = 0; i < 3; i++) {
		const gfloat *axis = trigger->axes + 3 * i;

		if (fabsf(axis[0] * x + axis[1] * y + axis[2] * z) > trigger->size[i] * 0.5f + 0.25f) {
			return FALSE;
		}
	}
	return TRUE;
}

/* Clips borrow their data from the level's mapped motion pack. */
static void
scene_animation(LfxLevel *self, LfxActor *actor, const gchar *name)
{
	g_autofree gchar *clip = g_strdup(name);
	gchar *dot = clip ? strrchr(clip, '.') : NULL;
	const guint8 *bytes;
	gsize size;
	guint32 start, end;

	if (!dot || strlen(dot) != 4) {
		return;
	}
	memcpy(dot, ".rfa", 4);
	bytes = lfx_level_resolve_member(self, "motions.vpp", clip, &size);
	if (!bytes || size < 24 || memcmp(bytes, "VMVF", 4)) {
		return;
	}
	memcpy(&start, bytes + 16, 4);
	memcpy(&end, bytes + 20, 4);
	actor->clip = bytes;
	actor->clip_size = size;
	actor->phase = 0;
	actor->clip_left = ((gfloat)GUINT32_FROM_LE(end) - GUINT32_FROM_LE(start)) / 4800.0f;
}

/* Apply a command to each linked instance, preserving AI between commands. */
static void
scene_command(LfxLevel *self, LfxEvent *event, gint32 uid, const gfloat *feet)
{
	guint i;

	for (i = 0; i < self->actors->len; i++) {
		LfxActor *actor = &g_array_index(self->actors, LfxActor, i);
		const gchar *kind = event->kind;

		if (actor->uid != uid || actor->dead) {
			continue;
		}
		if (!g_ascii_strcasecmp(kind, "Set_Friendliness")) {
			actor->friendliness = event->argument;
			actor->alert = event->argument == 0;
		} else if (!g_ascii_strcasecmp(kind, "UnHide")) {
			actor->hidden = FALSE;
			actor->alert = actor->ai_mode != 0;
		} else if (!g_ascii_strcasecmp(kind, "Slay_Object")) {
			lfx_level_damage_hostile(self, i, actor->life);
		} else if (!g_ascii_strcasecmp(kind, "Play_Animation")) {
			scene_animation(self, actor, event->animation);
		} else if (!g_ascii_strcasecmp(kind, "Look_At")) {
			guint j;

			for (j = 0; j < self->actors->len; j++) {
				LfxActor *target = &g_array_index(self->actors, LfxActor, j);

				if (target->uid == event->argument) {
					actor->yaw = atan2f(target->x - actor->x, target->z - actor->z);
					break;
				}
			}
		} else if (!g_ascii_strcasecmp(kind, "Follow_Waypoints")) {
			actor->path = self->paths ? g_hash_table_lookup(self->paths, event->text) : NULL;
			if (actor->path && actor->path->len) {
				actor->waypoint = 0;
				memcpy(actor->goal, actor->path->data, sizeof(actor->goal));
				actor->going = TRUE;
			}
		} else if (!g_ascii_strcasecmp(kind, "Goto") || !g_ascii_strcasecmp(kind, "Goto_Player")) {
			gfloat pos[] = { event->x, event->y, event->z };

			actor->path = NULL;
			memcpy(actor->goal, !g_ascii_strcasecmp(kind, "Goto") ? pos : feet, sizeof(actor->goal));
			actor->going = TRUE;
		}
		break;
	}
}

/* Automatic triggers run at map start. Actor crossings require the linked
 * actor, so the player cannot start a conversation by outrunning a miner. */
void
lfx_level_step_scripts(LfxLevel *self, const gfloat *feet, gboolean use,
	gboolean vehicle, gfloat dt, void (*sound)(LfxLevel *, const gchar *, gpointer),
	gpointer data)
{
	guint i;

	if (!self->from_install) {
		return;
	}
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);
		gboolean active;
		gint j;

		if (!trigger->enabled || trigger->scripted || (trigger->use_key && !use) || (trigger->in_vehicle && !vehicle)) {
			continue;
		}
		active = trigger->automatic;
		if (trigger->actor_only) {
			guint a;

			active = FALSE;
			for (a = 0; a < self->actors->len && !active; a++) {
				LfxActor *actor = &g_array_index(self->actors, LfxActor, a);

				if (actor->hidden || actor->dead || !scene_inside(trigger, actor->x, actor->y + 0.9f, actor->z)) {
					continue;
				}
				for (j = 0; j < trigger->n_links; j++) {
					if (actor->uid == trigger->links[j]) {
						active = TRUE;
						break;
					}
				}
			}
		} else if (!active) {
			active = scene_inside(trigger, feet[0], feet[1] + 0.9f, feet[2]) ||
				scene_inside(trigger, feet[0], feet[1] + 0.2f, feet[2]);
		}
		if (active) {
			trigger->scripted = TRUE;
			for (j = 0; j < trigger->n_links; j++) {
				queue_scene_link(self, trigger->links[j]);
			}
		}
	}
	for (i = 0; i < self->events->len; i++) {
		LfxEvent *event = &g_array_index(self->events, LfxEvent, i);
		const gchar *kind = event->kind;
		guint j;

		if (!event->pending || event->fired || (event->remaining -= dt) > 0) {
			continue;
		}
		event->pending = FALSE;
		if (!g_ascii_strcasecmp(kind, "Message") || !g_ascii_strcasecmp(kind, "Play_Sound")) {
			const gchar *name = event->text;

			if (!g_ascii_strcasecmp(kind, "Message") && self->voices) {
				name = g_hash_table_lookup(self->voices, GINT_TO_POINTER(event->argument));
			}
			/* Some effect references have no corresponding PC member. */
			if (name && *name && sound && lfx_level_resolve_member(self, "audio.vpp", name, NULL)) {
				sound(self, name, data);
			}
		} else if (!g_ascii_strcasecmp(kind, "Give_Item_To_Player")) {
			if (*event->text) {
				lfx_level_add_item(self, event->text, feet[0], feet[1] + 0.9f, feet[2], 1);
			}
		} else if (!g_ascii_strcasecmp(kind, "Delay") || !g_ascii_strcasecmp(kind, "Goto") ||
			!g_ascii_strcasecmp(kind, "Goto_Player") || !g_ascii_strcasecmp(kind, "Follow_Waypoints") ||
			!g_ascii_strcasecmp(kind, "Play_Animation") || !g_ascii_strcasecmp(kind, "Look_At") ||
			!g_ascii_strcasecmp(kind, "Slay_Object") || !g_ascii_strcasecmp(kind, "UnHide") ||
			!g_ascii_strcasecmp(kind, "Set_Friendliness")) {
			for (j = 0; j <= (event->outputs ? event->outputs->len : 0); j++) {
				gint32 uid = j ? g_array_index(event->outputs, gint32, j - 1) : event->link;

				if (!g_ascii_strcasecmp(kind, "Delay")) {
					queue_scene_link(self, uid);
				} else {
					scene_command(self, event, uid, feet);
				}
			}
		} else {
			continue;
		}
		event->fired = TRUE;
	}
}
