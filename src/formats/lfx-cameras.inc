/* PC camera records and cubic paths. SPDX-License-Identifier: AGPL-3.0-or-later */
typedef struct {
	LfxCameraPose pose, path[4];
	gfloat before, travel, after, seconds;
	gint32 cue, target;
	gboolean moving;
} LfxCut;

static void queue_scene_link(LfxLevel *self, gint32 uid);

/* Camera and path-node records have the same transform and trailing
 * editor name. Keep the forward and up axes, including camera roll. */
static void
read_camera_poses(Reader reader, GHashTable *poses)
{
	gint32 count, i;

	if (!reader.bytes || !read_i32(&reader, &count)) {
		return;
	}
	for (i = 0; i < count; i++) {
		g_autofree gchar *kind = NULL, *name = NULL;
		gfloat v[12];
		gint32 uid;
		gint j;
		LfxCameraPose *pose;

		if (!read_i32(&reader, &uid) || !read_vstr(&reader, &kind)) {
			return;
		}
		for (j = 0; j < 12; j++) {
			if (!read_f32(&reader, &v[j]) || !isfinite(v[j]) || fabsf(v[j]) > 100000) {
				return;
			}
		}
		if (!read_vstr(&reader, &name) || !skip(&reader, 1)) {
			return;
		}
		pose = g_new0(LfxCameraPose, 1);
		memcpy(pose->eye, v, sizeof(pose->eye));
		memcpy(pose->forward, v + 3, sizeof(pose->forward));
		memcpy(pose->up, v + 9, sizeof(pose->up));
		g_hash_table_replace(poses, GINT_TO_POINTER(uid), pose);
	}
}

/* A missing control point leaves the shot on its fixed camera. */
static void
read_camera_paths(Reader reader, GHashTable *poses, GHashTable *paths)
{
	gint32 count, i;

	if (!reader.bytes || !read_i32(&reader, &count)) {
		return;
	}
	for (i = 0; i < count; i++) {
		g_autofree gchar *name = NULL;
		LfxCameraPose path[4];
		gint32 n, j, uid;
		gboolean valid = TRUE;

		if (!read_vstr(&reader, &name) || !read_i32(&reader, &n) || n < 0) {
			return;
		}
		for (j = 0; j < n; j++) {
			LfxCameraPose *node;

			if (!read_i32(&reader, &uid)) {
				return;
			}
			node = g_hash_table_lookup(poses, GINT_TO_POINTER(uid));
			if (!node || j >= 4) {
				valid = FALSE;
			} else {
				path[j] = *node;
			}
		}
		if (valid && n == 4) {
			g_hash_table_replace(paths, g_steal_pointer(&name), g_memdup2(path, sizeof(path)));
		}
	}
}

/* Only interactive windows take camera control. Headless route drivers
 * keep their deterministic simulation clock and existing exit timers. */
void
lfx_level_cinema_enable(LfxLevel *level, gboolean enabled)
{
	level->cinema = enabled;
	if (!enabled) {
		level->playing = NULL;
	}
}

gboolean
lfx_level_cinema_start(LfxLevel *level, gint uid)
{
	gint index = lfx_level_event_for_uid(level, uid);
	LfxEvent *event;
	guint i;

	if (!level->cinema || level->playing || index < 0) {
		return FALSE;
	}
	event = &g_array_index(level->events, LfxEvent, index);
	if (!event->shots || event->fired) {
		return FALSE;
	}
	event->fired = TRUE;
	level->playing = event->shots;
	level->shot_time = 0;
	level->shot_index = 0;
	/* Seed scene-wide commands and the first shot's own event. */
	if (!event->duration) {
		queue_scene_link(level, event->link);
	}
	for (i = 0; event->outputs && i < event->outputs->len; i++) {
		queue_scene_link(level, g_array_index(event->outputs, gint32, i));
	}
	/* The PC maps keep the scene mix in a separate music event. */
	for (i = 0; i < level->events->len; i++) {
		LfxEvent *mix = &g_array_index(level->events, LfxEvent, i);

		if (!g_strcmp0(mix->kind, "Music_Start") && mix->text &&
			!g_ascii_strncasecmp(mix->text, "RFCS_", 5)) {
			queue_scene_link(level, mix->uid);
		}
	}
	queue_scene_link(level, g_array_index(level->playing, LfxCut, 0).cue);
	return TRUE;
}

/* A scene can own the load via its final shot, or share an automatic
 * trigger with a delayed load. Only accept the trigger that actually
 * started this sequence. Other exits still require normal interaction. */
gint
lfx_level_cinema_exit(LfxLevel *level)
{
	guint i;

	if (!level->playing) {
		return -1;
	}
	for (i = 0; i < level->triggers->len; i++) {
		LfxTrigger *trigger = &g_array_index(level->triggers, LfxTrigger, i);
		gboolean scene = FALSE, load = FALSE;
		gint j;

		if (!trigger->scripted) {
			continue;
		}
		for (j = 0; j < trigger->n_links; j++) {
			gint idx = lfx_level_event_for_uid(level, trigger->links[j]);
			LfxEvent *event;

			if (idx < 0) {
				continue;
			}
			event = &g_array_index(level->events, LfxEvent, idx);
			if (trigger->automatic && !strcmp(event->kind, "Load_Level") && event->delay > 0) {
				load = TRUE;
			}
			if (!strcmp(event->kind, "Delay")) {
				idx = lfx_level_event_for_uid(level, event->link);
				if (idx < 0) {
					continue;
				}
				event = &g_array_index(level->events, LfxEvent, idx);
			}
			if (event->shots == level->playing) {
				scene = TRUE;
				load |= event->duration > 0;
			}
		}
		if (scene && load) {
			return (gint)i;
		}
	}
	return -1;
}

/* Consume only the time spent on camera. The exit timer shares this
 * clock so skipping the final shot cannot strand the player. */
gfloat
lfx_level_cinema_step(LfxLevel *level, gfloat dt)
{
	gfloat left = dt;

	while (level->playing && left > 0) {
		LfxCut *cut = &g_array_index(level->playing, LfxCut, level->shot_index);
		gfloat step = MIN(left, cut->seconds - level->shot_time);

		left -= step;
		level->shot_time += step;
		if (level->shot_time < cut->seconds) {
			break;
		}
		level->shot_time = 0;
		if (++level->shot_index == level->playing->len) {
			level->playing = NULL;
			break;
		}
		queue_scene_link(level, g_array_index(level->playing, LfxCut, level->shot_index).cue);
	}
	return dt - left;
}

/* Interpolate all three vectors on the same curve. A linked actor, if
 * present, overrides the path's facing throughout the shot. */
gboolean
lfx_level_camera(LfxLevel *level, LfxCameraPose *pose)
{
	LfxCut *cut;
	guint i, j;

	if (!level->playing || !pose) {
		return level->playing != NULL;
	}
	cut = &g_array_index(level->playing, LfxCut, level->shot_index);
	*pose = cut->pose;
	if (cut->moving) {
		gfloat t = CLAMP((level->shot_time - cut->before) / cut->travel, 0, 1);
		gfloat s = 1 - t;
		gfloat weights[] = { s*s*s, 3*s*s*t, 3*s*t*t, t*t*t };

		for (i = 0; i < 3; i++) {
			pose->eye[i] = pose->forward[i] = pose->up[i] = 0;
			for (j = 0; j < 4; j++) {
				pose->eye[i] += weights[j] * cut->path[j].eye[i];
				pose->forward[i] += weights[j] * cut->path[j].forward[i];
				pose->up[i] += weights[j] * cut->path[j].up[i];
			}
		}
	}
	for (i = 0; cut->target >= 0 && i < level->actors->len; i++) {
		LfxActor *actor = &g_array_index(level->actors, LfxActor, i);

		if (actor->uid == cut->target) {
			pose->forward[0] = actor->x - pose->eye[0];
			pose->forward[1] = actor->y + (actor->human ? 1.5f : 0) - pose->eye[1];
			pose->forward[2] = actor->z - pose->eye[2];
			break;
		}
	}
	return TRUE;
}
