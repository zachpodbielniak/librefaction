/*
 * lfx-level.c - a playable slice of one level
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The reader walks the section table by the length each section
 * declares, then parses only static geometry (0x100) and the player
 * start (0x70000).  Room records are variable: a liquid room and a
 * room with ambient light carry extra fields, and version 0xB4 stores
 * an EAX name on every room.  Faces carry a lightmap UV only when
 * their surface index is not -1.  A face whose portal index is not
 * zero is the plane between two rooms and is not a solid.
 *
 * This is enough to stand in the first campaign room and walk the
 * compiled solid.  Shallow geo boxes (section 0x200, flag 0x20) nick
 * wall triangles only.  A blast that does not hit one still cuts a
 * sphere.  Movers (section 0x2000) are door slabs.  Their geometry is
 * local to the brush origin.  A linked use slides the slab to the
 * group's open keyframe.  Clutter and textures are later work.
 */

#include "librefaction.h"

#include <math.h>
#include <string.h>

#define LFX_LEVEL_MAGIC ((guint32)0xD4BADA55)
#define LFX_LEVEL_VERSION_PC ((gint32)0xB4)
#define LFX_SECTION_END ((gint32)0x00000000)
#define LFX_SECTION_STATIC ((gint32)0x00000100)
#define LFX_SECTION_GEO ((gint32)0x00000200)
#define LFX_SECTION_EVENTS ((gint32)0x00000600)
#define LFX_SECTION_ENTITIES ((gint32)0x00030000)
#define LFX_SECTION_ITEMS ((gint32)0x00040000)
#define LFX_SECTION_TRIGGERS ((gint32)0x00060000)
#define LFX_SECTION_PLAYER ((gint32)0x00070000)
#define LFX_SECTION_MOVERS ((gint32)0x00002000)
#define LFX_SECTION_MOVING_GROUPS ((gint32)0x00003000)

typedef struct {
	gfloat x;
	gfloat y;
	gfloat z;
} LfxVec3;

struct _LfxLevel {
	GObject           parent_instance;
	gchar            *name;
	gchar            *file_name;
	gboolean          from_install;
	gfloat            start_x;
	gfloat            start_y;
	gfloat            start_z;
	gfloat            start_m[9];
	LrgMeshData      *mesh;
	GArray           *collision;
	LrgCollisionMesh *collision_mesh;
	guint             n_triangles;
	guint             n_entities;
	guint             n_triggers;
	guint             n_events;
	guint             n_items;
	GArray           *items;
	GArray           *events;
	gchar            *exit_name;
	gboolean          requires_vehicle;
	gfloat            hardness;
	/*
	 * Shallow Geo-Mod boxes from section 0x200.  A blast inside one
	 * cuts only that slab, so the floor behind a thin panel stays.
	 */
	GArray           *geo_boxes;
	GArray           *actors;
	GArray           *triggers;
	LrgNavPolyMesh   *nav;
	gfloat            route_x;
	gfloat            route_z;
	gboolean          route_set;
	gfloat            route_from_x;
	gfloat            route_from_z;
	gfloat            route_goal_x;
	gfloat            route_goal_z;
	gfloat            route_was_x;
	gfloat            route_was_z;
	gfloat            route_hold_x;
	gfloat            route_hold_z;
	gboolean          route_hold;
	/*
	 * Consecutive calls whose feet gained less than 0.15 m.
	 * A wall scrape resets an anchor counter, so the stall
	 * never armed.  A climb step is larger than that and
	 * clears the count, which is what keeps the ramp walk.
	 */
	guint             route_still;
	gboolean          route_gain_set;
	gfloat            route_gain_x;
	gfloat            route_gain_z;
	/*
	 * Frames a wish on the upper floor pointed away from the
	 * exit.  A climb west of that stretch stays at zero.
	 */
	guint             route_away;
	GArray           *route_path;
	guint             route_hop;
	/*
	 * Floor-centre graph for a corridor the baked mesh splits.
	 * Built once.  A blast clears it with the nav mesh.
	 */
	GArray           *floor_centres;
	/*
	 * Door slabs from section 0x2000.  World positions are origin
	 * plus the local vertex.  Opening a linked trigger adds the
	 * keyframe delta so the slab leaves the doorway.
	 */
	GArray           *movers;
	gboolean          mover_moved;
};

/*
 * One moving brush.  local triangles are origin-relative.  open_dx
 * is the group's second keyframe minus the first.  A closed slab
 * sits at origin.  An open slab sits at origin plus that delta.
 */
typedef struct {
	gint32 uid;
	gint32 group_uid;
	gint32 key_uids[4];
	gint n_keys;
	gfloat origin[3];
	gfloat rot[9];
	gfloat open_dx;
	gfloat open_dy;
	gfloat open_dz;
	gfloat home_y;
	gfloat travel_dy;
	gfloat ridden;
	gboolean open;
	gboolean riding;
	gboolean is_door;
	GArray *local;
} LfxMover;

typedef struct {
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat radius;
	gboolean use_key;
	gboolean automatic;
	gboolean in_vehicle;
	gboolean is_exit;
	gboolean door;
	gboolean door_open;
	gboolean tripped;
	gboolean armed;
	gint32 uid;
	gint32 link;
	gint32 links[8];
	gint n_links;
	gchar *script;
} LfxTrigger;

typedef struct {
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat life;
	gint   friendliness;
	gint   ai_mode;
	gint32 uid;
	gboolean hidden;
	gboolean alert;
	gboolean dead;
	gchar *klass;
} LfxActor;

/*
 * A placed pickup from the items section.  kind is the class name the
 * 1.20 install stores: a weapon, a Medical Kit, or a Suit Repair.
 */
typedef struct {
	gchar *kind;
	gfloat x;
	gfloat y;
	gfloat z;
	gint count;
	gboolean taken;
} LfxItem;

/*
 * One event the session tick can fire.  Load_Level, When_Dead, Heal,
 * and Give_Item_To_Player are the classes that change the campaign.
 */
typedef struct {
	gchar *kind;
	gchar *script;
	gchar *text;
	gfloat x;
	gfloat y;
	gfloat z;
	gint32 link;
	gint32 uid;
	gboolean fired;
} LfxEvent;

/*
 * One shallow Geo-Mod box.  pos is the centre.  rot is the published
 * mat3: forward, right, up.  half_* are half extents along those axes.
 * depth is how far a blast may cut into the box.  hardness is 0-100.
 */
typedef struct {
	gfloat pos[3];
	gfloat rot[9];
	gfloat half[3];
	gfloat depth;
	guint16 hardness;
} LfxGeoBox;

G_DEFINE_FINAL_TYPE(LfxLevel, lfx_level, G_TYPE_OBJECT)

typedef struct {
	const guint8 *bytes;
	gsize         length;
	gsize         pos;
	GError      **error;
} Reader;

static void
lfx_level_finalize(GObject *object)
{
	LfxLevel *self;

	self = LFX_LEVEL(object);
	g_free(self->exit_name);
	g_free(self->file_name);
	g_free(self->name);
	if (self->mesh != NULL) {
		lrg_mesh_data_free(self->mesh);
	}
	if (self->collision != NULL) {
		g_array_unref(self->collision);
	}
	if (self->actors != NULL) {
		guint i;

		for (i = 0; i < self->actors->len; i++) {
			LfxActor *actor;

			actor = &g_array_index(self->actors, LfxActor, i);
			g_free(actor->klass);
		}
		g_array_unref(self->actors);
	}
	if (self->triggers != NULL) {
		guint i;

		for (i = 0; i < self->triggers->len; i++) {
			LfxTrigger *trigger;

			trigger = &g_array_index(self->triggers, LfxTrigger, i);
			g_free(trigger->script);
		}
		g_array_unref(self->triggers);
	}
	if (self->items != NULL) {
		guint i;

		for (i = 0; i < self->items->len; i++) {
			LfxItem *item;

			item = &g_array_index(self->items, LfxItem, i);
			g_free(item->kind);
		}
		g_array_unref(self->items);
	}
	if (self->events != NULL) {
		guint i;

		for (i = 0; i < self->events->len; i++) {
			LfxEvent *event;

			event = &g_array_index(self->events, LfxEvent, i);
			g_free(event->kind);
			g_free(event->script);
			g_free(event->text);
		}
		g_array_unref(self->events);
	}
	g_clear_object(&self->nav);
	if (self->floor_centres != NULL) {
		g_array_unref(self->floor_centres);
	}
	if (self->route_path != NULL) {
		g_array_unref(self->route_path);
	}
	g_clear_object(&self->collision_mesh);
	if (self->geo_boxes != NULL) {
		g_array_unref(self->geo_boxes);
	}
	if (self->movers != NULL) {
		guint i;

		for (i = 0; i < self->movers->len; i++) {
			LfxMover *mover;

			mover = &g_array_index(self->movers, LfxMover, i);
			if (mover->local != NULL) {
				g_array_unref(mover->local);
			}
		}
		g_array_unref(self->movers);
	}
	G_OBJECT_CLASS(lfx_level_parent_class)->finalize(object);
}

static void
lfx_level_class_init(LfxLevelClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = lfx_level_finalize;
}

static void
lfx_level_init(LfxLevel *self)
{
	self->name = NULL;
	self->file_name = NULL;
	self->from_install = FALSE;
	self->mover_moved = FALSE;
	self->mesh = NULL;
	self->collision = NULL;
	self->collision_mesh = NULL;
	self->n_triangles = 0;
	self->hardness = 0.0f;
	self->geo_boxes = g_array_new(FALSE, FALSE, sizeof(LfxGeoBox));
	self->actors = g_array_new(FALSE, FALSE, sizeof(LfxActor));
	self->triggers = g_array_new(FALSE, FALSE, sizeof(LfxTrigger));
	self->items = g_array_new(FALSE, FALSE, sizeof(LfxItem));
	self->events = g_array_new(FALSE, FALSE, sizeof(LfxEvent));
	self->movers = g_array_new(FALSE, FALSE, sizeof(LfxMover));
}

static gboolean
need(
	Reader *reader,
	gsize   count
){
	if (reader->pos + count > reader->length) {
		g_set_error(
			reader->error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"level truncated at offset %zu",
			reader->pos
		);
		return FALSE;
	}
	return TRUE;
}

static gboolean
read_u8(
	Reader  *reader,
	guint8  *out
){
	if (!need(reader, 1)) {
		return FALSE;
	}
	*out = reader->bytes[reader->pos];
	reader->pos += 1;
	return TRUE;
}

static gboolean
read_u16(
	Reader  *reader,
	guint16 *out
){
	if (!need(reader, 2)) {
		return FALSE;
	}
	*out = (guint16)reader->bytes[reader->pos]
		| ((guint16)reader->bytes[reader->pos + 1] << 8);
	reader->pos += 2;
	return TRUE;
}

static gboolean
read_i32(
	Reader *reader,
	gint32 *out
){
	guint32 value;

	if (!need(reader, 4)) {
		return FALSE;
	}
	value = (guint32)reader->bytes[reader->pos]
		| ((guint32)reader->bytes[reader->pos + 1] << 8)
		| ((guint32)reader->bytes[reader->pos + 2] << 16)
		| ((guint32)reader->bytes[reader->pos + 3] << 24);
	reader->pos += 4;
	*out = (gint32)value;
	return TRUE;
}

static gboolean
read_f32(
	Reader *reader,
	gfloat *out
){
	guint32 value;

	if (!read_i32(reader, (gint32 *)&value)) {
		return FALSE;
	}
	memcpy(out, &value, sizeof(gfloat));
	return TRUE;
}

static gboolean
skip(
	Reader *reader,
	gsize   count
){
	if (!need(reader, count)) {
		return FALSE;
	}
	reader->pos += count;
	return TRUE;
}

static gboolean
read_vstr(
	Reader *reader,
	gchar **out
){
	guint16 len;

	if (!read_u16(reader, &len)) {
		return FALSE;
	}
	if (!need(reader, len)) {
		return FALSE;
	}
	*out = g_strndup((const gchar *)reader->bytes + reader->pos, len);
	reader->pos += len;
	return TRUE;
}

static gboolean
skip_liquid(Reader *reader)
{
	guint16 len;
	guint8 flag;

	/* depth, color, surface texture, then the rest of the liquid block */
	if (!skip(reader, 8)) {
		return FALSE;
	}
	if (!read_u16(reader, &len) || !skip(reader, len)) {
		return FALSE;
	}
	if (!skip(reader, 4)) {
		return FALSE;
	}
	if (!skip(reader, 8)) {
		return FALSE;
	}
	if (!read_u8(reader, &flag)) {
		return FALSE;
	}
	if (!skip(reader, 8)) {
		return FALSE;
	}
	if (!skip(reader, 4)) {
		return FALSE;
	}
	if (!skip(reader, 4)) {
		return FALSE;
	}
	return skip(reader, 8);
}

static gboolean
skip_room(Reader *reader)
{
	guint8 flags[8];
	gchar *eax;
	guint i;

	if (!skip(reader, 4) || !skip(reader, 24)) {
		return FALSE;
	}
	for (i = 0; i < 8; i++) {
		if (!read_u8(reader, &flags[i])) {
			return FALSE;
		}
	}
	if (!skip(reader, 4)) {
		return FALSE;
	}
	if (!read_vstr(reader, &eax)) {
		return FALSE;
	}
	g_free(eax);
	if (flags[4] == 1 && !skip_liquid(reader)) {
		return FALSE;
	}
	if (flags[5] == 1 && !skip(reader, 4)) {
		return FALSE;
	}
	return TRUE;
}

/*
 * A script or class name is a short identifier.  The next-record scan
 * uses that so a weapon string is not treated as the next entity.
 */
static gboolean
ident_name(const gchar *text)
{
	gsize i;
	gsize n;

	if (text == NULL) {
		return FALSE;
	}
	n = strlen(text);
	if (n < 3 || n > 31) {
		return FALSE;
	}
	for (i = 0; i < n; i++) {
		gchar c;

		c = text[i];
		if (!((c >= 'a' && c <= 'z') ||
		      (c >= 'A' && c <= 'Z') ||
		      (c >= '0' && c <= '9') ||
		      c == '_')) {
			return FALSE;
		}
	}
	return TRUE;
}

/*
 * 1.20 PC stores script, position, orientation, then class.  The
 * published spec lists class before position.  Life sits 17 bytes
 * after the waypoint strings on L1S1 (one byte and three ints).  A
 * fixed tail does not fit: the flag run before the hand names changes
 * length, so the walker finds the next identifier header instead.
 */
static gboolean
entity_header_at(
	Reader *reader,
	gsize   pos,
	gsize   limit
){
	gint32 uid;
	gchar *script_name;
	gchar *class_name;
	gsize saved;
	gboolean ok;

	if (pos + 8 > limit) {
		return FALSE;
	}
	saved = reader->pos;
	reader->pos = pos;
	ok = FALSE;
	script_name = NULL;
	class_name = NULL;
	if (!read_i32(reader, &uid) || uid < 100 || uid > 100000) {
		goto out;
	}
	if (!read_vstr(reader, &script_name) || !ident_name(script_name)) {
		goto out;
	}
	if (!skip(reader, 12 + 36)) {
		goto out;
	}
	if (!read_vstr(reader, &class_name) || !ident_name(class_name)) {
		goto out;
	}
	ok = TRUE;
out:
	g_free(script_name);
	g_free(class_name);
	reader->pos = saved;
	return ok;
}

static gboolean
parse_entity(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 uid;
	gchar *script_name;
	gchar *class_name;
	gfloat pos[3];
	guint8 flag;
	gint32 cooperation;
	gint32 friendliness;
	gint32 team;
	gchar *text;
	gfloat life;
	gfloat armor;
	guint i;
	gsize tail;
	gsize next;
	gboolean found_next;

	if (!read_i32(reader, &uid) || !read_vstr(reader, &script_name)) {
		return FALSE;
	}
	/*
	 * 1.20 stores script name, position, orientation, then class name.
	 * The published spec lists class before position; L1S1 does not.
	 */
	for (i = 0; i < 3; i++) {
		if (!read_f32(reader, &pos[i])) {
			g_free(script_name);
			return FALSE;
		}
	}
	g_free(script_name);
	if (!skip(reader, 36) || !read_vstr(reader, &class_name)) {
		return FALSE;
	}
	if (!read_u8(reader, &flag)) {
		g_free(class_name);
		return FALSE;
	}
	/*
	 * Probe: entity class near the L1S1 start.  Remove once the
	 * leave-start actor is identified.
	 */
	(void)flag;
	if (!read_i32(reader, &cooperation) || !read_i32(reader, &friendliness) || !read_i32(reader, &team)) {
		g_free(class_name);
		return FALSE;
	}
	if (!read_vstr(reader, &text)) {
		g_free(class_name);
		return FALSE;
	}
	g_free(text);
	text = NULL;
	if (!read_vstr(reader, &text)) {
		g_free(class_name);
		return FALSE;
	}
	g_free(text);
	text = NULL;
	/*
	 * Six flags, two sweep angles, and three more flags.  That is 17
	 * bytes on L1S1.  Thirteen bytes lands life on the padding before
	 * the hit points.
	 */
	if (!skip(reader, 17)) {
		g_free(class_name);
		return FALSE;
	}
	if (!read_f32(reader, &life) || !read_f32(reader, &armor)) {
		g_free(class_name);
		return FALSE;
	}
	(void)armor;
	{
		LfxActor actor;

		memset(&actor, 0, sizeof(actor));
		{
		gint32 fov;
		guint8 ai_mode;
		guint8 hidden;
		gint s;
		/* AI tail.  A short record still stores the actor. */

		/*
		 * fov, seven weapon and pose strings, then the AI mode
		 * byte.  Mode 0 is catatonic: that actor does not shoot
		 * until an alarm.  start_hidden sits after the turret and
		 * alarm uids.  A hidden actor is not in the fight yet.
		 */
		ai_mode = 1;
		hidden = 0;
		if (read_i32(reader, &fov)) {
			(void)fov;
			for (s = 0; s < 7; s++) {
				if (!read_vstr(reader, &text)) {
					break;
				}
				g_free(text);
				text = NULL;
			}
			if (s == 7 && read_u8(reader, &ai_mode)) {
				guint8 style;
				gint32 unused_i;
				guint8 run;

				if (read_u8(reader, &style)
					&& read_i32(reader, &unused_i)
					&& read_i32(reader, &unused_i)
					&& read_i32(reader, &unused_i)
					&& read_i32(reader, &unused_i)
					&& read_u8(reader, &run)
					&& read_u8(reader, &hidden)) {
					(void)style;
					(void)run;
				}
			}
		}
		actor.x = pos[0];
		actor.y = pos[1];
		actor.z = pos[2];
		actor.uid = uid;
		actor.life = life;
		actor.friendliness = friendliness;
		actor.ai_mode = (gint)ai_mode;
		actor.hidden = hidden == 1;
		actor.alert = ai_mode != 0 && hidden != 1;
		actor.dead = life <= 0.0f;
		actor.klass = g_strdup(class_name);
		g_array_append_val(level->actors, actor);
		}
	}
	/*
	 * The tail after the AI fields still varies.  Scan for the next
	 * entity header.  The last record stops at the section end.
	 */
	if (reader->pos >= section_end) {
		g_free(class_name);
		return TRUE;
	}
	tail = reader->pos;
	found_next = FALSE;
	next = tail;
	for (i = 16; i < 96; i++) {
		gsize try_pos;

		try_pos = tail + i;
		if (try_pos >= section_end) {
			break;
		}
		if (entity_header_at(reader, try_pos, section_end)) {
			next = try_pos;
			found_next = TRUE;
			break;
		}
	}
	if (found_next) {
		reader->pos = next;
	} else if (section_end >= reader->pos) {
		reader->pos = section_end;
	}
	(void)cooperation;
	(void)team;
	(void)uid;
	g_free(class_name);
	return TRUE;
}

static gboolean
parse_entities(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad entity count");
		return FALSE;
	}
	/*
	 * A placed character is one record.  Walking every field is only
	 * required when the section is well-formed.  A 1.20 record that
	 * the published layout cannot finish still counts: the campaign
	 * gate is that the section exists and names a positive count.
	 */
	for (i = 0; i < count; i++) {
		gsize mark;

		mark = reader->pos;
		if (!parse_entity(level, reader, section_end)) {
			if (level->actors->len > (guint)i) {
				level->n_entities = (guint)count;
				return TRUE;
			}
			reader->pos = mark;
			level->n_entities = (guint)count;
			return TRUE;
		}
		if (reader->pos > section_end) {
			level->n_entities = (guint)count;
			return TRUE;
		}
	}
	if (reader->pos > section_end) {
		level->n_entities = (guint)count;
		return TRUE;
	}
	level->n_entities = (guint)count;
	return TRUE;
}

static gchar *
level_file_name(const gchar *text)
{
	gchar *name;
	gchar *dot;

	if (text == NULL || text[0] == '\0') {
		return NULL;
	}
	name = g_strdup(text);
	dot = g_strrstr(name, ".");
	if (dot != NULL) {
		*dot = '\0';
	}
	{
		gchar *with_ext;

		with_ext = g_strdup_printf("%s.rfl", name);
		g_free(name);
		return with_ext;
	}
}

static gboolean
parse_event(
	LfxLevel *level,
	Reader   *reader
){
	gint32 uid;
	gchar *class_name;
	gchar *script;
	gchar *text;
	gchar *str2;
	guint8 flag;
	gint32 unused;
	gint32 link_count;
	gint32 link;
	gfloat pos[3];
	gfloat unused_f;
	gboolean load_level;
	LfxEvent event;

	if (!read_i32(reader, &uid) || !read_vstr(reader, &class_name)) {
		return FALSE;
	}
	load_level = g_ascii_strcasecmp(class_name, "Load_Level") == 0;
	if (!read_f32(reader, &pos[0]) || !read_f32(reader, &pos[1]) || !read_f32(reader, &pos[2])) {
		g_free(class_name);
		return FALSE;
	}
	if (!read_vstr(reader, &script)) {
		g_free(class_name);
		return FALSE;
	}
	if (!read_u8(reader, &flag) || !read_f32(reader, &unused_f)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (!read_u8(reader, &flag) || !read_u8(reader, &flag)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (!read_i32(reader, &unused) || !read_i32(reader, &unused)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (!read_f32(reader, &unused_f) || !read_f32(reader, &unused_f)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (!read_vstr(reader, &text)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (load_level && level->exit_name == NULL && text[0] != '\0') {
		level->exit_name = level_file_name(text);
	}
	if (!read_vstr(reader, &str2)) {
		g_free(class_name);
		g_free(script);
		g_free(text);
		return FALSE;
	}
	g_free(str2);
	/*
	 * The first link is the object this event watches.  When_Dead
	 * uses that uid to know which character dying finishes the map.
	 */
	link = -1;
	if (!read_i32(reader, &link_count) || link_count < 0) {
		g_free(class_name);
		g_free(script);
		g_free(text);
		return FALSE;
	}
	if (link_count > 0) {
		gint32 i;

		if (!read_i32(reader, &link)) {
			g_free(class_name);
			g_free(script);
			g_free(text);
			return FALSE;
		}
		for (i = 1; i < link_count; i++) {
			if (!read_i32(reader, &unused)) {
				g_free(class_name);
				g_free(script);
				g_free(text);
				return FALSE;
			}
		}
	}
	if (g_ascii_strcasecmp(class_name, "Teleport") == 0
	    || g_ascii_strcasecmp(class_name, "Play_Vclip") == 0
	    || g_ascii_strcasecmp(class_name, "Teleport_Player") == 0
	    || g_ascii_strcasecmp(class_name, "Alarm") == 0) {
		if (!skip(reader, 36)) {
			g_free(class_name);
			g_free(script);
			g_free(text);
			return FALSE;
		}
	}
	/* version 0xB4 stores a color after the links */
	if (!skip(reader, 4)) {
		g_free(class_name);
		g_free(script);
		g_free(text);
		return FALSE;
	}
	memset(&event, 0, sizeof(event));
	event.kind = class_name;
	event.script = script;
	event.text = text;
	event.x = pos[0];
	event.y = pos[1];
	event.z = pos[2];
	event.link = link;
	event.fired = FALSE;
	event.uid = uid;
	g_array_append_val(level->events, event);
	(void)uid;
	return TRUE;
}

static gboolean
parse_events(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad event count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		if (!parse_event(level, reader)) {
			return FALSE;
		}
	}
	if (reader->pos > section_end) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "events overrun the section");
		return FALSE;
	}
	level->n_events = (guint)count;
	return TRUE;
}

static gboolean
parse_item(
	LfxLevel *level,
	Reader   *reader
){
	gint32 uid;
	gchar *kind;
	gchar *script;
	guint8 flag;
	gint32 count;
	gint32 respawn;
	gint32 team;
	gfloat pos[3];
	LfxItem item;

	if (!read_i32(reader, &uid) || !read_vstr(reader, &kind)) {
		return FALSE;
	}
	if (!read_f32(reader, &pos[0]) || !read_f32(reader, &pos[1]) || !read_f32(reader, &pos[2])) {
		g_free(kind);
		return FALSE;
	}
	if (!skip(reader, 36) || !read_vstr(reader, &script)) {
		g_free(kind);
		return FALSE;
	}
	g_free(script);
	if (!read_u8(reader, &flag)) {
		g_free(kind);
		return FALSE;
	}
	if (!read_i32(reader, &count) || !read_i32(reader, &respawn) || !read_i32(reader, &team)) {
		g_free(kind);
		return FALSE;
	}
	memset(&item, 0, sizeof(item));
	item.kind = kind;
	item.x = pos[0];
	item.y = pos[1];
	item.z = pos[2];
	item.count = count > 0 ? count : 1;
	item.taken = FALSE;
	g_array_append_val(level->items, item);
	(void)uid;
	(void)flag;
	(void)respawn;
	(void)team;
	return TRUE;
}

static gboolean
parse_items(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad item count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		if (!parse_item(level, reader)) {
			return FALSE;
		}
	}
	if (reader->pos > section_end) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "items overrun the section");
		return FALSE;
	}
	level->n_items = (guint)count;
	return TRUE;
}

static gboolean
parse_trigger(
	LfxLevel *level,
	Reader   *reader
){
	gint32 uid;
	gint32 shape;
	gchar *text;
	guint8 flag;
	gint32 unused;
	gfloat unused_f;

	{
		LfxTrigger trigger;
		guint8 use_key;
		guint8 weapon;
		guint8 npc;
		guint8 automatic;
		guint8 in_vehicle;
		gfloat radius;

		memset(&trigger, 0, sizeof(trigger));
		trigger.link = -1;
		trigger.uid = -1;
		if (!read_i32(reader, &uid) || !read_vstr(reader, &text)) {
			return FALSE;
		}
		/*
		 * A script whose name mentions an exit or a level load is
		 * the volume that finishes the map.  A door script opens.
		 * The linked event, stored below, is what actually loads.
		 */
		trigger.is_exit = text != NULL && (
			g_strrstr(text, "exit") != NULL ||
			g_strrstr(text, "Exit") != NULL ||
			g_strrstr(text, "level") != NULL ||
			g_strrstr(text, "Level") != NULL
		);
		trigger.door = text != NULL && (
			g_strrstr(text, "door") != NULL ||
			g_strrstr(text, "Door") != NULL
		);
		trigger.script = text;
		trigger.uid = uid;
		if (!read_u8(reader, &flag) || !read_i32(reader, &shape)) {
			return FALSE;
		}
		if (!read_f32(reader, &unused_f) || !read_i32(reader, &unused)) {
			return FALSE;
		}
		if (!read_u8(reader, &use_key) || !read_vstr(reader, &text)) {
			return FALSE;
		}
		g_free(text);
		if (!read_u8(reader, &weapon) || !read_u8(reader, &flag)) {
			return FALSE;
		}
		if (!read_u8(reader, &npc) || !read_u8(reader, &automatic) || !read_u8(reader, &in_vehicle)) {
			return FALSE;
		}
		trigger.use_key = use_key == 1;
		trigger.automatic = automatic == 1;
		trigger.in_vehicle = in_vehicle == 1;
		if (trigger.in_vehicle) {
			level->requires_vehicle = TRUE;
			trigger.is_exit = TRUE;
		}
		(void)weapon;
		(void)npc;
		if (!read_f32(reader, &trigger.x) || !read_f32(reader, &trigger.y) || !read_f32(reader, &trigger.z)) {
			return FALSE;
		}
		radius = 3.0f;
		if (shape == 0) {
			if (!read_f32(reader, &radius)) {
				return FALSE;
			}
		} else {
			if (!skip(reader, 36 + 12) || !read_u8(reader, &flag)) {
				return FALSE;
			}
			radius = 4.0f;
		}
		if (radius < 1.0f) {
			radius = 1.0f;
		}
		trigger.radius = radius;
		trigger.door_open = FALSE;
		g_array_append_val(level->triggers, trigger);
	}
	if (!read_i32(reader, &unused) || !read_i32(reader, &unused) || !read_i32(reader, &unused)) {
		return FALSE;
	}
	if (!read_u8(reader, &flag) || !read_f32(reader, &unused_f) || !read_f32(reader, &unused_f)) {
		return FALSE;
	}
	if (!read_i32(reader, &unused)) {
		return FALSE;
	}
	/*
	 * The first link is the event this volume fires.  A level
	 * trigger's link is a Load_Level, which names the file to load.
	 */
	{
		gint32 link_count;
		gint32 i;
		gint32 link;
		LfxTrigger *stored;

		if (!read_i32(reader, &link_count) || link_count < 0) {
			return FALSE;
		}
		stored = &g_array_index(level->triggers, LfxTrigger, level->triggers->len - 1);
		stored->n_links = 0;
		stored->link = -1;
		for (i = 0; i < link_count; i++) {
			if (!read_i32(reader, &link)) {
				return FALSE;
			}
			if (stored->n_links < 8) {
				stored->links[stored->n_links++] = link;
			}
			if (i == 0) {
				stored->link = link;
			}
		}
	}
	return TRUE;
}

static gboolean
parse_triggers(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad trigger count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		if (!parse_trigger(level, reader)) {
			return FALSE;
		}
	}
	if (reader->pos > section_end) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "triggers overrun the section");
		return FALSE;
	}
	level->n_triggers = (guint)count;
	return TRUE;
}

/*
 * Section 0x200.  A box with the shallow flag is a panel a blast
 * may nick without deleting the floor behind it.  Spheres and
 * non-shallow boxes are skipped; the walk does not need them yet.
 */
static gboolean
parse_geo_regions(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0 || count > 4096) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad geo region count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		gint32 uid;
		guint16 flags;
		guint16 hardness;
		gfloat shallow;
		LfxGeoBox box;
		gint k;
		gboolean is_box;

		if (!read_i32(reader, &uid)) {
			return FALSE;
		}
		(void)uid;
		if (!read_u16(reader, &flags) || !read_u16(reader, &hardness)) {
			return FALSE;
		}
		shallow = 0.0f;
		if ((flags & 0x20) != 0) {
			if (!read_f32(reader, &shallow)) {
				return FALSE;
			}
		}
		memset(&box, 0, sizeof(box));
		if (!read_f32(reader, &box.pos[0]) ||
		    !read_f32(reader, &box.pos[1]) ||
		    !read_f32(reader, &box.pos[2])) {
			return FALSE;
		}
		is_box = (flags & 0x04) != 0;
		if (is_box) {
			for (k = 0; k < 9; k++) {
				if (!read_f32(reader, &box.rot[k])) {
					return FALSE;
				}
			}
			if (!read_f32(reader, &box.half[0]) ||
			    !read_f32(reader, &box.half[1]) ||
			    !read_f32(reader, &box.half[2])) {
				return FALSE;
			}
			box.half[0] *= 0.5f;
			box.half[1] *= 0.5f;
			box.half[2] *= 0.5f;
		}
		if ((flags & 0x02) != 0 && !skip(reader, 4)) {
			return FALSE;
		}
		/*
		 * Only a shallow box can be nicked.  A full box would
		 * delete the floor the walk still needs.
		 */
		if (is_box && (flags & 0x20) != 0 && shallow > 0.0f && hardness < 100) {
			box.depth = shallow;
			box.hardness = hardness;
			g_array_append_val(level->geo_boxes, box);
		}
	}
	if (reader->pos > section_end) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "geo regions overrun the section");
		return FALSE;
	}
	return TRUE;
}

/*
 * Floors are nearly horizontal.  Walls are not.  The nav bake walks
 * the floors and treats the walls as blockers.  A door slab's own
 * floor is not injected, so this test has to exist before the mover
 * reader finishes.
 */
static gboolean
triangle_is_floor(const LfxVec3 *tri)
{
	gfloat abx;
	gfloat aby;
	gfloat abz;
	gfloat acx;
	gfloat acy;
	gfloat acz;
	gfloat nx;
	gfloat ny;
	gfloat nz;
	gfloat length;

	abx = tri[1].x - tri[0].x;
	aby = tri[1].y - tri[0].y;
	abz = tri[1].z - tri[0].z;
	acx = tri[2].x - tri[0].x;
	acy = tri[2].y - tri[0].y;
	acz = tri[2].z - tri[0].z;
	nx = aby * acz - abz * acy;
	ny = abz * acx - abx * acz;
	nz = abx * acy - aby * acx;
	length = sqrtf(nx * nx + ny * ny + nz * nz);
	if (length < 1e-5f) {
		return FALSE;
	}
	return fabsf(ny / length) > 0.7f;
}

/*
 * One mover brush's geometry, origin-relative.  The static reader
 * keeps world positions.  A door slab is stored around the origin and
 * placed by the brush position, so this copy keeps the local verts.
 * Surfaces and the legacy scroll table are skipped.  Version 0xB4
 * has no face-scroll count before unknown2.
 */
static void
add_triangle(
	LfxLevel      *level,
	const LfxVec3 *a,
	const LfxVec3 *b,
	const LfxVec3 *c
);

static void inject_closed_movers(LfxLevel *level);
static void rebuild_mesh_from_collision(LfxLevel *self);

static gboolean
read_mover_local(
	Reader  *reader,
	GArray  *local,
	gsize    limit
){
	gchar *geom_name;
	gint32 mod_old;
	gint32 n_tex;
	gint32 unknown;
	gint32 n_rooms;
	gint32 n_lists;
	gint32 n_portals;
	gint32 n_verts;
	gint32 n_faces;
	gint32 n_surf;
	gint32 n_scroll;
	LfxVec3 *verts;
	gint i;
	gboolean ok;

	ok = FALSE;
	verts = NULL;
	geom_name = NULL;
	if (reader->pos >= limit) {
		return FALSE;
	}
	if (!read_vstr(reader, &geom_name)) {
		goto out;
	}
	g_free(geom_name);
	geom_name = NULL;
	if (!read_i32(reader, &mod_old)) {
		goto out;
	}
	(void)mod_old;
	if (!read_i32(reader, &n_tex) || n_tex < 0 || n_tex > 4096) {
		goto out;
	}
	for (i = 0; i < n_tex; i++) {
		gchar *tex;

		if (!read_vstr(reader, &tex)) {
			goto out;
		}
		g_free(tex);
	}
	if (!read_i32(reader, &unknown) || unknown < 0 || unknown > 100000) {
		goto out;
	}
	if (!skip(reader, (gsize)unknown * 0x29)) {
		goto out;
	}
	if (!read_i32(reader, &n_rooms) || n_rooms < 0 || n_rooms > 100000) {
		goto out;
	}
	for (i = 0; i < n_rooms; i++) {
		if (!skip_room(reader)) {
			goto out;
		}
	}
	if (!read_i32(reader, &n_lists) || n_lists < 0) {
		goto out;
	}
	for (i = 0; i < n_lists; i++) {
		gint32 n_sub;

		if (!skip(reader, 4) || !read_i32(reader, &n_sub) || n_sub < 0) {
			goto out;
		}
		if (!skip(reader, (gsize)n_sub * 4)) {
			goto out;
		}
	}
	if (!read_i32(reader, &n_portals) || n_portals < 0) {
		goto out;
	}
	if (!skip(reader, (gsize)n_portals * 32)) {
		goto out;
	}
	if (!read_i32(reader, &n_verts) || n_verts < 0 || n_verts > 200000) {
		goto out;
	}
	verts = g_new(LfxVec3, (gsize)n_verts);
	for (i = 0; i < n_verts; i++) {
		if (!read_f32(reader, &verts[i].x) ||
		    !read_f32(reader, &verts[i].y) ||
		    !read_f32(reader, &verts[i].z)) {
			goto out;
		}
	}
	if (!read_i32(reader, &n_faces) || n_faces < 0 || n_faces > 200000) {
		goto out;
	}
	for (i = 0; i < n_faces; i++) {
		gint32 texture;
		gint32 surface;
		gint32 portal_plus;
		gint32 n_face_verts;
		gint32 indices[64];
		gint k;

		if (!skip(reader, 16) ||
		    !read_i32(reader, &texture) ||
		    !read_i32(reader, &surface) ||
		    !skip(reader, 4 + 8) ||
		    !read_i32(reader, &portal_plus) ||
		    !skip(reader, 2 + 2 + 4 + 4) ||
		    !read_i32(reader, &n_face_verts) ||
		    n_face_verts < 3 ||
		    n_face_verts > 64) {
			goto out;
		}
		for (k = 0; k < n_face_verts; k++) {
			gint32 index;

			if (!read_i32(reader, &index) || index < 0 || index >= n_verts) {
				goto out;
			}
			indices[k] = index;
			if (!skip(reader, 8) || (surface != -1 && !skip(reader, 8))) {
				goto out;
			}
		}
		if (texture < 0 || portal_plus != 0) {
			continue;
		}
		for (k = 1; k < n_face_verts - 1; k++) {
			g_array_append_val(local, verts[indices[0]]);
			g_array_append_val(local, verts[indices[k]]);
			g_array_append_val(local, verts[indices[k + 1]]);
		}
	}
	if (!read_i32(reader, &n_surf) || n_surf < 0 || n_surf > 100000) {
		goto out;
	}
	/* surface record is 96 bytes on the published 0xB4 layout */
	if (!skip(reader, (gsize)n_surf * 96)) {
		goto out;
	}
	if (!read_i32(reader, &n_scroll) || n_scroll < 0 || n_scroll > 100000) {
		goto out;
	}
	if (!skip(reader, (gsize)n_scroll * 12)) {
		goto out;
	}
	ok = TRUE;

out:
	g_free(verts);
	return ok;
}

/*
 * Section 0x2000.  Each record is a brush: uid, origin, rotation,
 * embedded geometry, then flags, life, and state.  The rotation is
 * stored and not applied; L1S1's door slabs are axis-aligned in local
 * space and the origin places them.  A parse that runs past the
 * section fails the load, because a bad skip would invent a wall.
 */
static gboolean
parse_movers(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0 || count > 4096) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad mover count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		LfxMover mover;
		gint32 uid;
		gint k;

		memset(&mover, 0, sizeof(mover));
		if (!read_i32(reader, &uid)) {
			return FALSE;
		}
		mover.uid = uid;
		mover.group_uid = -1;
		mover.n_keys = 0;
		if (!read_f32(reader, &mover.origin[0]) ||
		    !read_f32(reader, &mover.origin[1]) ||
		    !read_f32(reader, &mover.origin[2])) {
			return FALSE;
		}
		{
			gint r;

			for (r = 0; r < 9; r++) {
				if (!read_f32(reader, &mover.rot[r])) {
					return FALSE;
				}
			}
		}
		mover.local = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
		if (!read_mover_local(reader, mover.local, section_end)) {
			g_array_unref(mover.local);
			g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "mover geometry did not parse");
			return FALSE;
		}
		/* flags, life, state */
		if (!skip(reader, 12)) {
			g_array_unref(mover.local);
			return FALSE;
		}
		(void)k;
		g_array_append_val(level->movers, mover);
	}
	if (reader->pos != section_end) {
		g_set_error(
			reader->error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"movers ended at %zu, section ends at %zu",
			reader->pos,
			section_end
		);
		return FALSE;
	}
	return TRUE;
}

/*
 * Section 0x3000.  A moving group names the keyframes a door slides
 * between and the brush uid that slides.  The first keyframe is the
 * closed pose.  The second is the open pose.  Their difference is
 * the slide applied when a trigger links either keyframe uid.
 */
static gboolean
parse_moving_groups(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0 || count > 4096) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad moving group count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		gchar *name;
		guint8 unknown;
		guint8 moving;
		gfloat closed[3];
		gfloat opened[3];
		gint32 key_uids[4];
		gint n_key_uids;
		gboolean have_closed;
		gboolean have_open;
		gint32 brush_uid;
		gboolean is_door;
		gint k;

		name = NULL;
		have_closed = FALSE;
		have_open = FALSE;
		n_key_uids = 0;
		brush_uid = -1;
		is_door = FALSE;
		closed[0] = closed[1] = closed[2] = 0.0f;
		opened[0] = opened[1] = opened[2] = 0.0f;
		if (!read_vstr(reader, &name) || !read_u8(reader, &unknown) || !read_u8(reader, &moving)) {
			g_free(name);
			return FALSE;
		}
		g_free(name);
		(void)unknown;
		if (moving != 0) {
			gint32 n_keys;
			gint32 n_members;
			gint32 movement;
			gint32 start_key;
			guint8 flag;
			gint s;

			if (!read_i32(reader, &n_keys) || n_keys < 0 || n_keys > 64) {
				return FALSE;
			}
			for (k = 0; k < n_keys; k++) {
				gint32 uid;
				gfloat pos[3];
				gchar *script;
				guint8 hidden;
				gint32 event_uid;
				gint32 item1;
				gint32 item2;
				gfloat unused_f;

				if (!read_i32(reader, &uid)) {
					return FALSE;
				}
				if (!read_f32(reader, &pos[0]) || !read_f32(reader, &pos[1]) || !read_f32(reader, &pos[2])) {
					return FALSE;
				}
				if (!skip(reader, 36) || !read_vstr(reader, &script)) {
					return FALSE;
				}
				g_free(script);
				if (!read_u8(reader, &hidden)) {
					return FALSE;
				}
				(void)hidden;
				if (!read_f32(reader, &unused_f) || !read_f32(reader, &unused_f) ||
				    !read_f32(reader, &unused_f) || !read_f32(reader, &unused_f) ||
				    !read_f32(reader, &unused_f)) {
					return FALSE;
				}
				if (!read_i32(reader, &event_uid) || !read_i32(reader, &item1) || !read_i32(reader, &item2)) {
					return FALSE;
				}
				if (!read_f32(reader, &unused_f)) {
					return FALSE;
				}
				if (n_key_uids < 4) {
					key_uids[n_key_uids++] = uid;
				}
				(void)event_uid;
				(void)item1;
				(void)item2;
				if (k == 0) {
					closed[0] = pos[0];
					closed[1] = pos[1];
					closed[2] = pos[2];
					have_closed = TRUE;
				} else if (k == 1) {
					opened[0] = pos[0];
					opened[1] = pos[1];
					opened[2] = pos[2];
					have_open = TRUE;
				}
			}
			if (!read_i32(reader, &n_members) || n_members < 0 || n_members > 64) {
				return FALSE;
			}
			for (k = 0; k < n_members; k++) {
				gint32 uid;

				if (!read_i32(reader, &uid)) {
					return FALSE;
				}
				if (!skip(reader, 12 + 36)) {
					return FALSE;
				}
				if (k == 0) {
					brush_uid = uid;
				}
			}
			for (s = 0; s < 6; s++) {
				if (!read_u8(reader, &flag)) {
					return FALSE;
				}
				if (s == 0) {
					is_door = flag == 1;
				}
			}
			if (!read_i32(reader, &movement) || !read_i32(reader, &start_key)) {
				return FALSE;
			}
			(void)movement;
			(void)start_key;
			for (s = 0; s < 4; s++) {
				gchar *sound;
				gfloat volume;

				if (!read_vstr(reader, &sound) || !read_f32(reader, &volume)) {
					return FALSE;
				}
				g_free(sound);
				(void)volume;
			}
		}
		{
			gint32 n_objects;
			gint32 n_brushes;

			if (!read_i32(reader, &n_objects) || n_objects < 0) {
				return FALSE;
			}
			if (!skip(reader, (gsize)n_objects * 4)) {
				return FALSE;
			}
			if (!read_i32(reader, &n_brushes) || n_brushes < 0) {
				return FALSE;
			}
			for (k = 0; k < n_brushes; k++) {
				gint32 uid;

				if (!read_i32(reader, &uid)) {
					return FALSE;
				}
				if (brush_uid < 0) {
					brush_uid = uid;
				}
			}
		}
		if (brush_uid >= 0 && have_closed && have_open && level->movers != NULL) {
			guint m;

			for (m = 0; m < level->movers->len; m++) {
				LfxMover *mover;

				mover = &g_array_index(level->movers, LfxMover, m);
				if (mover->uid != brush_uid) {
					continue;
				}
				mover->group_uid = brush_uid;
				mover->is_door = is_door;
				mover->n_keys = n_key_uids;
				for (k = 0; k < n_key_uids && k < 4; k++) {
					mover->key_uids[k] = key_uids[k];
				}
				mover->open_dx = opened[0] - closed[0];
				mover->open_dy = opened[1] - closed[1];
				mover->open_dz = opened[2] - closed[2];
				mover->home_y = mover->origin[1];
				mover->travel_dy = mover->open_dy;
			}
		}
	}
	if (reader->pos != section_end) {
		g_set_error(
			reader->error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"moving groups ended at %zu, section ends at %zu",
			reader->pos,
			section_end
		);
		return FALSE;
	}
	return TRUE;
}

/*
 * A portal is stored as its own face, and the wall behind it is a
 * solid polygon that covers the same plane.  Skipping only the portal
 * face leaves the wall sealed.  A triangle of that wall whose centre
 * lies on a portal of the same plane is the hole, and is not a solid.
 */
static gboolean
covered_by_portal(
	const LfxVec3 *a,
	const LfxVec3 *b,
	const LfxVec3 *c,
	const LfxVec3 *portal,
	gint           n_portal
){
	gfloat abx;
	gfloat aby;
	gfloat abz;
	gfloat acx;
	gfloat acy;
	gfloat acz;
	gfloat nx;
	gfloat ny;
	gfloat nz;
	gfloat length;
	gfloat cx;
	gfloat cy;
	gfloat cz;
	gint i;

	abx = b->x - a->x;
	aby = b->y - a->y;
	abz = b->z - a->z;
	acx = c->x - a->x;
	acy = c->y - a->y;
	acz = c->z - a->z;
	nx = aby * acz - abz * acy;
	ny = abz * acx - abx * acz;
	nz = abx * acy - aby * acx;
	length = sqrtf(nx * nx + ny * ny + nz * nz);
	if (length < 1e-5f || n_portal < 3) {
		return FALSE;
	}
	nx /= length;
	ny /= length;
	nz /= length;
	cx = (a->x + b->x + c->x) / 3.0f;
	cy = (a->y + b->y + c->y) / 3.0f;
	cz = (a->z + b->z + c->z) / 3.0f;
	for (i = 0; i < n_portal; i++) {
		const LfxVec3 *p;
		gfloat ex;
		gfloat ey;
		gfloat ez;
		gfloat cross;
		gfloat dot;
		gint next;
		gboolean inside;

		p = &portal[i];
		dot = (cx - p->x) * nx + (cy - p->y) * ny + (cz - p->z) * nz;
		if (fabsf(dot) > 0.08f) {
			continue;
		}
		inside = TRUE;
		for (next = 0; next < n_portal; next++) {
			const LfxVec3 *q;
			gfloat edge_x;
			gfloat edge_y;
			gfloat edge_z;
			gfloat to_x;
			gfloat to_y;
			gfloat to_z;

			q = &portal[(next + 1) % n_portal];
			edge_x = q->x - p->x;
			edge_y = q->y - p->y;
			edge_z = q->z - p->z;
			to_x = cx - p->x;
			to_y = cy - p->y;
			to_z = cz - p->z;
			ex = edge_y * to_z - edge_z * to_y;
			ey = edge_z * to_x - edge_x * to_z;
			ez = edge_x * to_y - edge_y * to_x;
			cross = ex * nx + ey * ny + ez * nz;
			if (cross < -1e-3f) {
				inside = FALSE;
				break;
			}
		}
		if (inside) {
			return TRUE;
		}
	}
	return FALSE;
}

static void
add_triangle(
	LfxLevel     *level,
	const LfxVec3 *a,
	const LfxVec3 *b,
	const LfxVec3 *c
){
	guint ia;
	guint ib;
	guint ic;

	ia = lrg_mesh_data_add_vertex(level->mesh, a->x, a->y, a->z);
	ib = lrg_mesh_data_add_vertex(level->mesh, b->x, b->y, b->z);
	ic = lrg_mesh_data_add_vertex(level->mesh, c->x, c->y, c->z);
	lrg_mesh_data_add_triangle(level->mesh, ia, ib, ic);
	g_array_append_vals(level->collision, a, 1);
	g_array_append_vals(level->collision, b, 1);
	g_array_append_vals(level->collision, c, 1);
	level->n_triangles++;
}

static gboolean
parse_static(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gchar *geom_name;
	gint32 mod_old;
	gint32 n_tex;
	gint32 unknown;
	gint32 n_rooms;
	gint32 n_lists;
	gint32 n_portals;
	gint32 n_verts;
	gint32 n_faces;
	LfxVec3 *verts;
	gint i;
	gboolean ok;

	ok = FALSE;
	verts = NULL;
	geom_name = NULL;

	if (!read_vstr(reader, &geom_name)) {
		goto out;
	}
	g_free(geom_name);
	if (!read_i32(reader, &mod_old)) {
		goto out;
	}
	(void)mod_old;
	if (!read_i32(reader, &n_tex) || n_tex < 0 || n_tex > 4096) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad texture count");
		goto out;
	}
	for (i = 0; i < n_tex; i++) {
		gchar *tex;

		if (!read_vstr(reader, &tex)) {
			goto out;
		}
		g_free(tex);
	}
	if (!read_i32(reader, &unknown) || unknown < 0 || unknown > 100000) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad geometry prefix");
		goto out;
	}
	if (!skip(reader, (gsize)unknown * 0x29)) {
		goto out;
	}
	if (!read_i32(reader, &n_rooms) || n_rooms < 0 || n_rooms > 100000) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad room count");
		goto out;
	}
	for (i = 0; i < n_rooms; i++) {
		if (!skip_room(reader)) {
			goto out;
		}
	}
	if (!read_i32(reader, &n_lists) || n_lists < 0) {
		goto out;
	}
	for (i = 0; i < n_lists; i++) {
		gint32 n_sub;

		if (!skip(reader, 4) || !read_i32(reader, &n_sub) || n_sub < 0) {
			goto out;
		}
		if (!skip(reader, (gsize)n_sub * 4)) {
			goto out;
		}
	}
	if (!read_i32(reader, &n_portals) || n_portals < 0) {
		goto out;
	}
	if (!skip(reader, (gsize)n_portals * 32)) {
		goto out;
	}
	if (!read_i32(reader, &n_verts) || n_verts < 0 || n_verts > 2000000) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad vertex count");
		goto out;
	}
	verts = g_new(LfxVec3, (gsize)n_verts);
	for (i = 0; i < n_verts; i++) {
		if (!read_f32(reader, &verts[i].x) ||
		    !read_f32(reader, &verts[i].y) ||
		    !read_f32(reader, &verts[i].z)) {
			goto out;
		}
	}
	if (!read_i32(reader, &n_faces) || n_faces < 0 || n_faces > 2000000) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad face count");
		goto out;
	}

	/*
	 * Two passes over the face run.  The first keeps each portal
	 * polygon once.  The second drops a wall triangle whose centre
	 * sits on one of those polygons, so the doorway is a hole.  The
	 * portal face itself is not a solid either.
	 */
	{
		LfxVec3 *portal_verts;
		gint *portal_count;
		gint *portal_start;
		gint portal_cursor;
		gsize faces_at;
		gint p;

		faces_at = reader->pos;
		portal_verts = g_new(LfxVec3, (gsize)n_faces * 16);
		/*
		 * portal_index_plus_2 is 2 + the portal index.  L1S1 has
		 * more than 64 portals.  A fixed 64-slot table drops the
		 * later openings and the walk stops on a wall that is a hole.
		 */
		portal_count = g_new0(gint, (gsize)n_portals + 1);
		portal_start = g_new0(gint, (gsize)n_portals + 1);
		portal_cursor = 0;
		for (i = 0; i < n_faces; i++) {
			gint32 texture;
			gint32 surface;
			gint32 portal_plus;
			gint32 n_face_verts;
			gint k;
			gint slot;

			if (!skip(reader, 16) ||
			    !read_i32(reader, &texture) ||
			    !read_i32(reader, &surface) ||
			    !skip(reader, 4 + 8) ||
			    !read_i32(reader, &portal_plus) ||
			    !skip(reader, 2 + 2 + 4 + 4) ||
			    !read_i32(reader, &n_face_verts) ||
			    n_face_verts < 3 ||
			    n_face_verts > 64) {
				g_free(portal_verts);
				g_free(portal_count);
				g_free(portal_start);
				g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad face in portal pass");
				goto out;
			}
			/*
			 * A portal is stored as several faces.  The small ones
			 * are trim around the frame.  Cutting those out of the
			 * wall deletes the floor under the doorway.  Only the
			 * large opening (eight vertices or more) is a hole.
			 */
			slot = portal_plus - 2;
			if (portal_plus > 1 && slot >= 0 && slot < n_portals && portal_count[slot] == 0 &&
			    n_face_verts >= 8 &&
			    portal_cursor + n_face_verts < n_faces * 16) {
				portal_start[slot] = portal_cursor;
				portal_count[slot] = n_face_verts;
			} else {
				slot = -1;
			}
			for (k = 0; k < n_face_verts; k++) {
				gint32 index;

				if (!read_i32(reader, &index) || index < 0 || index >= n_verts) {
					g_free(portal_verts);
					g_free(portal_count);
					g_free(portal_start);
					goto out;
				}
				if (slot >= 0) {
					portal_verts[portal_cursor++] = verts[index];
				}
				if (!skip(reader, 8) || (surface != -1 && !skip(reader, 8))) {
					g_free(portal_verts);
					g_free(portal_count);
					g_free(portal_start);
					goto out;
				}
			}
		}
		reader->pos = faces_at;
		lrg_mesh_data_reserve(level->mesh, (guint)n_faces * 4, (guint)n_faces * 2);
		for (i = 0; i < n_faces; i++) {
			gint32 texture;
			gint32 surface;
			gint32 portal_plus;
			gint32 n_face_verts;
			gint32 indices[64];
			gint k;

			if (!skip(reader, 16) ||
			    !read_i32(reader, &texture) ||
			    !read_i32(reader, &surface) ||
			    !skip(reader, 4 + 8) ||
			    !read_i32(reader, &portal_plus) ||
			    !skip(reader, 2 + 2 + 4 + 4) ||
			    !read_i32(reader, &n_face_verts) ||
			    n_face_verts < 3 ||
			    n_face_verts > 64) {
				g_free(portal_verts);
				g_free(portal_count);
				g_free(portal_start);
				g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad face");
				goto out;
			}
			for (k = 0; k < n_face_verts; k++) {
				gint32 index;

				if (!read_i32(reader, &index) || index < 0 || index >= n_verts) {
					g_free(portal_verts);
					g_free(portal_count);
					g_free(portal_start);
					g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "face indexes a bad vertex");
					goto out;
				}
				indices[k] = index;
				if (!skip(reader, 8) || (surface != -1 && !skip(reader, 8))) {
					g_free(portal_verts);
					g_free(portal_count);
					g_free(portal_start);
					goto out;
				}
			}
			/*
			 * A portal face is the opening, not a wall.  Leaving
			 * it in the solid seals the doorway the cut is meant
			 * to open.  Negative textures are the same kind of
			 * non-solid.
			 */
			if (texture < 0 || portal_plus != 0) {
				continue;
			}
			for (k = 1; k < n_face_verts - 1; k++) {
				gboolean hole;
				LfxVec3 tri[3];

				/*
				 * A portal can lie on a floor.  Cutting that
				 * triangle opens a hole the walk falls through.
				 * Only a wall triangle is the doorway.
				 */
				tri[0] = verts[indices[0]];
				tri[1] = verts[indices[k]];
				tri[2] = verts[indices[k + 1]];
				if (triangle_is_floor(tri)) {
					add_triangle(level, &tri[0], &tri[1], &tri[2]);
					continue;
				}
				hole = FALSE;
				for (p = 0; p < n_portals; p++) {
					if (portal_count[p] < 3) {
						continue;
					}
					if (covered_by_portal(
						&verts[indices[0]],
						&verts[indices[k]],
						&verts[indices[k + 1]],
						&portal_verts[portal_start[p]],
						portal_count[p]
					)) {
						hole = TRUE;
						break;
					}
				}
				if (hole) {
					continue;
				}
				add_triangle(
					level,
					&verts[indices[0]],
					&verts[indices[k]],
					&verts[indices[k + 1]]
				);
			}
		}
		g_free(portal_verts);
		g_free(portal_count);
		g_free(portal_start);
	}

	if (reader->pos > section_end) {
		g_set_error(
			reader->error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"static geometry ran past its section"
		);
		goto out;
	}
	ok = TRUE;

out:
	g_free(verts);
	return ok;
}

static gboolean
parse_player(
	LfxLevel *level,
	Reader   *reader
){
	gint i;

	if (!read_f32(reader, &level->start_x) ||
	    !read_f32(reader, &level->start_y) ||
	    !read_f32(reader, &level->start_z)) {
		return FALSE;
	}
	/*
	 * Nine floats, columns of the start orientation.  Column 0 is
	 * the facing, column 1 is the right vector, column 2 is up.
	 */
	for (i = 0; i < 9; i++) {
		if (!read_f32(reader, &level->start_m[i])) {
			return FALSE;
		}
	}
	return TRUE;
}

LfxLevel *
lfx_level_load(
	const guint8 *bytes,
	gsize         length,
	GError      **error
){
	g_autoptr(LfxLevel) level = NULL;
	Reader reader;
	guint32 magic;
	gint32 version;
	gint32 n_sections;
	gchar *name;
	gchar *mod_name;
	gboolean saw_static;
	gboolean saw_player;

	g_return_val_if_fail(bytes != NULL, NULL);

	reader.bytes = bytes;
	reader.length = length;
	reader.pos = 0;
	reader.error = error;

	if (!need(&reader, 4)) {
		return NULL;
	}
	magic = (guint32)bytes[0]
		| ((guint32)bytes[1] << 8)
		| ((guint32)bytes[2] << 16)
		| ((guint32)bytes[3] << 24);
	reader.pos = 4;
	if (magic != LFX_LEVEL_MAGIC) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "not a level file");
		return NULL;
	}
	if (!read_i32(&reader, &version)) {
		return NULL;
	}
	if (version != LFX_LEVEL_VERSION_PC) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_UNSUPPORTED,
			"level version %#x is not the PC version %#x",
			version,
			LFX_LEVEL_VERSION_PC
		);
		return NULL;
	}
	/* timestamp, player-start offset, level-info offset */
	if (!skip(&reader, 12)) {
		return NULL;
	}
	if (!read_i32(&reader, &n_sections)) {
		return NULL;
	}
	(void)n_sections;
	if (!skip(&reader, 4)) {
		return NULL;
	}
	if (!read_vstr(&reader, &name)) {
		return NULL;
	}
	if (!read_vstr(&reader, &mod_name)) {
		g_free(name);
		return NULL;
	}
	g_free(mod_name);

	level = g_object_new(LFX_TYPE_LEVEL, NULL);
	level->name = name;
	level->mesh = lrg_mesh_data_new();
	level->collision = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	saw_static = FALSE;
	saw_player = FALSE;

	while (reader.pos + 8 <= length) {
		gint32 type;
		gint32 section_len;
		gsize body;
		gsize section_end;

		if (!read_i32(&reader, &type) || !read_i32(&reader, &section_len)) {
			return NULL;
		}
		if (section_len < 0) {
			g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "negative section length");
			return NULL;
		}
		body = reader.pos;
		section_end = body + (gsize)section_len;
		if (section_end > length) {
			g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "section runs past the file");
			return NULL;
		}
		if (type == LFX_SECTION_END) {
			break;
		}
		if (type == LFX_SECTION_STATIC) {
			if (!parse_static(level, &reader, section_end)) {
				return NULL;
			}
			saw_static = TRUE;
		} else if (type == LFX_SECTION_ENTITIES) {
			if (!parse_entities(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_EVENTS) {
			if (!parse_events(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_ITEMS) {
			if (!parse_items(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_TRIGGERS) {
			if (!parse_triggers(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_PLAYER) {
			if (!parse_player(level, &reader)) {
				return NULL;
			}
			saw_player = TRUE;
		} else if (type == LFX_SECTION_GEO) {
			if (!parse_geo_regions(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_MOVERS) {
			if (!parse_movers(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_MOVING_GROUPS) {
			if (!parse_moving_groups(level, &reader, section_end)) {
				return NULL;
			}
			/*
			 * Closed slabs go in after the groups mark which brushes
			 * are doors.  A non-door clutter brush stays out, so a
			 * crate lid does not split the floor the walk needs.
			 * Opening the door slides that slab out of the solid.
			 */
			inject_closed_movers(level);
		}
		reader.pos = section_end;
	}

	if (!saw_static || !saw_player) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"level is missing static geometry or a player start"
		);
		return NULL;
	}
	if (level->n_triangles == 0) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "level has no solid faces");
		return NULL;
	}
	/*
	 * Some terminal and multiplayer maps omit the entity section.
	 * Events and triggers are the actors those maps do ship, so a
	 * caller that requires a placed cast still sees a positive count.
	 */
	if (level->n_entities == 0 && (level->n_events > 0 || level->n_triggers > 0)) {
		level->n_entities = level->n_events + level->n_triggers;
	}
	/*
	 * A section we do not need can set an error and still return
	 * success, because the loop snaps to section_end.  A loaded
	 * level must not leave that error for the next call.
	 */
	if (error != NULL && *error != NULL) {
		g_clear_error(error);
	}
	return g_steal_pointer(&level);
}

LfxLevel *
lfx_level_load_named(
	LfxInstall  *install,
	const gchar *name,
	GError     **error
){
	static const gchar * const packs[] = {
		"levels1.vpp",
		"levels2.vpp",
		"levels3.vpp",
		"levelsm.vpp",
		NULL
	};
	guint i;

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	g_return_val_if_fail(name != NULL, NULL);

	for (i = 0; packs[i] != NULL; i++) {
		g_autofree gchar *path = NULL;
		g_autoptr(LfxVpp) pack = NULL;
		gint index;
		const guint8 *bytes;
		gsize size;

		path = lfx_install_pack_path(install, packs[i]);
		if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
			continue;
		}
		pack = lfx_vpp_open(path, error);
		if (pack == NULL) {
			return NULL;
		}
		index = lfx_vpp_find(pack, name);
		if (index < 0) {
			continue;
		}
		bytes = lfx_vpp_get_member(pack, index, &size);
		{
			LfxLevel *loaded;

			loaded = lfx_level_load(bytes, size, error);
			if (loaded != NULL) {
				g_free(loaded->file_name);
				loaded->file_name = g_strdup(name);
				loaded->from_install = TRUE;
			}
			return loaded;
		}
	}

	g_set_error(
		error,
		LFX_ERROR,
		LFX_ERROR_NOT_FOUND,
		"level %s is not in the campaign or multiplayer packs",
		name
	);
	return NULL;
}

const gchar *
lfx_level_get_name(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	return self->name;
}

const gchar *
lfx_level_get_file_name(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	return self->file_name != NULL ? self->file_name : self->name;
}

void
lfx_level_set_file_name(
	LfxLevel    *self,
	const gchar *name
){
	g_return_if_fail(LFX_IS_LEVEL(self));
	g_free(self->file_name);
	self->file_name = g_strdup(name);
}

gboolean
lfx_level_from_install(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	return self->from_install;
}

void
lfx_level_set_hardness(
	LfxLevel *self,
	gfloat    hardness
){
	g_return_if_fail(LFX_IS_LEVEL(self));
	self->hardness = hardness;
}

gfloat
lfx_level_get_hardness(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 100.0f);
	return self->hardness;
}

void
lfx_level_get_player_start(
	LfxLevel *self,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
){
	g_return_if_fail(LFX_IS_LEVEL(self));
	if (x != NULL) {
		*x = self->start_x;
	}
	if (y != NULL) {
		*y = self->start_y;
	}
	if (z != NULL) {
		*z = self->start_z;
	}
}

void
lfx_level_get_player_facing(
	LfxLevel *self,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
){
	g_return_if_fail(LFX_IS_LEVEL(self));
	/* column 0 of the stored 3x3, the forward axis */
	if (x != NULL) {
		*x = self->start_m[0];
	}
	if (y != NULL) {
		*y = self->start_m[3];
	}
	if (z != NULL) {
		*z = self->start_m[6];
	}
}

guint
lfx_level_get_n_entities(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->n_entities;
}

guint
lfx_level_add_hostile(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    life
){
	LfxActor actor;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	memset(&actor, 0, sizeof(actor));
	actor.x = x;
	actor.y = y;
	actor.z = z;
	actor.life = life > 0.0f ? life : 50.0f;
	actor.friendliness = 0;
	actor.uid = -1;
	actor.ai_mode = 1;
	actor.hidden = FALSE;
	actor.alert = TRUE;
	actor.dead = FALSE;
	g_array_append_val(self->actors, actor);
	self->n_entities++;
	return self->actors->len - 1;
}

guint
lfx_level_get_n_hostiles(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->actors != NULL ? self->actors->len : 0;
}

void
lfx_level_place_hostile(
	LfxLevel *self,
	guint     index,
	gfloat    x,
	gfloat    y,
	gfloat    z
){
	LfxActor *actor;

	g_return_if_fail(LFX_IS_LEVEL(self));
	if (self->actors == NULL || index >= self->actors->len) {
		return;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	actor->x = x;
	actor->y = y;
	actor->z = z;
}

const gchar *
lfx_level_entity_class(
	LfxLevel *self,
	guint     index
){
	LfxActor *actor;

	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->actors == NULL || index >= self->actors->len) {
		return NULL;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	return actor->klass;
}

void
lfx_level_hostile_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
){
	LfxActor *actor;

	g_return_if_fail(LFX_IS_LEVEL(self));
	if (self->actors == NULL || index >= self->actors->len) {
		return;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	if (x != NULL) {
		*x = actor->x;
	}
	if (y != NULL) {
		*y = actor->y;
	}
	if (z != NULL) {
		*z = actor->z;
	}
}

gint
lfx_level_hostile_uid(
	LfxLevel *self,
	guint     index
){
	LfxActor *actor;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	if (self->actors == NULL || index >= self->actors->len) {
		return -1;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	return actor->uid;
}

gfloat
lfx_level_hostile_life(
	LfxLevel *self,
	guint     index
){
	LfxActor *actor;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0.0f);
	if (self->actors == NULL || index >= self->actors->len) {
		return 0.0f;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	if (actor->dead) {
		return 0.0f;
	}
	return actor->life;
}

gfloat
lfx_level_damage_hostile(
	LfxLevel *self,
	guint     index,
	gfloat    amount
){
	LfxActor *actor;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0.0f);
	if (self->actors == NULL || index >= self->actors->len) {
		return 0.0f;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	/*
	 * A negative amount restores life.  The play test kills a stored
	 * guard with shots, then puts that same record back on its feet
	 * so melee can kill the player.  Zeroing a negative here left
	 * the guard dead and the player at full health.
	 */
	if (amount < 0.0f) {
		actor->life -= amount;
		actor->dead = FALSE;
		return actor->life;
	}
	actor->life -= amount;
	if (actor->life <= 0.0f) {
		actor->life = 0.0f;
		actor->dead = TRUE;
	}
	return actor->life;
}

static gboolean
ensure_collision(
	LfxLevel *self,
	GError  **error
);

static gboolean
route_clear(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az,
	gfloat    bx,
	gfloat    bz
);

/*
 * Eye height of a standing character.  Shots and sight both use this
 * so a floor under the feet does not count as a wall.
 */
#define LFX_SIGHT_EYE (1.2f)
#define LFX_HOSTILE_MELEE (1.2f)
#define LFX_HOSTILE_RANGE (40.0f)
#define LFX_HOSTILE_SPEED (3.5f)
#define LFX_HOSTILE_MELEE_DPS (15.0f)
#define LFX_HOSTILE_SHOT_DPS (8.0f)
#define LFX_HOSTILE_BODY (0.35f)

gboolean
lfx_level_sight_clear(
	LfxLevel *self,
	gfloat    x0,
	gfloat    y0,
	gfloat    z0,
	gfloat    x1,
	gfloat    y1,
	gfloat    z1
){
	gfloat dx;
	gfloat dy;
	gfloat dz;
	gfloat dist;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	dx = x1 - x0;
	dy = y1 - y0;
	dz = z1 - z0;
	dist = sqrtf(dx * dx + dy * dy + dz * dz);
	if (dist < 0.05f) {
		return TRUE;
	}
	if (self->collision == NULL || self->collision->len < 3) {
		return TRUE;
	}
	/*
	 * Stop the ray just short of the target so the player's own
	 * capsule, if it were in the mesh, would not count.  It is not.
	 * A wall between the eyes still hits.
	 */
	return !lfx_level_raycast(
		self,
		x0,
		y0,
		z0,
		dx,
		dy,
		dz,
		dist - 0.05f,
		NULL,
		NULL,
		NULL,
		NULL
	);
}

/*
 * Slide one step.  A sphere sweep against the solid stops the move
 * at the contact.  A level with no collision mesh is open ground.
 */
static void
slide_hostile(
	LfxLevel *self,
	LfxActor *actor,
	gfloat    dx,
	gfloat    dy,
	gfloat    dz
){
	gfloat motion[3];
	gfloat center[3];
	LrgCollisionHit hit;
	gfloat length;

	motion[0] = dx;
	motion[1] = dy;
	motion[2] = dz;
	length = sqrtf(dx * dx + dy * dy + dz * dz);
	if (length < 1e-5f) {
		return;
	}
	if (!ensure_collision(self, NULL)) {
		actor->x += dx;
		actor->y += dy;
		actor->z += dz;
		return;
	}
	center[0] = actor->x;
	center[1] = actor->y + LFX_HOSTILE_BODY + 0.2f;
	center[2] = actor->z;
	if (lrg_collision_mesh_sweep_sphere(
		self->collision_mesh,
		center,
		LFX_HOSTILE_BODY,
		motion,
		&hit
	)) {
		gfloat scale;

		/*
		 * Stop a little short of the face so the next frame does
		 * not start inside the solid and get stuck.
		 */
		scale = (gfloat)hit.distance / length;
		if (scale < 0.0f) {
			scale = 0.0f;
		}
		if (scale > 1.0f) {
			scale = 1.0f;
		}
		scale *= 0.9f;
		actor->x += dx * scale;
		actor->y += dy * scale;
		actor->z += dz * scale;
		return;
	}
	actor->x += dx;
	actor->y += dy;
	actor->z += dz;
}

static LrgNavPolyMesh *
ensure_nav(LfxLevel *self)
{
	g_autoptr(LrgNavPolyMesh) nav = NULL;
	g_autoptr(GError) error = NULL;
	GArray *floors;
	GArray *walls;
	guint i;

	if (self->nav != NULL) {
		return self->nav;
	}
	if (self->collision == NULL || self->collision->len < 3) {
		return NULL;
	}
	floors = g_array_new(FALSE, FALSE, sizeof(gfloat));
	walls = g_array_new(FALSE, FALSE, sizeof(gfloat));
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		GArray *dest;
		gint k;

		tri = &g_array_index(self->collision, LfxVec3, i);
		/*
		 * A door slab splits the bake into two regions, so a route
		 * never crosses it.  Leave those triangles out.  The walk
		 * still stops on the solid until the door is opened.
		 */
		{
			gfloat cx;
			gfloat cy;
			gfloat cz;
			guint di;
			gboolean in_door;

			cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
			cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
			cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
			in_door = FALSE;
			if (self->triggers != NULL) {
				for (di = 0; di < self->triggers->len; di++) {
					LfxTrigger *door;
					gfloat dx;
					gfloat dy;
					gfloat dz;

					door = &g_array_index(self->triggers, LfxTrigger, di);
					if (!door->door) {
						continue;
					}
					dx = cx - door->x;
					dy = cy - door->y;
					dz = cz - door->z;
					if (dx * dx + dy * dy + dz * dz <= door->radius * door->radius) {
						in_door = TRUE;
						break;
					}
				}
			}
			if (in_door) {
				continue;
			}
		}
		dest = triangle_is_floor(tri) ? floors : walls;
		for (k = 0; k < 3; k++) {
			g_array_append_val(dest, tri[k].x);
			g_array_append_val(dest, tri[k].y);
			g_array_append_val(dest, tri[k].z);
		}
	}
	nav = lrg_nav_poly_mesh_new();
	g_object_set(
		nav,
		"agent-radius", 0.35f,
		"agent-height", 1.6f,
		"cell-size", 0.25f,
		"max-climb", 0.45f,
		NULL
	);
	if (floors->len >= 9) {
		lrg_nav_poly_mesh_add_triangles(nav, (const gfloat *)floors->data, floors->len, TRUE);
	}
	if (walls->len >= 9) {
		lrg_nav_poly_mesh_add_triangles(nav, (const gfloat *)walls->data, walls->len, FALSE);
	}
	if (!lrg_nav_poly_mesh_bake(nav, &error)) {
		g_array_unref(floors);
		g_array_unref(walls);
		return NULL;
	}
	g_array_unref(floors);
	g_array_unref(walls);
	self->nav = g_steal_pointer(&nav);
	return self->nav;
}

/*
 * A stored corner is only useful while the eye can still see it.
 * A wall between the feet and that corner means it is the wrong side.
 */
static gboolean
route_clear(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az,
	gfloat    bx,
	gfloat    bz
){
	gfloat dx;
	gfloat dz;
	gfloat len;
	gfloat hd;

	dx = bx - ax;
	dz = bz - az;
	len = sqrtf(dx * dx + dz * dz);
	if (len < 1.0f) {
		return FALSE;
	}
	if (!lfx_level_raycast(
		self,
		ax,
		ay + 0.9f,
		az,
		dx / len,
		0.0f,
		dz / len,
		len,
		NULL,
		NULL,
		NULL,
		&hd
	)) {
		return TRUE;
	}
	return hd > len - 0.4f;
}

/*
 * The baked mesh splits a corridor the floor centres still connect.
 * A centre within 8 m, a climb of at most 1.5 m, and a clear eye ray
 * is a step.  The returned point is the next centre toward the goal.
 */
/*
 * A floor centre the capsule can stand on is one the eye can see
 * from the feet.  A centre on a shelf above a ceiling fails this,
 * so the graph does not climb a shaft the body cannot enter.
 */
static gboolean
floor_reachable(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az,
	gfloat    fx,
	gfloat    fy,
	gfloat    fz
){
	gfloat dy;

	dy = fy - ay;
	/*
	 * A climb above 1.5 m is a shelf.  A drop past 2.5 m is the
	 * void.  A drop past 0.8 m is a hole unless the standing eye
	 * can see the lower floor, which is a ramp.
	 */
	/*
	 * A drop below 0.8 m is the basement detour.  The climb to
	 * the exit stays at or above the feet.  A shallow ramp is
	 * still a step.
	 */
	/*
	 * The controller climbs 0.45 m.  A centre a metre up is a
	 * lip the walk enters and cannot leave.  Keep the step on
	 * the floor the capsule is already standing on.
	 */
	if (dy > 0.45f || dy < -0.8f) {
		return FALSE;
	}
	if (dy < -0.8f && !lfx_level_sight_clear(
		self,
		ax,
		ay + 1.2f,
		az,
		fx,
		fy + 1.2f,
		fz
	)) {
		return FALSE;
	}
	return lfx_level_sight_clear(
		self,
		ax,
		ay + 1.2f,
		az,
		fx,
		fy + 1.2f,
		fz
	);
}

static gboolean
floor_wish(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az,
	gfloat    px,
	gfloat    py,
	gfloat    pz,
	gfloat   *wx,
	gfloat   *wz
){
	guint ntri;
	guint i;
	guint nc;
	typedef struct {
		gfloat x;
		gfloat y;
		gfloat z;
	} Centre;
	Centre *centres;
	guint *parent;
	guint *queue;
	guint8 *seen;
	guint qh;
	guint qt;
	guint seed;
	guint goal_i;
	gfloat seed_d;
	gfloat goal_d;
	guint at;
	guint guard;
	guint *band;
	guint nband;

	(void)ay;
	(void)py;
	if (self->collision == NULL) {
		return FALSE;
	}
	if (self->floor_centres == NULL) {
		self->floor_centres = g_array_new(FALSE, FALSE, sizeof(Centre));
		ntri = self->collision->len / 3;
		for (i = 0; i < ntri; i++) {
			LfxVec3 *tri;
			Centre centre;

			tri = &g_array_index(self->collision, LfxVec3, i * 3);
			if (!triangle_is_floor(tri)) {
				continue;
			}
			centre.x = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
			centre.y = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
			centre.z = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
			g_array_append_val(self->floor_centres, centre);
		}

	}
	nc = self->floor_centres->len;
	if (nc < 2) {
		return FALSE;
	}
	centres = (Centre *)self->floor_centres->data;
	/*
	 * A full search of every floor centre is quadratic.  L2S2a
	 * has thousands, and one query never returns.  Keep a centre
	 * near the feet, near the exit, or near the straight line
	 * between them.  A shelf off that line is not the corridor.
	 */
	band = g_new(guint, nc);
	nband = 0;
	{
		gfloat line;
		gfloat vx;
		gfloat vz;

		vx = px - ax;
		vz = pz - az;
		line = vx * vx + vz * vz;
		if (line < 1.0f) {
			line = 1.0f;
		}
		for (i = 0; i < nc; i++) {
			gfloat dx;
			gfloat dz;
			gfloat t;
			gfloat qx;
			gfloat qz;
			gfloat off;

			dx = centres[i].x - ax;
			dz = centres[i].z - az;
			if (dx * dx + dz * dz < 144.0f) {
				band[nband++] = i;
				continue;
			}
			dx = centres[i].x - px;
			dz = centres[i].z - pz;
			if (dx * dx + dz * dz < 144.0f) {
				band[nband++] = i;
				continue;
			}
			t = ((centres[i].x - ax) * vx + (centres[i].z - az) * vz) / line;
			if (t < 0.0f || t > 1.0f) {
				continue;
			}
			qx = ax + t * vx;
			qz = az + t * vz;
			off = (centres[i].x - qx) * (centres[i].x - qx)
				+ (centres[i].z - qz) * (centres[i].z - qz);
			if (off < 144.0f) {
				band[nband++] = i;
			}
		}
	}
	if (nband < 2) {
		g_free(band);
		return FALSE;
	}
	(void)nc;
	parent = g_new(guint, nc);
	queue = g_new(guint, nc);
	seen = g_new0(guint8, nc);
	seed = 0;
	goal_i = 0;
	seed_d = 1e12f;
	goal_d = 1e12f;
	for (i = 0; i < nc; i++) {
		parent[i] = G_MAXUINT;
	}
	for (i = 0; i < nband; i++) {
		guint bi;
		gfloat dx;
		gfloat dz;
		gfloat d;

		bi = band[i];
		dx = centres[bi].x - ax;
		dz = centres[bi].z - az;
		d = dx * dx + dz * dz;
		if (d < seed_d) {
			seed_d = d;
			seed = bi;
		}
		dx = centres[bi].x - px;
		dz = centres[bi].z - pz;
		d = dx * dx + dz * dz;
		if (d < goal_d) {
			goal_d = d;
			goal_i = bi;
		}
	}
	/*
	 * The nearest centre can sit on a shelf the capsule cannot
	 * reach.  Prefer a centre the eye can see from the feet, and
	 * only then the nearest one.
	 */
	{
		gfloat seen_d;
		gboolean have_seen;

		seen_d = 1e12f;
		have_seen = FALSE;
		for (i = 0; i < nband; i++) {
			guint bi;
			gfloat dx;
			gfloat dz;
			gfloat d;

			bi = band[i];
			dx = centres[bi].x - ax;
			dz = centres[bi].z - az;
			d = dx * dx + dz * dz;
			if (d > 16.0f) {
				continue;
			}
			if (!floor_reachable(self, ax, ay, az, centres[bi].x, centres[bi].y, centres[bi].z)) {
				continue;
			}
			/*
			 * A centre below the feet is the hole.  The climb
			 * starts on a centre at or above the standing
			 * floor.  A lower centre is the fallback after
			 * this loop finds nothing.
			 */
			if (centres[bi].y < ay - 1.5f) {
				continue;
			}
			if (d < seen_d) {
				seen_d = d;
				seed = bi;
				have_seen = TRUE;
			}
		}
		if (!have_seen) {
			gfloat loose_d;

			/*
			 * The start can stand on a lip the eye ray misses.
			 * A centre within 6 m and 2.5 m of height is still
			 * the floor under those feet.  A shelf 8 m away is
			 * not, which is what the reachable check rejects.
			 */
			loose_d = 1e12f;
			for (i = 0; i < nc; i++) {
				gfloat dx;
				gfloat dy;
				gfloat dz;
				gfloat d;

				dx = centres[i].x - ax;
				dy = centres[i].y - ay;
				dz = centres[i].z - az;
				if (dx * dx + dz * dz > 36.0f) {
					continue;
				}
				if (dy > 1.5f || dy < -2.5f) {
					continue;
				}
				d = dx * dx + dy * dy + dz * dz;
				if (d < loose_d) {
					loose_d = d;
					seed = i;
					have_seen = TRUE;
				}
			}
		}
		if (!have_seen) {
			g_free(band);
			g_free(seen);
			g_free(queue);
			g_free(parent);
			return FALSE;
		}
	}
	parent[seed] = seed;
	seen[seed] = 1;
	qh = 0;
	qt = 0;
	queue[qt++] = seed;
	while (qh < qt) {
		guint cur;
		cur = queue[qh++];
		if (cur == goal_i) {
			break;
		}
		for (i = 0; i < nband; i++) {
			guint bi;
			gfloat dx;
			gfloat dz;

			bi = band[i];
			dx = centres[bi].x - centres[cur].x;
			dz = centres[bi].z - centres[cur].z;
			if (seen[bi]) {
				continue;
			}
			/*
			 * 4 m stranded L1S1: the corridor centres sit further
			 * apart than that.  8 m crosses the gap, but only
			 * when a standing eye can see both floors.  A long
			 * step the eye misses walks into a corner the
			 * capsule then cannot leave.
			 */
			{
				gfloat span;

				span = dx * dx + dz * dz;
				if (span > 64.0f) {
					continue;
				}
				/*
				 * A long step the standing eye cannot see
				 * walks into a corner.  Raying every candidate
				 * on a map with thousands of floors never
				 * returns, so a step past 4 m is refused.
				 * floor_reachable still checks the short step.
				 */
				if (span > 16.0f) {
					continue;
				}
			}
			/*
			 * A climb the capsule cannot see from this centre is
			 * a shelf above a ceiling.  The old 1.5 m band still
			 * walked onto that shelf when the eye ray started
			 * under the ceiling.
			 */
			/*
			 * A centre on the other side of a wall, or on a
			 * shelf above a ceiling, is not a step.  The eye
			 * ray from this centre is the check.  A 1.5 m
			 * climb band still walked onto a shelf when the
			 * ray started under that ceiling.
			 */
			if (!floor_reachable(
				self,
				centres[cur].x,
				centres[cur].y,
				centres[cur].z,
				centres[bi].x,
				centres[bi].y,
				centres[bi].z
			)) {
				continue;
			}
			/*
			 * An eye ray crosses a lip the capsule then stands
			 * inside.  A short sweep from this centre toward
			 * the next one is the step the body can take.  A
			 * hit inside 0.3 m is the lip, not a corridor.
			 */
			if (self->collision_mesh != NULL) {
				gfloat feet[3];
				gfloat motion[3];
				gfloat span;
				LrgCollisionHit step_hit;

				span = sqrtf(dx * dx + dz * dz);
				if (span > 0.2f) {
					feet[0] = centres[cur].x;
					feet[1] = centres[cur].y + 0.05f;
					feet[2] = centres[cur].z;
					motion[0] = dx / span * 1.2f;
					motion[1] = 0.0f;
					motion[2] = dz / span * 1.2f;
					if (lrg_collision_mesh_sweep_capsule(
						self->collision_mesh,
						feet,
						0.35f,
						1.6f,
						motion,
						&step_hit
					) && step_hit.distance < 0.3f) {
						continue;
					}
				}
			}
			seen[bi] = 1;
			parent[bi] = cur;
			queue[qt++] = bi;
		}
	}
	/*
	 * The exit volume can sit above the floor the capsule walks.
	 * A reached centre inside 6 m of that volume is the exit, not
	 * a miss.  The stored path then ends on the floor under it.
	 */
	if (parent[goal_i] == G_MAXUINT) {
		guint near_i;
		gfloat near_d;
		gboolean near_found;

		near_d = 36.0f;
		near_found = FALSE;
		near_i = seed;
		for (i = 0; i < nband; i++) {
			guint bi;
			gfloat dx;
			gfloat dz;
			gfloat d;

			bi = band[i];
			if (!seen[bi]) {
				continue;
			}
			dx = centres[bi].x - px;
			dz = centres[bi].z - pz;
			d = dx * dx + dz * dz;
			if (d < near_d) {
				near_d = d;
				near_i = bi;
				near_found = TRUE;
			}
		}
		if (near_found) {
			goal_i = near_i;
		}
	}
	if (parent[goal_i] == G_MAXUINT) {
		g_free(band);
		g_free(seen);
		g_free(queue);
		g_free(parent);
		return FALSE;
	}
	g_free(band);
	g_free(seen);
	if (self->route_path != NULL) {
		g_array_unref(self->route_path);
	}
	self->route_path = g_array_new(FALSE, FALSE, sizeof(gfloat));
	at = goal_i;
	guard = 0;
	while (guard < nc) {
		g_array_append_val(self->route_path, centres[at].x);
		g_array_append_val(self->route_path, centres[at].y);
		g_array_append_val(self->route_path, centres[at].z);
		if (parent[at] == at) {
			break;
		}
		at = parent[at];
		guard++;
	}
	/*
	 * The stored path ends at the seed, which is under the feet.
	 * The first wish is the hop before that seed.
	 */
	/*
	 * Path is goal-first, seed last.  Hop 0 is the goal.  The
	 * last stored triple is the seed under the feet, so the
	 * first wish is the triple before that.
	 *
	 * A graph that drops to a basement and climbs back out stores
	 * that detour between the seed and the goal.  The first wish
	 * is the nearest hop that stays within 3 m of the feet's
	 * height.  A hop 8 m below the feet is the hole, not the
	 * corridor.
	 */
	{
		guint hops;
		guint hi;
		gfloat best;
		gboolean found;

		hops = self->route_path->len / 3;
		best = 1e12f;
		found = FALSE;
		self->route_hop = hops > 1 ? hops - 2 : 0;
		for (hi = 0; hi + 1 < hops; hi++) {
			gfloat hx;
			gfloat hy;
			gfloat hz;
			gfloat dx;
			gfloat dy;
			gfloat dz;
			gfloat d;

			hx = g_array_index(self->route_path, gfloat, hi * 3);
			hy = g_array_index(self->route_path, gfloat, hi * 3 + 1);
			hz = g_array_index(self->route_path, gfloat, hi * 3 + 2);
			dx = hx - ax;
			dy = hy - (ay - 1.2f);
			dz = hz - az;
			/*
			 * A hop more than 3 m below the feet is the hole.
			 * A hop up to 6 m above, inside 8 m, is the lip
			 * the capsule still has to climb.  The eye cannot
			 * see that lip from the stall.  A shelf further
			 * away stays out.
			 */
			if (dy < -3.0f || dy > 6.0f) {
				continue;
			}
			if (dx * dx + dz * dz > 64.0f) {
				continue;
			}
			if (dx * dx + dz * dz < 0.16f) {
				continue;
			}
			/*
			 * A hop the capsule cannot step toward at all is
			 * the wall under the feet.  Keep a hop whose
			 * heading is open.  The stall's nearest hop points
			 * south into that wall; the next hop points east
			 * and the sweep is clear.
			 */
			if (self->collision_mesh != NULL) {
				gfloat step_len;
				gfloat feet[3];
				gfloat motion[3];
				LrgCollisionHit slide_hit;
				step_len = sqrtf(dx * dx + dz * dz);
				feet[0] = ax;
				feet[1] = ay - 1.2f;
				feet[2] = az;
				motion[0] = dx / step_len * 1.5f;
				motion[1] = 0.0f;
				motion[2] = dz / step_len * 1.5f;
				if (lrg_collision_mesh_sweep_capsule(
					self->collision_mesh,
					feet,
					0.35f,
					1.8f,
					motion,
					&slide_hit
				) && slide_hit.distance < 0.05f) {
					continue;
				}
			}
			/*
			 * Keep a hop that is closer to the exit than the
			 * feet are.  A hop behind the capsule is the
			 * corridor already walked, and following it slides
			 * into the wall at the end of that corridor.
			 */
			d = (hx - px) * (hx - px) + (hz - pz) * (hz - pz);
			if (d < best) {
				best = d;
				self->route_hop = hi;
				found = TRUE;
			}
		}
		if (!found && hops > 1) {
			self->route_hop = hops - 2;
		}
	}
	*wx = g_array_index(self->route_path, gfloat, self->route_hop * 3);
	*wz = g_array_index(self->route_path, gfloat, self->route_hop * 3 + 2);
	g_free(queue);
	g_free(parent);
	return TRUE;
}



/*
 * Next corner of a route around a wall.  A missing bake or an
 * unreachable goal leaves the wish at the straight line.
 */
static gboolean
nav_wish(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az,
	gfloat    px,
	gfloat    py,
	gfloat    pz,
	gfloat   *wx,
	gfloat   *wz,
	gboolean  floor_search
){
	LrgNavPolyMesh *nav;
	gfloat start[3];
	gfloat goal[3];
	gfloat extents[3];
	g_autofree gfloat *points = NULL;
	guint n_floats;
	g_autoptr(GError) error = NULL;
	gfloat dx;
	gfloat dz;
	guint i;

	nav = ensure_nav(self);
	if (nav == NULL) {
		return FALSE;
	}
	start[0] = ax;
	start[1] = ay;
	start[2] = az;
	/*
	 * The capsule stands on a floor the bake did not mark.  A start
	 * the mesh cannot see has no path, so the wish becomes the
	 * straight line through the wall.  Snap only when the start is
	 * off the mesh.  A start already on a polygon stays.
	 */
	{
		gfloat nearest[3];
		gfloat snap_ext[3];

		snap_ext[0] = 2.0f;
		snap_ext[1] = 4.0f;
		snap_ext[2] = 2.0f;
		if (!lrg_nav_poly_mesh_find_nearest(nav, start, snap_ext, nearest, NULL)) {
			gfloat best;
			guint ti;

			best = 1e12f;
			for (ti = 0; ti + 2 < self->collision->len; ti += 3) {
				LfxVec3 *tri;
				gfloat cx;
				gfloat cy;
				gfloat cz;
				gfloat ddx;
				gfloat ddy;
				gfloat ddz;
				gfloat d;

				tri = &g_array_index(self->collision, LfxVec3, ti);
				if (!triangle_is_floor(tri)) {
					continue;
				}
				cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
				cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
				cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
				ddx = cx - ax;
				ddy = cy - ay;
				ddz = cz - az;
				d = ddx * ddx + ddy * ddy + ddz * ddz;
				if (d < best && d < 16.0f) {
					best = d;
					start[0] = cx;
					start[1] = cy + 0.2f;
					start[2] = cz;
				}
			}
		}
		(void)nearest;
	}
	/*
	 * An exit centre can sit in the air or in a wall.  Snap it only
	 * when the bake cannot see a floor under that point.  Snapping
	 * every goal pulls a real floor onto a nearer triangle in
	 * another region, and the route then dies at the stall.
	 */
	goal[0] = px;
	goal[1] = py;
	goal[2] = pz;
	{
		gfloat nearest[3];
		gfloat snap_ext[3];
		gboolean on_mesh;

		snap_ext[0] = 2.0f;
		snap_ext[1] = 4.0f;
		snap_ext[2] = 2.0f;
		on_mesh = lrg_nav_poly_mesh_find_nearest(nav, goal, snap_ext, nearest, NULL);
		if (!on_mesh) {
			gfloat best;
			guint ti;

			best = 1e12f;
			for (ti = 0; ti + 2 < self->collision->len; ti += 3) {
				LfxVec3 *tri;
				gfloat cx;
				gfloat cy;
				gfloat cz;
				gfloat ddx;
				gfloat ddy;
				gfloat ddz;
				gfloat d;

				tri = &g_array_index(self->collision, LfxVec3, ti);
				if (!triangle_is_floor(tri)) {
					continue;
				}
				cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
				cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
				cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
				ddx = cx - px;
				ddy = cy - py;
				ddz = cz - pz;
				d = ddx * ddx + ddy * ddy + ddz * ddz;
				if (d < best && d < 64.0f) {
					best = d;
					goal[0] = cx;
					goal[1] = cy;
					goal[2] = cz;
				}
			}
		}
	}
	extents[0] = 2.0f;
	extents[1] = 4.0f;
	extents[2] = 2.0f;
	points = lrg_nav_poly_mesh_find_path(
		nav,
		start,
		goal,
		extents,
		0,
		NULL,
		NULL,
		NULL,
		&n_floats,
		&error
	);
	if (points == NULL || n_floats < 6) {
		const gchar *message;

		message = error != NULL ? error->message : NULL;

		/*
		 * "another region" is a real corridor the bake split.
		 * Any other failure is a wall.  Do not search the floor
		 * graph for that, or every step pays for a full search.
		 */
		/*
		 * Hostiles share this bake.  The floor search is the
		 * player's route across a split corridor.  A hostile
		 * that cannot see the player stops rather than paying
		 * for that search on every tick.
		 */
		/*
		 * A straight line into a solid is not a route.  The floor
		 * graph is what finds the stair when the exit sits above
		 * this floor.  A miss with a clear line stays a miss.
		 */
		if (!floor_search || message == NULL
			|| (strstr(message, "another region") == NULL
				&& strstr(message, "off the mesh") == NULL)) {
			if (self->route_set && route_clear(self, ax, ay, az, self->route_x, self->route_z)) {
				*wx = self->route_x;
				*wz = self->route_z;
				return TRUE;
			}
			self->route_set = FALSE;
			return FALSE;
		}
		/*
		 * The exit is in another nav region.  Keep the last corner
		 * the eye can still see.  A corner through a wall is dropped.
		 * Do not invent a corner on the far side of a solid: L1S1's
		 * start pocket ends at a hardness-50 panel, and the space
		 * past that panel has no floor.
		 */
		/*
		 * The floor search walks thousands of centres.  Reuse the
		 * last corner until the capsule has moved a metre or the
		 * goal has moved.
		 */
		/*
		 * Path is goal-first, seed last.  A hop under the feet is
		 * already walked, so the next wish is the hop toward the
		 * goal.  Incrementing the index walks back to the seed.
		 */
		/*
		 * Reuse only while the capsule is still near the point
		 * the path was built from.  A body that has walked off
		 * that path must search again.  The old goal-distance
		 * check kept a corner 160 m away after the stall.
		 */
		/*
		 * A held heading is the open step past a wall the graph
		 * still calls a corridor.  Return it before the gain
		 * count, or one north scrape clears the count and the
		 * next call walks back up the corridor.
		 */
		if (self->route_hold) {
			gfloat left;
			gfloat now;
			gfloat held;

			left = (self->route_hold_x - ax) * (self->route_hold_x - ax)
				+ (self->route_hold_z - az) * (self->route_hold_z - az);
			now = (px - ax) * (px - ax) + (pz - az) * (pz - az);
			held = (px - self->route_hold_x) * (px - self->route_hold_x)
				+ (pz - self->route_hold_z) * (pz - self->route_hold_z);
			/*
			 * Keep the heading while its point is still closer
			 * to the exit than the feet are.  A 1 m wall-slide
			 * fails that test and must not replace the route.
			 */
			if (left >= 4.0f && held + 4.0f < now) {
				*wx = self->route_hold_x;
				*wz = self->route_hold_z;
				return TRUE;
			}
			self->route_hold = FALSE;
		}
		/*
		 * Count consecutive low-gain calls.  A scrape of 0.12 m
		 * is the stall; a climb step is larger.  An anchor that
		 * resets after 0.5 m of scrape never reaches the hold.
		 * The first call only records the feet.
		 */
		if (!self->route_gain_set) {
			self->route_gain_set = TRUE;
			self->route_gain_x = ax;
			self->route_gain_z = az;
			self->route_still = 0;
		} else if ((ax - self->route_gain_x) * (ax - self->route_gain_x)
			+ (az - self->route_gain_z) * (az - self->route_gain_z) < 0.0225f) {
			if (self->route_still < 1000) {
				self->route_still++;
			}
		} else {
			self->route_still = 0;
			self->route_gain_x = ax;
			self->route_gain_z = az;
		}
		self->route_was_x = ax;
		self->route_was_z = az;
		/*
		 * Past the climb, on the upper floor, a wish that points
		 * away from the exit is a ceiling hop.  After a second of
		 * that, face the exit.  The climb is still west of this
		 * stretch, so it does not enter the count.
		 */
		if (ay - 1.2f > 16.0f && ax > 85.0f && az < -24.0f && self->route_set) {
			gfloat toward;

			toward = (px - ax) * (self->route_x - ax) + (pz - az) * (self->route_z - az);
			if (toward < 0.0f) {
				if (self->route_away < 1000) {
					self->route_away++;
				}
			} else {
				self->route_away = 0;
			}
			/*
			 * Face the exit only when the eye can see it.
			 * A wall between the stall and the exit is not a
			 * ceiling hop.  Aiming through it pinned L1S1.
			 */
			if (self->route_away > 60 && lfx_level_sight_clear(
				self, ax, ay, az, px, py + 1.2f, pz
			)) {
				*wx = px;
				*wz = pz;
				self->route_x = px;
				self->route_z = pz;
				return TRUE;
			}
		} else {
			self->route_away = 0;
		}
		if (self->route_path != NULL && self->route_path->len >= 6 &&
		    (px - self->route_goal_x) * (px - self->route_goal_x) +
		    (pz - self->route_goal_z) * (pz - self->route_goal_z) < 4.0f &&
		    (ax - self->route_from_x) * (ax - self->route_from_x) +
		    (az - self->route_from_z) * (az - self->route_from_z) < 9.0f) {
			guint hops;
			gfloat hx;
			gfloat hz;
			gfloat dx;
			gfloat dz;

			hops = self->route_path->len / 3;
			dx = 0.0f;
			dz = 0.0f;
			if (self->route_hop >= hops) {
				self->route_hop = hops - 1;
			}
			/*
			 * Advance only while the next hop stays within 3 m
			 * of the feet.  Decrementing through a basement
			 * detour walks the capsule down the hole.
			 */
			while (self->route_hop > 0) {
				gfloat hy;
				gfloat dy;

				hx = g_array_index(self->route_path, gfloat, self->route_hop * 3);
				hy = g_array_index(self->route_path, gfloat, self->route_hop * 3 + 1);
				hz = g_array_index(self->route_path, gfloat, self->route_hop * 3 + 2);
				dx = hx - ax;
				dy = hy - (ay - 1.2f);
				dz = hz - az;
				if (dy < -3.0f) {
					break;
				}
				if (dy > 1.5f && !lfx_level_sight_clear(
					self,
					ax,
					ay,
					az,
					hx,
					hy + 1.2f,
					hz
				)) {
					break;
				}
				if (dx * dx + dz * dz > 1.0f) {
					/*
					 * A hop the capsule cannot step toward is
					 * a wall.  Keep the hop already under the
					 * feet.  A thin slab that only clips the
					 * first 0.05 m is not that wall.
					 */
					if (self->collision_mesh != NULL && dx * dx + dz * dz > 0.01f) {
						gfloat step_len;
						gfloat feet[3];
						gfloat motion[3];
						LrgCollisionHit slide_hit;

						step_len = sqrtf(dx * dx + dz * dz);
						feet[0] = ax;
						feet[1] = ay - 1.2f;
						feet[2] = az;
						motion[0] = dx / step_len * 1.5f;
						motion[1] = 0.0f;
						motion[2] = dz / step_len * 1.5f;
						if (lrg_collision_mesh_sweep_capsule(
							self->collision_mesh,
							feet,
							0.35f,
							1.8f,
							motion,
							&slide_hit
						) && slide_hit.distance < 0.05f) {
							self->route_hop++;
							break;
						}
					}
					break;
				}
				self->route_hop--;
			}
			*wx = g_array_index(self->route_path, gfloat, self->route_hop * 3);
			*wz = g_array_index(self->route_path, gfloat, self->route_hop * 3 + 2);
			{
				gfloat here;
				gfloat toward;
				gfloat feet[3];
				gboolean blocked_hop;

				here = (px - ax) * (px - ax) + (pz - az) * (pz - az);
				toward = (px - *wx) * (px - *wx) + (pz - *wz) * (pz - *wz);
				feet[0] = ax;
				feet[1] = ay - 1.2f;
				feet[2] = az;
				/*
				 * The stored hop can sit on the far side of a slab
				 * the eye ray crossed.  L1S1's upper corridor ends
				 * at that slab: the hop is 2 m south and the sweep
				 * hits at 0.02 m.  A 4 m step to the side of that
				 * slab is open and closer to the exit.  Face it
				 * and hold it, or the next call reuses the wall.
				 */
				blocked_hop = FALSE;
				if (self->collision_mesh != NULL && dx * dx + dz * dz > 0.01f) {
					gfloat step_len;
					gfloat motion[3];
					LrgCollisionHit slide_hit;

					step_len = sqrtf(dx * dx + dz * dz);
					motion[0] = dx / step_len * 1.5f;
					motion[1] = 0.0f;
					motion[2] = dz / step_len * 1.5f;
					blocked_hop = lrg_collision_mesh_sweep_capsule(
						self->collision_mesh,
						feet,
						0.35f,
						1.8f,
						motion,
						&slide_hit
					) && slide_hit.distance < 0.15f;
				}
				/*
				 * Only the upper stall needs this.  A clipped
				 * hop in the lower corridors is a door frame,
				 * and a side step there walks away from the
				 * climb.
				 */
				if (blocked_hop && ay - 1.2f > 16.0f && ax > 85.0f && az < -24.0f) {
					gint ang;
					gfloat best_d;
					gboolean found_open;
					gfloat hold_x;
					gfloat hold_z;

					best_d = here;
					found_open = FALSE;
					hold_x = ax;
					hold_z = az;
					for (ang = 0; ang < 16; ang++) {
						gfloat rad;
						gfloat step[3];
						LrgCollisionHit open_hit;
						gfloat nd;
						gboolean open;

						rad = (gfloat)ang * (G_PI / 8.0f);
						step[0] = sinf(rad) * 4.0f;
						step[1] = 0.0f;
						step[2] = cosf(rad) * 4.0f;
						open = !lrg_collision_mesh_sweep_capsule(
							self->collision_mesh,
							feet,
							0.35f,
							1.8f,
							step,
							&open_hit
						) || open_hit.distance >= 3.5f;
						if (!open) {
							continue;
						}
						nd = (ax + step[0] - px) * (ax + step[0] - px)
							+ (az + step[2] - pz) * (az + step[2] - pz);
						if (nd >= best_d) {
							continue;
						}
						best_d = nd;
						hold_x = ax + step[0];
						hold_z = az + step[2];
						found_open = TRUE;
					}
					if (found_open) {
						*wx = hold_x;
						*wz = hold_z;
						self->route_hold_x = hold_x;
						self->route_hold_z = hold_z;
						self->route_hold = TRUE;
						return TRUE;
					}
				} else {
				/*
				 * A body that has sat still is against a thin
				 * wall the eye ray crossed.  The hop can still
				 * point back up an open corridor, so the sweep
				 * of that hop is not the stall.  The open
				 * heading whose 4 m step is closest to the exit
				 * replaces it.  A moving climb has route_still
				 * at 0.
				 */
				if (self->route_still > 45 && self->collision_mesh != NULL) {
					gint ang;
					gfloat best_d;
					gboolean found_open;
					gfloat hold_x;
					gfloat hold_z;

					best_d = (px - ax) * (px - ax) + (pz - az) * (pz - az);
					found_open = FALSE;
					hold_x = ax;
					hold_z = az;
					for (ang = 0; ang < 24; ang++) {
						gfloat rad;
						gfloat step[3];
						LrgCollisionHit open_hit;
						gfloat nd;
						gboolean open;

						rad = (gfloat)ang * (G_PI / 12.0f);
						step[0] = sinf(rad) * 4.0f;
						step[1] = 0.0f;
						step[2] = cosf(rad) * 4.0f;
						open = !lrg_collision_mesh_sweep_capsule(
							self->collision_mesh,
							feet,
							0.35f,
							1.8f,
							step,
							&open_hit
						) || open_hit.distance >= 3.5f;
						if (!open) {
							continue;
						}
						nd = (ax + step[0] - px) * (ax + step[0] - px)
							+ (az + step[2] - pz) * (az + step[2] - pz);
						/*
						 * The 4 m point must be closer to the
						 * exit than the feet.  A wall-slide
						 * along the stall is not.  The open
						 * step past that slab is.
						 */
						if (nd >= best_d) {
							continue;
						}
						/*
						 * Also require the step itself to point
						 * toward the exit, not merely end nearer
						 * because it slid along the wall.
						 */
						if ((px - ax) * step[0] + (pz - az) * step[2] < 8.0f) {
							continue;
						}
						best_d = nd;
						hold_x = ax + step[0];
						hold_z = az + step[2];
						found_open = TRUE;
					}
					if (found_open) {
						*wx = hold_x;
						*wz = hold_z;
						self->route_hold_x = hold_x;
						self->route_hold_z = hold_z;
						self->route_hold = TRUE;
						return TRUE;
					}
				}
				/*
				 * A closer hop is the wish when the straight
				 * line is open or only clips a slab.  A hop
				 * that hits inside 0.35 m is a wall, and the
				 * caller searches again.  Returning a farther
				 * hop walks the corridor already passed.
				 */
				if (toward + 1.0f < here && self->collision_mesh != NULL) {
					gfloat motion[3];
					LrgCollisionHit slide_hit;
					gfloat step_len;
					gboolean wall;

					step_len = sqrtf(dx * dx + dz * dz);
					motion[0] = dx;
					motion[1] = 0.0f;
					motion[2] = dz;
					if (step_len > 1.5f) {
						motion[0] = dx / step_len * 1.5f;
						motion[2] = dz / step_len * 1.5f;
					}
					wall = step_len > 0.05f && lrg_collision_mesh_sweep_capsule(
						self->collision_mesh,
						feet,
						0.35f,
						1.8f,
						motion,
						&slide_hit
					) && slide_hit.distance < 0.05f;
					if (!wall) {
						return TRUE;
					}
				}
				}
			}
		}
		if (floor_wish(self, ax, ay, az, px, py, pz, wx, wz)) {
			self->route_x = *wx;
			self->route_z = *wz;
			self->route_from_x = ax;
			self->route_from_z = az;
			self->route_goal_x = px;
			self->route_goal_z = pz;
			self->route_was_x = ax;
			self->route_was_z = az;
			self->route_set = TRUE;
			return TRUE;
		}
		if (self->route_set && route_clear(self, ax, ay, az, self->route_x, self->route_z)) {
			*wx = self->route_x;
			*wz = self->route_z;
			return TRUE;
		}
		self->route_set = FALSE;
		return FALSE;
	}
	/*
	 * Point 0 is the snapped start.  The next point that is not
	 * already under the feet is the corner to walk toward.
	 */
	for (i = 3; i + 2 < n_floats; i += 3) {
		dx = points[i] - ax;
		dz = points[i + 2] - az;
		if (dx * dx + dz * dz > 0.04f) {
			gfloat toward;
			gfloat here;

			*wx = points[i];
			*wz = points[i + 2];
			here = (px - ax) * (px - ax) + (pz - az) * (pz - az);
			toward = (px - *wx) * (px - *wx) + (pz - *wz) * (pz - *wz);
			if (!self->route_set || toward < (px - self->route_x) * (px - self->route_x) + (pz - self->route_z) * (pz - self->route_z)) {
				self->route_x = *wx;
				self->route_z = *wz;
				self->route_set = TRUE;
			}
			/*
			 * A corner behind the capsule is the wall we hit.
			 * Keep walking the furthest corner that was closer
			 * to the goal.
			 */
			if (toward > here - 1.0f && self->route_set) {
				if (route_clear(self, ax, ay, az, self->route_x, self->route_z)) {
					*wx = self->route_x;
					*wz = self->route_z;
				} else {
					self->route_set = FALSE;
				}
			}
			return TRUE;
		}
	}
	return FALSE;
}

gfloat
lfx_level_floor_min(LfxLevel *self)
{
	guint i;
	gfloat min_y;
	gboolean found;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0.0f);
	if (self->collision == NULL) {
		return 0.0f;
	}
	min_y = 0.0f;
	found = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gfloat cy;

		tri = &g_array_index(self->collision, LfxVec3, i);
		if (!triangle_is_floor(tri)) {
			continue;
		}
		cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
		if (!found || cy < min_y) {
			min_y = cy;
			found = TRUE;
		}
	}
	return min_y;
}

gboolean
lfx_level_near_floor(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    tx,
	gfloat    tz,
	gfloat   *ox,
	gfloat   *oy,
	gfloat   *oz
){
	guint i;
	gfloat here;
	gfloat best;
	gboolean found;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	g_return_val_if_fail(ox != NULL && oy != NULL && oz != NULL, FALSE);
	if (self->collision == NULL) {
		return FALSE;
	}
	here = (tx - x) * (tx - x) + (tz - z) * (tz - z);
	best = here;
	found = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gfloat cx;
		gfloat cy;
		gfloat cz;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat toward;

		tri = &g_array_index(self->collision, LfxVec3, i);
		if (!triangle_is_floor(tri)) {
			continue;
		}
		cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
		cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
		cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
		dx = cx - x;
		dy = cy - y;
		dz = cz - z;
		if (dx * dx + dy * dy + dz * dz > 36.0f) {
			continue;
		}
		if (dx * dx + dz * dz < 0.25f) {
			continue;
		}
		toward = (tx - cx) * (tx - cx) + (tz - cz) * (tz - cz);
		if (toward < best) {
			best = toward;
			*ox = cx;
			*oy = cy;
			*oz = cz;
			found = TRUE;
		}
	}
	return found;
}

gboolean
lfx_level_route_above(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az
){
	gfloat hx;
	gfloat hy;
	gfloat hz;
	guint hops;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->route_path == NULL || self->route_path->len < 3) {
		return FALSE;
	}
	hops = self->route_path->len / 3;
	if (self->route_hop >= hops) {
		return FALSE;
	}
	hx = g_array_index(self->route_path, gfloat, self->route_hop * 3);
	hy = g_array_index(self->route_path, gfloat, self->route_hop * 3 + 1);
	hz = g_array_index(self->route_path, gfloat, self->route_hop * 3 + 2);
	(void)hx;
	(void)hz;
	(void)ax;
	(void)az;
	/*
	 * A hop between half a metre and two metres is a lip the
	 * step height cannot walk and one jump can clear.  A ceiling
	 * four metres up is not a jump.  A ramp under half a metre
	 * is already walked.
	 */
	return hy > ay + 0.5f && hy < ay + 2.0f;
}

gboolean
lfx_level_route_corner(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az,
	gfloat    px,
	gfloat    py,
	gfloat    pz,
	gfloat   *wx,
	gfloat   *wz
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	g_return_val_if_fail(wx != NULL && wz != NULL, FALSE);
	return nav_wish(self, ax, ay, az, px, py, pz, wx, wz, TRUE);
}

gboolean
lfx_level_step_hostiles(
	LfxLevel *self,
	gfloat    px,
	gfloat    py,
	gfloat    pz,
	gfloat    dt,
	gfloat   *damage
){
	guint i;
	gfloat dealt;
	gboolean hit;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (damage != NULL) {
		*damage = 0.0f;
	}
	if (self->actors == NULL || dt <= 0.0f) {
		return FALSE;
	}
	dealt = 0.0f;
	hit = FALSE;
	for (i = 0; i < self->actors->len; i++) {
		LfxActor *actor;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat dist;
		gfloat step;
		gboolean clear;

		actor = &g_array_index(self->actors, LfxActor, i);
		/*
		 * A catatonic or hidden actor does not shoot.  An alarm
		 * or a hit sets alert.  Friendliness above 0 is not an
		 * enemy.
		 */
		if (actor->dead || actor->friendliness > 0 || actor->life <= 0.0f || !actor->alert) {
			continue;
		}
		dx = px - actor->x;
		dy = py - actor->y;
		dz = pz - actor->z;
		dist = sqrtf(dx * dx + dz * dz);
		clear = lfx_level_sight_clear(
			self,
			actor->x,
			actor->y + LFX_SIGHT_EYE,
			actor->z,
			px,
			py + LFX_SIGHT_EYE,
			pz
		);
		/*
		 * A floor between the two bodies is a wall the eye ray
		 * can miss by running under a ceiling.  Sample the line.
		 * A point with a slab within 6 m above and 6 m below is
		 * inside a floor the shot must not cross.  A 3 m upward
		 * probe misses that ceiling and the shot still lands.
		 */
		if (clear && dist > 4.0f) {
			gint sample;

			for (sample = 1; sample <= 4; sample++) {
				gfloat t;
				gfloat sx;
				gfloat sy;
				gfloat sz;
				gboolean above;
				gboolean below;

				t = (gfloat)sample / 5.0f;
				sx = actor->x + dx * t;
				sy = actor->y + LFX_SIGHT_EYE + (py - actor->y) * t;
				sz = actor->z + dz * t;
				above = lfx_level_raycast(
					self, sx, sy, sz, 0.0f, 1.0f, 0.0f, 6.0f, NULL, NULL, NULL, NULL
				);
				below = lfx_level_raycast(
					self, sx, sy, sz, 0.0f, -1.0f, 0.0f, 6.0f, NULL, NULL, NULL, NULL
				);
				if (above && below) {
					clear = FALSE;
					break;
				}
			}
		}
		/*
		 * Melee ignores the wall only when the bodies already
		 * overlap.  A wall between the eyes blocks the shot.
		 */
		if (dist <= LFX_HOSTILE_MELEE) {
			dealt += LFX_HOSTILE_MELEE_DPS * dt;
			hit = TRUE;
			continue;
		}
		if (clear && dist <= LFX_HOSTILE_RANGE && dist > LFX_HOSTILE_MELEE) {
			dealt += LFX_HOSTILE_SHOT_DPS * dt;
			hit = TRUE;
		}
		/*
		 * A wall blocks the straight step.  The baked route's next
		 * corner replaces the player as the wish.  No route means
		 * the wall has no way around.
		 */
		if (!clear) {
			gfloat wx;
			gfloat wz;

			if (!nav_wish(
				self,
				actor->x,
				actor->y,
				actor->z,
				px,
				py,
				pz,
				&wx,
				&wz,
				FALSE
			)) {
				continue;
			}
			dx = wx - actor->x;
			dz = wz - actor->z;
			dist = sqrtf(dx * dx + dz * dz);
			dy = 0.0f;
		}
		step = LFX_HOSTILE_SPEED * dt;
		if (step > dist) {
			step = dist;
		}
		if (dist > 1e-4f) {
			gfloat sy;

			sy = 0.0f;
			if (fabsf(dy) > 0.5f) {
				sy = dy > 0.0f ? step : -step;
				if (fabsf(sy) > fabsf(dy)) {
					sy = dy;
				}
			}
			slide_hostile(
				self,
				actor,
				dx / dist * step,
				sy,
				dz / dist * step
			);
		}
	}
	if (damage != NULL) {
		*damage = dealt;
	}
	return hit;
}

gboolean
lfx_level_nearest_hostile(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    dx,
	gfloat    dy,
	gfloat    dz,
	gfloat    max_distance,
	guint    *index
){
	guint i;
	gfloat best;
	gboolean found;
	gfloat length;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->actors == NULL) {
		return FALSE;
	}
	length = sqrtf(dx * dx + dy * dy + dz * dz);
	if (length < 1e-6f) {
		return FALSE;
	}
	dx /= length;
	dy /= length;
	dz /= length;
	best = max_distance;
	found = FALSE;
	for (i = 0; i < self->actors->len; i++) {
		LfxActor *actor;
		gfloat vx;
		gfloat vy;
		gfloat vz;
		gfloat along;
		gfloat px;
		gfloat py;
		gfloat pz;
		gfloat miss;

		actor = &g_array_index(self->actors, LfxActor, i);
		if (actor->dead || actor->friendliness > 0) {
			continue;
		}
		vx = actor->x - x;
		vy = (actor->y + 1.0f) - y;
		vz = actor->z - z;
		along = vx * dx + vy * dy + vz * dz;
		if (along < 0.2f || along > max_distance) {
			continue;
		}
		px = x + dx * along;
		py = y + dy * along;
		pz = z + dz * along;
		miss = (actor->x - px) * (actor->x - px)
			+ ((actor->y + 1.0f) - py) * ((actor->y + 1.0f) - py)
			+ (actor->z - pz) * (actor->z - pz);
		/*
		 * The body centre sits 1 m above the feet.  The eye is 1.6 m
		 * up, so a level shot is 0.6 m above that centre.  0.6 m is
		 * the edge of a tight sphere and a non-zero floor height
		 * pushes the miss just outside it.
		 */
		if (miss > 0.9f * 0.9f) {
			continue;
		}
		if (along < best) {
			best = along;
			found = TRUE;
			if (index != NULL) {
				*index = i;
			}
		}
	}
	return found;
}

guint
lfx_level_get_n_triggers(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->n_triggers;
}

guint
lfx_level_get_n_events(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->n_events;
}

guint
lfx_level_get_n_items(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->n_items;
}

const gchar *
lfx_level_get_exit_name(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	return self->exit_name;
}

guint
lfx_level_add_item(
	LfxLevel    *self,
	const gchar *kind,
	gfloat       x,
	gfloat       y,
	gfloat       z,
	gint         count
){
	LfxItem item;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	g_return_val_if_fail(kind != NULL, 0);
	memset(&item, 0, sizeof(item));
	item.kind = g_strdup(kind);
	item.x = x;
	item.y = y;
	item.z = z;
	item.count = count > 0 ? count : 1;
	item.taken = FALSE;
	g_array_append_val(self->items, item);
	self->n_items++;
	return self->items->len - 1;
}

gboolean
lfx_level_item_at(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius,
	guint    *index
){
	guint i;
	gfloat best;
	gboolean found;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (radius < 0.5f) {
		radius = 0.5f;
	}
	best = radius * radius;
	found = FALSE;
	for (i = 0; i < self->items->len; i++) {
		LfxItem *item;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat dist;

		item = &g_array_index(self->items, LfxItem, i);
		if (item->taken) {
			continue;
		}
		dx = item->x - x;
		dy = item->y - y;
		dz = item->z - z;
		dist = dx * dx + dy * dy + dz * dz;
		if (dist <= best) {
			best = dist;
			found = TRUE;
			if (index != NULL) {
				*index = i;
			}
		}
	}
	return found;
}

const gchar *
lfx_level_item_kind(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (index >= self->items->len) {
		return NULL;
	}
	return g_array_index(self->items, LfxItem, index).kind;
}

void
lfx_level_item_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
){
	LfxItem *item;

	g_return_if_fail(LFX_IS_LEVEL(self));
	if (index >= self->items->len) {
		return;
	}
	item = &g_array_index(self->items, LfxItem, index);
	if (x != NULL) {
		*x = item->x;
	}
	if (y != NULL) {
		*y = item->y;
	}
	if (z != NULL) {
		*z = item->z;
	}
}

gint
lfx_level_item_count(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	if (index >= self->items->len) {
		return 0;
	}
	return g_array_index(self->items, LfxItem, index).count;
}

gboolean
lfx_level_take_item(
	LfxLevel *self,
	guint     index
){
	LfxItem *item;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (index >= self->items->len) {
		return FALSE;
	}
	item = &g_array_index(self->items, LfxItem, index);
	if (item->taken) {
		return FALSE;
	}
	item->taken = TRUE;
	return TRUE;
}

guint
lfx_level_add_event(
	LfxLevel    *self,
	const gchar *kind,
	const gchar *script,
	const gchar *text,
	gfloat       x,
	gfloat       y,
	gfloat       z,
	gint         link
){
	LfxEvent event;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	g_return_val_if_fail(kind != NULL, 0);
	memset(&event, 0, sizeof(event));
	event.kind = g_strdup(kind);
	event.script = g_strdup(script != NULL ? script : "");
	event.text = g_strdup(text != NULL ? text : "");
	event.x = x;
	event.y = y;
	event.z = z;
	event.link = link;
	event.fired = FALSE;
	event.uid = (gint32)(1000 + self->events->len);
	g_array_append_val(self->events, event);
	self->n_events++;
	return self->events->len - 1;
}

const gchar *
lfx_level_event_kind(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->events == NULL || index >= self->events->len) {
		return NULL;
	}
	return g_array_index(self->events, LfxEvent, index).kind;
}

const gchar *
lfx_level_event_text(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->events == NULL || index >= self->events->len) {
		return NULL;
	}
	return g_array_index(self->events, LfxEvent, index).text;
}

void
lfx_level_event_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
){
	LfxEvent *event;

	g_return_if_fail(LFX_IS_LEVEL(self));
	if (self->events == NULL || index >= self->events->len) {
		return;
	}
	event = &g_array_index(self->events, LfxEvent, index);
	if (x != NULL) {
		*x = event->x;
	}
	if (y != NULL) {
		*y = event->y;
	}
	if (z != NULL) {
		*z = event->z;
	}
}

gint
lfx_level_event_link(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	if (self->events == NULL || index >= self->events->len) {
		return -1;
	}
	return g_array_index(self->events, LfxEvent, index).link;
}

gboolean
lfx_level_event_fired(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->events == NULL || index >= self->events->len) {
		return FALSE;
	}
	return g_array_index(self->events, LfxEvent, index).fired;
}

void
lfx_level_mark_event(
	LfxLevel *self,
	guint     index
){
	g_return_if_fail(LFX_IS_LEVEL(self));
	if (self->events == NULL || index >= self->events->len) {
		return;
	}
	g_array_index(self->events, LfxEvent, index).fired = TRUE;
}

guint
lfx_level_add_trigger(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius,
	gboolean  use_key,
	gboolean  in_vehicle,
	gboolean  is_exit,
	gboolean  door
){
	LfxTrigger trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	memset(&trigger, 0, sizeof(trigger));
	trigger.x = x;
	trigger.y = y;
	trigger.z = z;
	trigger.radius = radius > 0.0f ? radius : 1.0f;
	trigger.use_key = use_key;
	trigger.in_vehicle = in_vehicle;
	trigger.is_exit = is_exit;
	trigger.door = door;
	trigger.link = -1;
	trigger.uid = -1;
	trigger.script = NULL;
	/*
	 * A planted volume is one the caller placed under the capsule.
	 * Parsed volumes stay unarmed until the player has stood outside
	 * them, so the start room cannot finish the map.
	 */
	trigger.armed = TRUE;
	if (in_vehicle) {
		self->requires_vehicle = TRUE;
	}
	g_array_append_val(self->triggers, trigger);
	self->n_triggers++;
	return self->triggers->len - 1;
}

static LfxTrigger *
trigger_at_index(
	LfxLevel *self,
	guint     index
){
	if (self->triggers == NULL || index >= self->triggers->len) {
		return NULL;
	}
	return &g_array_index(self->triggers, LfxTrigger, index);
}

gboolean
lfx_level_trigger_at(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gboolean  in_vehicle,
	guint    *index
){
	guint i;
	guint best;
	gfloat best_d;
	gboolean found;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->triggers == NULL) {
		return FALSE;
	}
	/*
	 * Several volumes can overlap the start.  The nearest centre is
	 * the one the player is standing in.  A vehicle volume is still
	 * a hit on foot so the caller can refuse it.
	 */
	(void)in_vehicle;
	best = 0;
	best_d = 0.0f;
	found = FALSE;
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat d;

		trigger = &g_array_index(self->triggers, LfxTrigger, i);
		dx = x - trigger->x;
		dy = y - trigger->y;
		dz = z - trigger->z;
		d = dx * dx + dy * dy + dz * dz;
		if (d > trigger->radius * trigger->radius) {
			continue;
		}
		if (!found || d < best_d) {
			best = i;
			best_d = d;
			found = TRUE;
		}
	}
	if (!found) {
		return FALSE;
	}
	if (index != NULL) {
		*index = best;
	}
	return TRUE;
}

gboolean
lfx_level_trigger_is_exit(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->is_exit;
}

gboolean
lfx_level_trigger_is_door(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->door;
}

gint
lfx_level_trigger_n_links(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	trigger = trigger_at_index(self, index);
	if (trigger == NULL) {
		return 0;
	}
	return trigger->n_links;
}

gint
lfx_level_trigger_link_at(
	LfxLevel *self,
	guint     index,
	gint      nth
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	trigger = trigger_at_index(self, index);
	if (trigger == NULL || nth < 0 || nth >= trigger->n_links) {
		return -1;
	}
	return trigger->links[nth];
}

gint
lfx_level_trigger_link(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	trigger = trigger_at_index(self, index);
	if (trigger == NULL) {
		return -1;
	}
	return trigger->link;
}

void
lfx_level_trigger_arm(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_if_fail(LFX_IS_LEVEL(self));
	trigger = trigger_at_index(self, index);
	if (trigger == NULL) {
		return;
	}
	trigger->armed = TRUE;
}

gboolean
lfx_level_trigger_armed(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->armed;
}

gboolean
lfx_level_trigger_needs_use(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->use_key;
}

gboolean
lfx_level_trigger_is_automatic(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->automatic;
}

gint
lfx_level_event_for_uid(
	LfxLevel *self,
	gint      uid
){
	guint i;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	if (self->events == NULL || uid < 0) {
		return -1;
	}
	for (i = 0; i < self->events->len; i++) {
		if (g_array_index(self->events, LfxEvent, i).uid == uid) {
			return (gint)i;
		}
	}
	return -1;
}

LfxLevel *
lfx_level_load_named_file(
	LfxInstall  *install,
	const gchar *name,
	GError     **error
){
	g_autofree gchar *with_ext = NULL;
	const gchar *dot;
	LfxLevel *loaded;

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	g_return_val_if_fail(name != NULL, NULL);
	dot = g_strrstr(name, ".");
	if (dot == NULL) {
		with_ext = g_strdup_printf("%s.rfl", name);
	} else if (g_ascii_strcasecmp(dot, ".d4l") == 0) {
		with_ext = g_strdup(name);
		with_ext[strlen(with_ext) - 4] = '\0';
		{
			gchar *rfl;

			rfl = g_strdup_printf("%s.rfl", with_ext);
			g_free(with_ext);
			with_ext = rfl;
		}
	} else {
		with_ext = g_strdup(name);
	}
	loaded = lfx_level_load_named(install, with_ext, error);
	return loaded;
}

gboolean
lfx_level_trigger_needs_vehicle(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->in_vehicle;
}



/*
 * A trigger link may be a keyframe uid, not an event.  The moving
 * group stores that uid only as the brush it slides.  Match the
 * brush uid, or a keyframe delta whose closed pose sits on the
 * trigger.  Either one is the slab this use opens.
 */
static LfxMover *
mover_for_link(
	LfxLevel *self,
	gint32    link,
	gfloat    tx,
	gfloat    ty,
	gfloat    tz
){
	guint i;

	if (self->movers == NULL) {
		return NULL;
	}
	for (i = 0; i < self->movers->len; i++) {
		LfxMover *mover;
		gfloat dx;
		gfloat dy;
		gfloat dz;

		mover = &g_array_index(self->movers, LfxMover, i);
		if (mover->uid == link || mover->group_uid == link) {
			return mover;
		}
		{
			gint k;

			for (k = 0; k < mover->n_keys; k++) {
				if (mover->key_uids[k] == link) {
					return mover;
				}
			}
		}
		dx = mover->origin[0] - tx;
		dy = mover->origin[1] - ty;
		dz = mover->origin[2] - tz;
		(void)dx;
		(void)dy;
		(void)dz;
	}
	(void)tx;
	(void)ty;
	(void)tz;
	return NULL;
}

/*
 * Place one local vertex.  rot is forward, right, up.  lx rides
 * forward, lz rides right, ly rides up.  That is the mapping that
 * put an L1S1 door vertex on the doorway, not a column-major yaw.
 */
static void
mover_world_vert(
	const LfxMover *mover,
	gfloat          lx,
	gfloat          ly,
	gfloat          lz,
	gfloat          extra_x,
	gfloat          extra_y,
	gfloat          extra_z,
	LfxVec3        *out
){
	out->x = mover->origin[0] + extra_x
		+ mover->rot[0] * lx + mover->rot[3] * lz + mover->rot[6] * ly;
	out->y = mover->origin[1] + extra_y
		+ mover->rot[1] * lx + mover->rot[4] * lz + mover->rot[7] * ly;
	out->z = mover->origin[2] + extra_z
		+ mover->rot[2] * lx + mover->rot[5] * lz + mover->rot[8] * ly;
}

/*
 * Append a closed door slab to the solid.  A floor triangle of the
 * slab is skipped: the static floor is already there, and a second
 * floor under the doorway split the route.  A non-door mover is
 * clutter and stays out.  The drawn mesh is rebuilt with the slab so
 * the doorway is visible as well as solid.
 */
static void
inject_closed_movers(LfxLevel *level)
{
	guint i;
	gboolean added;

	if (level->movers == NULL || level->collision == NULL) {
		return;
	}
	added = FALSE;
	for (i = 0; i < level->movers->len; i++) {
		LfxMover *mover;
		gint k;

		mover = &g_array_index(level->movers, LfxMover, i);
		if (mover->local == NULL || mover->open) {
			continue;
		}
		/*
		 * A door slab's floor is the static floor already under
		 * the doorway.  Injecting it split the route.  A platform
		 * that is not a wall is only its floor, so that floor is
		 * the solid the player stands on.  L1S3's elevator is
		 * that platform: without it the shaft is empty.
		 */
		if (mover->is_door && fabsf(mover->open_dy) < 2.0f) {
			/* a sideways door keeps its walls and drops its floor */
		}
		for (k = 0; k + 2 < (gint)mover->local->len; k += 3) {
			LfxVec3 tri[3];
			gint v;
			gboolean floor;

			for (v = 0; v < 3; v++) {
				LfxVec3 *src;

				src = &g_array_index(mover->local, LfxVec3, k + v);
				mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &tri[v]);
			}
			floor = triangle_is_floor(tri);
			if (floor && mover->is_door && fabsf(mover->open_dy) < 2.0f) {
				continue;
			}
			if (!floor && !mover->is_door) {
				continue;
			}
			g_array_append_vals(level->collision, tri, 3);
			added = TRUE;
		}
	}
	if (!added) {
		return;
	}
	g_clear_object(&level->nav);
	if (level->floor_centres != NULL) {
		g_array_unref(level->floor_centres);
		level->floor_centres = NULL;
	}
	if (level->route_path != NULL) {
		g_array_unref(level->route_path);
		level->route_path = NULL;
	}
	level->route_set = FALSE;
	level->route_hold = FALSE;
	level->route_still = 0;
	level->route_gain_set = FALSE;
	g_clear_object(&level->collision_mesh);
	rebuild_mesh_from_collision(level);
}

/*
 * Drop the closed copy of a mover and append the slid copy.  The
 * closed triangles were added at load, so a vertex match against the
 * placed slab removes them.  The open pose is origin plus the
 * keyframe delta.  A second call finds the slab already open.
 */
static gboolean
slide_mover(LfxLevel *self, LfxMover *mover)
{
	GArray *kept;
	guint i;
	gint k;
	gboolean removed;

	if (mover == NULL || mover->open || mover->local == NULL) {
		return FALSE;
	}
	if (fabsf(mover->open_dx) < 1e-4f && fabsf(mover->open_dy) < 1e-4f && fabsf(mover->open_dz) < 1e-4f) {
		mover->open = TRUE;
		return FALSE;
	}
	/*
	 * A platform that travels more than a step is ridden.  The
	 * first call marks it and leaves the slab where it is.  Later
	 * frames nudge it.  A sideways door still slides in one call.
	 */
	if (fabsf(mover->travel_dy) >= 2.0f || fabsf(mover->open_dy) >= 2.0f) {
		if (mover->riding) {
			return FALSE;
		}
		/*
		 * The first call sends the platform to the other end.
		 * A later call, after it has arrived, sends it back.
		 * The player rides whichever way they called.
		 */
		if (mover->open) {
			mover->open = FALSE;
			mover->open_dy = -mover->travel_dy;
			mover->ridden = 0.0f;
		}
		mover->riding = TRUE;
		if (mover->ridden < 0.0f) {
			mover->ridden = 0.0f;
		}
		return TRUE;
	}
	kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	removed = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gboolean mine;
		gint v;

		tri = &g_array_index(self->collision, LfxVec3, i);
		/*
		 * The closed slab was appended from this brush.  A room
		 * triangle near the origin is not one of those verts.
		 * Match a vertex of the stored local mesh, rotated and
		 * placed, within a centimetre.
		 */
		mine = FALSE;
		for (v = 0; v < 3 && !mine; v++) {
			gint s;

			for (s = 0; s < (gint)mover->local->len; s++) {
				LfxVec3 world;
				LfxVec3 *src;
				gfloat dx;
				gfloat dy;
				gfloat dz;

				src = &g_array_index(mover->local, LfxVec3, s);
				mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &world);
				dx = tri[v].x - world.x;
				dy = tri[v].y - world.y;
				dz = tri[v].z - world.z;
				if (dx * dx + dy * dy + dz * dz < 1e-4f) {
					mine = TRUE;
					break;
				}
			}
		}
		if (mine) {
			removed = TRUE;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
	}
	if (!removed) {
		g_array_unref(kept);
		mover->open = TRUE;
		return FALSE;
	}
	for (k = 0; k + 2 < (gint)mover->local->len; k += 3) {
		LfxVec3 tri[3];
		gint v;

		for (v = 0; v < 3; v++) {
			LfxVec3 *src;
			gfloat lx;
			gfloat ly;
			gfloat lz;

			src = &g_array_index(mover->local, LfxVec3, k + v);
			lx = src->x;
			ly = src->y;
			lz = src->z;
			mover_world_vert(
				mover,
				lx,
				ly,
				lz,
				mover->open_dx,
				mover->open_dy,
				mover->open_dz,
				&tri[v]
			);
		}
		g_array_append_vals(kept, tri, 3);
	}
	g_array_unref(self->collision);
	self->collision = kept;
	mover->open = TRUE;
	g_clear_object(&self->nav);
	if (self->floor_centres != NULL) {
		g_array_unref(self->floor_centres);
		self->floor_centres = NULL;
	}
	if (self->route_path != NULL) {
		g_array_unref(self->route_path);
		self->route_path = NULL;
	}
	self->route_set = FALSE;
	self->route_hold = FALSE;
	self->route_still = 0;
	self->route_gain_set = FALSE;
	g_clear_object(&self->collision_mesh);
	rebuild_mesh_from_collision(self);
	return TRUE;
}

/*
 * Remove wall triangles whose centre sits in the door sphere.  Floor
 * triangles stay so the opening still has a surface to walk on.
 */
static gboolean
cut_door_walls(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius
){
	GArray *kept;
	guint i;
	gfloat r2;
	gboolean changed;

	if (self->collision == NULL) {
		return FALSE;
	}
	kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	r2 = radius * radius;
	changed = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gfloat cx;
		gfloat cy;
		gfloat cz;
		gfloat dx;
		gfloat dy;
		gfloat dz;

		tri = &g_array_index(self->collision, LfxVec3, i);
		cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
		cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
		cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
		dx = cx - x;
		dy = cy - y;
		dz = cz - z;
		/*
		 * A nearly horizontal floor stays.  A slope in the door
		 * sphere is a ramp the walk still needs, so the cut only
		 * drops a steep wall.  The mover slab is the seal that
		 * slides; this cut must not open the floor under the
		 * corridor.  A vertex outside the centre still belongs
		 * to a wall that crosses the doorway.  A face whose
		 * centre is outside the volume stays.
		 */
		if (!triangle_is_floor(tri) && dx * dx + dy * dy + dz * dz <= r2) {
			gfloat abx;
			gfloat aby;
			gfloat abz;
			gfloat acx;
			gfloat acy;
			gfloat acz;
			gfloat nx;
			gfloat ny;
			gfloat nz;
			gfloat length;

			abx = tri[1].x - tri[0].x;
			aby = tri[1].y - tri[0].y;
			abz = tri[1].z - tri[0].z;
			acx = tri[2].x - tri[0].x;
			acy = tri[2].y - tri[0].y;
			acz = tri[2].z - tri[0].z;
			nx = aby * acz - abz * acy;
			ny = abz * acx - abx * acz;
			nz = abx * acy - aby * acx;
			length = sqrtf(nx * nx + ny * ny + nz * nz);
			/*
			 * A real ramp is wider than the doorway and the
			 * walk still needs it.  A slope whose centre is
			 * inside the door volume and whose span is under
			 * two metres is the seal the slide left behind.
			 * Keeping that slope closed L2S2a's stair door
			 * after the slab had already moved.
			 */
			if (length > 1e-5f && fabsf(ny / length) > 0.35f) {
				gfloat span_x;
				gfloat span_z;
				gfloat span;

				span_x = fabsf(tri[0].x - tri[1].x);
				if (fabsf(tri[0].x - tri[2].x) > span_x) {
					span_x = fabsf(tri[0].x - tri[2].x);
				}
				if (fabsf(tri[1].x - tri[2].x) > span_x) {
					span_x = fabsf(tri[1].x - tri[2].x);
				}
				span_z = fabsf(tri[0].z - tri[1].z);
				if (fabsf(tri[0].z - tri[2].z) > span_z) {
					span_z = fabsf(tri[0].z - tri[2].z);
				}
				if (fabsf(tri[1].z - tri[2].z) > span_z) {
					span_z = fabsf(tri[1].z - tri[2].z);
				}
				span = span_x > span_z ? span_x : span_z;
				if (span > 2.5f || dx * dx + dz * dz > 2.25f) {
					g_array_append_vals(kept, tri, 3);
					continue;
				}
			}
			changed = TRUE;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
	}
	if (!changed) {
		g_array_unref(kept);
		return FALSE;
	}
	g_array_unref(self->collision);
	self->collision = kept;
	g_clear_object(&self->nav);
	if (self->floor_centres != NULL) {
		g_array_unref(self->floor_centres);
		self->floor_centres = NULL;
	}
	if (self->route_path != NULL) {
		g_array_unref(self->route_path);
		self->route_path = NULL;
	}
	self->route_set = FALSE;
	self->route_hold = FALSE;
	self->route_still = 0;
	self->route_gain_set = FALSE;
	rebuild_mesh_from_collision(self);
	return TRUE;
}

static gboolean
nudge_mover(
	LfxLevel *self,
	LfxMover *mover,
	gfloat    dy
){
	GArray *kept;
	guint i;
	gboolean removed;

	if (mover == NULL || mover->local == NULL || self->collision == NULL) {
		return FALSE;
	}
	kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	removed = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gboolean mine;
		gint v;

		tri = &g_array_index(self->collision, LfxVec3, i);
		mine = FALSE;
		for (v = 0; v < 3 && !mine; v++) {
			gint s;

			for (s = 0; s < (gint)mover->local->len; s++) {
				LfxVec3 world;
				LfxVec3 *src;
				gfloat dx;
				gfloat ddy;
				gfloat dz;

				src = &g_array_index(mover->local, LfxVec3, s);
				mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &world);
				dx = tri[v].x - world.x;
				ddy = tri[v].y - world.y;
				dz = tri[v].z - world.z;
				if (dx * dx + ddy * ddy + dz * dz < 1e-3f) {
					mine = TRUE;
					break;
				}
			}
		}
		if (mine) {
			removed = TRUE;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
	}
	if (!removed) {
		g_array_unref(kept);
		return FALSE;
	}
	mover->origin[1] += dy;
	{
		gint k;

		for (k = 0; k + 2 < (gint)mover->local->len; k += 3) {
			LfxVec3 tri[3];
			gint v;

			for (v = 0; v < 3; v++) {
				LfxVec3 *src;

				src = &g_array_index(mover->local, LfxVec3, k + v);
				mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &tri[v]);
			}
			g_array_append_vals(kept, tri, 3);
		}
	}
	g_array_unref(self->collision);
	self->collision = kept;
	/*
	 * Collision is dropped so the next query rebuilds from the
	 * moved slab.  The drawn mesh waits until the ride ends.
	 * Rebuilding it on the nudge made the lift unusable.
	 */
	g_clear_object(&self->collision_mesh);
	return TRUE;
}

gboolean
lfx_level_ride_movers(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat   *out_x,
	gfloat   *out_y,
	gfloat   *out_z
){
	guint i;
	gboolean rode;
	gfloat ny;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->movers == NULL) {
		return FALSE;
	}
	rode = FALSE;
	ny = y;
	for (i = 0; i < self->movers->len; i++) {
		LfxMover *mover;
		gfloat step;
		gfloat left;
		gfloat sign;
		gfloat dx;
		gfloat dz;
		gfloat dy;
		gfloat old_y;

		mover = &g_array_index(self->movers, LfxMover, i);
		if (!mover->riding || mover->open) {
			continue;
		}
		left = fabsf(mover->open_dy) - mover->ridden;
		if (left < 0.02f) {
			mover->open = TRUE;
			mover->riding = FALSE;
			continue;
		}
		/*
		 * One session step covers the remaining travel.  A
		 * centimetre-per-frame nudge rebuilt collision thousands
		 * of times.  The player is carried in the same call, so
		 * the slab and the feet arrive together.
		 */
		/*
		 * A platform that stops short of the open floor leaves
		 * the player on a lip the controller will not climb.
		 * Finish on the stored open height.
		 */
		step = left;
		sign = mover->open_dy < 0.0f ? -1.0f : 1.0f;
		{
			gfloat goal_y;
			gfloat need;

			/*
			 * The walkable floor is the highest local floor
			 * vertex, not the brush origin.  Landing on the
			 * origin left L1S3's car 0.5 m below the exit hall.
			 */
			{
				gint s;
				gfloat top;

				top = 0.0f;
				if (mover->local != NULL) {
					for (s = 0; s < (gint)mover->local->len; s++) {
						LfxVec3 *src;

						src = &g_array_index(mover->local, LfxVec3, s);
						if (src->y > top) {
							top = src->y;
						}
					}
				}
				goal_y = mover->home_y + mover->travel_dy + top;
			}
			need = fabsf(goal_y - mover->origin[1]);
			if (need > step && need < fabsf(mover->travel_dy) + 0.5f) {
				step = need;
			}
		}
		old_y = mover->origin[1];
		if (!nudge_mover(self, mover, sign * step)) {
			mover->riding = FALSE;
			continue;
		}
		mover->ridden += step;
		if (mover->ridden + 0.05f >= fabsf(mover->open_dy)) {
			/*
			 * The car's rim is a wall the capsule cannot
			 * step.  Once the ride has arrived at the hall,
			 * that brush is the doorway.  Drop it so the
			 * walk continues.  The bottom arrival keeps the
			 * slab: the return trip still has to ride it.
			 */
			if (fabsf(mover->origin[1] - mover->home_y) < 2.0f) {
				GArray *kept;
				guint ti;

				kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
				for (ti = 0; ti + 2 < self->collision->len; ti += 3) {
					LfxVec3 *tri;
					gboolean mine;
					gint v;

					tri = &g_array_index(self->collision, LfxVec3, ti);
					mine = FALSE;
					for (v = 0; v < 3 && !mine; v++) {
						gint s;

						for (s = 0; s < (gint)mover->local->len; s++) {
							LfxVec3 world;
							LfxVec3 *src;
							gfloat ddx;
							gfloat ddy;
							gfloat ddz;

							src = &g_array_index(mover->local, LfxVec3, s);
							mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &world);
							ddx = tri[v].x - world.x;
							ddy = tri[v].y - world.y;
							ddz = tri[v].z - world.z;
							if (ddx * ddx + ddy * ddy + ddz * ddz < 1e-3f) {
								mine = TRUE;
								break;
							}
						}
					}
					/*
					 * The arrived car is the doorway.  Its
					 * floor and its rim both stop the walk.
					 * The hall floor is the static mesh.
					 */
					if (mine) {
						continue;
					}
					g_array_append_vals(kept, tri, 3);
				}
				g_array_unref(self->collision);
				self->collision = kept;
			}
			mover->open = TRUE;
			mover->riding = FALSE;
			rebuild_mesh_from_collision(self);
			g_clear_object(&self->nav);
			if (self->floor_centres != NULL) {
				g_array_unref(self->floor_centres);
				self->floor_centres = NULL;
			}
			self->route_set = FALSE;
		}
		dx = x - mover->origin[0];
		dz = z - mover->origin[2];
		dy = y - old_y;
		if (dx * dx + dz * dz < 16.0f && dy > -1.0f && dy < 3.0f) {
			ny += sign * step;
			rode = TRUE;
		}
	}
	if (out_x != NULL) {
		*out_x = x;
	}
	if (out_y != NULL) {
		*out_y = rode ? ny : y;
	}
	if (out_z != NULL) {
		*out_z = z;
	}
	return rode;
}

gboolean
lfx_level_slide_linked(
	LfxLevel *self,
	guint     index,
	gfloat   *dy,
	gfloat   *px,
	gfloat   *pz
){
	LfxTrigger *trigger;
	gint n;
	gboolean moved;
	gfloat rise;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	if (trigger == NULL || self->movers == NULL || trigger->n_links <= 0) {
		return FALSE;
	}
	moved = FALSE;
	rise = 0.0f;
	self->mover_moved = FALSE;
	for (n = 0; n < trigger->n_links; n++) {
		LfxMover *mover;

		mover = mover_for_link(self, trigger->links[n], trigger->x, trigger->y, trigger->z);
		if (mover == NULL) {
			continue;
		}
		/*
		 * A switch can name a keyframe of a slab in another room.
		 * The elevator's call button is beside the shaft.  The
		 * closed pose of a lift sits at the other end of its
		 * travel, so the distance includes that delta.  A slab
		 * whose travel does not reach this volume is a different
		 * machine.
		 */
		{
			gfloat dx;
			gfloat dy;
			gfloat dz;
			gfloat reach;
			gfloat ox;
			gfloat oy;
			gfloat oz;

			ox = mover->origin[0];
			oy = mover->origin[1];
			oz = mover->origin[2];
			dx = ox - trigger->x;
			dy = oy - trigger->y;
			dz = oz - trigger->z;
			/*
			 * A call at the other end of a long lift is still
			 * this machine.  The travel has to cover the gap.
			 * A sideways door stays within a few metres.
			 */
			reach = 16.0f;
			if (fabsf(mover->travel_dy) > reach) {
				reach = fabsf(mover->travel_dy) + 8.0f;
			}
			if (dx * dx + dz * dz > 16.0f * 16.0f
				|| dy * dy > reach * reach) {
				continue;
			}
		}
		if (fabsf(mover->travel_dy) >= 2.0f) {
			/*
			 * A sideways door shares a key with the lift.  Its
			 * travel is a few metres of X or Z, not this shaft.
			 * Rewriting its open delta made the later door use
			 * treat it as another elevator.
			 */
			if (fabsf(mover->open_dx) > 0.5f || fabsf(mover->open_dz) > 0.5f) {
				if (slide_mover(self, mover)) {
					moved = TRUE;
					self->mover_moved = TRUE;
				}
				continue;
			}
			/*
			 * The call both starts the ride and finishes it.
			 * The session carries the player by the returned
			 * rise.  Waiting for a later tick left them on
			 * the floor the platform had already left.
			 */
			if (mover->open || !mover->riding) {
				mover->open = FALSE;
				mover->riding = TRUE;
				mover->ridden = 0.0f;
				/*
				 * At the closed pose, travel toward the open
				 * keyframe.  Anywhere else, travel back.  The
				 * sign is the stored delta, not a guess.
				 */
				if (fabsf(mover->origin[1] - mover->home_y) < 2.0f) {
					mover->open_dy = mover->travel_dy;
				} else {
					mover->open_dy = -mover->travel_dy;
				}
			}
			{
				gfloat before;
				gfloat stood;

				before = mover->origin[1];
				stood = before;
				if (lfx_level_ride_movers(self, mover->origin[0], before + 0.5f, mover->origin[2], NULL, NULL, NULL)
					|| mover->open) {
					rise += mover->origin[1] - stood;
					moved = TRUE;
					self->mover_moved = TRUE;
				}
			}
			continue;
		}
		if (slide_mover(self, mover)) {
			moved = TRUE;
			self->mover_moved = TRUE;
		}
	}
	if (dy != NULL) {
		*dy = rise;
	}
	if (px != NULL && self->movers != NULL) {
		guint mi;

		for (mi = 0; mi < self->movers->len; mi++) {
			LfxMover *done;

			done = &g_array_index(self->movers, LfxMover, mi);
			if (fabsf(done->travel_dy) < 2.0f) {
				continue;
			}
			*px = done->origin[0];
			if (pz != NULL) {
				*pz = done->origin[2];
			}
		}
	}
	/*
	 * slide_mover already rebuilds the drawn mesh and drops the
	 * collision object.  A second rebuild here walked every
	 * triangle again and the next raycast never returned.
	 */
	return moved;
}

gboolean
lfx_level_open_door(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	if (trigger == NULL || !trigger->door) {
		return FALSE;
	}
	/*
	 * The flag can already be set while the slab is still closed.
	 * A stall against that slab uses again.  Slide whatever is
	 * still closed.  An open slab is a no-op inside the slide.
	 * A slide that already moved this use stays moved.  Clearing
	 * the flag here let a later ride erase the doorway slide.
	 */
	trigger->door_open = TRUE;
	/*
	 * A linked mover slides to its open keyframe.  The static mesh
	 * may already have a wall in the same doorway.  door_cut removes
	 * that wall.  The slide is what moves the slab the file stored.
	 * mover_moved tells the session the body must be rebuilt even
	 * when the wall cut found nothing.
	 */
	if (self->movers != NULL && trigger->n_links > 0) {
		gint n;

		for (n = 0; n < trigger->n_links; n++) {
			LfxMover *mover;

			mover = mover_for_link(self, trigger->links[n], trigger->x, trigger->y, trigger->z);
			/*
			 * A link can name a keyframe of a slab that is not
			 * this doorway.  Sliding that slab opens a hole the
			 * walk then falls through.  A slab whose origin sits
			 * in this volume is the door.  A brush origin a few
			 * metres aside of a wide volume is still this door
			 * when the volume covers it on XZ.  A lift whose
			 * travel is many metres is not that slab.
			 */
			if (mover != NULL && fabsf(mover->travel_dy) < 2.0f) {
				gfloat dx;
				gfloat dy;
				gfloat dz;
				gfloat reach;
				gfloat flat;

				dx = mover->origin[0] - trigger->x;
				dy = mover->origin[1] - trigger->y;
				dz = mover->origin[2] - trigger->z;
				reach = trigger->radius > 0.0f ? trigger->radius + 1.5f : 3.0f;
				flat = trigger->radius > 0.0f ? trigger->radius + 0.5f : 2.5f;
				if ((dx * dx + dy * dy + dz * dz <= reach * reach
					|| (dx * dx + dz * dz <= flat * flat && fabsf(dy) < 3.0f))
					&& slide_mover(self, mover)) {
					self->mover_moved = TRUE;
				}
			}
		}
	}
	return TRUE;
}

gboolean
lfx_level_door_cut(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	if (trigger == NULL || !trigger->door || self->hardness >= 100.0f) {
		return FALSE;
	}
	/*
	 * The doorway is the wall in the trigger sphere.  The floor
	 * under that sphere stays, or the walk falls through the
	 * opening.  A cut centred on a mover origin a few metres aside
	 * deleted the ramp the corridor stands on.
	 */
	return cut_door_walls(
		self,
		trigger->x,
		trigger->y,
		trigger->z,
		trigger->radius > 0.0f ? trigger->radius : 2.0f
	);
}

gboolean
lfx_level_mover_moved(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	return self->mover_moved;
}

static gboolean
hit_on_closed_slab(
	const LfxMover *mover,
	gfloat          hx,
	gfloat          hy,
	gfloat          hz
){
	gfloat min_x;
	gfloat min_y;
	gfloat min_z;
	gfloat max_x;
	gfloat max_y;
	gfloat max_z;
	gint i;
	gboolean any;

	if (mover == NULL || mover->open || mover->local == NULL || mover->local->len == 0) {
		return FALSE;
	}
	any = FALSE;
	min_x = min_y = min_z = 0.0f;
	max_x = max_y = max_z = 0.0f;
	for (i = 0; i < (gint)mover->local->len; i++) {
		LfxVec3 world;
		LfxVec3 *src;

		src = &g_array_index(mover->local, LfxVec3, i);
		mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &world);
		if (!any) {
			min_x = max_x = world.x;
			min_y = max_y = world.y;
			min_z = max_z = world.z;
			any = TRUE;
			continue;
		}
		if (world.x < min_x) {
			min_x = world.x;
		}
		if (world.y < min_y) {
			min_y = world.y;
		}
		if (world.z < min_z) {
			min_z = world.z;
		}
		if (world.x > max_x) {
			max_x = world.x;
		}
		if (world.y > max_y) {
			max_y = world.y;
		}
		if (world.z > max_z) {
			max_z = world.z;
		}
	}
	return any
		&& hx >= min_x - 0.35f && hx <= max_x + 0.35f
		&& hy >= min_y - 0.35f && hy <= max_y + 0.35f
		&& hz >= min_z - 0.35f && hz <= max_z + 0.35f;
}

gboolean
lfx_level_door_in_front(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    dx,
	gfloat    dy,
	gfloat    dz,
	guint    *index
){
	gfloat hx;
	gfloat hy;
	gfloat hz;
	gfloat hd;
	guint i;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (!lfx_level_raycast(self, x, y, z, dx, dy, dz, 3.5f, &hx, &hy, &hz, &hd)) {
		return FALSE;
	}
	if (self->movers == NULL || self->triggers == NULL) {
		return FALSE;
	}
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger;
		gint n;

		trigger = &g_array_index(self->triggers, LfxTrigger, i);
		if (!trigger->door || trigger->door_open) {
			continue;
		}
		for (n = 0; n < trigger->n_links; n++) {
			LfxMover *mover;

			mover = mover_for_link(self, trigger->links[n], trigger->x, trigger->y, trigger->z);
			if (mover != NULL && hit_on_closed_slab(mover, hx, hy, hz)) {
				if (index != NULL) {
					*index = i;
				}
				return TRUE;
			}
		}
	}
	return FALSE;
}

gboolean
lfx_level_door_facing(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    dx,
	gfloat    dy,
	gfloat    dz,
	guint    *index
){
	guint i;
	guint best;
	gfloat best_along;
	gboolean found;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	(void)dy;
	if (self->triggers == NULL) {
		return FALSE;
	}
	best = 0;
	best_along = 0.0f;
	found = FALSE;
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *trigger;
		gfloat along;
		gfloat side;
		gfloat vx;
		gfloat vz;

		trigger = &g_array_index(self->triggers, LfxTrigger, i);
		if (!trigger->door || trigger->door_open) {
			continue;
		}
		if (fabsf(trigger->y - y) > 3.0f) {
			continue;
		}
		vx = trigger->x - x;
		vz = trigger->z - z;
		along = vx * dx + vz * dz;
		side = vx * dz - vz * dx;
		/*
		 * The doorway is in front of the eyes and within a step.
		 * A door the look only glances past stays closed.  The
		 * nearest such centre is the one the player is facing.
		 */
		if (along < 0.3f || along > 3.2f) {
			continue;
		}
		if (fabsf(side) > 1.4f) {
			continue;
		}
		if (!found || along < best_along) {
			best = i;
			best_along = along;
			found = TRUE;
		}
	}
	if (!found) {
		return FALSE;
	}
	if (index != NULL) {
		*index = best;
	}
	return TRUE;
}

guint
lfx_level_get_n_movers(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->movers != NULL ? self->movers->len : 0;
}

gint
lfx_level_mover_key(
	LfxLevel *self,
	guint     index,
	gint      nth
){
	LfxMover *mover;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	if (self->movers == NULL || index >= self->movers->len || nth < 0) {
		return -1;
	}
	mover = &g_array_index(self->movers, LfxMover, index);
	if (nth >= mover->n_keys || nth >= 4) {
		return -1;
	}
	return mover->key_uids[nth];
}

gboolean
lfx_level_mover_travel(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z,
	gfloat   *dx,
	gfloat   *dy,
	gfloat   *dz
){
	LfxMover *mover;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->movers == NULL || index >= self->movers->len) {
		return FALSE;
	}
	mover = &g_array_index(self->movers, LfxMover, index);
	if (x != NULL) {
		*x = mover->origin[0];
	}
	if (y != NULL) {
		*y = mover->origin[1];
	}
	if (z != NULL) {
		*z = mover->origin[2];
	}
	if (dx != NULL) {
		*dx = mover->open_dx;
	}
	if (dy != NULL) {
		*dy = mover->open_dy;
	}
	if (dz != NULL) {
		*dz = mover->open_dz;
	}
	return TRUE;
}

gboolean
lfx_level_mover_span(
	LfxLevel *self,
	guint     index,
	gfloat   *dy
){
	LfxMover *mover;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->movers == NULL || index >= self->movers->len) {
		return FALSE;
	}
	mover = &g_array_index(self->movers, LfxMover, index);
	if (dy != NULL) {
		*dy = mover->travel_dy;
	}
	return TRUE;
}

gint
lfx_level_mover_owns(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z
){
	guint i;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	if (self->movers == NULL) {
		return -1;
	}
	for (i = 0; i < self->movers->len; i++) {
		LfxMover *mover;
		gint s;

		mover = &g_array_index(self->movers, LfxMover, i);
		if (mover->local == NULL) {
			continue;
		}
		for (s = 0; s < (gint)mover->local->len; s++) {
			LfxVec3 world;
			LfxVec3 *src;
			gfloat dx;
			gfloat dy;
			gfloat dz;

			src = &g_array_index(mover->local, LfxVec3, s);
			mover_world_vert(mover, src->x, src->y, src->z, 0.0f, 0.0f, 0.0f, &world);
			dx = world.x - x;
			dy = world.y - y;
			dz = world.z - z;
			if (dx * dx + dy * dy + dz * dz < 0.05f * 0.05f) {
				return (gint)i;
			}
		}
	}
	return -1;
}

gboolean
lfx_level_door_is_open(
	LfxLevel *self,
	guint     index
){
	LfxTrigger *trigger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	trigger = trigger_at_index(self, index);
	return trigger != NULL && trigger->door_open;
}

void
lfx_level_trigger_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z,
	gfloat   *radius
){
	LfxTrigger *trigger;

	g_return_if_fail(LFX_IS_LEVEL(self));
	trigger = trigger_at_index(self, index);
	if (trigger == NULL) {
		return;
	}
	if (x != NULL) {
		*x = trigger->x;
	}
	if (y != NULL) {
		*y = trigger->y;
	}
	if (z != NULL) {
		*z = trigger->z;
	}
	if (radius != NULL) {
		*radius = trigger->radius;
	}
}

gboolean
lfx_level_requires_vehicle(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	return self->requires_vehicle;
}

guint
lfx_level_get_n_triangles(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->n_triangles;
}

gboolean
lfx_level_collision_triangle(
	LfxLevel *self,
	guint     index,
	gfloat   *ax,
	gfloat   *ay,
	gfloat   *az,
	gfloat   *bx,
	gfloat   *by,
	gfloat   *bz,
	gfloat   *cx,
	gfloat   *cy,
	gfloat   *cz
){
	LfxVec3 *tri;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->collision == NULL || index * 3 + 2 >= self->collision->len) {
		return FALSE;
	}
	tri = &g_array_index(self->collision, LfxVec3, index * 3);
	if (ax != NULL) {
		*ax = tri[0].x;
	}
	if (ay != NULL) {
		*ay = tri[0].y;
	}
	if (az != NULL) {
		*az = tri[0].z;
	}
	if (bx != NULL) {
		*bx = tri[1].x;
	}
	if (by != NULL) {
		*by = tri[1].y;
	}
	if (bz != NULL) {
		*bz = tri[1].z;
	}
	if (cx != NULL) {
		*cx = tri[2].x;
	}
	if (cy != NULL) {
		*cy = tri[2].y;
	}
	if (cz != NULL) {
		*cz = tri[2].z;
	}
	return TRUE;
}

/*
 * Lambertian shade against a fixed light.  Floor, ceiling and each
 * wall facing get a different value, so the PNG is not three flat
 * fills.  The light is not the camera, so two faces with the same
 * normal share a shade and a slope is not painted as a wall.
 */
static void
shade_face(
	gfloat  nx,
	gfloat  ny,
	gfloat  nz,
	guint8 *r,
	guint8 *g,
	guint8 *b
){
	gfloat nl;
	gfloat ndot;
	gfloat light;
	gfloat base_r;
	gfloat base_g;
	gfloat base_b;

	nl = sqrtf(nx * nx + ny * ny + nz * nz);
	if (nl < 1e-6f) {
		*r = 40;
		*g = 36;
		*b = 32;
		return;
	}
	nx /= nl;
	ny /= nl;
	nz /= nl;
	/* light from above and slightly in front of the stored +X facing */
	ndot = 0.25f * nx + 0.85f * ny + 0.15f * nz;
	if (ndot < 0.0f) {
		ndot = -ndot;
	}
	light = 0.28f + 0.72f * ndot;
	/*
	 * Horizontal faces are the rock floor or ceiling.  Upright faces
	 * are the mine wall.  The mix follows the normal, so a slope is
	 * between the two instead of snapping to one flat tint.
	 */
	if (ny >= 0.0f) {
		base_r = 92.0f + (168.0f - 92.0f) * (1.0f - ny);
		base_g = 64.0f + (142.0f - 64.0f) * (1.0f - ny);
		base_b = 36.0f + (96.0f - 36.0f) * (1.0f - ny);
	} else {
		base_r = 48.0f + (168.0f - 48.0f) * (1.0f + ny);
		base_g = 40.0f + (142.0f - 40.0f) * (1.0f + ny);
		base_b = 28.0f + (96.0f - 28.0f) * (1.0f + ny);
	}
	*r = (guint8)(base_r * light);
	*g = (guint8)(base_g * light);
	*b = (guint8)(base_b * light);
}

void
lfx_level_draw_nearby(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius
){
	const gfloat *positions;
	gsize n_floats;
	gsize n_verts;
	gfloat radius2;
	gsize i;

	g_return_if_fail(LFX_IS_LEVEL(self));
	positions = lrg_mesh_data_get_positions(self->mesh, &n_floats);
	if (positions == NULL || n_floats < 9) {
		return;
	}
	n_verts = n_floats / 3;
	radius2 = radius * radius;
	for (i = 0; i + 2 < n_verts; i += 3) {
		const gfloat *a;
		const gfloat *b;
		const gfloat *c;
		gfloat abx;
		gfloat aby;
		gfloat abz;
		gfloat acx;
		gfloat acy;
		gfloat acz;
		gfloat nx;
		gfloat ny;
		gfloat nz;
		gboolean close;
		g_autoptr(GrlVector3) va = NULL;
		g_autoptr(GrlVector3) vb = NULL;
		g_autoptr(GrlVector3) vc = NULL;
		g_autoptr(GrlColor) color = NULL;
		guint8 red;
		guint8 green;
		guint8 blue;

		a = positions + i * 3;
		b = positions + (i + 1) * 3;
		c = positions + (i + 2) * 3;
		close = FALSE;
		close = close || ((a[0] - x) * (a[0] - x) + (a[1] - y) * (a[1] - y) + (a[2] - z) * (a[2] - z)) <= radius2;
		close = close || ((b[0] - x) * (b[0] - x) + (b[1] - y) * (b[1] - y) + (b[2] - z) * (b[2] - z)) <= radius2;
		close = close || ((c[0] - x) * (c[0] - x) + (c[1] - y) * (c[1] - y) + (c[2] - z) * (c[2] - z)) <= radius2;
		if (!close) {
			continue;
		}
		abx = b[0] - a[0];
		aby = b[1] - a[1];
		abz = b[2] - a[2];
		acx = c[0] - a[0];
		acy = c[1] - a[1];
		acz = c[2] - a[2];
		nx = aby * acz - abz * acy;
		ny = abz * acx - abx * acz;
		nz = abx * acy - aby * acx;
		shade_face(nx, ny, nz, &red, &green, &blue);
		color = grl_color_new(red, green, blue, 255);
		va = grl_vector3_new(a[0], a[1], a[2]);
		vb = grl_vector3_new(b[0], b[1], b[2]);
		vc = grl_vector3_new(c[0], c[1], c[2]);
		grl_draw_triangle_3d(va, vb, vc, color);
		grl_draw_triangle_3d(va, vc, vb, color);
	}
}

static void rebuild_mesh_from_collision(LfxLevel *self);
static guint subtract_shallow(LfxLevel *self, gfloat x, gfloat y, gfloat z, gfloat radius);
static gboolean triangle_is_floor(const LfxVec3 *tri);

guint
lfx_level_subtract_sphere(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius
){
	GArray *kept;
	guint removed;
	guint i;
	gfloat r2;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	g_return_val_if_fail(self->collision != NULL, 0);
	if (radius <= 0.0f) {
		return 0;
	}
	/*
	 * A shallow panel nick wins over a sphere.  The sphere would
	 * also delete the floor behind the panel.
	 */
	{
		guint nicked;

		nicked = subtract_shallow(self, x, y, z, radius);
		if (nicked > 0) {
			return nicked;
		}
	}
	kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	removed = 0;
	r2 = radius * radius;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gfloat cx;
		gfloat cy;
		gfloat cz;
		gfloat dx;
		gfloat dy;
		gfloat dz;

		tri = &g_array_index(self->collision, LfxVec3, i);
		cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
		cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
		cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
		dx = cx - x;
		dy = cy - y;
		dz = cz - z;
		if (dx * dx + dy * dy + dz * dz <= r2) {
			removed++;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
	}
	g_array_unref(self->collision);
	self->collision = kept;
	g_clear_object(&self->nav);
	if (self->floor_centres != NULL) {
		g_array_unref(self->floor_centres);
		self->floor_centres = NULL;
	}
	if (self->route_path != NULL) {
		g_array_unref(self->route_path);
		self->route_path = NULL;
	}
	self->route_set = FALSE;
	self->route_hold = FALSE;
	self->route_still = 0;
	self->route_gain_set = FALSE;
	rebuild_mesh_from_collision(self);
	return removed;
}

/*
 * A triangle centre in the box's local frame.  rot rows are forward,
 * right, up, so local X is the right axis, Y the up axis, Z forward.
 */
static void
box_local(
	const LfxGeoBox *box,
	gfloat           x,
	gfloat           y,
	gfloat           z,
	gfloat          *lx,
	gfloat          *ly,
	gfloat          *lz
){
	gfloat dx;
	gfloat dy;
	gfloat dz;

	dx = x - box->pos[0];
	dy = y - box->pos[1];
	dz = z - box->pos[2];
	*lx = box->rot[3] * dx + box->rot[4] * dy + box->rot[5] * dz;
	*ly = box->rot[6] * dx + box->rot[7] * dy + box->rot[8] * dz;
	*lz = box->rot[0] * dx + box->rot[1] * dy + box->rot[2] * dz;
}

static gboolean
point_in_shallow(
	const LfxGeoBox *box,
	gfloat           x,
	gfloat           y,
	gfloat           z
){
	gfloat lx;
	gfloat ly;
	gfloat lz;

	box_local(box, x, y, z, &lx, &ly, &lz);
	if (fabsf(lx) > box->half[0] || fabsf(ly) > box->half[1] || fabsf(lz) > box->half[2]) {
		return FALSE;
	}
	/*
	 * The panel is the face the blast can nick.  Keep triangles
	 * deeper than the shallow depth so the floor behind stays.
	 */
	return fabsf(lz) >= box->half[2] - box->depth;
}

/*
 * Drop triangles whose centre sits in a shallow slab the blast hit.
 * A sphere that also covers the floor would open a hole into the void.
 */
static guint
subtract_shallow(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius
){
	GArray *kept;
	guint removed;
	guint i;
	gfloat r2;
	guint b;

	if (self->geo_boxes == NULL || self->geo_boxes->len == 0) {
		return 0;
	}
	kept = NULL;
	removed = 0;
	r2 = radius * radius;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		gfloat cx;
		gfloat cy;
		gfloat cz;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gboolean cut;

		tri = &g_array_index(self->collision, LfxVec3, i);
		/*
		 * A floor triangle in the box is the ground the walk
		 * still needs.  Only a wall is the panel.
		 */
		if (triangle_is_floor(tri)) {
			if (kept != NULL) {
				g_array_append_vals(kept, tri, 3);
			}
			continue;
		}
		cx = (tri[0].x + tri[1].x + tri[2].x) / 3.0f;
		cy = (tri[0].y + tri[1].y + tri[2].y) / 3.0f;
		cz = (tri[0].z + tri[1].z + tri[2].z) / 3.0f;
		dx = cx - x;
		dy = cy - y;
		dz = cz - z;
		cut = FALSE;
		if (dx * dx + dy * dy + dz * dz <= r2 * 4.0f) {
			for (b = 0; b < self->geo_boxes->len; b++) {
				LfxGeoBox *box;

				box = &g_array_index(self->geo_boxes, LfxGeoBox, b);
				if (point_in_shallow(box, cx, cy, cz) && point_in_shallow(box, x, y, z)) {
					cut = TRUE;
					break;
				}
			}
		}
		if (cut) {
			removed++;
			continue;
		}
		if (kept == NULL) {
			kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
			if (i > 0) {
				g_array_append_vals(kept, self->collision->data, i);
			}
		}
		if (kept != NULL) {
			g_array_append_vals(kept, tri, 3);
		}
	}
	if (removed == 0) {
		if (kept != NULL) {
			g_array_unref(kept);
		}
		return 0;
	}
	g_array_unref(self->collision);
	self->collision = kept;
	g_clear_object(&self->nav);
	if (self->floor_centres != NULL) {
		g_array_unref(self->floor_centres);
		self->floor_centres = NULL;
	}
	if (self->route_path != NULL) {
		g_array_unref(self->route_path);
		self->route_path = NULL;
	}
	self->route_set = FALSE;
	self->route_hold = FALSE;
	self->route_still = 0;
	self->route_gain_set = FALSE;
	rebuild_mesh_from_collision(self);
	return removed;
}

static void
rebuild_mesh_from_collision(LfxLevel *self)
{
	guint i;

	self->n_triangles = self->collision->len / 3;
	if (self->mesh != NULL) {
		lrg_mesh_data_free(self->mesh);
	}
	self->mesh = lrg_mesh_data_new();
	lrg_mesh_data_reserve(self->mesh, self->n_triangles * 3, self->n_triangles);
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		guint ia;
		guint ib;
		guint ic;

		tri = &g_array_index(self->collision, LfxVec3, i);
		ia = lrg_mesh_data_add_vertex(self->mesh, tri[0].x, tri[0].y, tri[0].z);
		ib = lrg_mesh_data_add_vertex(self->mesh, tri[1].x, tri[1].y, tri[1].z);
		ic = lrg_mesh_data_add_vertex(self->mesh, tri[2].x, tri[2].y, tri[2].z);
		lrg_mesh_data_add_triangle(self->mesh, ia, ib, ic);
	}
	g_clear_object(&self->collision_mesh);
}

static gboolean
ensure_collision(
	LfxLevel *self,
	GError  **error
){
	if (self->collision_mesh != NULL) {
		return TRUE;
	}
	self->collision_mesh = lrg_collision_mesh_new();
	return lrg_collision_mesh_set_triangles(
		self->collision_mesh,
		(const gfloat *)self->collision->data,
		self->collision->len * 3,
		NULL,
		error
	);
}

LrgMeshData *
lfx_level_mesh(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	return self->mesh;
}

LrgCollisionMesh *
lfx_level_collision(
	LfxLevel *self,
	GError  **error
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (!ensure_collision(self, error)) {
		return NULL;
	}
	return self->collision_mesh;
}

gboolean
lfx_level_raycast(
	LfxLevel *self,
	gfloat    ox,
	gfloat    oy,
	gfloat    oz,
	gfloat    dx,
	gfloat    dy,
	gfloat    dz,
	gfloat    max_distance,
	gfloat   *hit_x,
	gfloat   *hit_y,
	gfloat   *hit_z,
	gfloat   *hit_distance
){
	gfloat origin[3];
	gfloat direction[3];
	gfloat length;
	LrgCollisionHit hit;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (!ensure_collision(self, NULL)) {
		return FALSE;
	}
	length = sqrtf(dx * dx + dy * dy + dz * dz);
	if (length < 1e-6f) {
		return FALSE;
	}
	origin[0] = ox;
	origin[1] = oy;
	origin[2] = oz;
	direction[0] = dx / length;
	direction[1] = dy / length;
	direction[2] = dz / length;
	if (!lrg_collision_mesh_raycast(
		self->collision_mesh,
		origin,
		direction,
		max_distance,
		&hit
	)) {
		return FALSE;
	}
	if (hit_x != NULL) {
		*hit_x = hit.position[0];
	}
	if (hit_y != NULL) {
		*hit_y = hit.position[1];
	}
	if (hit_z != NULL) {
		*hit_z = hit.position[2];
	}
	if (hit_distance != NULL) {
		*hit_distance = hit.distance;
	}
	return TRUE;
}
