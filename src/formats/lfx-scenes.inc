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
		guint8 oriented;
		gint32 links;

		/* The orientation flag is one byte. Reading it as a word
		 * consumes part of the matrix or the following flags. */
		if (!skip(&points, 9) || !read_f32(&points, &pos.x) ||
			!read_f32(&points, &pos.y) || !read_f32(&points, &pos.z) ||
			!skip(&points, 8) || !read_u8(&points, &oriented) ||
			(oriented && !skip(&points, 36)) || !skip(&points, 7) ||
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
			if (!read_i32(&paths, &index)) {
				return;
			}
			/* Deleted points leave -1 slots, even before valid patrols. */
			if (index < 0 || (guint)index >= positions->len) {
				continue;
			}
			g_array_append_val(path, g_array_index(positions, LfxVec3, index));
		}
		g_hash_table_replace(self->paths, g_steal_pointer(&name), g_steal_pointer(&path));
	}
}

/* Both placed patrols and event commands name the same path table. */
static void
begin_path(LfxLevel *self, LfxActor *actor, const gchar *name)
{
	GArray *path = self->paths && name && *name ? g_hash_table_lookup(self->paths, name) : NULL;

	if (!path || !path->len) {
		return;
	}
	actor->path = path;
	actor->detour_len = 0;
	actor->waypoint = 0;
	actor->reverse = FALSE;
	actor->following = FALSE;
	actor->stalled = 0;
	memcpy(actor->goal, path->data, sizeof(actor->goal));
	actor->going = TRUE;
}

static void
start_patrols(LfxLevel *self)
{
	guint i;

	for (i = 0; i < self->actors->len; i++) {
		LfxActor *actor = &g_array_index(self->actors, LfxActor, i);

		if (actor->ai_mode != 0) {
			begin_path(self, actor, actor->route);
		}
	}
}

/* Do not repeat either endpoint when reversing direction. */
static void
next_point(LfxActor *actor)
{
	GArray *path = actor->path;

	if (!path || path->len < 2) {
		actor->going = FALSE;
		return;
	}
	if (actor->ping_pong) {
		if (actor->waypoint == 0) {
			actor->reverse = FALSE;
		} else if (actor->waypoint + 1 == path->len) {
			actor->reverse = TRUE;
		}
	}
	if (actor->reverse) {
		actor->waypoint--;
	} else if (++actor->waypoint == path->len) {
		if (!actor->loop) {
			actor->going = FALSE;
			return;
		}
		actor->waypoint = 0;
	}
	memcpy(actor->goal, &g_array_index(path, LfxVec3, actor->waypoint), sizeof(actor->goal));
}

/* Resolve zero-delay inventory resets before the first input or save. */
gboolean
lfx_level_starts_unarmed(LfxLevel *self)
{
	guint i;

	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);
		gint j;

		if (!trigger->automatic || !trigger->enabled) {
			continue;
		}
		for (j = 0; j < trigger->n_links; j++) {
			gint index = lfx_level_event_for_uid(self, trigger->links[j]);

			if (index >= 0 && !g_ascii_strcasecmp(lfx_level_event_kind(self, index), "Strip_Player_Weapons") &&
				g_array_index(self->events, LfxEvent, index).delay <= 0) {
				return TRUE;
			}
		}
	}
	return FALSE;
}

/* A scripted disarm and a later death must never drop the same weapon twice.
 * Weapon table names and the corresponding pickup classes can differ. */
static void
drop_weapon(LfxLevel *self, LfxActor *actor)
{
	guint i;

	if (!actor->armed || !actor->weapon) {
		return;
	}
	/* Use the first standard pickup, before variants like the silenced gun. */
	for (i = 0; self->pickups && i < self->pickups->len; i++) {
		LfxPickup *item = self->pickups->pdata[i];

		if (item->weapon && !g_ascii_strcasecmp(item->weapon, actor->weapon)) {
			spawn_pickup(self, actor, item);
			break;
		}
	}
	actor->armed = FALSE;
	actor->melee_only = TRUE;
	/* A disarmed guard remains a valid opponent. */
	actor->friendliness = 0;
	actor->alert = TRUE;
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

/* A monitor mixes actor and command IDs in arbitrary order. Only a
 * fresh hit can activate it; loaded corpses never start an encounter. */
/* A death monitor can lead through a delay or enable a previously
 * disabled scene volume. Limit traversal to avoid cyclic event graphs. */
static gboolean
camera_link(LfxLevel *self, gint uid, gint depth)
{
	gint index;
	guint i;

	if (depth > 2 || uid < 0) {
		return FALSE;
	}
	index = lfx_level_event_for_uid(self, uid);
	if (index >= 0) {
		LfxEvent *event = &g_array_index(self->events, LfxEvent, index);

		if (event->shots) {
			return TRUE;
		}
		if (strcmp(event->kind, "Delay")) {
			return FALSE;
		}
		if (camera_link(self, event->link, depth + 1)) {
			return TRUE;
		}
		for (i = 0; event->outputs && i < event->outputs->len; i++) {
			if (camera_link(self, g_array_index(event->outputs, gint32, i), depth + 1)) {
				return TRUE;
			}
		}
		return FALSE;
	}
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger = &g_array_index(self->triggers, LfxTrigger, i);
		gint j;

		for (j = 0; uid == trigger->uid && j < trigger->n_links; j++) {
			if (camera_link(self, trigger->links[j], depth + 1)) {
				return TRUE;
			}
		}
	}
	return FALSE;
}

static void
scene_actor_hit(LfxLevel *self, LfxActor *actor)
{
	guint i;

	if (!self->from_install || actor->uid < 0) {
		return;
	}
	for (i = 0; i < self->events->len; i++) {
		LfxEvent *event = &g_array_index(self->events, LfxEvent, i);
		gboolean death = !g_ascii_strcasecmp(event->kind, "When_Dead") ||
			(self->cinema && !g_ascii_strcasecmp(event->kind, "When_Life_Reaches"));
		gboolean watched = FALSE;
		gboolean cinematic = FALSE;
		gboolean movement = FALSE;
		guint j;

		if (event->pending || event->fired || !event->outputs ||
			(death ? !actor->dead : g_ascii_strcasecmp(event->kind, "When_Hit") != 0)) {
			continue;
		}
		for (j = 0; j <= event->outputs->len; j++) {
			gint32 uid = j ? g_array_index(event->outputs, gint32, j - 1) : event->link;
			gint target;

			if (uid == actor->uid) {
				watched = TRUE;
			}
			if (self->cinema && camera_link(self, uid, 0)) {
				cinematic = TRUE;
			}
			target = lfx_level_event_for_uid(self, uid);
			if (death && event->link == actor->uid && target < 0) {
				guint k;

				/* A death monitor can drive the conveyor directly,
				 * without an intermediate Switch event. */
				for (k = 0; k < self->movers->len; k++) {
					LfxMover *part = &g_array_index(self->movers, LfxMover, k);

					if (part->n_keys && part->key_uids[0] == uid) {
						movement = TRUE;
					}
				}
			}
			if (target >= 0) {
				const gchar *kind = lfx_level_event_kind(self, target);

				if (!g_ascii_strcasecmp(kind, "Goto") || !g_ascii_strcasecmp(kind, "Goto_Player") ||
					!g_ascii_strcasecmp(kind, "Follow_Waypoints") || !g_ascii_strcasecmp(kind, "Switch")) {
					movement = TRUE;
				}
			}
		}
		/* Reinforcement and exit monitors have separate handling in
		 * apply_events(). Queue movement and switch reactions here. */
		if (watched && (movement || cinematic)) {
			event->pending = TRUE;
			event->remaining = event->delay;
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

		if (!event->pending && !event->fired && g_ascii_strcasecmp(event->kind, "When_Dead") &&
			g_ascii_strcasecmp(event->kind, "When_Hit") && g_ascii_strcasecmp(event->kind, "When_Life_Reaches")) {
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
		/* The basis is forward, right, up. The stored dimensions
		 * are height, width, depth. A thin crossing spans the ramp
		 * vertically and is narrow along the direction of travel. */
		gfloat extent = trigger->size[2 - i] * 0.5f;

		if (fabsf(axis[0] * x + axis[1] * y + axis[2] * z) > extent + 0.25f) {
			return FALSE;
		}
	}
	return TRUE;
}

/* Clips borrow their data from the level's mapped motion pack. */
static void
scene_animation(LfxLevel *self, LfxActor *actor, const gchar *name)
{
	g_autofree gchar *clip = NULL;
	const gchar *dot = name ? strrchr(name, '.') : NULL;
	const guint8 *bytes;
	gsize size;
	guint32 start, end;

	/* The editor truncates long names to twenty characters, sometimes
	 * leaving only .m or .mv. Allocate space for the complete suffix. */
	if (!dot || dot == name || (g_ascii_strcasecmp(dot, ".mvf") &&
		g_ascii_strcasecmp(dot, ".rfa") && !(strlen(name) == 20 &&
			(!g_ascii_strcasecmp(dot, ".m") || !g_ascii_strcasecmp(dot, ".mv"))))) {
		return;
	}
	clip = g_strdup_printf("%.*s.rfa", (gint)(dot - name), name);
	bytes = lfx_level_resolve_member(self, "motions.vpp", clip, &size);
	if (!bytes || size < 24 || memcmp(bytes, "VMVF", 4)) {
		return;
	}
	memcpy(&start, bytes + 16, 4);
	memcpy(&end, bytes + 20, 4);
	if (GUINT32_FROM_LE(end) <= GUINT32_FROM_LE(start)) {
		return;
	}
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
		} else if (!g_ascii_strcasecmp(kind, "Drop_Weapon")) {
			drop_weapon(self, actor);
		} else if (!g_ascii_strcasecmp(kind, "Set_AI_Mode")) {
			actor->ai_mode = event->argument;
			actor->alert = actor->ai_mode != 0;
			if (actor->alert) {
				begin_path(self, actor, actor->route);
			} else {
				actor->going = FALSE;
			}
		} else if (!g_ascii_strcasecmp(kind, "UnHide")) {
			actor->hidden = FALSE;
			actor->alert = actor->ai_mode != 0;
		} else if (!g_ascii_strcasecmp(kind, "Slay_Object")) {
			lfx_level_damage_hostile(self, i, actor->life);
		} else if (!g_ascii_strcasecmp(kind, "Play_Animation")) {
			scene_animation(self, actor, event->animation);
			actor->clip_uid = event->uid;
		} else if (!g_ascii_strcasecmp(kind, "Look_At") || !g_ascii_strcasecmp(kind, "Attack")) {
			actor->look_uid = MAX(0, event->argument);
		} else if (!g_ascii_strcasecmp(kind, "Follow_Waypoints")) {
			actor->loop = !g_ascii_strcasecmp(event->animation, "Loop");
			actor->ping_pong = !g_ascii_strcasecmp(event->animation, "Ping Pong");
			begin_path(self, actor, event->text);
		} else if (!g_ascii_strcasecmp(kind, "Goto") || !g_ascii_strcasecmp(kind, "Goto_Player")) {
			gfloat pos[] = { event->x, event->y, event->z };

			actor->path = NULL;
			actor->detour_len = 0;
			actor->following = !g_ascii_strcasecmp(kind, "Goto_Player");
			/* Plan before a direct step can lead into a dead end. */
			actor->stalled = actor->escort ? 1.0f : 0;
			memcpy(actor->goal, !g_ascii_strcasecmp(kind, "Goto") ? pos : feet, sizeof(actor->goal));
			actor->going = TRUE;
		}
		break;
	}
}

/* Automatic triggers run at map start. Actor crossings require the linked
 * actor, so the player cannot start a conversation by outrunning a miner. */
gboolean
lfx_level_step_scripts(LfxLevel *self, const gfloat *feet, gboolean use,
	gboolean vehicle, gfloat dt, void (*sound)(LfxLevel *, const gchar *, gpointer),
	gpointer data)
{
	guint i;
	gboolean moved = FALSE;

	if (!self->from_install) {
		return FALSE;
	}
	/* The ladder is fixed to the shaft. When the car falls away,
	 * leave the rider on the ladder or subject to ordinary gravity. */
	for (i = 0; i < self->movers->len; i++) {
		LfxMover *m = &g_array_index(self->movers, LfxMover, i);

		if (m->open && m->drop_wait > 0 && m->origin[1] > m->drop_y &&
			(m->drop_wait -= dt) <= 0 && nudge_mover(self, m, m->drop_y - m->origin[1])) {
			rebuild_mesh_from_collision(self);
			g_clear_object(&self->nav);
			g_clear_pointer(&self->floor_centres, g_array_unref);
			g_clear_pointer(&self->route_path, g_array_unref);
			self->route_set = FALSE;
			moved = TRUE;
		}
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
			if (trigger->actor_only && !trigger->door_open) {
				moved |= lfx_level_slide_linked(self, i, NULL, NULL, NULL);
			}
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
		if (event->shots) {
			lfx_level_cinema_start(self, event->uid);
			continue;
		}
		if (!g_ascii_strcasecmp(kind, "Message") || !g_ascii_strcasecmp(kind, "Play_Sound") ||
			(self->playing && !g_ascii_strcasecmp(kind, "Music_Start") && event->text &&
			!g_ascii_strncasecmp(event->text, "RFCS_", 5))) {
			const gchar *name = event->text;

			if (!g_ascii_strcasecmp(kind, "Message") && self->voices) {
				name = g_hash_table_lookup(self->voices, GINT_TO_POINTER(event->argument));
			}
			/* Some effect references have no corresponding PC member. */
			if (name && *name && sound && lfx_level_resolve_member(self, "audio.vpp", name, NULL)) {
				sound(self, name, data);
			}
		} else if (!g_ascii_strcasecmp(kind, "Give_Item_To_Player")) {
			/* The nearby grant volume backs up the physical drop. */
			gboolean dropped = FALSE;

			for (j = 0; j < self->items->len; j++) {
				LfxItem *item = &g_array_index(self->items, LfxItem, j);

				if (!g_ascii_strcasecmp(item->kind, event->text) &&
					hypotf(item->x - feet[0], item->z - feet[2]) < 3 && fabsf(item->y - feet[1]) < 2) {
					dropped = TRUE;
					break;
				}
			}
			if (*event->text && !dropped) {
				const LfxPickup *grant = lfx_level_pickup(self, event->text);

				lfx_level_add_item(self, event->text, feet[0], feet[1] + 0.9f, feet[2],
					grant ? grant->count : 1);
			}
		} else if (!g_ascii_strcasecmp(kind, "When_Dead") || !g_ascii_strcasecmp(kind, "When_Hit") ||
			!g_ascii_strcasecmp(kind, "When_Life_Reaches")) {
			for (j = 0; j <= event->outputs->len; j++) {
				gint32 uid = j ? g_array_index(event->outputs, gint32, j - 1) : event->link;

				if (lfx_level_event_for_uid(self, uid) >= 0 || (self->cinema && camera_link(self, uid, 0))) {
					queue_scene_link(self, uid);
				} else if (!strcmp(kind, "When_Dead")) {
					guint k;

					for (k = 0; k < self->movers->len; k++) {
						LfxMover *part = &g_array_index(self->movers, LfxMover, k);

						if (part->n_keys && part->key_uids[0] == uid && !part->open) {
							moved |= slide_mover(self, part);
						}
					}
				}
			}
		} else if (!g_ascii_strcasecmp(kind, "Go_Undercover")) {
			/* The equipment change also starts the exit enable timer. */
			for (j = 0; event->outputs && j < event->outputs->len; j++) {
				queue_scene_link(self, g_array_index(event->outputs, gint32, j));
			}
		} else if (!g_ascii_strcasecmp(kind, "Delay") || !g_ascii_strcasecmp(kind, "Switch") || !g_ascii_strcasecmp(kind, "Reverse_Mover") ||
			!g_ascii_strcasecmp(kind, "Goto") ||
			!g_ascii_strcasecmp(kind, "Goto_Player") || !g_ascii_strcasecmp(kind, "Follow_Waypoints") ||
			!g_ascii_strcasecmp(kind, "Play_Animation") || !g_ascii_strcasecmp(kind, "Look_At") ||
			!g_ascii_strcasecmp(kind, "Attack") ||
			!g_ascii_strcasecmp(kind, "Slay_Object") || !g_ascii_strcasecmp(kind, "UnHide") ||
			!g_ascii_strcasecmp(kind, "Drop_Weapon") || !g_ascii_strcasecmp(kind, "Set_AI_Mode") ||
			!g_ascii_strcasecmp(kind, "Set_Friendliness")) {
			for (j = 0; j <= (event->outputs ? event->outputs->len : 0); j++) {
				gint32 uid = j ? g_array_index(event->outputs, gint32, j - 1) : event->link;

				if (!g_ascii_strcasecmp(kind, "Delay") || !g_ascii_strcasecmp(kind, "Switch") || !g_ascii_strcasecmp(kind, "Reverse_Mover")) {
					guint k;

					/* Timers and obstruction reversals can address every
					 * closed leaf of an iris by its first keyframe. */
					for (k = 0; k < self->movers->len; k++) {
						LfxMover *part = &g_array_index(self->movers, LfxMover, k);

						/* Timed starts can also name a lift's departure key.
						 * Leave rider detection to the normal physics tick. */
						if (part->n_keys && part->key_uids[0] == uid && !part->open &&
							((part->is_door && fabsf(part->travel_dy) < 2) ||
							(!strcmp(kind, "Delay") && fabsf(part->travel_dy) >= 2))) {
							moved |= slide_mover(self, part);
						}
					}
					if (g_ascii_strcasecmp(kind, "Reverse_Mover")) {
						queue_scene_link(self, uid);
					}
				} else {
					scene_command(self, event, uid, feet);
					if (!g_ascii_strcasecmp(kind, "UnHide")) {
						gint target = lfx_level_event_for_uid(self, uid);

						if (target >= 0 && !g_ascii_strcasecmp(lfx_level_event_kind(self, target), "Set_Friendliness")) {
							queue_scene_link(self, uid);
						}
					}
				}
			}
		} else {
			continue;
		}
		event->fired = TRUE;
	}
	return moved;
}
