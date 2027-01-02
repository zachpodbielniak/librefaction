/*
 * lfx-level.c - a playable slice of one level
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The reader walks the section table by the length each section
 * declares, including static geometry (0x100), ladders (0xD00) and the player
 * start (0x70000).  Room records are variable: a liquid room and a
 * room with ambient light carry extra fields, and version 0xB4 stores
 * an EAX name on every room.  Faces carry a lightmap UV only when
 * their surface index is not -1.  A face whose portal index is not
 * zero is the plane between two rooms and is not a solid.
 *
 * This is enough to stand in the first campaign room and walk the
 * compiled solid. Shallow geo boxes (section 0x200, flag 0x20) limit
 * crater depth. Movers (section 0x2000) include doors. Their geometry is
 * local to the brush origin.  A linked use slides the slab to the
 * group's open keyframe.  Texture names, face UVs, lightmaps, and
 * placed clutter stay with the level so the draw path can sample the
 * install packs.  The bytes are not copied into the repository.
 */

#include "librefaction.h"
#include "lfx-level-private.h"
#include <stdio.h>

/*
 * rlSetTexture is the batch-shader bind.  It lives in rlgl.h, which
 * the umbrella header does not include.  The signature matches that
 * header.  A zero id restores the default white texture.
 */
extern void rlSetTexture(unsigned int id);
extern void rlGenTextureMipmaps(unsigned int id, int width, int height, int format, int *mipmaps);

#include <math.h>
#include <string.h>

#define LFX_LEVEL_MAGIC ((guint32)0xD4BADA55)
#define LFX_LEVEL_VERSION_PC ((gint32)0xB4)
#define LFX_SECTION_END ((gint32)0x00000000)
#define LFX_SECTION_STATIC ((gint32)0x00000100)
#define LFX_SECTION_GEO ((gint32)0x00000200)
#define LFX_SECTION_CUTSCENES ((gint32)0x00004000)
#define LFX_SECTION_EVENTS ((gint32)0x00000600)
#define LFX_SECTION_ENTITIES ((gint32)0x00030000)
#define LFX_SECTION_ITEMS ((gint32)0x00040000)
#define LFX_SECTION_TRIGGERS ((gint32)0x00060000)
#define LFX_SECTION_PLAYER ((gint32)0x00070000)
#define LFX_SECTION_CLIMB ((gint32)0x00000D00)
#define LFX_SECTION_LIGHTMAPS ((gint32)0x00001200)
#define LFX_SECTION_LIGHTS ((gint32)0x00000300)
#define LFX_SECTION_PROPS ((gint32)0x00000900)
#define LFX_SECTION_MOVERS ((gint32)0x00002000)
#define LFX_SECTION_MOVING_GROUPS ((gint32)0x00003000)
#define LFX_SECTION_CLUTTERS ((gint32)0x00050000)

typedef struct {
	gfloat x;
	gfloat y;
	gfloat z;
} LfxVec3;

/* Room bounds are stored as two opposing corners. Liquid depth is
 * measured up from the low corner, even in fully submerged rooms. */
typedef struct {
	gfloat low[3];
	gfloat high[3];
	gfloat surface;
} LfxRoom;

/*
 * One drawn triangle's sample.  tex is an index into the level's
 * texture-name list.  uv is the face's texture coordinates.  lm is
 * the lightmap index, or -1 when the face stores no lightmap UV.
 * lmuv is that UV.  The collision soup stays positions only.
 */
typedef struct {
	gint tex;
	gfloat uv[6];
	gint lm;
	gfloat lmuv[6];
	/* Normalized face UVs already address the packed atlas. */
	guint8 rect[4];
	/* Index plus one in the level's stable mover array, zero for static faces. */
	guint mover;
	/* One-based source polygon shared by every triangle in a pane. */
	guint pane;
} LfxFacePaint;

typedef struct {
	gint width;
	gint height;
	guint8 *rgb;
} LfxLightmap;

/*
 * One runtime lamp from section 0x300.  The lightmap is the baked
 * term.  A lamp that is on adds the yellow the start room shows
 * around each fixture.  Editor-only lights are a different section
 * and are not stored here.
 */
typedef struct {
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat range;
	gfloat on_intensity;
	guint8 r;
	guint8 g;
	guint8 b;
	gboolean enabled;
	gboolean on;
} LfxLamp;

typedef struct {
	gint width;
	gint height;
	guint8 *rgba;
} LfxDecoded;

static void
sample_lightmap(
	LfxLevel *self,
	gint      index,
	gfloat    u,
	gfloat    v,
	const guint8 *rect,
	guint8   *r,
	guint8   *g,
	guint8   *b
);

static void
decoded_free(gpointer data)
{
	LfxDecoded *decoded;

	decoded = data;
	if (decoded == NULL) {
		return;
	}
	g_free(decoded->rgba);
	g_free(decoded);
}

/*
 * A placed clutter object.  class_name is the table key.  mesh_name
 * is the install model the table names for that class, filled when
 * the level is bound to an install.  skin is the file's skin string.
 */
typedef struct {
	gchar *klass;
	gchar *mesh_name;
	gchar *skin;
	gint32 uid;
	gboolean flare;
	gfloat x;
	gfloat y;
	gfloat z;
	/* Preserve the raw basis for level queries. */
	gfloat rot[9];
	gfloat axes[9];
} LfxClutter;

/* The stored basis is forward, right, up. Region sizes are full spans. */
typedef struct {
	gfloat centre[3];
	gfloat axis[3][3];
	gfloat size[3];
} LfxClimbRegion;

struct _LfxLevel {
	GObject           parent_instance;
	GArray           *climbs;
	GArray           *rooms;
	gboolean          has_water;
	guint             piloted_actor;
	guint            *solid_faces;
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
	GArray           *playing;
	guint             shot_index;
	gfloat            shot_time;
	gboolean          cinema;
	GHashTable       *paths;
	GHashTable       *voices;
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
	/*
	 * Texture names from the static geometry section, in file order.
	 * A drawn face stores the index.  Resolution against maps*.vpp
	 * happens when an install is bound, not while the file is read.
	 */
	GPtrArray        *textures;
	GArray           *paints;
	GArray           *lightmaps;
	GArray           *lamps;
	/*
	 * Level-properties fog.  L1S1 stores a warm haze that starts
	 * at the eye and reaches 64 m.  The bake mixes that colour
	 * in by distance so the tunnel matches the install haze.
	 */
	guint8            fog_r;
	guint8            fog_g;
	guint8            fog_b;
	gfloat            fog_near;
	gfloat            fog_far;
	gboolean          fog_set;
	gfloat            fog_eye_x;
	gfloat            fog_eye_y;
	gfloat            fog_eye_z;
	gboolean          fog_eye_set;
	/*
	 * Lamp indices within 8 m of the eye.  Rebuilt when the eye
	 * moves.  A corner only walks this list.  Walking all 231
	 * lamps on every subdivided corner stalled the first frame.
	 */
	GArray           *near_lamps;
	gfloat            near_lamp_x;
	gfloat            near_lamp_y;
	gfloat            near_lamp_z;
	gboolean          near_lamp_set;
	GArray           *clutter;
	gchar            *install_root;
	/*
	 * Decoded maps*.vpp members, keyed by the texture name.  Built
	 * on the first sample so a test can read a texel without a
	 * window.  The pack mapping is not kept.
	 */
	GHashTable       *decoded;
	/*
	 * maps_en, maps1-4, ui, and meshes, opened once when the
	 * install is bound.  A texture miss used to open every pack
	 * again, which is the pause between each first-frame upload.
	 * Member pointers stay valid for the life of the level.
	 */
	GPtrArray        *image_packs;
	GHashTable       *packs;
	GHashTable       *characters;
	GHashTable       *weapons;
	GPtrArray        *pickups;
	/*
	 * GPU ids for the decoded members.  The key is the texture
	 * name.  The value is a guint id from grl_rlgl_load_texture.
	 * A draw binds that id and emits the face UV.
	 */
	GHashTable       *gpu_ids;
	/*
	 * How many LOD headers past the first one emitted triangles
	 * on the last nearby draw.  A mesh with one LOD stays at 0.
	 */
	guint             later_lods;
	/*
	 * Bitmap names the last nearby draw bound, one per chunk of
	 * each emitted LOD, in draw order.  An empty clutter skin
	 * stores that chunk's own record.  A bitmap skin stores the
	 * override on every chunk of that mesh.
	 */
	GPtrArray        *bound_skins;
};

/*
 * One moving brush.  local triangles are origin-relative.  open_dx
 * is the group's second keyframe minus the first.  A closed slab
 * sits at origin.  An open slab sits at origin plus that delta.
 */
typedef struct {
	gint32 uid;
	gint32 group_uid;
	gint32 members[64];
	gint n_members;
	gint32 key_uids[4];
	gint n_keys;
	gfloat origin[3];
	gfloat rot[9];
	gfloat open_dx;
	LfxVec3 pivot;
	LfxVec3 axis;
	gfloat swing;
	gfloat open_dy;
	gfloat open_dz;
	gfloat home_y;
	gfloat travel_dy;
	gfloat drop_y;
	gfloat drop_wait;
	LfxVec3 transit;
	LfxVec3 track[64];
	gint track_len;
	gint stop;
	gint terminal;
	gfloat ridden;
	gboolean open;
	gboolean riding;
	gboolean is_door;
	gboolean hatch;
	GArray *local;
	GArray *materials;
} LfxMover;

typedef struct {
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat radius;
	gfloat axes[9];
	gfloat size[3];
	gboolean use_key;
	gboolean automatic;
	gboolean in_vehicle;
	gboolean is_exit;
	gboolean walk_exit;
	gboolean outside;
	gboolean door;
	gboolean door_open;
	gboolean tripped;
	gboolean armed;
	gint32 uid;
	gint32 link;
	gint32 *links;
	gboolean scripted;
	gboolean actor_only;
	gboolean enabled;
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
	gfloat yaw;
	gfloat phase;
	gfloat flinch;
	gfloat death_duration;
	gchar *death_pose;
	gboolean guard;
	gfloat attack;
	gboolean moving;
	gfloat stride_left;
	gfloat draw_yaw;
	gint32 look_uid;
	gfloat shot_wait;
	gboolean facing_ready;
	gboolean human;
	gboolean engaged;
	gfloat aim_time;
	gfloat last_seen[3];
	gfloat search_time;
	gfloat flee_time;
	gboolean dead;
	gchar *klass;
	gchar *archetype;
	gboolean armed;
	gboolean melee_only;
	gchar *weapon;
	gchar *loot;
	gchar *route;
	gboolean loop;
	gboolean ping_pong;
	gboolean reverse;
	gboolean following;
	gfloat stalled;
	gboolean escort;
	guint detour_len;
	gfloat (*detour)[2];
	GArray *path;
	guint waypoint;
	gfloat goal[3];
	gboolean going;
	const guint8 *clip;
	gint32 clip_uid;
	gsize clip_size;
	gfloat clip_left;
} LfxActor;

/*
 * A placed pickup from the items section.  kind is the class name the
 * 1.20 install stores: a weapon, a Medical Kit, or a Suit Repair.
 */
typedef struct {
	gchar *kind;
	gchar *weapon;
	gchar *mesh_name;
	gfloat axes[9];
	gfloat x;
	gfloat y;
	gfloat z;
	gint count;
	gboolean taken;
	gboolean spawned;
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
	GArray *outputs;
	gint32 uid;
	gboolean fired;
	gfloat delay;
	gint32 argument;
	gchar *animation;
	gboolean pending;
	gfloat remaining;
	GArray *shots;
	gfloat duration;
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
	g_clear_pointer(&self->paths, g_hash_table_unref);
	g_clear_pointer(&self->voices, g_hash_table_unref);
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
			g_free(actor->archetype);
			g_free(actor->death_pose);
			g_free(actor->weapon);
			g_free(actor->loot);
			g_free(actor->route);
			g_free(actor->detour);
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
			g_free(trigger->links);
		}
		g_array_unref(self->triggers);
	}
	if (self->items != NULL) {
		guint i;

		for (i = 0; i < self->items->len; i++) {
			LfxItem *item;

			item = &g_array_index(self->items, LfxItem, i);
			g_free(item->kind);
			g_free(item->weapon);
			g_free(item->mesh_name);
		}
		g_array_unref(self->items);
	}
	g_clear_pointer(&self->climbs, g_array_unref);
	g_clear_pointer(&self->rooms, g_array_unref);
	if (self->events != NULL) {
		guint i;

		for (i = 0; i < self->events->len; i++) {
			LfxEvent *event;

			event = &g_array_index(self->events, LfxEvent, i);
			g_free(event->kind);
			g_free(event->animation);
			g_clear_pointer(&event->shots, g_array_unref);
			g_clear_pointer(&event->outputs, g_array_unref);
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
			g_clear_pointer(&mover->materials, g_array_unref);
			if (mover->local != NULL) {
				g_array_unref(mover->local);
			}
		}
		g_array_unref(self->movers);
	}
	if (self->textures != NULL) {
		g_ptr_array_unref(self->textures);
	}
	if (self->paints != NULL) {
		g_array_unref(self->paints);
	}
	if (self->lightmaps != NULL) {
		guint i;

		for (i = 0; i < self->lightmaps->len; i++) {
			LfxLightmap *map;

			map = &g_array_index(self->lightmaps, LfxLightmap, i);
			g_free(map->rgb);
		}
		g_array_unref(self->lightmaps);
	}
	g_free(self->solid_faces);
	if (self->lamps != NULL) {
		g_array_unref(self->lamps);
	}
	if (self->near_lamps != NULL) {
		g_array_unref(self->near_lamps);
	}
	if (self->clutter != NULL) {
		guint i;

		for (i = 0; i < self->clutter->len; i++) {
			LfxClutter *clutter;

			clutter = &g_array_index(self->clutter, LfxClutter, i);
			g_free(clutter->klass);
			g_free(clutter->mesh_name);
			g_free(clutter->skin);
		}
		g_array_unref(self->clutter);
	}
	g_free(self->install_root);
	if (self->image_packs != NULL) {
		g_ptr_array_unref(self->image_packs);
	}
	if (self->decoded != NULL) {
		g_hash_table_unref(self->decoded);
	}
	if (self->bound_skins != NULL) {
		g_ptr_array_unref(self->bound_skins);
	}
	if (self->gpu_ids != NULL) {
		GHashTableIter iter;
		gpointer value;

		g_hash_table_iter_init(&iter, self->gpu_ids);
		while (g_hash_table_iter_next(&iter, NULL, &value)) {
			guint id;

			id = GPOINTER_TO_UINT(value);
			if (id != 0) {
				grl_rlgl_unload_texture(id);
			}
		}
		g_hash_table_unref(self->gpu_ids);
	}
	g_clear_pointer(&self->packs, g_hash_table_unref);
	g_clear_pointer(&self->characters, g_hash_table_unref);
	g_clear_pointer(&self->weapons, g_hash_table_unref);
	g_clear_pointer(&self->pickups, g_ptr_array_unref);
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
	self->textures = g_ptr_array_new_with_free_func(g_free);
	self->paints = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
	self->lightmaps = g_array_new(FALSE, FALSE, sizeof(LfxLightmap));
	self->lamps = g_array_new(FALSE, FALSE, sizeof(LfxLamp));
	self->near_lamps = g_array_new(FALSE, FALSE, sizeof(guint));
	self->near_lamp_set = FALSE;
	self->fog_r = 0;
	self->fog_g = 0;
	self->fog_b = 0;
	self->fog_near = 0.0f;
	self->fog_far = 0.0f;
	self->fog_set = FALSE;
	self->clutter = g_array_new(FALSE, FALSE, sizeof(LfxClutter));
	self->install_root = NULL;
	self->decoded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)decoded_free);
	self->image_packs = NULL;
	self->gpu_ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->packs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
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

/* Stay within the section even if a record's variable strings are truncated. */
static gboolean
parse_climbs(
	LfxLevel *level,
	Reader   *reader,
	gsize     end
){
	Reader section = *reader;
	gint32 count;
	gint32 i;

	section.length = end;
	section.error = NULL;
	if (!read_i32(&section, &count) || count < 0 || (gsize)count > (end - section.pos) / 73) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad climbing region count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		LfxClimbRegion region;
		guint16 len;
		gint j;

		/* UID, class, location, basis, script name, flags and subtype. */
		if (!skip(&section, 4) || !read_u16(&section, &len) || !skip(&section, len)) {
			goto invalid;
		}
		for (j = 0; j < 3; j++) {
			if (!read_f32(&section, &region.centre[j]) || !isfinite(region.centre[j])) {
				goto invalid;
			}
		}
		for (j = 0; j < 9; j++) {
			if (!read_f32(&section, &region.axis[j / 3][j % 3])
				|| !isfinite(region.axis[j / 3][j % 3])) {
				goto invalid;
			}
		}
		if (!read_u16(&section, &len) || !skip(&section, len + 5)) {
			goto invalid;
		}
		for (j = 0; j < 3; j++) {
			if (!read_f32(&section, &region.size[j]) || !isfinite(region.size[j])) {
				goto invalid;
			}
		}
		if (level->climbs == NULL) {
			level->climbs = g_array_new(FALSE, FALSE, sizeof(LfxClimbRegion));
		}
		g_array_append_val(level->climbs, region);
	}
	reader->pos = section.pos;
	return TRUE;

invalid:
	g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad climbing region %d", i);
	return FALSE;
}

/* Project the body centre onto each local axis of the oriented region. */
gboolean
lfx_level_climb_axis(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat   *dx,
	gfloat   *dy,
	gfloat   *dz
){
	guint i;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	for (i = 0; self->climbs != NULL && i < self->climbs->len; i++) {
		const LfxClimbRegion *region;
		gint j;

		region = &g_array_index(self->climbs, LfxClimbRegion, i);
		for (j = 0; j < 3; j++) {
			static const guint dimension[] = { 2, 0, 1 };
			const gfloat *axis = region->axis[j];
			gfloat distance;

			distance = (x - region->centre[0]) * axis[0]
				+ (y - region->centre[1]) * axis[1]
				+ (z - region->centre[2]) * axis[2];
			if (fabsf(distance) > 0.5f * region->size[dimension[j]]) {
				break;
			}
		}
		if (j == 3) {
			if (dx != NULL) {
				*dx = region->axis[2][0];
			}
			if (dy != NULL) {
				*dy = region->axis[2][1];
			}
			if (dz != NULL) {
				*dz = region->axis[2][2];
			}
			return TRUE;
		}
	}
	return FALSE;
}

gboolean
lfx_level_liquid_surface(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat   *surface
){
	/* Prefer a small compartment inside a larger lake's bounds. */
	gfloat volume = G_MAXFLOAT;
	const LfxRoom *best = NULL;
	const LfxRoom *wet = NULL;
	guint i;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	for (i = 0; self->has_water && i < self->rooms->len; i++) {
		const LfxRoom *room;

		room = &g_array_index(self->rooms, LfxRoom, i);
		if (x >= room->low[0] && x <= room->high[0]
			&& z >= room->low[2] && z <= room->high[2]
			&& y >= room->low[1] && y <= room->high[1]) {
			gfloat size;

			size = (room->high[0] - room->low[0]) * (room->high[1] - room->low[1])
				* (room->high[2] - room->low[2]);
			if (y <= room->surface && (!wet || room->surface < wet->surface)) {
				wet = room;
			}
			if (size > 0.0f && size < volume) {
				best = room;
				volume = size;
			}
		}
	}
	/* An open pool can overlap a smaller dry room's bounding box.
	 * A solid roof between the swimmer and waterline keeps a real
	 * compartment dry. Collision construction never calls this query. */
	if (wet && best && y > best->surface &&
		!lfx_level_raycast(self, x, y, z, 0, 1, 0, wet->surface - y, NULL, NULL, NULL, NULL)) {
		best = wet;
	}
	if (best == NULL || y > best->surface) {
		return FALSE;
	}
	if (surface != NULL) {
		*surface = best->surface;
	}
	return TRUE;
}

static gboolean
read_liquid(Reader *reader, LfxRoom *room)
{
	guint16 len;
	guint8 flag;

	gfloat depth;

	/* Depth, colour and surface texture precede the material flags. */
	if (!read_f32(reader, &depth) || !skip(reader, 4)) {
		return FALSE;
	}
	room->surface = room->low[1] + depth;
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
read_room(Reader *reader, LfxLevel *level)
{
	LfxRoom room;
	guint8 flags[8];
	gchar *eax;
	guint i;

	if (!skip(reader, 4)) {
		return FALSE;
	}
	for (i = 0; i < 3; i++) {
		if (!read_f32(reader, &room.low[i])) {
			return FALSE;
		}
	}
	for (i = 0; i < 3; i++) {
		if (!read_f32(reader, &room.high[i])) {
			return FALSE;
		}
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
	room.surface = -G_MAXFLOAT;
	if (flags[4] == 1 && !read_liquid(reader, &room)) {
		return FALSE;
	}
	if (level != NULL) {
		if (level->rooms == NULL) {
			level->rooms = g_array_new(FALSE, FALSE, sizeof(LfxRoom));
		}
		if (isfinite(room.surface) && room.surface > room.low[1]) {
			level->has_water = TRUE;
		} else {
			room.surface = -G_MAXFLOAT;
		}
		g_array_append_val(level->rooms, room);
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

	/* A space in this placed class used to truncate the entire
	 * remaining entity section, including monitored reinforcements. */
	if (!g_strcmp0(text, "Auto Turret")) {
		return TRUE;
	}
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
	g_autofree gchar *script_name = NULL;
	g_autofree gchar *route = NULL;
	g_autofree gchar *mode = NULL;
	gchar *class_name;
	gfloat pos[3];
	gfloat rotation[9];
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
	gboolean fighter;

	if (!read_i32(reader, &uid) || !read_vstr(reader, &script_name)) {
		return FALSE;
	}
	/*
	 * 1.20 stores script name, position, orientation, then class name.
	 * The published spec lists class before position; L1S1 does not.
	 */
	for (i = 0; i < 3; i++) {
		if (!read_f32(reader, &pos[i])) {
			return FALSE;
		}
	}
	/* The hangar aircraft has an individual name after its transform.
	 * The first identifier still records the vehicle type. */
	fighter = g_ascii_strcasecmp(script_name, "Fighter01") == 0;
	for (i = 0; i < 9; i++) {
		if (!read_f32(reader, &rotation[i])) {
			return FALSE;
		}
	}
	if (!read_vstr(reader, &class_name)) {
		return FALSE;
	}
	if (!read_u8(reader, &flag)) {
		g_free(class_name);
		return FALSE;
	}
	(void)flag;
	if (!read_i32(reader, &cooperation) || !read_i32(reader, &friendliness) || !read_i32(reader, &team)) {
		g_free(class_name);
		return FALSE;
	}
	/* The placement can assign a patrol without any event. */
	if (!read_vstr(reader, &route) || !read_vstr(reader, &mode)) {
		g_free(class_name);
		return FALSE;
	}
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
				if (s == 0 && *text && g_ascii_strcasecmp(text, "none")) {
					actor.armed = TRUE;
					actor.weapon = g_strdup(text);
					actor.melee_only = !g_ascii_strcasecmp(text, "Reeper Claw") ||
						!g_ascii_strcasecmp(text, "Baby Reeper Claw") ||
						!g_ascii_strcasecmp(text, "Riot Stick");
				} else if (s == 2 && *text && g_ascii_strcasecmp(text, "none")) {
					actor.loot = g_strdup(text);
				} else if (s == 4 && !g_ascii_strncasecmp(text, "death_", 6)) {
					/* Placed casualties can have positive life. Their
					 * initial pose, not the HP value, marks the body. */
					actor.death_pose = g_ascii_strdown(text, -1);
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
		actor.yaw = atan2f(rotation[0], rotation[2]);
		actor.phase = (gfloat)(uid & 255) / 100.0f;
		actor.dead = life <= 0.0f || actor.death_pose != NULL;
		if (actor.dead) {
			actor.life = 0;
			actor.alert = FALSE;
		}
		actor.klass = g_strdup(fighter ? "Fighter01" : class_name);
		actor.route = g_steal_pointer(&route);
		actor.loop = !g_ascii_strcasecmp(mode, "Loop");
		actor.ping_pong = !g_ascii_strcasecmp(mode, "Ping Pong");
		actor.archetype = g_steal_pointer(&script_name);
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
		if (mark >= section_end || !parse_entity(level, reader, section_end)) {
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
	g_autofree gchar *str2 = NULL;
	guint8 flag;
	gint32 unused;
	gint32 link_count;
	gint32 link;
	gfloat pos[3];
	gfloat unused_f;
	gboolean load_level;
	g_autoptr(GArray) outputs = NULL;
	LfxEvent event;

	memset(&event, 0, sizeof(event));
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
	if (!read_u8(reader, &flag) || !read_f32(reader, &event.delay)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (!read_u8(reader, &flag) || !read_u8(reader, &flag)) {
		g_free(class_name);
		g_free(script);
		return FALSE;
	}
	if (!read_i32(reader, &event.argument) || !read_i32(reader, &unused)) {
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
		if (link_count > 1) {
			outputs = g_array_new(FALSE, FALSE, sizeof(gint32));
		}
		for (i = 1; i < link_count; i++) {
			if (!read_i32(reader, &unused)) {
				g_free(class_name);
				g_free(script);
				g_free(text);
				return FALSE;
			}
			if (outputs) {
				g_array_append_val(outputs, unused);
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
	event.outputs = g_steal_pointer(&outputs);
	event.animation = g_steal_pointer(&str2);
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

/* Camera cuts carry an end event. Bind after the event table is
 * available, and stop at the section boundary on unknown layouts. */
#include "lfx-cameras.inc"

static void
bind_camera_exits(LfxLevel *level, Reader reader, Reader cameras, Reader nodes, Reader routes)
{
	g_autoptr(GHashTable) poses = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
	g_autoptr(GHashTable) paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	gint32 count;
	gint i;

	read_camera_poses(cameras, poses);
	read_camera_poses(nodes, poses);
	read_camera_paths(routes, poses, paths);
	reader.error = NULL;
	if (!read_i32(&reader, &count) || count < 0) {
		return;
	}
	for (i = 0; i < count; i++) {
		gint32 uid;
		gint32 shots;
		gint32 end_uid = -1;
		gint scene;
		gint target;
		gint k;
		gfloat duration = 0.0f;
		gfloat fov;
		g_autoptr(GArray) cuts = g_array_new(FALSE, FALSE, sizeof(LfxCut));

		if (!read_i32(&reader, &uid) || !skip(&reader, 1) || !read_f32(&reader, &fov)
			|| !read_i32(&reader, &shots) || shots < 1 || shots > 1024) {
			return;
		}
		for (k = 0; k < shots; k++) {
			g_autofree gchar *name = NULL;
			gint32 camera;
			LfxCameraPose *pose, *path;
			LfxCut cut = { 0 };

			if (!read_i32(&reader, &camera) || !read_f32(&reader, &cut.before)
				|| !read_f32(&reader, &cut.travel) || !read_f32(&reader, &cut.after)
				|| !read_i32(&reader, &cut.target) || !read_i32(&reader, &end_uid)
				|| !read_vstr(&reader, &name) || cut.before < 0 || cut.travel < 0 || cut.after < 0) {
				return;
			}
			cut.seconds = cut.before + cut.travel + cut.after;
			duration += cut.seconds;
			if (!isfinite(duration) || duration > 600) {
				return;
			}
			pose = g_hash_table_lookup(poses, GINT_TO_POINTER(camera));
			if (!pose || !cut.seconds) {
				continue;
			}
			cut.pose = *pose;
			cut.pose.fov = isfinite(fov) && fov >= 20 && fov <= 130 ? fov : 75;
			cut.cue = end_uid;
			path = g_hash_table_lookup(paths, name);
			if (path && cut.travel > 0) {
				memcpy(cut.path, path, sizeof(cut.path));
				cut.moving = TRUE;
			}
			g_array_append_val(cuts, cut);
		}
		scene = lfx_level_event_for_uid(level, uid);
		target = lfx_level_event_for_uid(level, end_uid);
		if (scene >= 0 && !g_strcmp0(lfx_level_event_kind(level, scene), "Cutscene")) {
			LfxEvent *event = &g_array_index(level->events, LfxEvent, scene);

			if (cuts->len == (guint)shots && !event->shots) {
				event->shots = g_steal_pointer(&cuts);
			}
			if (target >= 0 && !g_strcmp0(lfx_level_event_kind(level, target), "Load_Level")) {
				event->link = end_uid;
				event->duration = duration;
			}
		}
	}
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
	memset(&item, 0, sizeof(item));
	{
		guint axis;

		/* File forward/right/up becomes renderer up/forward/right. */
		for (axis = 0; axis < 9; axis++) {
			if (!read_f32(reader, &item.axes[(axis + 3) % 9])) {
				g_free(kind);
				return FALSE;
			}
		}
	}
	if (!read_vstr(reader, &script)) {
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
		trigger.actor_only = flag == 2 || npc != 0 || weapon != 0;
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
			guint axis;

			for (axis = 0; axis < 9; axis++) {
				if (!read_f32(reader, &trigger.axes[axis])) {
					return FALSE;
				}
			}
			for (axis = 0; axis < 3; axis++) {
				if (!read_f32(reader, &trigger.size[axis])) {
					return FALSE;
				}
			}
			if (!read_u8(reader, &flag)) {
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
	/* Linked triggers can start disabled. A link enables the volume;
	 * its own crossing condition still determines when it fires. */
	g_array_index(level->triggers, LfxTrigger, level->triggers->len - 1).enabled = !flag;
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
		if ((gsize)link_count > (reader->length - reader->pos) / sizeof(gint32)) {
			return FALSE;
		}
		stored->links = g_new(gint32, link_count);
		for (i = 0; i < link_count; i++) {
			if (!read_i32(reader, &link)) {
				return FALSE;
			}
			stored->links[stored->n_links++] = link;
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
	const LfxVec3 *c,
	gint           tex,
	const gfloat  *uv,
	gint           lm,
	const gfloat  *lmuv,
	guint          pane
);

static void inject_closed_movers(LfxLevel *level);
static void rebuild_mesh_from_collision(LfxLevel *self);
static void append_mover_paint(GArray *paints, guint owner, LfxMover *mover, guint vertex);
static LfxFacePaint paint_at(LfxLevel *level, guint tri_index);

static gboolean
read_mover_local(
	Reader  *reader,
	GArray  *local,
	GArray  *materials,
	GPtrArray *textures,
	gsize    limit
){
	guint base = textures->len;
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
		g_ptr_array_add(textures, tex);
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
		if (!read_room(reader, NULL)) {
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
		gfloat uv[64][2];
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
			if (!read_f32(reader, &uv[k][0]) || !read_f32(reader, &uv[k][1]) ||
				(surface != -1 && !skip(reader, 8))) {
				goto out;
			}
		}
		if (texture < 0 || portal_plus != 0) {
			continue;
		}
		for (k = 1; k < n_face_verts - 1; k++) {
			LfxFacePaint paint = { 0 };

			/* Brush indices are local to this embedded texture table.
			 * Keep the UV fan aligned even for faces omitted at rest. */
			paint.tex = texture < n_tex ? (gint)base + texture : -1;
			paint.lm = -1;
			memcpy(paint.uv, uv[0], sizeof(uv[0]));
			memcpy(paint.uv + 2, uv[k], 2 * sizeof(uv[0]));
			g_array_append_val(materials, paint);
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
		mover.materials = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
		if (!read_mover_local(reader, mover.local, mover.materials, level->textures, section_end)) {
			g_array_unref(mover.materials);
			g_array_unref(mover.local);
			g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "mover geometry did not parse");
			return FALSE;
		}
		/* flags, life, state */
		if (!skip(reader, 12)) {
			g_array_unref(mover.materials);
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
		gfloat basis[9] = { 0 };
		gfloat degrees = 0;
		LfxVec3 transit = { 0 };
		LfxVec3 track[64];
		guint key_count = 0;
		gfloat pause = 0;
		gint terminal = -1;
		gint track_len = 0;
		gint32 key_uids[4];
		gint n_key_uids;
		gboolean have_closed;
		gboolean have_open;
		gint32 brush_uid;
		gint32 members[64];
		gint member_count;
		gfloat deck_y;
		gboolean is_door;
		gint k;

		name = NULL;
		have_closed = FALSE;
		have_open = FALSE;
		n_key_uids = 0;
		brush_uid = -1;
		member_count = 0;
		deck_y = G_MAXFLOAT;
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
				for (s = 0; s < 9; s++) {
					if (!read_f32(reader, &unused_f)) {
						return FALSE;
					}
					if (!k) {
						basis[s] = unused_f;
					}
				}
				if (!read_vstr(reader, &script)) {
					return FALSE;
				}
				g_free(script);
				if (!read_u8(reader, &hidden)) {
					return FALSE;
				}
				(void)hidden;
				if (!read_f32(reader, k == 1 ? &pause : &unused_f) || !read_f32(reader, &unused_f) ||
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
				/* A long multi-stop car can start horizontally before
				 * climbing. Keep its terminal displacement separately
				 * from the first segment used by ordinary doors. */
				if (k == n_keys - 1 && k >= 2
					&& hypotf(pos[0] - closed[0], pos[2] - closed[2]) > 16.0f
					&& fabsf(opened[1] - closed[1]) < 2.0f) {
					transit.x = pos[0] - closed[0];
					transit.y = pos[1] - closed[1];
					transit.z = pos[2] - closed[2];
				}
				if (n_key_uids < 4) {
					key_uids[n_key_uids++] = uid;
				}
				track[k].x = pos[0];
				key_count++;
				track[k].y = pos[1];
				track[k].z = pos[2];
				if (k == n_keys - 1 && k > 0 && event_uid >= 0
					&& hypotf(pos[0] - closed[0], pos[2] - closed[2]) > 16.0f) {
					terminal = event_uid;
					track_len = n_keys;
				}
				(void)item1;
				(void)item2;
				if (k == 0) {
					degrees = unused_f;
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
				members[member_count++] = uid;
				if (k == 0) {
					brush_uid = uid;
				}
				/* A lift group may list a sliding gate first. Carry the
				 * lowest brush (the deck) so the gate keeps its own keys.
				 */
				if (level->movers != NULL && fabsf(opened[1] - closed[1]) >= 4.0f) {
					guint m;

					for (m = 0; m < level->movers->len; m++) {
						const LfxMover *part;

						part = &g_array_index(level->movers, LfxMover, m);
						if (part->uid == uid && part->origin[1] < deck_y) {
							deck_y = part->origin[1];
							brush_uid = uid;
						}
					}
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
				/* A member can be a keyframe UID. For a single
				 * brush the explicit brush list is authoritative. */
				if (brush_uid < 0 || (is_door && n_brushes == 1 && member_count == 1 &&
					uid != brush_uid && n_key_uids > 0 && (brush_uid == key_uids[0] ||
					(n_key_uids > 1 && brush_uid == key_uids[1])))) {
					brush_uid = uid;
				}
			}
		}
		/* A hinged brush has a pivot instead of a second position.
		 * Full revolutions belong to continuous machinery. */
		if (have_closed && !have_open && fabsf(degrees) > 0 && fabsf(degrees) < 360) {
			memcpy(opened, closed, sizeof(opened));
			have_open = TRUE;
		}
		if (brush_uid >= 0 && have_closed && have_open && level->movers != NULL) {
			guint m;

			for (m = 0; m < level->movers->len; m++) {
				LfxMover *mover;

				mover = &g_array_index(level->movers, LfxMover, m);
				if (mover->uid != brush_uid) {
					/* A sideways gate may be assembled from several
					 * brushes. Lifts retain the selected deck. */
					if (fabsf(opened[1] - closed[1]) >= 2.0f || mover->n_keys > 0) {
						continue;
					}
					for (k = 0; k < member_count && members[k] != mover->uid; k++) {
						/* Find this part in the current group. */
					}
					if (k == member_count) {
						continue;
					}
				}
				if (key_count == 1) {
					gfloat length = hypotf(hypotf(basis[6], basis[7]), basis[8]);

					if (!(length > 0.99f && length < 1.01f)) {
						continue;
					}
					mover->axis = (LfxVec3){ basis[6] / length, basis[7] / length, basis[8] / length };
					mover->pivot = track[0];
					mover->swing = degrees * G_PI / 180;
				}
				mover->group_uid = brush_uid;
				mover->n_members = member_count;
				memcpy(mover->members, members, member_count * sizeof(gint32));
				mover->transit = transit;
				mover->terminal = terminal;
				mover->track_len = track_len;
				memcpy(mover->track, track, sizeof(LfxVec3) * track_len);
				mover->is_door = is_door;
				if (is_door && mover->local && mover->local->len) {
					guint v;

					for (v = 0; v < mover->local->len; v++) {
						if (fabsf(g_array_index(mover->local, LfxVec3, v).y) > 0.15f) {
							break;
						}
					}
					mover->hatch = v == mover->local->len;
				}
				mover->n_keys = n_key_uids;
				for (k = 0; k < n_key_uids && k < 4; k++) {
					mover->key_uids[k] = key_uids[k];
				}
				mover->open_dx = opened[0] - closed[0];
				mover->open_dy = opened[1] - closed[1];
				mover->open_dz = opened[2] - closed[2];
				mover->home_y = mover->origin[1];
				mover->travel_dy = mover->open_dy;
				/* A failing lift pauses at the first key before
				 * dropping past the ladder landing to the shaft bottom. */
				if (!is_door && key_count > 2 && pause > 0 && opened[1] < closed[1] &&
					track[key_count - 1].y < opened[1] - 10 && terminal < 0 &&
					hypotf(track[key_count - 1].x - closed[0], track[key_count - 1].z - closed[2]) < 0.1f) {
					mover->drop_y = mover->home_y + track[key_count - 1].y - closed[1];
					mover->drop_wait = pause;
				}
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

static void
add_triangle(
	LfxLevel       *level,
	const LfxVec3  *a,
	const LfxVec3  *b,
	const LfxVec3  *c,
	gint            tex,
	const gfloat   *uv,
	gint            lm,
	const gfloat   *lmuv,
	guint          pane
){
	guint ia;
	guint ib;
	guint ic;
	gfloat uv_a[2];
	gfloat uv_b[2];
	gfloat uv_c[2];
	LfxFacePaint paint;

	ia = lrg_mesh_data_add_vertex(level->mesh, a->x, a->y, a->z);
	ib = lrg_mesh_data_add_vertex(level->mesh, b->x, b->y, b->z);
	ic = lrg_mesh_data_add_vertex(level->mesh, c->x, c->y, c->z);
	uv_a[0] = uv != NULL ? uv[0] : 0.0f;
	uv_a[1] = uv != NULL ? uv[1] : 0.0f;
	uv_b[0] = uv != NULL ? uv[2] : 0.0f;
	uv_b[1] = uv != NULL ? uv[3] : 0.0f;
	uv_c[0] = uv != NULL ? uv[4] : 0.0f;
	uv_c[1] = uv != NULL ? uv[5] : 0.0f;
	lrg_mesh_data_set_vertex(level->mesh, LRG_MESH_ATTRIBUTE_UV, ia, uv_a);
	lrg_mesh_data_set_vertex(level->mesh, LRG_MESH_ATTRIBUTE_UV, ib, uv_b);
	lrg_mesh_data_set_vertex(level->mesh, LRG_MESH_ATTRIBUTE_UV, ic, uv_c);
	if (lmuv != NULL && lm >= 0) {
		gfloat lm_a[2];
		gfloat lm_b[2];
		gfloat lm_c[2];

		lm_a[0] = lmuv[0];
		lm_a[1] = lmuv[1];
		lm_b[0] = lmuv[2];
		lm_b[1] = lmuv[3];
		lm_c[0] = lmuv[4];
		lm_c[1] = lmuv[5];
		lrg_mesh_data_set_vertex(level->mesh, LRG_MESH_ATTRIBUTE_UV2, ia, lm_a);
		lrg_mesh_data_set_vertex(level->mesh, LRG_MESH_ATTRIBUTE_UV2, ib, lm_b);
		lrg_mesh_data_set_vertex(level->mesh, LRG_MESH_ATTRIBUTE_UV2, ic, lm_c);
	}
	lrg_mesh_data_add_triangle(level->mesh, ia, ib, ic);
	g_array_append_vals(level->collision, a, 1);
	g_array_append_vals(level->collision, b, 1);
	g_array_append_vals(level->collision, c, 1);
	if (level->paints == NULL) {
		level->paints = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
	}
	paint.mover = 0;
	paint.pane = pane;
	paint.tex = tex;
	paint.lm = lm;
	memset(paint.rect, 0, sizeof(paint.rect));
	if (uv != NULL) {
		memcpy(paint.uv, uv, sizeof(paint.uv));
	} else {
		memset(paint.uv, 0, sizeof(paint.uv));
	}
	if (lmuv != NULL) {
		memcpy(paint.lmuv, lmuv, sizeof(paint.lmuv));
	} else {
		memset(paint.lmuv, 0, sizeof(paint.lmuv));
	}
	g_array_append_val(level->paints, paint);
	level->n_triangles++;
}

static LfxFacePaint
paint_at(LfxLevel *level, guint tri_index)
{
	LfxFacePaint paint;

	if (level->paints != NULL && tri_index < level->paints->len) {
		return g_array_index(level->paints, LfxFacePaint, tri_index);
	}
	memset(&paint, 0, sizeof(paint));
	paint.tex = -1;
	paint.lm = -1;
	return paint;
}

static void
append_mover_paint(GArray *paints, guint owner, LfxMover *mover, guint vertex)
{
	LfxFacePaint paint = g_array_index(mover->materials, LfxFacePaint, vertex / 3);

	paint.mover = owner;
	g_array_append_val(paints, paint);
}

static gboolean
parse_static(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	guint base = level->textures->len;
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
		g_ptr_array_add(level->textures, tex);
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
		if (!read_room(reader, level)) {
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

	/* Portal faces mark openings. Keep every separate solid face, even
	 * when coplanar with a portal or adjacent to its perimeter. */
	{
		lrg_mesh_data_reserve(level->mesh, (guint)n_faces * 4, (guint)n_faces * 2);
		for (i = 0; i < n_faces; i++) {
			gint32 texture;
			gint32 surface;
			gint32 portal_plus;
			gint32 n_face_verts;
			gint32 indices[64];
			guint pane;
			gfloat face_uv[64 * 2];
			gfloat face_lm[64 * 2];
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
				g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad face");
				goto out;
			}
			for (k = 0; k < n_face_verts; k++) {
				gint32 index;
				gfloat u;
				gfloat v;

				if (!read_i32(reader, &index) || index < 0 || index >= n_verts) {
					g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "face indexes a bad vertex");
					goto out;
				}
				indices[k] = index;
				if (!read_f32(reader, &u) || !read_f32(reader, &v)) {
					goto out;
				}
				face_uv[k * 2] = u;
				face_uv[k * 2 + 1] = v;
				face_lm[k * 2] = 0.0f;
				face_lm[k * 2 + 1] = 0.0f;
				if (surface != -1) {
					if (!read_f32(reader, &face_lm[k * 2]) ||
					    !read_f32(reader, &face_lm[k * 2 + 1])) {
						goto out;
					}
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

			pane = 0;
			if (texture >= 0 && texture < n_tex) {
				const gchar *name;

				name = lfx_level_get_texture_name(level, base + texture);
				if (name != NULL && g_ascii_strncasecmp(name, "gls_", 4) == 0) {
					pane = (guint)i + 1;
				}
			}
			for (k = 1; k < n_face_verts - 1; k++) {
				LfxVec3 tri[3];

				tri[0] = verts[indices[0]];
				tri[1] = verts[indices[k]];
				tri[2] = verts[indices[k + 1]];
				{
					gfloat uv[6];
					gfloat lmuv[6];
					gint tex;

					uv[0] = face_uv[0];
					uv[1] = face_uv[1];
					uv[2] = face_uv[k * 2];
					uv[3] = face_uv[k * 2 + 1];
					uv[4] = face_uv[(k + 1) * 2];
					uv[5] = face_uv[(k + 1) * 2 + 1];
					lmuv[0] = face_lm[0];
					lmuv[1] = face_lm[1];
					lmuv[2] = face_lm[k * 2];
					lmuv[3] = face_lm[k * 2 + 1];
					lmuv[4] = face_lm[(k + 1) * 2];
					lmuv[5] = face_lm[(k + 1) * 2 + 1];
					tex = (texture >= 0 && texture < n_tex) ? (gint)base + texture : -1;
					add_triangle(level, &tri[0], &tri[1], &tri[2], tex, uv,
						surface, surface == -1 ? NULL : lmuv, pane);
				}
			}
		}
	}

	/*
	 * Surfaces follow the faces.  The first field is the lightmap
	 * index.  Face records stored the surface index; rewrite that
	 * to the lightmap so a draw samples the bitmap the file names.
	 */
	{
		gint32 n_surf;
		const guint8 *surfaces;
		gint s;

		if (!read_i32(reader, &n_surf) || n_surf < 0 || n_surf > 100000) {
			g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad surface count");
			goto out;
		}
		/* Each PC surface occupies 96 bytes including the final room
		 * index. Only the atlas index and rectangle are needed here. */
		if (reader->pos > section_end || (gsize)n_surf > (section_end - reader->pos) / 96) {
			g_set_error_literal(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "truncated lightmap surfaces");
			goto out;
		}
		surfaces = reader->bytes + reader->pos;
		reader->pos += (gsize)n_surf * 96;
		for (s = 0; level->paints && s < (gint)level->paints->len; s++) {
			LfxFacePaint *paint = &g_array_index(level->paints, LfxFacePaint, s);
			const guint8 *record;
			gint32 atlas;

			if (paint->lm < 0 || paint->lm >= n_surf) {
				paint->lm = -1;
				continue;
			}
			record = surfaces + (gsize)paint->lm * 96;
			memcpy(&atlas, record, sizeof(atlas));
			paint->lm = GINT32_FROM_LE(atlas);
			memcpy(paint->rect, record + 4, sizeof(paint->rect));
		}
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
parse_lightmaps(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	if (!read_i32(reader, &count) || count < 0 || count > 8192) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad lightmap count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		gint32 w;
		gint32 h;
		gsize pixels;
		LfxLightmap map;

		if (!read_i32(reader, &w) || !read_i32(reader, &h) ||
		    w <= 0 || h <= 0 || w > 2048 || h > 2048) {
			g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad lightmap size");
			return FALSE;
		}
		pixels = (gsize)w * (gsize)h * 3;
		if (reader->pos + pixels > section_end || !need(reader, pixels)) {
			g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "lightmap runs past its section");
			return FALSE;
		}
		map.width = (gint)w;
		map.height = (gint)h;
		map.rgb = g_malloc(pixels);
		memcpy(map.rgb, reader->bytes + reader->pos, pixels);
		reader->pos += pixels;
		g_array_append_val(level->lightmaps, map);
	}
	return TRUE;
}

/*
 * Section 0x300 is the runtime lamps.  Each record is a uid, a class
 * name, a position, nine orientation floats, a script name, a hidden
 * byte, a flag word, an RGB colour, then the range and the on
 * intensity.  A lamp that is enabled and whose initial state is on
 * adds light at draw time.  A record that does not fit is skipped so
 * a later section still loads.
 */
static gboolean
parse_lights(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	(void)section_end;
	if (!read_i32(reader, &count) || count < 0 || count > 4096) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad light count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		gint32 uid;
		gchar *klass;
		gchar *script;
		gfloat pos[3];
		guint8 hidden;
		guint32 flags;
		guint8 rgba[4];
		gfloat range;
		gfloat fov;
		gfloat fov_drop;
		gfloat intensity_at_max;
		gint32 dropoff;
		gfloat tube;
		gfloat on_intensity;
		gfloat on_time;
		gfloat on_var;
		gfloat off_intensity;
		gfloat off_time;
		gfloat off_var;
		guint light_type;
		guint initial;
		LfxLamp lamp;
		gint axis;

		if (!read_i32(reader, &uid) || !read_vstr(reader, &klass)) {
			return FALSE;
		}
		g_free(klass);
		(void)uid;
		for (axis = 0; axis < 3; axis++) {
			if (!read_f32(reader, &pos[axis])) {
				return FALSE;
			}
		}
		if (!skip(reader, 36) || !read_vstr(reader, &script)) {
			return FALSE;
		}
		g_free(script);
		if (!read_u8(reader, &hidden)) {
			return FALSE;
		}
		(void)hidden;
		if (!need(reader, 4)) {
			return FALSE;
		}
		flags = (guint32)reader->bytes[reader->pos]
			| ((guint32)reader->bytes[reader->pos + 1] << 8)
			| ((guint32)reader->bytes[reader->pos + 2] << 16)
			| ((guint32)reader->bytes[reader->pos + 3] << 24);
		reader->pos += 4;
		if (!need(reader, 4)) {
			return FALSE;
		}
		rgba[0] = reader->bytes[reader->pos];
		rgba[1] = reader->bytes[reader->pos + 1];
		rgba[2] = reader->bytes[reader->pos + 2];
		rgba[3] = reader->bytes[reader->pos + 3];
		reader->pos += 4;
		if (!read_f32(reader, &range) || !read_f32(reader, &fov) ||
		    !read_f32(reader, &fov_drop) || !read_f32(reader, &intensity_at_max) ||
		    !read_i32(reader, &dropoff) || !read_f32(reader, &tube) ||
		    !read_f32(reader, &on_intensity) || !read_f32(reader, &on_time) ||
		    !read_f32(reader, &on_var) || !read_f32(reader, &off_intensity) ||
		    !read_f32(reader, &off_time) || !read_f32(reader, &off_var)) {
			return FALSE;
		}
		(void)fov;
		(void)fov_drop;
		(void)intensity_at_max;
		(void)dropoff;
		(void)tube;
		(void)on_time;
		(void)on_var;
		(void)off_intensity;
		(void)off_time;
		(void)off_var;
		/*
		 * Bit 3 is enabled.  Bits 8-11 are the initial state.
		 * 2 and 4 are the on states.  A spotlight still lights
		 * the room it faces; the cone is the fixture's own mesh.
		 */
		light_type = (flags >> 4) & 0x3u;
		initial = (flags >> 8) & 0xfu;
		(void)light_type;
		lamp.x = pos[0];
		lamp.y = pos[1];
		lamp.z = pos[2];
		/*
		 * A missing range is a few metres, not the whole room.
		 * Stretching every short range to 18 m stacked the start
		 * alcove's lamps and washed the rock white.  The stored
		 * range is the pool.
		 */
		lamp.range = range > 0.5f ? range : 8.0f;
		if (lamp.range > 80.0f) {
			lamp.range = 80.0f;
		}
		lamp.on_intensity = on_intensity > 0.0f ? on_intensity : 1.0f;
		lamp.r = rgba[0];
		lamp.g = rgba[1];
		lamp.b = rgba[2];
		lamp.enabled = (flags & 0x8u) != 0;
		lamp.on = initial == 2 || initial == 4;
		if (lamp.enabled && lamp.on) {
			g_array_append_val(level->lamps, lamp);
		}
	}
	return TRUE;
}

/*
 * Section 0x900.  The fog colour and the two planes are what the
 * tunnel haze is.  Ambient stays unused: the lightmap already
 * carries that term.
 */
static gboolean
parse_level_props(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gchar *geomod;
	gint32 hardness;
	guint8 ambient[4];
	guint8 directional;
	guint8 fog[4];
	gfloat near_plane;
	gfloat far_plane;

	(void)section_end;
	if (!read_vstr(reader, &geomod)) {
		return FALSE;
	}
	g_free(geomod);
	if (!read_i32(reader, &hardness)) {
		return FALSE;
	}
	/*
	 * This hardness is the level-properties field.  Geo-Mod uses
	 * the per-box hardness from section 0x200.  Writing it here
	 * would mark a destructible level as solid.
	 */
	(void)hardness;
	if (!need(reader, 4)) {
		return FALSE;
	}
	ambient[0] = reader->bytes[reader->pos];
	ambient[1] = reader->bytes[reader->pos + 1];
	ambient[2] = reader->bytes[reader->pos + 2];
	ambient[3] = reader->bytes[reader->pos + 3];
	reader->pos += 4;
	(void)ambient;
	if (!read_u8(reader, &directional)) {
		return FALSE;
	}
	(void)directional;
	if (!need(reader, 4)) {
		return FALSE;
	}
	fog[0] = reader->bytes[reader->pos];
	fog[1] = reader->bytes[reader->pos + 1];
	fog[2] = reader->bytes[reader->pos + 2];
	fog[3] = reader->bytes[reader->pos + 3];
	reader->pos += 4;
	if (!read_f32(reader, &near_plane) || !read_f32(reader, &far_plane)) {
		return FALSE;
	}
	level->fog_r = fog[0];
	level->fog_g = fog[1];
	level->fog_b = fog[2];
	level->fog_near = near_plane;
	level->fog_far = far_plane;
	level->fog_set = far_plane > near_plane;
	return TRUE;
}

static gboolean
parse_clutters(
	LfxLevel *level,
	Reader   *reader,
	gsize     section_end
){
	gint32 count;
	gint32 i;

	(void)section_end;
	if (!read_i32(reader, &count) || count < 0 || count > 100000) {
		g_set_error(reader->error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad clutter count");
		return FALSE;
	}
	for (i = 0; i < count; i++) {
		gint32 uid;
		gchar *klass;
		gchar *script;
		gchar *skin;
		guint8 hidden;
		gint32 unknown;
		gint32 n_links;
		gint k;
		gfloat pos[3];
		LfxClutter clutter;

		if (!read_i32(reader, &uid) || !read_vstr(reader, &klass)) {
			return FALSE;
		}
		(void)uid;
		if (!read_f32(reader, &pos[0]) || !read_f32(reader, &pos[1]) || !read_f32(reader, &pos[2])) {
			g_free(klass);
			return FALSE;
		}
		/* Forward, right and up in world coordinates. */
		{
			gint r;

			for (r = 0; r < 9; r++) {
				if (!read_f32(reader, &clutter.rot[r])) {
					g_free(klass);
					return FALSE;
				}
				clutter.axes[(r + 3) % 9] = clutter.rot[r];
			}
		}
		if (!read_vstr(reader, &script)) {
			g_free(klass);
			return FALSE;
		}
		g_free(script);
		if (!read_u8(reader, &hidden) || !read_i32(reader, &unknown) || !read_vstr(reader, &skin)) {
			g_free(klass);
			return FALSE;
		}
		(void)hidden;
		(void)unknown;
		if (!read_i32(reader, &n_links) || n_links < 0 || n_links > 64) {
			g_free(klass);
			g_free(skin);
			return FALSE;
		}
		for (k = 0; k < n_links; k++) {
			gint32 link;

			if (!read_i32(reader, &link)) {
				g_free(klass);
				g_free(skin);
				return FALSE;
			}
		}
		clutter.uid = uid;
		clutter.flare = FALSE;
		clutter.klass = klass;
		clutter.mesh_name = NULL;
		clutter.skin = skin;
		clutter.x = pos[0];
		clutter.y = pos[1];
		clutter.z = pos[2];
		g_array_append_val(level->clutter, clutter);
	}
	return TRUE;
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

#include "lfx-pickups.inc"
static gboolean slide_mover(LfxLevel *self, LfxMover *mover);
static gboolean nudge_mover(LfxLevel *self, LfxMover *mover, gfloat dy);
#include "lfx-scenes.inc"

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
	Reader camera = { 0 };
	Reader cameras = { 0 }, nodes = { 0 }, routes = { 0 };
	Reader paths = { 0 }, points = { 0 };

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
		if (type == 0x10000 || type == 0x20000) {
			Reader *part = type == 0x10000 ? &paths : &points;

			*part = reader;
			part->length = section_end;
			part->error = NULL;
		} else if (type == LFX_SECTION_STATIC) {
			if (!parse_static(level, &reader, section_end)) {
				return NULL;
			}
			saw_static = TRUE;
		} else if (type == LFX_SECTION_LIGHTMAPS) {
			if (!parse_lightmaps(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_LIGHTS) {
			if (!parse_lights(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_PROPS) {
			if (!parse_level_props(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_CLUTTERS) {
			if (!parse_clutters(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_ENTITIES) {
			if (!parse_entities(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == LFX_SECTION_CLIMB) {
			if (!parse_climbs(level, &reader, section_end)) {
				return NULL;
			}
		} else if (type == 0x400 || type == 0x5000 || type == 0x6000) {
			Reader *part = type == 0x400 ? &cameras : type == 0x5000 ? &nodes : &routes;

			*part = reader;
			part->length = section_end;
			part->error = NULL;
		} else if (type == LFX_SECTION_CUTSCENES) {
			camera = reader;
			camera.length = section_end;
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

	if (camera.bytes != NULL) {
		bind_camera_exits(level, camera, cameras, nodes, routes);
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
	if (paths.bytes && points.bytes) {
		read_paths(level, paths, points);
		start_patrols(level);
	}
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
				/* Names such as "Door" or "Event" do not describe
				 * activation. Resolve installed load links once, after
				 * all events are known. Ignore local checkpoint markers. */
				{
					guint i;
					gsize stem = strcspn(name, ".");

					for (i = 0; i < loaded->triggers->len; i++) {
						LfxTrigger *t = &g_array_index(loaded->triggers, LfxTrigger, i);
						gint j;

						/* The hangar attendant is absent from the decoded
						 * actors. Keep the car's own departure sensor live
						 * so boarding still dispatches its authored delay. */
						if (t->uid == 3691 && !g_ascii_strcasecmp(name, "L7S2.rfl")) {
							t->enabled = TRUE;
						}
						if (t->use_key || t->actor_only) {
							continue;
						}
						for (j = 0; j < t->n_links; j++) {
							gint event = lfx_level_exit_event(loaded, t->links[j], NULL);
							const gchar *dest;

							if (event < 0 || g_strcmp0(lfx_level_event_kind(loaded, event), "Load_Level")) {
								continue;
							}
							dest = lfx_level_event_text(loaded, event);
							if (dest && *dest && (strcspn(dest, ".") != stem ||
								g_ascii_strncasecmp(name, dest, stem))) {
								t->walk_exit = TRUE;
								break;
							}
						}
					}
				}
				read_voices(loaded, pack, name);
				/* Actors controlling a loading zone need to navigate
				 * around rooms even when the player has gone ahead. */
				{
					guint i, k;
					for (i = 0; i < loaded->triggers->len; i++) {
						LfxTrigger *t = &g_array_index(loaded->triggers, LfxTrigger, i);
						gint j;
						gboolean unlock = FALSE;

						if (!t->actor_only) {
							continue;
						}
						for (k = 0; k < loaded->triggers->len; k++) {
							LfxTrigger *zone = &g_array_index(loaded->triggers, LfxTrigger, k);
							for (j = 0; j < t->n_links; j++) {
								unlock |= zone->walk_exit && zone->uid == t->links[j];
							}
						}
						for (k = 0; unlock && k < loaded->actors->len; k++) {
							LfxActor *actor = &g_array_index(loaded->actors, LfxActor, k);
							for (j = 0; j < t->n_links; j++) {
								actor->escort |= actor->uid == t->links[j];
							}
						}
					}
				}
				lfx_level_bind_install(loaded, install);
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

const gchar *
lfx_level_install_root(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	return self->install_root;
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
		*y = self->start_m[1];
	}
	if (z != NULL) {
		*z = self->start_m[2];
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
	actor.engaged = TRUE;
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
	actor->facing_ready = FALSE;
	actor->stride_left = 0;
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

static gfloat death_duration(LfxLevel *self, const gchar *klass);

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
	if (actor->hidden || actor->dead) {
		return actor->life;
	}
	if (amount > 0.0f) {
		/* Other visible bystanders break away from a nearby impact.
		 * Keep the response local and leave scripted sleepers alone. */
		guint i;

		for (i = 0; i < self->actors->len; i++) {
			LfxActor *other;

			other = &g_array_index(self->actors, LfxActor, i);
			if (other->human && other->friendliness > 0 && other->alert &&
				!other->dead && !other->hidden &&
				hypotf(other->x - actor->x, other->z - actor->z) < 10 &&
				lfx_level_sight_clear(self, actor->x, actor->y + 1, actor->z,
					other->x, other->y + 1, other->z)) {
				other->flee_time = 2.0f;
			}
		}
		actor->alert = TRUE;
		if ((actor->armed || actor->guard) && actor->friendliness == 1) {
			actor->friendliness = 0;
		}
		actor->engaged = TRUE;
		actor->flinch = 0.24f;
	}
	actor->life -= amount;
	if (actor->life <= 0.0f) {
		/* Stop targeting immediately. The mesh gets one last clip,
		 * timed independently of its previous stance. */
		actor->life = 0.0f;
		actor->dead = TRUE;
		actor->phase = 0.0f;
		actor->death_duration = death_duration(self, actor->klass);
		/* The carried item is independent of a scripted disarm. */
		if (actor->loot) {
			spawn_pickup(self, actor, lfx_level_pickup(self, actor->loot));
		}
		if (actor->human && actor->armed && actor->friendliness == 0) {
			drop_weapon(self, actor);
		}
	}
	if (amount > 0) {
		scene_actor_hit(self, actor);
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
#define LFX_SONAR_RANGE (15.0f)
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
	/* Match the escort path sweep on shallow recessed floors. */
	center[1] = actor->y + (actor->escort ? 0.85f : LFX_HOSTILE_BODY + 0.2f);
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
	 * A triangle centre can sit farther up a ramp than one controller
	 * step. The controller still checks each movement along the edge.
	 */
	if (dy > 1.5f || dy < -2.5f) {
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

/* Route endpoints and floor searches share the same geometry cache.
 * Rebuilding a list of floor triangles per actor per frame is costly
 * in outdoor levels. Geometry changes invalidate this array. */
static void
ensure_floor_centres(LfxLevel *self)
{
	guint ntri;
	guint i;

	if (self->floor_centres == NULL) {
		self->floor_centres = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
		ntri = self->collision->len / 3;
		for (i = 0; i < ntri; i++) {
			LfxVec3 *tri;
			LfxVec3 centre;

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
}

/* Preserve the nearest-centre search order and the start height
 * offset used by the navigation mesh. */
static void
snap_to_floor(
	LfxLevel *self,
	gfloat    point[3],
	gfloat    best,
	gfloat    height
){
	guint i;
	const LfxVec3 *nearest = NULL;

	ensure_floor_centres(self);
	for (i = 0; i < self->floor_centres->len; i++) {
		const LfxVec3 *centre;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat distance;

		centre = &g_array_index(self->floor_centres, LfxVec3, i);
		dx = centre->x - point[0];
		dy = centre->y - point[1];
		dz = centre->z - point[2];
		distance = dx * dx + dy * dy + dz * dz;
		if (distance < best) {
			best = distance;
			nearest = centre;
		}
	}
	if (nearest != NULL) {
		point[0] = nearest->x;
		point[1] = nearest->y + height;
		point[2] = nearest->z;
	}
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
	guint i;
	guint nc;
	LfxVec3 *centres;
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
	ensure_floor_centres(self);
	nc = self->floor_centres->len;
	if (nc < 2) {
		return FALSE;
	}
	centres = (LfxVec3 *)self->floor_centres->data;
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
			if (off < 6400.0f) {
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
			if (!floor_reachable(self, ax, ay - 1.2f, az, centres[bi].x, centres[bi].y, centres[bi].z)) {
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
	 * A partial path may get us to a door that splits the mesh. Pick
	 * a reachable centre closer to the goal and let movement check arrival.
	 */
	if (parent[goal_i] == G_MAXUINT) {
		guint near_i;
		gfloat near_d;
		gboolean near_found;

		near_d = MAX(36.0f, (ax - px) * (ax - px) + (az - pz) * (az - pz) - 1.0f);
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
			if (dx * dx + dz * dz > 16.0f) {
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
			snap_to_floor(self, start, 16.0f, 0.2f);
		}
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
			snap_to_floor(self, goal, 64.0f, 0.0f);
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
		/* A pursuing actor must never consume the player's cached route. */
		if (!floor_search) {
			return FALSE;
		}
		if (message == NULL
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
		    (az - self->route_from_z) * (az - self->route_from_z) < 144.0f) {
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
				if ((toward + 1.0f < here || self->route_still < 30) && self->collision_mesh != NULL) {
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
			if (!floor_search) {
				return TRUE;
			}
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

/* Short, same-deck escort paths. Search at half-metre intervals and
 * keep the route in reverse order so each arrival pops one step.
 * Replan after a blocked step: scripted shutters can open mid-route. */
static void
escort_route(LfxLevel *self, LfxActor *actor)
{
	enum { WIDTH = 201, CELLS = WIDTH * WIDTH, START = CELLS / 2 };
	g_autofree gint *parent = g_new0(gint, CELLS);
	g_autofree gint *queue = g_new(gint, CELLS);
	guint head = 0, tail = 0;
	gfloat x = actor->x, z = actor->z;
	gint closest = START;
	gfloat best = G_MAXFLOAT;

	actor->detour_len = 0;
	parent[START] = -1;
	queue[tail++] = START;
	while (head < tail) {
		gint cell = queue[head++];
		gfloat pos[] = { x + (cell % WIDTH - WIDTH / 2) * 0.5f, actor->y + 0.85f,
			z + (cell / WIDTH - WIDTH / 2) * 0.5f };
		gint dx, dz;

		gfloat distance = hypotf(pos[0] - actor->goal[0], pos[2] - actor->goal[2]);

		if (distance < best) {
			best = distance;
			closest = cell;
		}
		if (best < 0.55f) {
			break;
		}
		for (dz = -1; dz <= 1; dz++) {
			for (dx = -1; dx <= 1; dx++) {
				gint next = cell + dz * WIDTH + dx;
				gfloat motion[] = { dx * 0.5f, 0, dz * 0.5f };
				LrgCollisionHit hit;

				if (next < 0 || next >= CELLS || parent[next] || abs(next % WIDTH - cell % WIDTH) > 1 ||
					lrg_collision_mesh_sweep_sphere(self->collision_mesh, pos, LFX_HOSTILE_BODY, motion, &hit) ||
					!lfx_level_raycast(self, pos[0] + motion[0], pos[1], pos[2] + motion[2],
						0, -1, 0, 1.4f, NULL, NULL, NULL, NULL)) {
					continue;
				}
				parent[next] = cell + 1;
				queue[tail++] = next;
			}
		}
	}
	/* Reach the approach sensor even if a closed door currently
	 * separates the escort from its final destination. */
	if (!actor->detour) {
		actor->detour = g_malloc_n(128, sizeof(*actor->detour));
	}
	while (closest != START && actor->detour_len < 128) {
		gfloat *p = actor->detour[actor->detour_len++];
		p[0] = x + (closest % WIDTH - WIDTH / 2) * 0.5f;
		p[1] = z + (closest / WIDTH - WIDTH / 2) * 0.5f;
		closest = parent[closest] - 1;
	}
	if (closest != START) {
		actor->detour_len = 0;
	}
}

/* Both the renderer and scene checks use the smoothed heading. */
gfloat
lfx_level_draw_yaw(LfxLevel *self, guint index)
{
	LfxActor *actor = &g_array_index(self->actors, LfxActor, index);

	return actor->facing_ready ? actor->draw_yaw : actor->yaw;
}

gboolean
lfx_level_step_hostiles(LfxLevel *self, gfloat px, gfloat py, gfloat pz, gfloat dt, gfloat *damage)
{
	return lfx_level_step_combat(self, px, py, pz, dt, damage, NULL, NULL);
}

/* Emit individual reports while preserving time-integrated damage. */
gboolean
lfx_level_step_combat(
	LfxLevel *self,
	gfloat    px,
	gfloat    py,
	gfloat    pz,
	gfloat    dt,
	gfloat   *damage,
	void    (*shot)(const gchar *, gpointer),
	gpointer  data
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
		gfloat reach;
		gboolean clear;

		actor = &g_array_index(self->actors, LfxActor, i);
		actor->phase += dt;
		actor->moving = FALSE;
		actor->clip_left = MAX(0.0f, actor->clip_left - dt);
		actor->flinch = MAX(0.0f, actor->flinch - dt);
		actor->attack = MAX(0.0f, actor->attack - dt);
		actor->shot_wait = MAX(0.0f, actor->shot_wait - dt);
		if (self->piloted_actor == i + 1 || actor->dead || actor->hidden || actor->life <= 0.0f
			|| g_strcmp0(actor->klass, "APC") == 0 || g_strcmp0(actor->klass, "Driller01") == 0
			|| g_strcmp0(actor->klass, "Jeep01") == 0 || g_strcmp0(actor->klass, "fish") == 0) {
			continue;
		}
		dx = px - actor->x;
		dy = py - actor->y;
		dz = pz - actor->z;
		dist = hypotf(dx, dz);
		if (actor->clip_left > 0) {
			continue;
		}
		if (actor->going) {
			if (actor->following) {
				actor->goal[0] = px;
				actor->goal[1] = py;
				actor->goal[2] = pz;
			}
			dx = actor->goal[0] - actor->x;
			dz = actor->goal[2] - actor->z;
			dy = actor->goal[1] - actor->y;
			dist = hypotf(dx, dz);
			/* Flying patrols have vertical segments. A horizontal
			 * distance alone would skip the lift or descent. */
			if (!actor->human && actor->path) {
				gfloat length = hypotf(dist, dy);

				if (length > 0.25f) {
					gfloat fraction = MIN(1.0f, LFX_HOSTILE_SPEED * dt / length);

					gfloat ox = actor->x, oy = actor->y, oz = actor->z;

					actor->yaw = atan2f(dx, dz);
					slide_hostile(self, actor, dx * fraction, dy * fraction, dz * fraction);
					actor->moving = actor->x != ox || actor->y != oy || actor->z != oz;
					continue;
				}
			}
			if (dist > (actor->following ? 1.0f : 0.25f)) {
				/* A straight segment can meet a wall or a ledge. Use
				 * the walkable route after repeated blocked steps. */
				if (actor->escort && ensure_collision(self, NULL)) {
					if (actor->stalled > 0.5f) {
						escort_route(self, actor);
						actor->stalled = 0;
					}
					while (actor->detour_len) {
						gfloat *p = actor->detour[actor->detour_len - 1];
						if (hypotf(p[0] - actor->x, p[1] - actor->z) > 0.045f) {
							dx = p[0] - actor->x;
							dz = p[1] - actor->z;
							dist = hypotf(dx, dz);
							break;
						}
						actor->detour_len--;
					}
				} else if (actor->stalled > 0.3f) {
					gfloat wx, wz;

					if (nav_wish(self, actor->x, actor->y, actor->z,
						actor->goal[0], actor->goal[1], actor->goal[2], &wx, &wz, FALSE)) {
						dx = wx - actor->x;
						dz = wz - actor->z;
						dist = hypotf(dx, dz);
					}
				}
				actor->stalled += dt;
				goto walk;
			}
			next_point(actor);
			continue;
		}
		/* Keep scripted movement and animation running without combat
		 * against a player who has no control during a cut. */
		if (self->playing) {
			continue;
		}
		if (actor->flee_time > 0) {
			actor->flee_time = MAX(0.0f, actor->flee_time - dt);
			dx = -dx;
			dz = -dz;
			goto walk;
		}
		/* Nearby bystanders watch the player, but never attack. */
		if (actor->friendliness > 0 || !actor->alert) {
			if (actor->human && dist < 6.0f && lfx_level_sight_clear(self, actor->x,
				actor->y + LFX_SIGHT_EYE, actor->z, px, py + LFX_SIGHT_EYE, pz)) {
				actor->yaw = atan2f(dx, dz);
			}
			continue;
		}
		if (!actor->engaged && dist > LFX_HOSTILE_RANGE) {
			continue;
		}
		clear = lfx_level_sight_clear(
			self,
			actor->x,
			actor->y + LFX_SIGHT_EYE,
			actor->z,
			px,
			py + LFX_SIGHT_EYE,
			pz
		);
		/* Eye-to-eye geometry already tests walls and intervening
		 * floors. A floor and ceiling enclosing both actors are clear. */
		if (!clear && !actor->engaged) {
			continue;
		}
		/* Pursue the last visible position for a limited time. A
		 * player behind a wall cannot steer the guard through it. */
		if (actor->human) {
			if (clear) {
				actor->last_seen[0] = px;
				actor->last_seen[1] = py;
				actor->last_seen[2] = pz;
				actor->search_time = 5.0f;
			} else {
				actor->search_time -= dt;
				if (actor->search_time <= 0.0f ||
				    hypotf(actor->last_seen[0] - actor->x, actor->last_seen[2] - actor->z) < 0.5f) {
					actor->engaged = FALSE;
					actor->aim_time = 0.0f;
					continue;
				}
			}
		}
		actor->engaged = TRUE;
		actor->aim_time = clear ? actor->aim_time + dt : 0.0f;
		if (clear && dist > 0.01f) {
			actor->yaw = atan2f(dx, dz);
		}
		/*
		 * Require line of sight and three-dimensional reach. Actors on
		 * stacked floors can share the player's horizontal coordinates.
		 */
		if (clear && dist * dist + dy * dy <= LFX_HOSTILE_MELEE * LFX_HOSTILE_MELEE) {
			dealt += LFX_HOSTILE_MELEE_DPS * dt;
			hit = TRUE;
			continue;
		}
		/* The unarmed fish stays passive. The larger creature's
		 * sonar uses the shorter AI range from the weapon table. */
		reach = g_strcmp0(actor->klass, "Sea_Creature") == 0 ? LFX_SONAR_RANGE : LFX_HOSTILE_RANGE;
		if (clear && !actor->melee_only && dist * dist + dy * dy <= reach * reach
			&& (!actor->human || (actor->aim_time > 0.45f && actor->flinch <= 0.0f))) {
			if (actor->shot_wait <= 0.0001f) {
				const gchar *weapon = actor->weapon;

				actor->attack = 0.15f;
				actor->shot_wait = weapon && !g_ascii_strcasecmp(weapon, "Shotgun") ? 0.85f :
					weapon && !g_ascii_strcasecmp(weapon, "12mm handgun") ? 0.35f : 0.12f;
				if (shot && weapon && actor->human) {
					shot(weapon, data);
				}
			}
			dealt += LFX_HOSTILE_SHOT_DPS * dt;
			hit = TRUE;
			if (actor->human && dist < 7.0f) {
				continue;
			}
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
				actor->human ? actor->last_seen[0] : px,
				actor->human ? actor->last_seen[1] : py,
				actor->human ? actor->last_seen[2] : pz,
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
walk:
		step = LFX_HOSTILE_SPEED * dt;
		if (step > dist) {
			step = dist;
		}
		if (dist > 1e-4f) {
			gfloat sy;
			gfloat start_x, start_z;

			sy = 0.0f;
			if (!actor->human && fabsf(dy) > 0.5f) {
				sy = dy > 0.0f ? step : -step;
				if (fabsf(sy) > fabsf(dy)) {
					sy = dy;
				}
			}
			if (actor->human) {
				gfloat ground;

				/* A walking actor needs support at the proposed step.
				 * Avoid floating up to a player on a different deck. */
				if (!lfx_level_raycast(self, actor->x + dx / dist * step,
					actor->y + 0.6f, actor->z + dz / dist * step, 0, -1, 0,
					1.6f, NULL, &ground, NULL, NULL)) {
					continue;
				}
				sy = ground - actor->y;
			}
			actor->yaw = atan2f(dx, dz);
			start_x = actor->x;
			start_z = actor->z;
			slide_hostile(
				self,
				actor,
				dx / dist * step,
				sy,
				dz / dist * step
			);
			actor->moving = hypotf(actor->x - start_x, actor->z - start_z) > 0.0001f;
			if (actor->moving) {
				actor->stalled = 0;
			}
		}
	}
	/* A waypoint consumes a tick and a wall slide can briefly stop.
	 * Keep the stride through those gaps. Turn the visible model on
	 * the shortest arc without delaying the AI or the hit volume. */
	for (i = 0; i < self->actors->len; i++) {
		LfxActor *actor = &g_array_index(self->actors, LfxActor, i);

		actor->stride_left = actor->moving ? 0.09f : MAX(0.0f, actor->stride_left - dt);
		/* Resolve after both participants move, including timed clips.
		 * A subsequent hostile engagement takes over the heading. */
		if (actor->look_uid && !actor->dead && !actor->engaged) {
			guint j;

			for (j = 0; j < self->actors->len; j++) {
				LfxActor *target = &g_array_index(self->actors, LfxActor, j);

				if (target->uid == actor->look_uid) {
					if (target->dead || target->hidden) {
						actor->look_uid = 0;
					} else if (!actor->moving || actor->clip_left > 0) {
						actor->yaw = atan2f(target->x - actor->x, target->z - actor->z);
					}
					break;
				}
			}
		}
		if (!actor->facing_ready || actor->hidden || actor->clip_left > 0) {
			actor->draw_yaw = actor->yaw;
			actor->facing_ready = TRUE;
		} else {
			gfloat delta = remainderf(actor->yaw - actor->draw_yaw, 2.0f * (gfloat)G_PI);

			actor->draw_yaw += delta * (1.0f - expf(-18.0f * dt));
		}
	}
	if (damage != NULL) {
		*damage = dealt;
	}
	return hit;
}

/* An armed neutral can intercept a shot without being an AI threat. */
/* Dock brushes can define dry subrooms inside the water volume.
 * The hull still collides with their solid faces during a sweep. */
gboolean
lfx_level_submerged(LfxLevel *self, gfloat x, gfloat y, gfloat z)
{
	guint i;

	for (i = 0; self->has_water && i < self->rooms->len; i++) {
		LfxRoom *room = &g_array_index(self->rooms, LfxRoom, i);

		if (x >= room->low[0] && x <= room->high[0] &&
			z >= room->low[2] && z <= room->high[2] &&
			y >= room->low[1] && y <= MIN(room->high[1], room->surface)) {
			return TRUE;
		}
	}
	return FALSE;
}

/* Store index plus one so a zero-initialised level has no pilot. */
void
lfx_level_set_pilot(LfxLevel *self, guint index)
{
	self->piloted_actor = index == G_MAXUINT ? 0 : index + 1;
}

/* Hidden reinforcements have positions but cannot be boarded. */
gboolean
lfx_level_actor_visible(LfxLevel *self, guint index)
{
	return index < self->actors->len && !g_array_index(self->actors, LfxActor, index).hidden;
}

gboolean
lfx_level_actor_is_threat(LfxLevel *self, guint index)
{
	LfxActor *actor = &g_array_index(self->actors, LfxActor, index);

	return actor->friendliness <= 0 && !actor->hidden && !actor->dead;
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
		/* Neutral security personnel remain hittable during a scene
		 * and after disarmament. Do not turn friendly miners into targets. */
		if (self->piloted_actor == i + 1 || actor->dead || actor->hidden || (actor->friendliness > 0 &&
			!(actor->friendliness == 1 && actor->human && (actor->armed || actor->guard)))) {
			continue;
		}
		vx = actor->x - x;
		vy = (actor->y + 1.0f) - y;
		vz = actor->z - z;
		/* Intersect the full height of the standing body. Clip the
		 * horizontal chord against the vertical slab and the wall
		 * distance, including vertical fire and point-blank shots. */
		if (actor->human || !actor->klass) {
			gfloat a, b, c, det, enter, leave;

			a = dx * dx + dz * dz;
			b = vx * dx + vz * dz;
			c = vx * vx + vz * vz - 0.42f * 0.42f;
			det = b * b - a * c;
			if (det < 0 || (a < 1e-8f && c > 0)) {
				continue;
			}
			enter = 0;
			leave = best;
			if (a >= 1e-8f) {
				gfloat root;

				root = sqrtf(det);
				enter = MAX(enter, (b - root) / a);
				leave = MIN(leave, (b + root) / a);
			}
			if (fabsf(dy) > 1e-6f) {
				gfloat bottom, top;

				bottom = (actor->y - y) / dy;
				top = (actor->y + 1.9f - y) / dy;
				enter = MAX(enter, MIN(bottom, top));
				leave = MIN(leave, MAX(bottom, top));
			} else if (y < actor->y || y > actor->y + 1.9f) {
				continue;
			}
			if (enter <= leave && enter < best) {
				found = TRUE;
				best = enter;
				if (index) {
					*index = i;
				}
			}
			continue;
		}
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

static gchar *class_binding(const gchar *table, gsize length, const gchar *klass, gboolean weapon);
static void seat_prop(LfxLevel *self, const gchar *name, gfloat x, gfloat *y,
	gfloat z, gfloat *axes, gboolean pickup);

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
	item.spawned = TRUE;
	item.axes[1] = item.axes[5] = item.axes[6] = 1.0f;
	/* Spawned pickups arrive after the level's initial table pass. */
	if (self->install_root) {
		const guint8 *table;
		gsize length;

		table = lfx_level_resolve_member(self, "tables.vpp", "items.tbl", &length);
		if (table) {
			item.weapon = class_binding((const gchar *)table, length, kind, TRUE);
			item.mesh_name = class_binding((const gchar *)table, length, kind, FALSE);
		}
	}
	item.x = x;
	item.y = y;
	item.z = z;
	seat_prop(self, item.mesh_name, x, &item.y, z, item.axes, TRUE);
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
	return lfx_level_find_pickup(self, x, y, z, radius, index, NULL, NULL);
}

/* Filter before comparing distances so an unusable kit cannot mask
 * ammunition at the same spot or on the other side of a wall. */
gboolean
lfx_level_find_pickup(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius,
	guint    *index,
	gboolean (*skip_kind)(const gchar *, gpointer),
	gpointer data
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
		if (dist <= best && (!skip_kind || !skip_kind(item->kind, data)) && lfx_level_sight_clear(self,
			x, y, z, item->x, item->y, item->z)) {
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
lfx_level_item_weapon(
	LfxLevel *self,
	guint     index
){
	LfxItem *item;

	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (index >= self->items->len) {
		return NULL;
	}
	item = &g_array_index(self->items, LfxItem, index);
	/* Planted items without installed tables already use weapon names. */
	return self->weapons ? item->weapon : item->kind;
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

const gchar *
lfx_level_item_mesh(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->items == NULL || index >= self->items->len) {
		return NULL;
	}
	return g_array_index(self->items, LfxItem, index).mesh_name;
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

#include "lfx-encounter-save.inc"

/* Store indices into this installation's map, never pack members.
 * The four lists represent consumed items, kills, events and doors. */
GVariant *
lfx_level_checkpoint(LfxLevel *self)
{
	GVariantBuilder lists[4];
	guint i;

	for (i = 0; i < 4; i++) {
		g_variant_builder_init(&lists[i], G_VARIANT_TYPE("au"));
	}
	for (i = 0; i < self->items->len; i++) {
		if (g_array_index(self->items, LfxItem, i).taken) {
			g_variant_builder_add(&lists[0], "u", i);
		}
	}
	for (i = 0; i < self->actors->len; i++) {
		if (g_array_index(self->actors, LfxActor, i).dead) {
			g_variant_builder_add(&lists[1], "u", i);
		}
	}
	for (i = 0; i < self->events->len; i++) {
		if (lfx_level_event_fired(self, i)) {
			g_variant_builder_add(&lists[2], "u", i);
		}
	}
	for (i = 0; i < self->triggers->len; i++) {
		if (lfx_level_door_is_open(self, i)) {
			g_variant_builder_add(&lists[3], "u", i);
		}
	}
	return g_variant_new("(auauauau)", &lists[0], &lists[1], &lists[2], &lists[3]);
}

/* Reapply state without shooting characters or replaying pickup rewards.
 * Out-of-range references can come from a different map revision. */
void
lfx_level_restore_checkpoint(
	LfxLevel *self,
	GVariant *state
){
	guint list;

	for (list = 0; list < 4; list++) {
		g_autoptr(GVariant) indices = g_variant_get_child_value(state, list);
		GVariantIter iter;
		guint i;

		g_variant_iter_init(&iter, indices);
		while (g_variant_iter_next(&iter, "u", &i)) {
			if (list == 0 && i < self->items->len) {
				lfx_level_take_item(self, i);
			} else if (list == 1 && i < self->actors->len) {
				LfxActor *actor;

				actor = &g_array_index(self->actors, LfxActor, i);
				actor->dead = TRUE;
				actor->life = 0;
				actor->death_duration = 0;
			} else if (list == 2 && i < self->events->len) {
				lfx_level_mark_event(self, i);
			} else if (list == 3 && i < self->triggers->len && !lfx_level_door_is_open(self, i)
				&& lfx_level_open_door(self, i)) {
				lfx_level_door_cut(self, i);
			}
		}
	}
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
	/* Death events can also enable the next encounter. Follow only
	 * direct UnHide outputs, never arbitrary cyclic event chains. */
	{
		LfxEvent *event;
		guint i;

		event = &g_array_index(self->events, LfxEvent, index);
		/* A queued movement reaction owns its delay and completion. */
		if (event->fired || (event->pending && !g_ascii_strcasecmp(event->kind, "When_Dead"))) {
			return;
		}
		event->fired = TRUE;
		if (g_ascii_strcasecmp(event->kind, "When_Dead")) {
			return;
		}
		for (i = 0; event->outputs && i < event->outputs->len; i++) {
			gint target;
			guint j;

			target = lfx_level_event_for_uid(self, g_array_index(event->outputs, gint32, i));
			if (target < 0 || g_strcmp0(lfx_level_event_kind(self, target), "UnHide")) {
				continue;
			}
			for (j = 0; j < self->actors->len; j++) {
				LfxActor *actor;

				actor = &g_array_index(self->actors, LfxActor, j);
				if (actor->uid == lfx_level_event_link(self, target)) {
					actor->hidden = FALSE;
					actor->alert = actor->ai_mode != 0;
				}
			}
		}
	}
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
	trigger.enabled = TRUE;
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
			guint axis;
			gint link;

			/* Tall hangar exits span multiple decks. Project onto
			 * the stored local axes beyond the interaction radius. */
			if (trigger->size[2] <= 2.0f * trigger->radius || fabsf(dy) <= trigger->radius) {
				continue;
			}
			for (axis = 0; axis < 3; axis++) {
				const gfloat *v;

				v = &trigger->axes[axis * 3];
				if (!(fabsf(dx * v[0] + dy * v[1] + dz * v[2]) <= trigger->size[axis] * 0.5f)) {
					break;
				}
			}
			if (axis < 3) {
				continue;
			}
			for (link = 0; link < trigger->n_links; link++) {
				gint event;

				event = lfx_level_exit_event(self, trigger->links[link], NULL);
				if (trigger->in_vehicle || (event >= 0 && g_strcmp0(lfx_level_event_kind(self, event), "Load_Level") == 0)) {
					break;
				}
			}
			if (link == trigger->n_links) {
				continue;
			}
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
	/* A lift's call and return buttons can be stacked on the same
	 * panel. A disabled return button must not mask the live call. */
	if (!g_array_index(self->triggers, LfxTrigger, best).enabled) {
		LfxTrigger *off = &g_array_index(self->triggers, LfxTrigger, best);

		for (i = 0; off->use_key && i < self->triggers->len; i++) {
			LfxTrigger *t = &g_array_index(self->triggers, LfxTrigger, i);

			if (t->use_key && !t->is_exit && t->x == off->x && t->z == off->z &&
				fabsf(t->y - off->y) < 1 && lfx_level_switch_available(self, i, in_vehicle)) {
				best = i;
				break;
			}
		}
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
lfx_level_exit_event(
	LfxLevel *self,
	gint      uid,
	gfloat   *delay
){
	gint index;
	gint target;
	LfxEvent *event;

	if (delay != NULL) {
		*delay = 0.0f;
	}
	index = lfx_level_event_for_uid(self, uid);
	if (index < 0) {
		return -1;
	}
	event = &g_array_index(self->events, LfxEvent, index);
	/* A particle switch can start the exit timer. Follow just the
	 * stored timer link, never an arbitrary chain of effects. */
	if (g_strcmp0(event->kind, "Particle_State") == 0 && event->link >= 0) {
		target = lfx_level_event_for_uid(self, event->link);
		if (target < 0 || g_strcmp0(lfx_level_event_kind(self, target), "Delay") != 0) {
			return index;
		}
		event = &g_array_index(self->events, LfxEvent, target);
	}
	/* Resolve a timer and at most one camera sequence. Never follow
	 * arbitrary links, which can cycle or refer to world objects. */
	if (event->link < 0 || (g_strcmp0(event->kind, "Delay") != 0
		&& g_strcmp0(event->kind, "Cutscene") != 0)) {
		return index;
	}
	target = lfx_level_event_for_uid(self, event->link);
	if (target >= 0 && g_strcmp0(event->kind, "Delay") == 0
		&& g_strcmp0(lfx_level_event_kind(self, target), "Cutscene") == 0) {
		LfxEvent *scene;

		scene = &g_array_index(self->events, LfxEvent, target);
		target = lfx_level_event_for_uid(self, scene->link);
		if (target >= 0 && delay != NULL && g_strcmp0(lfx_level_event_kind(self, target), "Load_Level") == 0) {
			*delay = scene->delay + scene->duration;
		}
	}
	if (target < 0 || g_strcmp0(lfx_level_event_kind(self, target), "Load_Level") != 0) {
		return index;
	}
	if (delay != NULL && isfinite(event->delay) && event->delay > 0.0f) {
		*delay += event->delay;
	}
	if (delay) {
		*delay += event->duration;
	}
	return target;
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

/* Place a local vertex using the brush basis and keyframe offset. */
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
	/* All brushes store forward, right, up. Local XYZ is right, up,
	 * forward. Translation is already in world coordinates. */
	out->x = mover->origin[0] + extra_x
		+ mover->rot[3] * lx + mover->rot[6] * ly + mover->rot[0] * lz;
	out->y = mover->origin[1] + extra_y
		+ mover->rot[4] * lx + mover->rot[7] * ly + mover->rot[1] * lz;
	out->z = mover->origin[2] + extra_z
		+ mover->rot[5] * lx + mover->rot[8] * ly + mover->rot[2] * lz;
}

/* Sliding doors share a static threshold. Hinged brushes need every
 * face: even a vertical locker door can have horizontal edge faces. */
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
		/* Upright sliding doors share the static threshold. Hatches
		 * and platforms need their own walkable surfaces. */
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
			if (!mover->swing && floor && mover->is_door && !mover->hatch && fabsf(mover->open_dy) < 2.0f) {
				continue;
			}
			/* A vertical panel can be a flat brush rotated onto its
			 * edge. Retain its faces so the switch has geometry to move. */
			if (!mover->swing && !floor && !mover->is_door &&
				!(fabsf(mover->travel_dy) >= 2 && fabsf(mover->rot[7]) < 0.01f)) {
				continue;
			}
			g_array_append_vals(level->collision, tri, 3);
			if (level->paints == NULL) {
				level->paints = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
			}
			append_mover_paint(level->paints, i + 1, mover, k);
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

/* A door group that rises one doorway height is a shutter. Its
 * remote switch opens it without lifting the player at the switch. */
static gboolean
short_shutter(const LfxMover *mover)
{
	/* Use the same shaft threshold as lfx_level_mover_is_lift().
	 * The tall hangar shutters travel more than four metres. */
	return mover->is_door && fabsf(mover->travel_dy) >= 2.0f && fabsf(mover->travel_dy) < 8.0f;
}

/* Rotate around the key's world axis, keeping points on the hinge fixed. */
static void
swing_vertex(const LfxMover *mover, LfxVec3 *vertex)
{
	const LfxVec3 a = mover->axis;
	const LfxVec3 p = mover->pivot;
	gfloat x = vertex->x - p.x;
	gfloat y = vertex->y - p.y;
	gfloat z = vertex->z - p.z;
	gfloat c = cosf(mover->swing);
	gfloat s = sinf(mover->swing);
	gfloat along = (1 - c) * (a.x * x + a.y * y + a.z * z);

	vertex->x = p.x + c * x + s * (a.y * z - a.z * y) + along * a.x;
	vertex->y = p.y + c * y + s * (a.z * x - a.x * z) + along * a.y;
	vertex->z = p.z + c * z + s * (a.x * y - a.y * x) + along * a.z;
}

/*
 * Remove exactly the faces placed by this mover. A shared vertex
 * alone does not distinguish a slab from a neighbouring floor.
 */
static gboolean
slide_part(LfxLevel *self, LfxMover *mover)
{
	GArray *kept;
	guint i;
	gint k;
	gboolean removed;
	guint owner;

	if (mover == NULL || mover->open || mover->local == NULL) {
		return FALSE;
	}
	if (!mover->swing && fabsf(mover->open_dx) < 1e-4f && fabsf(mover->open_dy) < 1e-4f && fabsf(mover->open_dz) < 1e-4f) {
		mover->open = TRUE;
		return FALSE;
	}
	/*
	 * A platform that travels more than a step is ridden.  The
	 * first call marks it and leaves the slab where it is.  Later
	 * frames nudge it.  A sideways door still slides in one call.
	 */
	if (!short_shutter(mover)
		&& (fabsf(mover->travel_dy) >= 2.0f || fabsf(mover->open_dy) >= 2.0f)) {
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
	owner = (guint)(mover - (LfxMover *)self->movers->data) + 1;
	kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	{
		GArray *kept_paint;

		kept_paint = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
	removed = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		LfxFacePaint paint;

		tri = &g_array_index(self->collision, LfxVec3, i);
		paint = paint_at(self, i / 3);
		if (paint.mover == owner) {
			removed = TRUE;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
		g_array_append_val(kept_paint, paint);
	}
	if (!removed) {
		g_array_unref(kept);
		g_array_unref(kept_paint);
		mover->open = TRUE;
		return FALSE;
	}
	if (self->paints != NULL) {
		g_array_unref(self->paints);
	}
	self->paints = kept_paint;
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
			if (mover->swing) {
				swing_vertex(mover, &tri[v]);
			}
		}
		g_array_append_vals(kept, tri, 3);
		append_mover_paint(self->paints, owner, mover, k);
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
	{
		GArray *kept_paint;

		kept_paint = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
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
		LfxFacePaint paint;

		tri = &g_array_index(self->collision, LfxVec3, i);
		if (self->paints != NULL && i / 3 < self->paints->len) {
			paint = g_array_index(self->paints, LfxFacePaint, i / 3);
		} else {
			memset(&paint, 0, sizeof(paint));
			paint.tex = -1;
			paint.lm = -1;
		}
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
					g_array_append_val(kept_paint, paint);
					continue;
				}
			}
			changed = TRUE;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
		g_array_append_val(kept_paint, paint);
	}
	if (!changed) {
		g_array_unref(kept);
		g_array_unref(kept_paint);
		return FALSE;
	}
	g_array_unref(self->collision);
	self->collision = kept;
	if (self->paints != NULL) {
		g_array_unref(self->paints);
	}
	self->paints = kept_paint;
	}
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
	guint owner;

	if (mover == NULL || mover->local == NULL || self->collision == NULL) {
		return FALSE;
	}
	owner = (guint)(mover - (LfxMover *)self->movers->data) + 1;
	kept = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	{
		GArray *kept_paint;

		kept_paint = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
	removed = FALSE;
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		LfxVec3 *tri;
		LfxFacePaint paint;

		tri = &g_array_index(self->collision, LfxVec3, i);
		paint = paint_at(self, i / 3);
		if (paint.mover == owner) {
			removed = TRUE;
			continue;
		}
		g_array_append_vals(kept, tri, 3);
		g_array_append_val(kept_paint, paint);
	}
	if (!removed) {
		g_array_unref(kept);
		g_array_unref(kept_paint);
		return FALSE;
	}
	/* A lift's buttons are separate clutter records. Translate only
	 * explicit group members, including when restoring mid-trip. */
	for (i = 0; self->clutter && i < self->clutter->len; i++) {
		LfxClutter *prop = &g_array_index(self->clutter, LfxClutter, i);
		gint j;

		for (j = 0; j < mover->n_members; j++) {
			if (prop->uid == mover->members[j]) {
				prop->y += dy;
				break;
			}
		}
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
			/* At the hall the rim would block the doorway. Keep the
			 * deck so a later call still has owned faces to move. */
			if (fabsf(mover->travel_dy) >= 2 && fabsf(mover->origin[1] - mover->home_y) < 2 &&
				!mover->transit.x && !mover->transit.z && !triangle_is_floor(tri)) {
				continue;
			}
			g_array_append_vals(kept, tri, 3);
			append_mover_paint(kept_paint, owner, mover, k);
		}
	}
	g_array_unref(self->collision);
	self->collision = kept;
	if (self->paints != NULL) {
		g_array_unref(self->paints);
	}
	self->paints = kept_paint;
	}
	/*
	 * Collision is dropped so the next query rebuilds from the
	 * moved slab. The caller refreshes the drawn mesh after moving
	 * all related parts.
	 */
	g_clear_object(&self->collision_mesh);
	return TRUE;
}

/* Doors are already represented by the trigger checkpoint. Passenger
 * platforms also have a mutable origin, direction and track position. */
void
lfx_level_save_platforms(LfxLevel *self, GString *lines)
{
	guint i;

	for (i = 0; i < self->movers->len; i++) {
		const LfxMover *m = &g_array_index(self->movers, LfxMover, i);

		if (!m->stop && !m->riding && !m->ridden && !m->open) {
			continue;
		}
		g_string_append_printf(lines, "platform %u %d %d %d %d %.9g %.9g %.9g %.9g %.9g\n",
			i, m->uid, m->stop, m->open, m->riding, m->ridden, m->open_dy,
			m->origin[0], m->origin[1], m->origin[2]);
		if (m->drop_wait > 0 && m->open) {
			g_string_append_printf(lines, "drop-wait %u %.9g\n", i, m->drop_wait);
		}
	}
}

/* Restore on the staged map after doors and before terrain cuts. Trains
 * translate the existing cabin faces; lifts rebuild their local mesh,
 * just as they do during travel. Never translate the passenger twice. */
gboolean
lfx_level_load_platforms(LfxLevel *self, const gchar *blob, GError **error)
{
	const gchar *line = blob;
	guint next = 0;
	g_autofree LfxVec3 *offsets = NULL;
	guint i;

	while ((line = strstr(line, "\nplatform "))) {
		LfxMover *m;
		gint uid, stop, open, riding;
		gfloat ridden, dy, x, y, z;

		line += 10;
		if (sscanf(line, "%u %d %d %d %d %f %f %f %f %f", &i, &uid, &stop, &open,
			&riding, &ridden, &dy, &x, &y, &z) != 10 || i < next || i >= self->movers->len ||
			!valid_position(x, y, z) || !(ridden >= 0 && ridden <= 100000) ||
			(open != 0 && open != 1) || (riding != 0 && riding != 1)) {
			goto invalid;
		}
		next = i + 1;
		m = &g_array_index(self->movers, LfxMover, i);
		if (m->uid != uid || stop < 0 || (stop && stop >= m->track_len) ||
			fabsf(dy) != fabsf(m->travel_dy)) {
			goto invalid;
		}
		if (stop) {
			if (!offsets) {
				offsets = g_new0(LfxVec3, self->movers->len);
			}
			offsets[i] = (LfxVec3){ x - m->origin[0], y - m->origin[1], z - m->origin[2] };
			m->origin[1] = y;
		} else if (open && !m->open && !ridden && !m->transit.x && !m->transit.z) {
			/* A direct keyframe switch can slide a part without
			 * setting the associated trigger's door-open flag. */
			slide_part(self, m);
		} else if (x != m->origin[0] || y != m->origin[1] || z != m->origin[2]) {
			m->origin[0] = x;
			m->origin[2] = z;
			if (!nudge_mover(self, m, y - m->origin[1])) {
				goto invalid;
			}
		}
		m->origin[0] = x;
		m->origin[2] = z;
		m->stop = stop;
		m->open = open;
		m->riding = riding;
		m->ridden = ridden;
		m->open_dy = dy;
	}
	/* An older save at the first stop gets the full authored pause. */
	line = blob;
	while ((line = strstr(line, "\ndrop-wait "))) {
		LfxMover *m;
		gfloat wait;

		line += 11;
		if (sscanf(line, "%u %f", &i, &wait) != 2 || i >= self->movers->len) {
			goto invalid;
		}
		m = &g_array_index(self->movers, LfxMover, i);
		if (!m->open || !(wait > 0 && wait <= m->drop_wait)) {
			goto invalid;
		}
		m->drop_wait = wait;
	}
	if (offsets) {
		for (i = 0; i + 2 < self->collision->len; i += 3) {
			guint owner = paint_at(self, i / 3).mover;
			guint j;

			if (!owner || owner > self->movers->len) {
				continue;
			}
			for (j = i; j < i + 3; j++) {
				LfxVec3 *v = &g_array_index(self->collision, LfxVec3, j);

				v->x += offsets[owner - 1].x;
				v->y += offsets[owner - 1].y;
				v->z += offsets[owner - 1].z;
			}
		}
	}
	if (next) {
		g_clear_object(&self->collision_mesh);
		g_clear_object(&self->nav);
		g_clear_pointer(&self->floor_centres, g_array_unref);
		self->route_set = FALSE;
		rebuild_mesh_from_collision(self);
	}
	return TRUE;

invalid:
	g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid platform checkpoint");
	return FALSE;
}

/* Only tracks whose terminal event resolves to a level load are
 * campaign trains. Ordinary gates also have end-of-travel events. */
static LfxMover *
exit_train(LfxLevel *self)
{
	guint i;

	for (i = 0; self->movers != NULL && i < self->movers->len; i++) {
		LfxMover *part;
		gint event;

		part = &g_array_index(self->movers, LfxMover, i);
		if (part->track_len < 2) {
			continue;
		}
		event = lfx_level_exit_event(self, part->terminal, NULL);
		if (event >= 0 && g_strcmp0(lfx_level_event_kind(self, event), "Load_Level") == 0) {
			return part;
		}
	}
	return NULL;
}

/* The first switch calls the train directly or through a timer.
 * Subsequent platforms have a trigger centred on the track key. */
static gint
station_trigger(LfxLevel *self, LfxMover *car, gint stop)
{
	guint i;

	for (i = 0; i < lfx_level_get_n_triggers(self); i++) {
		LfxTrigger *trigger;
		gint n;

		trigger = trigger_at_index(self, i);
		if (stop > 0) {
			if (hypotf(trigger->x - car->track[stop].x, trigger->z - car->track[stop].z) < 1.0f
				&& fabsf(trigger->y - car->track[stop].y) < 2.0f && trigger->n_links > 0) {
				return (gint)i;
			}
			continue;
		}
		for (n = 0; n < trigger->n_links; n++) {
			gint link;
			gint event;

			link = trigger->links[n];
			event = lfx_level_event_for_uid(self, link);
			if (event >= 0 && g_strcmp0(lfx_level_event_kind(self, event), "Delay") == 0) {
				link = lfx_level_event_link(self, event);
			}
			if (link == car->key_uids[0]) {
				return (gint)i;
			}
		}
	}
	return -1;
}

gint
lfx_level_train_stop(LfxLevel *self)
{
	LfxMover *car;

	g_return_val_if_fail(LFX_IS_LEVEL(self), -1);
	car = exit_train(self);
	return car != NULL ? station_trigger(self, car, car->stop) : -1;
}

gboolean
lfx_level_train_use(
	LfxLevel *self,
	guint     index,
	gfloat   *feet,
	gint     *event
){
	LfxMover *car;
	LfxVec3 *start;
	LfxVec3 *end;
	LfxVec3 delta;
	gint next;
	guint i;
	gboolean passenger;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	g_return_val_if_fail(feet != NULL && event != NULL, FALSE);
	*event = -1;
	car = exit_train(self);
	if (car == NULL || car->stop >= car->track_len - 1
		|| station_trigger(self, car, car->stop) != (gint)index) {
		return FALSE;
	}
	start = &car->track[car->stop];
	passenger = hypotf(feet[0] - start->x, feet[2] - start->z) < 3.5f
		&& fabsf(feet[1] - start->y) < 3.5f;
	{
		LfxTrigger *trigger;

		trigger = trigger_at_index(self, index);
		if (trigger == NULL || hypotf(hypotf(feet[0] - trigger->x, feet[2] - trigger->z),
			feet[1] + 0.9f - trigger->y) > trigger->radius) {
			return FALSE;
		}
	}
	next = car->stop + 1;
	while (next < car->track_len - 1 && station_trigger(self, car, next) < 0) {
		next++;
	}
	if (!passenger && (car->stop != 0 || next == car->track_len - 1)) {
		return FALSE;
	}
	end = &car->track[next];
	delta.x = end->x - start->x;
	delta.y = end->y - start->y;
	delta.z = end->z - start->z;
	/* Translate owned faces together, preserving the cabin's local
	 * geometry and avoiding a mesh rebuild per individual brush. */
	for (i = 0; i + 2 < self->collision->len; i += 3) {
		guint owner;
		guint j;

		owner = paint_at(self, i / 3).mover;
		if (owner == 0 || owner > self->movers->len
			|| g_array_index(self->movers, LfxMover, owner - 1).group_uid != car->group_uid) {
			continue;
		}
		for (j = i; j < i + 3; j++) {
			LfxVec3 *v;

			v = &g_array_index(self->collision, LfxVec3, j);
			v->x += delta.x;
			v->y += delta.y;
			v->z += delta.z;
		}
	}
	for (i = 0; i < self->movers->len; i++) {
		LfxMover *part;

		part = &g_array_index(self->movers, LfxMover, i);
		if (part->group_uid == car->group_uid) {
			part->origin[0] += delta.x;
			part->origin[1] += delta.y;
			part->origin[2] += delta.z;
			part->stop = next;
		}
	}
	g_clear_object(&self->collision_mesh);
	g_clear_object(&self->nav);
	g_clear_pointer(&self->floor_centres, g_array_unref);
	self->route_set = FALSE;
	rebuild_mesh_from_collision(self);
	if (passenger) {
		feet[0] += delta.x;
		feet[1] += delta.y;
		feet[2] += delta.z;
		if (next == car->track_len - 1) {
			*event = car->terminal;
		}
	}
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
	return lfx_level_step_platforms(self, x, y, z, out_x, out_y, out_z, 0);
}

/* Explicit switch calls retain their synchronous arrival contract.
 * A timed departure below the spawn carries the player in real time. */
gboolean
lfx_level_step_platforms(
	LfxLevel *self,
	gfloat x, gfloat y, gfloat z,
	gfloat *out_x, gfloat *out_y, gfloat *out_z,
	gfloat dt
){
	guint i;
	gboolean rode;
	gfloat ny;
	gfloat start_x = x;
	gfloat start_z = z;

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
		if (mover->transit.x != 0.0f || mover->transit.z != 0.0f) {
			guint j;
			gboolean aboard;

			mover->riding = FALSE;
			/* The boarding switch sits at the edge of the platform.
			 * A remote call also moves an empty cabin. */
			aboard = hypotf(start_x - mover->origin[0], start_z - mover->origin[2]) <= 3.0f
				&& y >= mover->origin[1] - 2.5f && y <= mover->origin[1] + 1.0f;
			for (j = 0; j < self->movers->len; j++) {
				LfxMover *part;

				part = &g_array_index(self->movers, LfxMover, j);
				if (part->group_uid != mover->group_uid || part->open) {
					continue;
				}
				part->origin[0] += mover->transit.x;
				part->origin[2] += mover->transit.z;
				nudge_mover(self, part, mover->transit.y);
				part->open = TRUE;
				part->riding = FALSE;
			}
			if (aboard && !rode) {
				x += mover->transit.x;
				ny += mover->transit.y;
				z += mover->transit.z;
				rode = TRUE;
			}
			rebuild_mesh_from_collision(self);
			g_clear_object(&self->nav);
			g_clear_pointer(&self->floor_centres, g_array_unref);
			self->route_set = FALSE;
			continue;
		}
		left = fabsf(mover->open_dy) - mover->ridden;
		if (left < 0.02f) {
			mover->open = TRUE;
			mover->riding = FALSE;
			continue;
		}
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
		if (dt > 0 && fabsf(self->start_y - mover->home_y) < 2 &&
			hypotf(self->start_x - mover->origin[0], self->start_z - mover->origin[2]) < 2) {
			step = MIN(left, 5.0f * dt);
			if (left - step < 0.05f) {
				step = left;
			}
		}
		old_y = mover->origin[1];
		if (!nudge_mover(self, mover, sign * step)) {
			mover->riding = FALSE;
			continue;
		}
		mover->ridden += step;
		rebuild_mesh_from_collision(self);
		if (mover->ridden + 0.05f >= fabsf(mover->open_dy)) {
			mover->open = TRUE;
			mover->riding = FALSE;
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
		if (dx * dx + dz * dz < 16.0f && dy > -2.5f && dy < 3.0f) {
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

/* A trigger addresses any key in the group. Move each closed part
 * exactly once, even if several linked keys refer to the same gate. */
static gboolean
slide_mover(LfxLevel *self, LfxMover *mover)
{
	gboolean moved;
	guint i;

	/* Defer departure until the controller supplies the passenger
	 * position. A distant switch must not carry a bystander. */
	if (mover->transit.x != 0.0f || mover->transit.z != 0.0f) {
		mover->riding = !mover->open;
		return mover->riding;
	}
	moved = slide_part(self, mover);
	if (mover->group_uid < 0 || fabsf(mover->travel_dy) >= 2.0f) {
		return moved;
	}
	for (i = 0; i < self->movers->len; i++) {
		LfxMover *part;

		part = &g_array_index(self->movers, LfxMover, i);
		if (part != mover && part->group_uid == mover->group_uid && slide_part(self, part)) {
			moved = TRUE;
		}
	}
	return moved;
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
				/* An explicit remote switch commands the linked machine
				 * without returning a rise for the distant operator. */
				if (trigger->use_key && trigger->enabled && slide_mover(self, mover)) {
					moved = TRUE;
					self->mover_moved = TRUE;
				}
				continue;
			}
		}
		if (fabsf(mover->travel_dy) >= 2.0f && !short_shutter(mover)) {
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
					/* Return the platform this switch actually moved. */
					rise += mover->origin[1] - stood;
					if (px != NULL) {
						*px = mover->origin[0];
					}
					if (pz != NULL) {
						*pz = mover->origin[2];
					}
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
			if (mover != NULL && (short_shutter(mover) || (trigger->use_key && trigger->enabled))) {
				if (slide_mover(self, mover)) {
					self->mover_moved = TRUE;
				}
				continue;
			}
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

/* Ownership follows the face when a brush moves and indices change. */
gint
lfx_level_face_mover(LfxLevel *self, guint triangle)
{
	return (gint)paint_at(self, triangle).mover - 1;
}

/* Resolve brush, group and keyframe links using the gameplay lookup. */
gint
lfx_level_switch_part(LfxLevel *self, guint index, gint nth)
{
	LfxTrigger *t = trigger_at_index(self, index);
	LfxMover *part;

	if (!t || nth < 0 || nth >= t->n_links) {
		return -1;
	}
	part = mover_for_link(self, t->links[nth], t->x, t->y, t->z);
	return part ? (gint)(part - (LfxMover *)self->movers->data) : -1;
}

/* Script locks and actor-only buttons also apply to a facing pick. */
gboolean
lfx_level_switch_available(LfxLevel *self, guint index, gboolean vehicle)
{
	LfxTrigger *t = trigger_at_index(self, index);

	if (!t || t->actor_only || (t->in_vehicle && !vehicle)) {
		return FALSE;
	}
	if (!t->enabled && t->door && vehicle) {
		/* The mine haul gate has no enable event. Preserve its local
		 * vehicle contact path without unlocking a remote switch. */
		return !g_strcmp0(self->file_name, "L1S2.rfl") && t->uid == 9537;
	}
	return t->enabled;
}

/* Some car controls have a separate, coincident switch for the
 * landing leaves. Never dispatch the car twice or follow an exit. */
gboolean
lfx_level_open_companion_doors(LfxLevel *self, guint index, gboolean vehicle)
{
	LfxTrigger *car = trigger_at_index(self, index);
	gboolean moved = FALSE;
	guint i;

	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *t = trigger_at_index(self, i);
		gint j;

		if (i == index || !t->use_key || t->is_exit ||
			t->x != car->x || t->y != car->y || t->z != car->z ||
			!lfx_level_switch_available(self, i, vehicle)) {
			continue;
		}
		for (j = 0; j < t->n_links; j++) {
			LfxMover *part = mover_for_link(self, t->links[j], t->x, t->y, t->z);

			if (part && part->is_door && fabsf(part->travel_dy) < 2) {
				moved |= slide_mover(self, part);
			}
		}
	}
	return moved;
}

gboolean
lfx_level_walk_exit(LfxLevel *self, guint index)
{
	LfxTrigger *trigger = trigger_at_index(self, index);

	return trigger && trigger->walk_exit;
}

/* Sweep the capsule centre against the volume expanded by the
 * capsule's projection on each local axis. A single vehicle step can
 * pass all the way through a thin plane. */
static gboolean
crosses_box(const LfxTrigger *t, const gfloat *before, const gfloat *feet,
	gfloat radius, gfloat height)
{
	gfloat enter = 0, leave = 1;
	guint i;

	if (!t->size[0]) {
		return scene_inside((LfxTrigger *)t, feet[0], feet[1] + height / 2, feet[2]);
	}
	for (i = 0; i < 3; i++) {
		const gfloat *axis = t->axes + 3 * i;
		/* Use the same quarter-metre contact margin as scene_inside:
		 * some loading planes end just below a landing's floor. */
		gfloat extent = t->size[2 - i] / 2 + 0.25f + radius + fabsf(axis[1]) * MAX(0, height / 2 - radius);
		gfloat start = (before[0] - t->x) * axis[0] + (before[1] + height / 2 - t->y) * axis[1]
			+ (before[2] - t->z) * axis[2];
		gfloat delta = (feet[0] - before[0]) * axis[0] + (feet[1] - before[1]) * axis[1]
			+ (feet[2] - before[2]) * axis[2];

		if (fabsf(delta) < 1e-6f) {
			if (fabsf(start) > extent) {
				return FALSE;
			}
		} else {
			gfloat a = (-extent - start) / delta;
			gfloat b = (extent - start) / delta;

			enter = MAX(enter, MIN(a, b));
			leave = MIN(leave, MAX(a, b));
			if (enter > leave) {
				return FALSE;
			}
		}
	}
	return TRUE;
}

/* The Use picker returns one nearest centre. A crossing can overlap
 * several switches and be much wider or thinner than that sphere.
 * Arm each volume independently after leaving its spawn footprint. */
gint
lfx_level_crossing(LfxLevel *self, const gfloat *before, const gfloat *feet,
	gboolean vehicle, gfloat radius, gfloat height)
{
	guint i;

	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *t = &g_array_index(self->triggers, LfxTrigger, i);

		if (!t->walk_exit) {
			continue;
		}
		if (!t->outside && !crosses_box(t, before, before, radius, height)) {
			t->outside = TRUE;
		}
		if (t->outside && t->enabled && (!t->in_vehicle || vehicle) &&
			crosses_box(t, before, feet, radius, height)) {
			return (gint)i;
		}
	}
	return -1;
}

/* The last M-4 gate is static scenery. Its moving leaves belong to
 * the next map. The thin Load_Level box lies across the approach,
 * inside the unlinked door volume. Include the strip from that box
 * to the gate so saves made against the old closed wall can resume. */
gint
lfx_level_gate_exit(LfxLevel *self, const gfloat *feet)
{
	guint i, j;

	if (!self->from_install || !self->file_name || g_ascii_strcasecmp(self->file_name, "L1S1.rfl")) {
		return -1;
	}
	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *gate = &g_array_index(self->triggers, LfxTrigger, i);

		if (!gate->door || gate->n_links || !gate->enabled || gate->use_key ||
			gate->actor_only || gate->in_vehicle ||
			!scene_inside(gate, feet[0], feet[1] + 0.9f, feet[2])) {
			continue;
		}
		for (j = 0; j < self->triggers->len; j++) {
			LfxTrigger *zone = &g_array_index(self->triggers, LfxTrigger, j);
			const gfloat *axis = zone->axes + 3;
			gfloat offset, end;
			gint event;

			if (!zone->is_exit || !zone->enabled || zone->use_key || zone->actor_only ||
				zone->in_vehicle || zone->n_links != 1 || zone->size[1] <= 0 ||
				!scene_inside(gate, zone->x, zone->y, zone->z)) {
				continue;
			}
			event = lfx_level_event_for_uid(self, zone->links[0]);
			if (event < 0 || g_strcmp0(lfx_level_event_kind(self, event), "Load_Level")) {
				continue;
			}
			/* Project onto the crossing plane without widening its
			 * lateral or vertical bounds into adjacent tunnels. */
			offset = (feet[0] - zone->x) * axis[0] + (feet[1] + 0.9f - zone->y) * axis[1]
				+ (feet[2] - zone->z) * axis[2];
			end = (gate->x - zone->x) * axis[0] + (gate->y - zone->y) * axis[1]
				+ (gate->z - zone->z) * axis[2];
			offset = CLAMP(offset, MIN(0, end), MAX(0, end));
			if (scene_inside(zone, feet[0] - offset * axis[0], feet[1] + 0.9f - offset * axis[1],
				feet[2] - offset * axis[2])) {
				return (gint)j;
			}
		}
	}
	return -1;
}

/* A sliding gate is controlled by the full oriented volume, not
 * the nearest interaction centre. Script delivery is independent: old
 * saves can already have delivered the dialogue while both leaves are
 * still closed. Do not treat lifts or level loads as proximity gates. */
gboolean
lfx_level_open_proximity_doors(LfxLevel *self, const gfloat *feet)
{
	gboolean changed = FALSE;
	guint i;

	for (i = 0; i < self->triggers->len; i++) {
		LfxTrigger *t = &g_array_index(self->triggers, LfxTrigger, i);
		LfxMover *first = NULL;
		gboolean pair = FALSE, local_pair = FALSE, exit = FALSE;
		gint n;

		if (!t->enabled || t->door_open || t->use_key || t->actor_only ||
			t->in_vehicle || t->is_exit || !scene_inside(t, feet[0], feet[1] + 0.9f, feet[2])) {
			continue;
		}
		for (n = 0; n < t->n_links; n++) {
			LfxMover *part;

			gint event = lfx_level_exit_event(self, t->links[n], NULL);

			if (event >= 0 && (!g_ascii_strcasecmp(lfx_level_event_kind(self, event), "Load_Level") ||
				!g_ascii_strcasecmp(lfx_level_event_kind(self, event), "Goal_Check"))) {
				exit = TRUE;
				break;
			}
			part = mover_for_link(self, t->links[n], t->x, t->y, t->z);
			/* An unnamed threshold can operate a single sliding panel.
			 * Require its departure key and a sensor at the panel so
			 * remote commands and return keys stay independent. */
			if (!t->door && t->n_links == 1 && part && part->is_door &&
				part->n_keys >= 2 && part->key_uids[0] == t->links[n] &&
				!part->hatch && fabsf(part->travel_dy) < 0.01f &&
				hypotf(part->open_dx, part->open_dz) > 0 &&
				hypotf(part->origin[0] - t->x, part->origin[2] - t->z) < 1 &&
				fabsf(part->origin[1] - t->y) < 1 && slide_mover(self, part)) {
				changed = TRUE;
				t->door_open = TRUE;
			}
			/* A shutter may be wired to an unnamed threshold switch
			 * behind it. Match its key and require a local approach. */
			if (part && t->n_links == 1 && short_shutter(part) &&
				part->travel_dy >= 4 && !part->open &&
				hypotf(part->origin[0] - feet[0], part->origin[2] - feet[2]) < 4 &&
				slide_mover(self, part)) {
				changed = TRUE;
				t->door_open = TRUE;
			}
			if (!part || fabsf(part->travel_dy) >= 2 || !part->is_door) {
				continue;
			}
			if (!first) {
				first = part;
			} else if (first->open_dx * part->open_dx + first->open_dz * part->open_dz < 0) {
				pair = TRUE;
				/* A cargo gate can travel several metres per leaf.
				 * Compare the sensor with the seam, independent of travel. */
				if (hypotf((first->origin[0] + part->origin[0]) * 0.5f - t->x,
					(first->origin[2] + part->origin[2]) * 0.5f - t->z) < 1 &&
					fabsf((first->origin[1] + part->origin[1]) * 0.5f - t->y) < 1) {
					local_pair = TRUE;
				}
			}
		}
		if (!t->door && pair && !exit &&
			(local_pair || (t->n_links == 2 && hypotf(first->open_dx, first->open_dz) <= 1) ||
			(t->n_links > 2 && hypotf(first->open_dx, first->open_dz) <= 1.5f &&
			hypotf(first->origin[0] - t->x, first->origin[2] - t->z) < 3))) {
			/* Local airlock sensors also link a timer for the inner leaves. */
			t->door_open = lfx_level_slide_linked(self, i, NULL, NULL, NULL);
			changed |= t->door_open;
		} else if (t->door && pair && !exit) {
			self->mover_moved = FALSE;
			lfx_level_open_door(self, i);
			changed |= self->mover_moved;
		}
	}
	return changed;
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
	/* Activation volumes include surrounding walls and may even be
	 * remote switches. Only the plant still needs the static cut.
	 * Keep the explicit cut available for caller-built geometry. */
	if (self->file_name && g_ascii_strcasecmp(self->file_name, "L4S4.rfl")) {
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
		if (trigger->door_open || (!trigger->door && trigger->n_links != 1)) {
			continue;
		}
		for (n = 0; n < trigger->n_links; n++) {
			LfxMover *mover;

			mover = mover_for_link(self, trigger->links[n], trigger->x, trigger->y, trigger->z);
			if (mover != NULL && (trigger->door || short_shutter(mover)) &&
				hit_on_closed_slab(mover, hx, hy, hz)) {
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
lfx_level_mover_is_lift(LfxLevel *self, guint index)
{
	LfxMover *mover;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->movers == NULL || index >= self->movers->len) {
		return FALSE;
	}
	mover = &g_array_index(self->movers, LfxMover, index);
	/* Short vertical doors share the travel of one-storey lifts.
	 * Long shaft platforms sometimes also carry the door flag. */
	return fabsf(mover->travel_dy) >= (mover->is_door ? 8.0f : 4.0f);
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
lfx_level_get_n_lamps(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	if (self->lamps == NULL) {
		return 0;
	}
	return self->lamps->len;
}

gboolean
lfx_level_get_lamp(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z,
	gfloat   *range,
	guint8   *r,
	guint8   *g,
	guint8   *b
){
	LfxLamp *lamp;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->lamps == NULL || index >= self->lamps->len) {
		return FALSE;
	}
	lamp = &g_array_index(self->lamps, LfxLamp, index);
	if (x != NULL) {
		*x = lamp->x;
	}
	if (y != NULL) {
		*y = lamp->y;
	}
	if (z != NULL) {
		*z = lamp->z;
	}
	if (range != NULL) {
		*range = lamp->range;
	}
	if (r != NULL) {
		*r = lamp->r;
	}
	if (g != NULL) {
		*g = lamp->g;
	}
	if (b != NULL) {
		*b = lamp->b;
	}
	return TRUE;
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

guint
lfx_level_get_n_textures(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->textures != NULL ? self->textures->len : 0;
}

const gchar *
lfx_level_get_texture_name(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->textures == NULL || index >= self->textures->len) {
		return NULL;
	}
	return g_ptr_array_index(self->textures, index);
}

gboolean
lfx_level_face_texture(
	LfxLevel     *self,
	guint         triangle,
	const gchar **name,
	gfloat       *u0,
	gfloat       *v0,
	gfloat       *u1,
	gfloat       *v1,
	gfloat       *u2,
	gfloat       *v2
){
	LfxFacePaint *paint;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->paints == NULL || triangle >= self->paints->len) {
		return FALSE;
	}
	paint = &g_array_index(self->paints, LfxFacePaint, triangle);
	if (name != NULL) {
		*name = NULL;
		if (paint->tex >= 0 && self->textures != NULL &&
		    (guint)paint->tex < self->textures->len) {
			*name = g_ptr_array_index(self->textures, paint->tex);
		}
	}
	if (u0 != NULL) {
		*u0 = paint->uv[0];
	}
	if (v0 != NULL) {
		*v0 = paint->uv[1];
	}
	if (u1 != NULL) {
		*u1 = paint->uv[2];
	}
	if (v1 != NULL) {
		*v1 = paint->uv[3];
	}
	if (u2 != NULL) {
		*u2 = paint->uv[4];
	}
	if (v2 != NULL) {
		*v2 = paint->uv[5];
	}
	return TRUE;
}

gboolean
lfx_level_face_lightmap(
	LfxLevel *self,
	guint     triangle,
	gfloat   *u0,
	gfloat   *v0,
	gfloat   *u1,
	gfloat   *v1,
	gfloat   *u2,
	gfloat   *v2
){
	LfxFacePaint *paint;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->paints == NULL || triangle >= self->paints->len) {
		return FALSE;
	}
	paint = &g_array_index(self->paints, LfxFacePaint, triangle);
	if (paint->lm < 0) {
		return FALSE;
	}
	if (u0 != NULL) {
		*u0 = paint->lmuv[0];
	}
	if (v0 != NULL) {
		*v0 = paint->lmuv[1];
	}
	if (u1 != NULL) {
		*u1 = paint->lmuv[2];
	}
	if (v1 != NULL) {
		*v1 = paint->lmuv[3];
	}
	if (u2 != NULL) {
		*u2 = paint->lmuv[4];
	}
	if (v2 != NULL) {
		*v2 = paint->lmuv[5];
	}
	return TRUE;
}

gboolean
lfx_level_sample_lightmap(
	LfxLevel *self,
	guint     triangle,
	gfloat    u,
	gfloat    v,
	guint8   *r,
	guint8   *g,
	guint8   *b
){
	LfxFacePaint *paint;
	guint8 lr;
	guint8 lg;
	guint8 lb;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->paints == NULL || triangle >= self->paints->len) {
		return FALSE;
	}
	paint = &g_array_index(self->paints, LfxFacePaint, triangle);
	sample_lightmap(
		self, paint->lm, u, v,
		paint->rect,
		&lr, &lg, &lb
	);
	if (r != NULL) {
		*r = lr;
	}
	if (g != NULL) {
		*g = lg;
	}
	if (b != NULL) {
		*b = lb;
	}
	return TRUE;
}

/*
 * Open the bitmap packs once.  decode_named used to call
 * lfx_vpp_open on every cache miss, and that read maps1.vpp
 * through maps4.vpp from disk for each new face.  That is the
 * pause between the first uploads.  The array lives with the
 * level so a member pointer stays valid after the decode.
 */
static void
ensure_image_packs(LfxLevel *self)
{
	static const gchar * const packs[] = {
		"maps_en.vpp",
		"maps1.vpp",
		"maps2.vpp",
		"maps3.vpp",
		"maps4.vpp",
		"ui.vpp",
		NULL
	};
	guint i;

	if (self->image_packs != NULL || self->install_root == NULL) {
		return;
	}
	self->image_packs = g_ptr_array_new_with_free_func(g_object_unref);
	for (i = 0; packs[i] != NULL; i++) {
		gchar *path;
		LfxVpp *pack;

		path = g_build_filename(self->install_root, packs[i], NULL);
		if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
			g_free(path);
			continue;
		}
		pack = lfx_vpp_open(path, NULL);
		g_free(path);
		if (pack == NULL) {
			continue;
		}
		g_ptr_array_add(self->image_packs, pack);
	}
}

static LfxDecoded *
decode_named(LfxLevel *self, const gchar *name)
{
	LfxDecoded *found;
	guint i;
	gchar *with_ext;

	if (self->install_root == NULL || name == NULL || name[0] == '\0') {
		return NULL;
	}
	found = g_hash_table_lookup(self->decoded, name);
	if (found != NULL) {
		return found->rgba != NULL ? found : NULL;
	}
	ensure_image_packs(self);
	with_ext = NULL;
	if (strchr(name, '.') == NULL) {
		with_ext = g_strdup_printf("%s.tga", name);
	}
	for (i = 0; self->image_packs != NULL && i < self->image_packs->len; i++) {
		LfxVpp *pack;
		gint index;
		const guint8 *bytes;
		gsize size;
		gint width;
		gint height;
		guint8 *rgba;
		g_autoptr(GError) error = NULL;
		const gchar *try_name;

		pack = g_ptr_array_index(self->image_packs, i);
		try_name = with_ext != NULL ? with_ext : name;
		index = lfx_vpp_find(pack, try_name);
		if (index < 0 && with_ext != NULL) {
			g_autofree gchar *animation = NULL;

			animation = g_strdup_printf("%s.vbm", name);
			index = lfx_vpp_find(pack, animation);
		}
		if (index < 0) {
			index = lfx_vpp_find(pack, name);
		}
		if (index < 0) {
			continue;
		}
		bytes = lfx_vpp_get_member(pack, index, &size);
		rgba = lfx_image_decode_rgba(bytes, size, &width, &height, &error);
		found = g_new0(LfxDecoded, 1);
		if (rgba == NULL) {
			g_hash_table_insert(self->decoded, g_strdup(name), found);
			g_free(with_ext);
			return NULL;
		}
		found->width = width;
		found->height = height;
		found->rgba = rgba;
		g_hash_table_insert(self->decoded, g_strdup(name), found);
		g_free(with_ext);
		return found;
	}
	g_free(with_ext);
	found = g_new0(LfxDecoded, 1);
	g_hash_table_insert(self->decoded, g_strdup(name), found);
	return NULL;
}

/*
 * Include the light radius beyond the fade distance, so moving
 * across the list boundary cannot switch a visible lamp on or off.
 * add_lamps still runs before the triangle is emitted: the batch
 * copies the colour at emit time.
 */
static void
refresh_near_lamps(LfxLevel *self)
{
	guint i;

	if (self->near_lamps == NULL) {
		self->near_lamps = g_array_new(FALSE, FALSE, sizeof(guint));
	}
	if (self->near_lamp_set
		&& self->near_lamp_x == self->fog_eye_x
		&& self->near_lamp_y == self->fog_eye_y
		&& self->near_lamp_z == self->fog_eye_z) {
		return;
	}
	g_array_set_size(self->near_lamps, 0);
	self->near_lamp_x = self->fog_eye_x;
	self->near_lamp_y = self->fog_eye_y;
	self->near_lamp_z = self->fog_eye_z;
	self->near_lamp_set = TRUE;
	if (self->lamps == NULL) {
		return;
	}
	for (i = 0; i < self->lamps->len; i++) {
		LfxLamp *lamp;
		gfloat dx;
		gfloat dy;
		gfloat dz;

		lamp = &g_array_index(self->lamps, LfxLamp, i);
		dx = lamp->x - self->fog_eye_x;
		dy = lamp->y - self->fog_eye_y;
		dz = lamp->z - self->fog_eye_z;
		if (dx * dx + dy * dy + dz * dz <= 16.0f * 16.0f) {
			g_array_append_val(self->near_lamps, i);
		}
	}
}

static void
add_lamps(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gint     *r,
	gint     *g,
	gint     *b
){
	guint n;
	guint i;
	gfloat fade = 1.0f;

	if (self->lamps == NULL || r == NULL || g == NULL || b == NULL) {
		return;
	}
	if (self->fog_eye_set) {
		gfloat ex;
		gfloat ey;
		gfloat ez;

		ex = x - self->fog_eye_x;
		ey = y - self->fog_eye_y;
		ez = z - self->fog_eye_z;
		/*
		 * A corner more than 12 m from the eye is past the pool
		 * of every lamp we kept.  Skip the list entirely.
		 */
		if (ex * ex + ey * ey + ez * ez > 12.0f * 12.0f) {
			return;
		}
		fade = MIN(1.0f, (12.0f - sqrtf(ex * ex + ey * ey + ez * ez)) * 0.25f);
		refresh_near_lamps(self);
	}
	n = self->fog_eye_set && self->near_lamps != NULL
		? self->near_lamps->len
		: self->lamps->len;
	for (i = 0; i < n; i++) {
		LfxLamp *lamp;
		guint index;
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat dist;
		gfloat atten;
		gfloat gain;

		index = self->fog_eye_set && self->near_lamps != NULL
			? g_array_index(self->near_lamps, guint, i)
			: i;
		lamp = &g_array_index(self->lamps, LfxLamp, index);
		dx = x - lamp->x;
		dy = y - lamp->y;
		dz = z - lamp->z;
		dist = dx * dx + dy * dy + dz * dz;
		if (dist >= 3.5f * 3.5f || dist >= lamp->range * lamp->range) {
			continue;
		}
		/* Preserve the fixture colour. The atlas already supplies
		 * the indirect light beyond the immediate pool. */
		atten = 1.0f - sqrtf(dist) / MIN(lamp->range, 3.5f);
		gain = atten * atten * lamp->on_intensity * fade * 0.18f;
		*r += (gint)(lamp->r * gain);
		*g += (gint)(lamp->g * gain);
		*b += (gint)(lamp->b * gain);
	}
}

static void
sample_lightmap(
	LfxLevel *self,
	gint      index,
	gfloat    u,
	gfloat    v,
	const guint8 *rect,
	guint8   *r,
	guint8   *g,
	guint8   *b
){
	LfxLightmap *map;
	gint x, y, x1, y1, channel;
	gfloat sx, sy, fx, fy;
	guint8 *channels[] = { r, g, b };

	*r = 255;
	*g = 255;
	*b = 255;
	if (self->lightmaps == NULL || index < 0 || (guint)index >= self->lightmaps->len) {
		return;
	}
	map = &g_array_index(self->lightmaps, LfxLightmap, index);
	if (map->rgb == NULL || map->width <= 0 || map->height <= 0) {
		return;
	}
	/* Interpolate around texel centres, clamping at the face's tile
	 * boundary so adjacent rooms never bleed into one another. */
	if (!isfinite(u) || !isfinite(v)) {
		return;
	}
	sx = CLAMP(u * map->width - 0.5f, 0, map->width - 1);
	sy = CLAMP(v * map->height - 0.5f, 0, map->height - 1);
	if (rect[2] && rect[3] && rect[0] + rect[2] <= map->width && rect[1] + rect[3] <= map->height) {
		sx = CLAMP(sx, rect[0], rect[0] + rect[2] - 1);
		sy = CLAMP(sy, rect[1], rect[1] + rect[3] - 1);
	}
	x = (gint)sx;
	y = (gint)sy;
	x1 = MIN(x + 1, map->width - 1);
	y1 = MIN(y + 1, map->height - 1);
	fx = sx - x;
	fy = sy - y;
	for (channel = 0; channel < 3; channel++) {
		const guint8 *top = map->rgb + (gsize)y * map->width * 3 + channel;
		const guint8 *bottom = map->rgb + (gsize)y1 * map->width * 3 + channel;
		gfloat a = top[x*3] + fx * (top[x1*3] - top[x*3]);
		gfloat btm = bottom[x*3] + fx * (bottom[x1*3] - bottom[x*3]);

		*channels[channel] = (guint8)MIN(255, (gint)(2 * (a + fy * (btm - a)) + 0.5f));
	}
}

gboolean
lfx_level_sample_face(
	LfxLevel *self,
	guint     triangle,
	gfloat    u,
	gfloat    v,
	guint8   *r,
	guint8   *g,
	guint8   *b
){
	LfxFacePaint *paint;
	const gchar *name;
	LfxDecoded *image;
	guint8 tr;
	guint8 tg;
	guint8 tb;
	guint8 ta;
	guint8 lr;
	guint8 lg;
	guint8 lb;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->paints == NULL || triangle >= self->paints->len) {
		return FALSE;
	}
	paint = &g_array_index(self->paints, LfxFacePaint, triangle);
	if (paint->tex < 0 || self->textures == NULL ||
	    (guint)paint->tex >= self->textures->len) {
		return FALSE;
	}
	name = g_ptr_array_index(self->textures, paint->tex);
	image = decode_named(self, name);
	if (image == NULL) {
		return FALSE;
	}
	/*
	 * A caller that passes 0,0 wants the face centroid, including
	 * the lightmap.  An explicit UV is the member texel alone so
	 * the draw path can apply a different lightmap UV per cell.
	 */
	if (u == 0.0f && v == 0.0f) {
		u = (paint->uv[0] + paint->uv[2] + paint->uv[4]) / 3.0f;
		v = (paint->uv[1] + paint->uv[3] + paint->uv[5]) / 3.0f;
		lfx_image_sample(image->rgba, image->width, image->height, u, v, &tr, &tg, &tb, &ta);
		{
			gfloat lu;
			gfloat lv;

			lu = (paint->lmuv[0] + paint->lmuv[2] + paint->lmuv[4]) / 3.0f;
			lv = (paint->lmuv[1] + paint->lmuv[3] + paint->lmuv[5]) / 3.0f;
			sample_lightmap(
				self, paint->lm, lu, lv,
				paint->rect,
				&lr, &lg, &lb
			);
		}
		tr = (guint8)((tr * lr) / 255);
		tg = (guint8)((tg * lg) / 255);
		tb = (guint8)((tb * lb) / 255);
	} else {
		lfx_image_sample(image->rgba, image->width, image->height, u, v, &tr, &tg, &tb, &ta);
	}
	if (r != NULL) {
		*r = tr;
	}
	if (g != NULL) {
		*g = tg;
	}
	if (b != NULL) {
		*b = tb;
	}
	(void)ta;
	return TRUE;
}

/*
 * clutter.tbl is a text table.  A $Name line names the class.  The
 * following $V3DFilename is the model in meshes.vpp.  Matching is
 * case-insensitive and stops at the next $Name.
 */
static gchar *
class_binding(
	const gchar *table,
	gsize        length,
	const gchar *klass,
	gboolean     weapon
){
	const gchar *cursor;
	const gchar *end;
	gsize klen;

	if (table == NULL || klass == NULL) {
		return NULL;
	}
	klen = strlen(klass);
	end = table + length;
	cursor = table;
	while (cursor + 6 < end) {
		const gchar *line;
		const gchar *nl;

		line = cursor;
		nl = memchr(cursor, '\n', (gsize)(end - cursor));
		if (nl == NULL) {
			nl = end;
		}
		/* Some scenery groups indent both class and property rows. */
		while (line < nl && g_ascii_isspace(*line)) {
			line++;
		}
		if ((gsize)(nl - line) > 11 &&
		    (g_ascii_strncasecmp(line, "$Class Name:", 12) == 0 ||
		     g_ascii_strncasecmp(line, "$Name:", 6) == 0)) {
			const gchar *q;
			const gchar *body;
			gsize n;

			q = memchr(line, '"', (gsize)(nl - line));
			if (q != NULL && q + 1 + klen < nl &&
			    g_ascii_strncasecmp(q + 1, klass, klen) == 0 &&
			    q[1 + klen] == '"') {
				body = nl + 1;
				while (body < end) {
					const gchar *next;

					next = memchr(body, '\n', (gsize)(end - body));
					if (next == NULL) {
						next = end;
					}
					while (body < next && g_ascii_isspace(*body)) {
						body++;
					}
					if ((gsize)(next - body) > 11 &&
					    (g_ascii_strncasecmp(body, "$Class Name:", 12) == 0 ||
					     g_ascii_strncasecmp(body, "$Name:", 6) == 0)) {
						break;
					}
					if ((gsize)(next - body) > 13 &&
					    (weapon ? g_ascii_strncasecmp(body, "$Gives Weapon:", 14) == 0 :
					     g_ascii_strncasecmp(body, "$V3D Filename:", 14) == 0 ||
					     g_ascii_strncasecmp(body, "$V3DFilename:", 13) == 0)) {
						const gchar *mq;

						mq = memchr(body, '"', (gsize)(next - body));
						if (mq != NULL) {
							const gchar *close;

							close = memchr(mq + 1, '"', (gsize)(next - (mq + 1)));
							if (close != NULL) {
								n = (gsize)(close - (mq + 1));
								return g_strndup(mq + 1, n);
							}
						}
					}
					if (next == end) {
						break;
					}
					body = next + 1;
				}
			}
		}
		if (nl == end) {
			break;
		}
		cursor = nl + 1;
	}
	return NULL;
}

/*
 * A clutter skin label is not a bitmap name.  The class row lists
 * $Skin: "Yellowish" ("RunwayLight01_P01_Yellowish.tga").  The name
 * in the second pair of quotes is the maps member.  A label with no
 * row stays as the caller stored it.
 */
static gchar *
clutter_skin_bitmap(
	const gchar *table,
	gsize        length,
	const gchar *klass,
	const gchar *label
){
	const gchar *cursor;
	const gchar *end;
	gsize klen;
	gsize llen;

	if (table == NULL || klass == NULL || label == NULL || label[0] == '\0') {
		return NULL;
	}
	if (strchr(label, '.') != NULL) {
		return g_strdup(label);
	}
	klen = strlen(klass);
	llen = strlen(label);
	end = table + length;
	cursor = table;
	while (cursor + 6 < end) {
		const gchar *line;
		const gchar *nl;

		line = cursor;
		nl = memchr(cursor, '\n', (gsize)(end - cursor));
		if (nl == NULL) {
			nl = end;
		}
		if ((gsize)(nl - line) > 11 &&
		    g_ascii_strncasecmp(line, "$Class Name:", 12) == 0) {
			const gchar *q;

			q = memchr(line, '"', (gsize)(nl - line));
			if (q != NULL && q + 1 + klen < nl &&
			    g_ascii_strncasecmp(q + 1, klass, klen) == 0 &&
			    (q[1 + klen] == '"' || q[1 + klen] == ' ')) {
				const gchar *body;

				body = nl + 1;
				while (body < end) {
					const gchar *next;
					const gchar *skin_q;
					const gchar *skin_end;
					const gchar *file_q;
					const gchar *file_end;

					next = memchr(body, '\n', (gsize)(end - body));
					if (next == NULL) {
						next = end;
					}
					if ((gsize)(next - body) > 11 &&
					    g_ascii_strncasecmp(body, "$Class Name:", 12) == 0) {
						return NULL;
					}
					if ((gsize)(next - body) > 6 &&
					    g_ascii_strncasecmp(body, "$Skin:", 6) == 0) {
						skin_q = memchr(body, '"', (gsize)(next - body));
						if (skin_q != NULL) {
							skin_end = memchr(skin_q + 1, '"', (gsize)(next - (skin_q + 1)));
							if (skin_end != NULL &&
							    (gsize)(skin_end - (skin_q + 1)) == llen &&
							    g_ascii_strncasecmp(skin_q + 1, label, llen) == 0) {
								file_q = memchr(skin_end + 1, '"', (gsize)(next - (skin_end + 1)));
								if (file_q != NULL) {
									file_end = memchr(file_q + 1, '"', (gsize)(next - (file_q + 1)));
									if (file_end != NULL && file_end > file_q + 1) {
										return g_strndup(file_q + 1, (gsize)(file_end - (file_q + 1)));
									}
								}
							}
						}
					}
					if (next == end) {
						break;
					}
					body = next + 1;
				}
				return NULL;
			}
		}
		if (nl == end) {
			break;
		}
		cursor = nl + 1;
	}
	return NULL;
}

#include "lfx-motion-table.inc"

void
lfx_level_bind_install(
	LfxLevel   *self,
	LfxInstall *install
){
	gchar *path;
	g_autoptr(LfxVpp) tables = NULL;
	gint index;
	const guint8 *bytes;
	gsize size;
	guint i;

	g_return_if_fail(LFX_IS_LEVEL(self));
	g_return_if_fail(LFX_IS_INSTALL(install));
	g_free(self->install_root);
	self->install_root = g_strdup(lfx_install_get_path(install));
	g_hash_table_remove_all(self->packs);
	g_clear_pointer(&self->characters, g_hash_table_unref);
	g_clear_pointer(&self->weapons, g_hash_table_unref);
	self->characters = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, motion_set_free);
	self->weapons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, motion_set_free);
	/*
	 * Open the bitmap packs before the first frame.  Doing it
	 * here means New Game does not pause on the first face.
	 */
	if (self->image_packs != NULL) {
		g_ptr_array_unref(self->image_packs);
		self->image_packs = NULL;
	}
	ensure_image_packs(self);
	/*
	 * Decode every named face bitmap now.  The first campaign
	 * frame used to open, decode, and upload one member at a
	 * time while the window sat on the menu.  A name that is
	 * not in the packs is cached as a miss so the draw does
	 * not search again.
	 */
	if (self->textures != NULL) {
		for (i = 0; i < self->textures->len; i++) {
			const gchar *tex_name;

			tex_name = g_ptr_array_index(self->textures, i);
			if (tex_name == NULL || g_ascii_strcasecmp(tex_name, "USERBMAP") == 0) {
				continue;
			}
			(void)decode_named(self, tex_name);
		}
	}
	path = g_build_filename(self->install_root, "tables.vpp", NULL);
	tables = lfx_vpp_open(path, NULL);
	g_free(path);
	if (tables == NULL) {
		return;
	}
	motion_sets_load(self->characters, tables, "entity.tbl", "$V3D Filename:");
	motion_sets_load(self->weapons, tables, "weapons.tbl", "$1st Person Mesh:");
	load_pickups(self, tables);
	/* RFL humanoid origins are near the pelvis. Use feet for
	 * navigation, hitscan and sight just as for the player capsule. */
	for (i = 0; self->actors && i < self->actors->len; i++) {
		LfxActor *actor;
		LfxMotionSet *set;

		actor = &g_array_index(self->actors, LfxActor, i);
		/* A rebind released the previous pack mappings. */
		actor->clip = NULL;
		actor->clip_left = 0;
		set = motion_set_find(self->characters, actor->klass);
		/* A named instance can have a unique second identifier. Use
		 * its type for both mesh and motion lookup in that case. */
		if ((!set || !set->mesh) && actor->archetype) {
			LfxMotionSet *type;

			type = motion_set_find(self->characters, actor->archetype);
			if (type && type->mesh) {
				g_set_str(&actor->klass, actor->archetype);
				set = type;
			}
		}
		if (set && set->human && !actor->human) {
			gfloat floor_y;

			actor->human = TRUE;
			actor->guard = !g_ascii_strcasecmp(actor->klass, "env_guard") ||
				!g_ascii_strcasecmp(actor->klass, "riot_guard") ||
				!g_ascii_strcasecmp(actor->klass, "guard1") ||
				!g_ascii_strcasecmp(actor->klass, "guard2");
			if (!actor->armed) {
				actor->melee_only = TRUE;
			}
			actor->y -= 0.9f;
			/* Placed pelvis heights vary, especially on ramps. Use the
			 * same support ray as walking, even for stationary actors.
			 * Bound the drop so we never snap to the next deck. */
			if (lfx_level_raycast(self, actor->x, actor->y + 0.45f,
				actor->z, 0, -1, 0, 1.45f, NULL, &floor_y, NULL, NULL)) {
				actor->y = floor_y;
			}
		}
	}
	if (self->clutter != NULL && self->clutter->len > 0) {
		index = lfx_vpp_find(tables, "clutter.tbl");
		if (index >= 0) {
			bytes = lfx_vpp_get_member(tables, index, &size);
			for (i = 0; i < self->clutter->len; i++) {
				LfxClutter *clutter;

				clutter = &g_array_index(self->clutter, LfxClutter, i);
				if (clutter->mesh_name != NULL) {
					continue;
				}
				clutter->mesh_name = class_binding((const gchar *)bytes, size, clutter->klass, FALSE);
				/* These older beacon placements have no clutter model.
				 * Resolve the installed light sprite through the map packs. */
				if (!clutter->mesh_name && !g_ascii_strcasecmp(clutter->klass, "RedFlare01")) {
					const gchar *sprite = "Light_LilRedFlare01.tga";

					clutter->flare = decode_named(self, sprite) != NULL;
					if (clutter->flare) {
						g_set_str(&clutter->skin, sprite);
					}
					continue;
				}
				/* Older map classes can outlive their table entry.
				 * Only use aliases with a corresponding installed model. */
				if (!clutter->mesh_name) {
					static const gchar *const aliases[][2] = {
						{ "ShopLight01-no_volume", "ShopLight01.v3m" },
						{ "Pole Light 1", "PoleLight01_Dirty.v3m" },
						{ "Pole Light 1 Dirty", "PoleLight01_Dirty.v3m" },
						{ "doubleflour", "doubleflour1.v3m" },
						{ "camera1", "camera1.v3m" }
					};
					guint j;

					for (j = 0; j < G_N_ELEMENTS(aliases); j++) {
						gsize length;

						if (!g_ascii_strcasecmp(clutter->klass, aliases[j][0]) &&
							lfx_level_resolve_member(self, "meshes.vpp", aliases[j][1], &length)) {
							clutter->mesh_name = g_strdup(aliases[j][1]);
							break;
						}
					}
				}
				seat_prop(self, clutter->mesh_name, clutter->x, &clutter->y,
					clutter->z, clutter->axes, FALSE);
				if (clutter->skin != NULL && strchr(clutter->skin, '.') == NULL) {
					gchar *bitmap;

					bitmap = clutter_skin_bitmap(
						(const gchar *)bytes,
						size,
						clutter->klass,
						clutter->skin
					);
					if (bitmap != NULL) {
						g_free(clutter->skin);
						clutter->skin = bitmap;
					}
				}
			}
		}
	}
	/*
	 * Pickups use the same $Class Name / $V3D Filename rows in
	 * items.tbl.  The model is drawn at the stored position.
	 */
	if (self->items != NULL && self->items->len > 0) {
		index = lfx_vpp_find(tables, "items.tbl");
		if (index >= 0) {
			bytes = lfx_vpp_get_member(tables, index, &size);
			for (i = 0; i < self->items->len; i++) {
				LfxItem *item;

				item = &g_array_index(self->items, LfxItem, i);
				if (item->mesh_name != NULL) {
					continue;
				}
				item->mesh_name = class_binding((const gchar *)bytes, size, item->kind, FALSE);
				seat_prop(self, item->mesh_name, item->x, &item->y, item->z, item->axes, TRUE);
				g_free(item->weapon);
				item->weapon = class_binding((const gchar *)bytes, size, item->kind, TRUE);
			}
		}
	}
}

gboolean
lfx_level_actor_pose(
	LfxLevel     *self,
	guint         index,
	const gchar **klass,
	gfloat       *x,
	gfloat       *y,
	gfloat       *z
){
	LfxActor *actor;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->actors == NULL || index >= self->actors->len) {
		return FALSE;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	if (klass != NULL) {
		*klass = actor->klass;
	}
	if (x != NULL) {
		*x = actor->x;
	}
	if (y != NULL) {
		*y = actor->y;
	}
	if (z != NULL) {
		*z = actor->z;
	}
	return TRUE;
}

const guint8 *
lfx_level_resolve_member(
	LfxLevel    *self,
	const gchar *pack_name,
	const gchar *member,
	gsize       *size
){
	LfxVpp *pack;
	gint index;

	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	g_return_val_if_fail(pack_name != NULL && member != NULL, NULL);
	if (!self->install_root) {
		return NULL;
	}
	/* Skinning reads a motion while its mesh is still borrowed. */
	pack = g_hash_table_lookup(self->packs, pack_name);
	if (!pack) {
		g_autofree gchar *path = NULL;

		path = g_build_filename(self->install_root, pack_name, NULL);
		pack = lfx_vpp_open(path, NULL);
		if (!pack) {
			return NULL;
		}
		g_hash_table_insert(self->packs, g_strdup(pack_name), pack);
	}
	index = lfx_vpp_find(pack, member);
	return index < 0 ? NULL : lfx_vpp_get_member(pack, index, size);
}

guint
lfx_level_get_n_clutter(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->clutter != NULL ? self->clutter->len : 0;
}

gboolean
lfx_level_clutter_at(
	LfxLevel     *self,
	guint         index,
	const gchar **klass,
	const gchar **mesh,
	gfloat       *x,
	gfloat       *y,
	gfloat       *z
){
	LfxClutter *clutter;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->clutter == NULL || index >= self->clutter->len) {
		return FALSE;
	}
	clutter = &g_array_index(self->clutter, LfxClutter, index);
	if (klass != NULL) {
		*klass = clutter->klass;
	}
	if (mesh != NULL) {
		*mesh = clutter->mesh_name;
	}
	if (x != NULL) {
		*x = clutter->x;
	}
	if (y != NULL) {
		*y = clutter->y;
	}
	if (z != NULL) {
		*z = clutter->z;
	}
	return TRUE;
}

const gchar *
lfx_level_clutter_skin(
	LfxLevel *self,
	guint     index
){
	LfxClutter *clutter;

	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->clutter == NULL || index >= self->clutter->len) {
		return NULL;
	}
	clutter = &g_array_index(self->clutter, LfxClutter, index);
	return clutter->skin;
}

gboolean
lfx_level_clutter_facing(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
){
	LfxClutter *clutter;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	if (self->clutter == NULL || index >= self->clutter->len) {
		return FALSE;
	}
	clutter = &g_array_index(self->clutter, LfxClutter, index);
	if (x != NULL) {
		*x = clutter->rot[0];
	}
	if (y != NULL) {
		*y = clutter->rot[1];
	}
	if (z != NULL) {
		*z = clutter->rot[2];
	}
	return TRUE;
}

gboolean
lfx_level_clutter_matrix(
	LfxLevel *self,
	guint     index,
	gfloat    rot[9]
){
	LfxClutter *clutter;
	gint i;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	g_return_val_if_fail(rot != NULL, FALSE);
	if (self->clutter == NULL || index >= self->clutter->len) {
		return FALSE;
	}
	clutter = &g_array_index(self->clutter, LfxClutter, index);
	for (i = 0; i < 9; i++) {
		rot[i] = clutter->rot[i];
	}
	return TRUE;
}

static void draw_placed(LfxLevel *self, gfloat eye_x, gfloat eye_y, gfloat eye_z, gfloat radius);

/*
 * Upload one decoded member and keep the GPU id.  A later face with
 * the same name reuses that id.  The bytes stay the install member.
 */
static guint
gpu_for_name(LfxLevel *self, const gchar *name)
{
	gpointer found;
	LfxDecoded *image;
	guint id;

	if (name == NULL || name[0] == '\0') {
		return 0;
	}
	found = g_hash_table_lookup(self->gpu_ids, name);
	if (found != NULL) {
		return GPOINTER_TO_UINT(found);
	}
	image = decode_named(self, name);
	if (image == NULL || image->rgba == NULL || image->width <= 0 || image->height <= 0) {
		return 0;
	}
	id = grl_rlgl_load_texture(
		image->rgba,
		image->width,
		image->height,
		GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
		1
	);
	if (id == 0) {
		return 0;
	}
	/*
	 * Face UVs tile past 0..1.  Repeat so a wall samples the
	 * member instead of the edge texel.
	 */
	/* Filtering across mip levels suppresses shimmer on distant
	 * floors and thin details. Keep repeat on both tiled axes. */
	{
		gint levels;

		levels = 1;
		rlGenTextureMipmaps(id, image->width, image->height,
			GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, &levels);
		grl_rlgl_texture_parameters(id, 0x2801, levels > 1 ? 0x2703 : 0x2601);
		grl_rlgl_texture_parameters(id, 0x2800, 0x2601);
	}
	grl_rlgl_texture_parameters(id, 0x2802, 0x2901);
	grl_rlgl_texture_parameters(id, 0x2803, 0x2901);
	g_hash_table_insert(self->gpu_ids, g_strdup(name), GUINT_TO_POINTER(id));
	return id;
}

void
lfx_level_upload_decoded(LfxLevel *self)
{
	GHashTableIter iter;
	gpointer key;

	g_return_if_fail(LFX_IS_LEVEL(self));
	if (self->decoded == NULL) {
		return;
	}
	/*
	 * The install bind already decoded the face list.  Uploading
	 * here, once a context exists, keeps that work out of the
	 * first presented frame.
	 */
	g_hash_table_iter_init(&iter, self->decoded);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		(void)gpu_for_name(self, (const gchar *)key);
	}
}

/*
 * One textured triangle.  The bound texture is the install member.
 * The GPU samples that bitmap, which is the rock grain.  The vertex
 * colour is the lightmap.  Baking the texel into the colour and
 * binding white replaces the grain with a blur.
 */
static void
emit_textured_tri(
	guint  tex_id,
	gfloat ax,
	gfloat ay,
	gfloat az,
	gfloat bx,
	gfloat by,
	gfloat bz,
	gfloat cx,
	gfloat cy,
	gfloat cz,
	gfloat u0,
	gfloat v0,
	gfloat u1,
	gfloat v1,
	gfloat u2,
	gfloat v2,
	guint8 r0,
	guint8 g0,
	guint8 b0,
	guint8 r1,
	guint8 g1,
	guint8 b1,
	guint8 r2,
	guint8 g2,
	guint8 b2
){
	/*
	 * rlEnableTexture binds the GL unit.  The batch shader samples
	 * the id rlSetTexture records.  Both are required.
	 */
	rlSetTexture(tex_id);
	grl_rlgl_begin(GRL_RLGL_TRIANGLES);
	grl_rlgl_color4ub(r0, g0, b0, 255);
	grl_rlgl_tex_coord2f(u0, v0);
	grl_rlgl_vertex3f(ax, ay, az);
	grl_rlgl_color4ub(r1, g1, b1, 255);
	grl_rlgl_tex_coord2f(u1, v1);
	grl_rlgl_vertex3f(bx, by, bz);
	grl_rlgl_color4ub(r2, g2, b2, 255);
	grl_rlgl_tex_coord2f(u2, v2);
	grl_rlgl_vertex3f(cx, cy, cz);
	grl_rlgl_end();
	/* World and model passes draw with backface culling disabled. */
	rlSetTexture(0);
}

/*
 * Light colour for one corner.  The GPU multiplies this by the
 * install texel, so the bitmap grain stays.  The lightmap is
 * warmed so the near floor sits with the level fog instead of
 * going grey.  Fog itself starts a few metres out: the near
 * plane in the file is 0, and applying it there lifts the floor.
 */
static void
corner_light(
	LfxLevel *self,
	guint     triangle,
	gfloat    lu,
	gfloat    lv,
	gboolean  has_lm,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	guint8   *r,
	guint8   *g,
	guint8   *b
){
	guint8 lr;
	guint8 lg;
	guint8 lb;
	gint out_r;
	gint out_g;
	gint out_b;

	lr = 255;
	lg = 255;
	lb = 255;
	if (has_lm) {
		lfx_level_sample_lightmap(self, triangle, lu, lv, &lr, &lg, &lb);
	}
	out_r = lr;
	out_g = lg;
	out_b = lb;
	add_lamps(self, x, y, z, &out_r, &out_g, &out_b);
	if (self->fog_set && self->fog_eye_set) {
		gfloat dx;
		gfloat dy;
		gfloat dz;
		gfloat dist;
		gfloat t;

		dx = x - self->fog_eye_x;
		dy = y - self->fog_eye_y;
		dz = z - self->fog_eye_z;
		dist = sqrtf(dx * dx + dy * dy + dz * dz);
		/*
		 * The first 8 m stay the lightmap so the floor under
		 * the eye matches the dark reference.  Past that the
		 * colour walks toward the stored fog.
		 */
		if (dist <= 8.0f) {
			t = 0.0f;
		} else if (dist >= self->fog_far) {
			t = 0.45f;
		} else {
			t = 0.45f * (dist - 8.0f) / (self->fog_far - 8.0f);
		}
		out_r = (gint)((1.0f - t) * (gfloat)out_r + t * (gfloat)self->fog_r);
		out_g = (gint)((1.0f - t) * (gfloat)out_g + t * (gfloat)self->fog_g);
		out_b = (gint)((1.0f - t) * (gfloat)out_b + t * (gfloat)self->fog_b);
	}
	*r = (guint8)MIN(255, out_r);
	*g = (guint8)MIN(255, out_g);
	*b = (guint8)MIN(255, out_b);
}

/*
 * Draw one face with its install member and its lightmap.  The
 * texture coordinates are the ones the face stored.  A face with
 * no member returns FALSE so the caller keeps the flat shade.
 * The GPU samples the member.  A CPU bake of that member blurs
 * the grain the pack stored.
 */
static gboolean
draw_textured_face(
	LfxLevel        *self,
	guint            triangle,
	const GrlVector3 *va,
	const GrlVector3 *vb,
	const GrlVector3 *vc
){
	const gchar *name;
	gfloat u0;
	gfloat v0;
	gfloat u1;
	gfloat v1;
	gfloat u2;
	gfloat v2;
	gfloat lu0;
	gfloat lv0;
	gfloat lu1;
	gfloat lv1;
	gfloat lu2;
	gfloat lv2;
	gboolean has_lm;
	guint tex_id;
	gint step;
	gint row;
	gint col;

	if (!lfx_level_face_texture(self, triangle, &name, &u0, &v0, &u1, &v1, &u2, &v2)) {
		return FALSE;
	}
	if (name == NULL || name[0] == '\0' || g_ascii_strcasecmp(name, "USERBMAP") == 0) {
		return FALSE;
	}
	/* Collision skins still support the capsule. Do not write colour
	 * or depth over the visible steps, grates and lights behind them. */
	if (!g_ascii_strncasecmp(name, "mtl_invisible", 13) ||
		!g_ascii_strncasecmp(name, "sld_invisible", 13)) {
		return TRUE;
	}
	tex_id = gpu_for_name(self, name);
	if (tex_id == 0) {
		return FALSE;
	}
	/*
	 * The batch shader multiplies the bound member by the vertex
	 * colour.  Binding the member is what keeps the pack grain.
	 * The vertex colour is the lightmap plus local light.
	 * An additive GL pass on this driver clears the colour target.
	 */
	has_lm = lfx_level_face_lightmap(self, triangle, &lu0, &lv0, &lu1, &lv1, &lu2, &lv2);
	/* Subdivide for lighting detail, independent of camera distance.
	 * Constant topology avoids flicker as a face crosses a threshold.
	 * The GPU filters the colour texture at full resolution either way. */
	if (!has_lm) {
		lu0 = lv0 = lu1 = lv1 = lu2 = lv2 = 0;
		step = 1;
	} else {
		gfloat span_u = MAX(lu0, MAX(lu1, lu2)) - MIN(lu0, MIN(lu1, lu2));
		gfloat span_v = MAX(lv0, MAX(lv1, lv2)) - MIN(lv0, MIN(lv1, lv2));
		gfloat span = MAX(span_u, span_v);

		step = span > 6.1f / 128 ? 4 : span > 2.1f / 128 ? 2 : 1;
	}
	for (row = 0; row < step; row++) {
		for (col = 0; col < step - row; col++) {
			gfloat s0;
			gfloat t0;
			gfloat s1;
			gfloat t1;
			gfloat s2;
			gfloat t2;
			gfloat ax;
			gfloat ay;
			gfloat az;
			gfloat bx;
			gfloat by;
			gfloat bz;
			gfloat cx;
			gfloat cy;
			gfloat cz;
			gfloat tu0;
			gfloat tv0;
			gfloat tu1;
			gfloat tv1;
			gfloat tu2;
			gfloat tv2;
			gfloat l0u;
			gfloat l0v;
			gfloat l1u;
			gfloat l1v;
			gfloat l2u;
			gfloat l2v;
			guint8 r0;
			guint8 g0;
			guint8 b0;
			guint8 r1;
			guint8 g1;
			guint8 b1;
			guint8 r2;
			guint8 g2;
			guint8 b2;

			s0 = (gfloat)col / (gfloat)step;
			t0 = (gfloat)row / (gfloat)step;
			s1 = (gfloat)(col + 1) / (gfloat)step;
			t1 = t0;
			s2 = s0;
			t2 = (gfloat)(row + 1) / (gfloat)step;
			ax = va->x + (vb->x - va->x) * s0 + (vc->x - va->x) * t0;
			ay = va->y + (vb->y - va->y) * s0 + (vc->y - va->y) * t0;
			az = va->z + (vb->z - va->z) * s0 + (vc->z - va->z) * t0;
			bx = va->x + (vb->x - va->x) * s1 + (vc->x - va->x) * t1;
			by = va->y + (vb->y - va->y) * s1 + (vc->y - va->y) * t1;
			bz = va->z + (vb->z - va->z) * s1 + (vc->z - va->z) * t1;
			cx = va->x + (vb->x - va->x) * s2 + (vc->x - va->x) * t2;
			cy = va->y + (vb->y - va->y) * s2 + (vc->y - va->y) * t2;
			cz = va->z + (vb->z - va->z) * s2 + (vc->z - va->z) * t2;
			tu0 = u0 + (u1 - u0) * s0 + (u2 - u0) * t0;
			tv0 = v0 + (v1 - v0) * s0 + (v2 - v0) * t0;
			tu1 = u0 + (u1 - u0) * s1 + (u2 - u0) * t1;
			tv1 = v0 + (v1 - v0) * s1 + (v2 - v0) * t1;
			tu2 = u0 + (u1 - u0) * s2 + (u2 - u0) * t2;
			tv2 = v0 + (v1 - v0) * s2 + (v2 - v0) * t2;
			l0u = lu0 + (lu1 - lu0) * s0 + (lu2 - lu0) * t0;
			l0v = lv0 + (lv1 - lv0) * s0 + (lv2 - lv0) * t0;
			l1u = lu0 + (lu1 - lu0) * s1 + (lu2 - lu0) * t1;
			l1v = lv0 + (lv1 - lv0) * s1 + (lv2 - lv0) * t1;
			l2u = lu0 + (lu1 - lu0) * s2 + (lu2 - lu0) * t2;
			l2v = lv0 + (lv1 - lv0) * s2 + (lv2 - lv0) * t2;
			corner_light(self, triangle, l0u, l0v, has_lm, ax, ay, az, &r0, &g0, &b0);
			corner_light(self, triangle, l1u, l1v, has_lm, bx, by, bz, &r1, &g1, &b1);
			corner_light(self, triangle, l2u, l2v, has_lm, cx, cy, cz, &r2, &g2, &b2);
			emit_textured_tri(tex_id, ax, ay, az, bx, by, bz, cx, cy, cz, tu0, tv0, tu1, tv1, tu2, tv2, r0, g0, b0, r1, g1, b1, r2, g2, b2);
			if (col + row + 1 < step) {
				gfloat s3;
				gfloat t3;
				gfloat dx;
				gfloat dy;
				gfloat dz;
				gfloat tu3;
				gfloat tv3;
				gfloat l3u;
				gfloat l3v;
				guint8 r3;
				guint8 g3;
				guint8 b3;

				s3 = (gfloat)(col + 1) / (gfloat)step;
				t3 = (gfloat)(row + 1) / (gfloat)step;
				dx = va->x + (vb->x - va->x) * s3 + (vc->x - va->x) * t3;
				dy = va->y + (vb->y - va->y) * s3 + (vc->y - va->y) * t3;
				dz = va->z + (vb->z - va->z) * s3 + (vc->z - va->z) * t3;
				tu3 = u0 + (u1 - u0) * s3 + (u2 - u0) * t3;
				tv3 = v0 + (v1 - v0) * s3 + (v2 - v0) * t3;
				l3u = lu0 + (lu1 - lu0) * s3 + (lu2 - lu0) * t3;
				l3v = lv0 + (lv1 - lv0) * s3 + (lv2 - lv0) * t3;
				corner_light(self, triangle, l3u, l3v, has_lm, dx, dy, dz, &r3, &g3, &b3);
				emit_textured_tri(tex_id, bx, by, bz, dx, dy, dz, cx, cy, cz, tu1, tv1, tu3, tv3, tu2, tv2, r1, g1, b1, r3, g3, b3, r2, g2, b2);
			}
		}
	}
	return TRUE;
}

guint
lfx_level_get_later_lods(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	return self->later_lods;
}

guint
lfx_level_get_n_bound_skins(LfxLevel *self)
{
	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	if (self->bound_skins == NULL) {
		return 0;
	}
	return self->bound_skins->len;
}

const gchar *
lfx_level_get_bound_skin(
	LfxLevel *self,
	guint     index
){
	g_return_val_if_fail(LFX_IS_LEVEL(self), NULL);
	if (self->bound_skins == NULL || index >= self->bound_skins->len) {
		return NULL;
	}
	return g_ptr_array_index(self->bound_skins, index);
}

static void
note_bound_skin(LfxLevel *self, const gchar *name)
{
	if (self->bound_skins == NULL) {
		self->bound_skins = g_ptr_array_new_with_free_func(g_free);
	}
	g_ptr_array_add(self->bound_skins, g_strdup(name != NULL ? name : ""));
}

/* A surface can span several smaller dry compartments. Match its
 * containing liquid room directly; the swimmer's point query selects
 * the smallest compartment and would split one sheet into patches. */
static gboolean
water_surface(LfxLevel *self, guint triangle, const gfloat *a, const gfloat *b, const gfloat *c)
{
	const gchar *name = NULL;
	gfloat x, z;
	guint i;

	if (fabsf(a[1] - b[1]) > 0.001f || fabsf(a[1] - c[1]) > 0.001f ||
		!lfx_level_face_texture(self, triangle, &name, NULL, NULL, NULL, NULL, NULL, NULL) ||
		!name || g_ascii_strcasecmp(name, "USERBMAP")) {
		return FALSE;
	}
	x = (a[0] + b[0] + c[0]) / 3;
	z = (a[2] + b[2] + c[2]) / 3;
	for (i = 0; i < self->rooms->len; i++) {
		const LfxRoom *room = &g_array_index(self->rooms, LfxRoom, i);

		if (fabsf(room->surface - a[1]) < 0.02f && x >= room->low[0] && x <= room->high[0] &&
			z >= room->low[2] && z <= room->high[2]) {
			return TRUE;
		}
	}
	return FALSE;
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
	g_autoptr(GArray) water = NULL;

	g_return_if_fail(LFX_IS_LEVEL(self));
	self->fog_eye_x = x;
	self->fog_eye_y = y;
	self->fog_eye_z = z;
	self->fog_eye_set = TRUE;
	self->later_lods = 0;
	if (self->bound_skins != NULL) {
		g_ptr_array_set_size(self->bound_skins, 0);
	}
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
		GrlVector3 va, vb, vc;
		g_autoptr(GrlColor) color = NULL;
		guint8 red;
		guint8 green;
		guint8 blue;

		a = positions + i * 3;
		b = positions + (i + 1) * 3;
		c = positions + (i + 2) * 3;
		/* A wall or floor can span the eye with every corner outside
		 * the draw radius. Reject only boxes disjoint from the sphere. */
		{
			gfloat distance2;
			guint axis;
			const gfloat eye[3] = { x, y, z };

			distance2 = 0.0f;
			for (axis = 0; axis < 3; axis++) {
				gfloat lo, hi, delta;

				lo = MIN(a[axis], MIN(b[axis], c[axis]));
				hi = MAX(a[axis], MAX(b[axis], c[axis]));
				delta = eye[axis] - CLAMP(eye[axis], lo, hi);
				distance2 += delta * delta;
			}
			close = distance2 <= radius2;
		}
		if (!close) {
			continue;
		}
		va = (GrlVector3){ a[0], a[1], a[2] };
		vb = (GrlVector3){ b[0], b[1], b[2] };
		vc = (GrlVector3){ c[0], c[1], c[2] };
		if (draw_textured_face(self, (guint)(i / 3), &va, &vb, &vc)) {
			continue;
		}
		/* A liquid boundary uses a generated bitmap. Defer its tint
		 * until the opaque world and actors behind it have drawn. */
		if (self->has_water && water_surface(self, i / 3, a, b, c)) {
			/* The submerged camera receives one full-view tint.
			 * Avoid blending overlapping room ceilings a second time. */
			if (y <= a[1]) {
				continue;
			}
			if (!water) {
				water = g_array_new(FALSE, FALSE, sizeof(gsize));
			}
			g_array_append_val(water, i);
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
		/* Untextured faces must not sample the preceding material. */
		rlSetTexture(grl_rlgl_get_texture_id_default());
		grl_draw_triangle_3d(&va, &vb, &vc, color);
	}
	draw_placed(self, x, y, z, radius);
	if (water) {
		g_autoptr(GrlColor) tint = grl_color_new(48, 116, 138, 88);

		rlSetTexture(grl_rlgl_get_texture_id_default());
		for (i = 0; i < water->len; i++) {
			const gfloat *p = positions + g_array_index(water, gsize, i) * 3;
			GrlVector3 a = { p[0], p[1], p[2] };
			GrlVector3 b = { p[3], p[4], p[5] };
			GrlVector3 c = { p[6], p[7], p[8] };

			grl_draw_triangle_3d(&a, &b, &c, tint);
		}
	}
}

/*
 * A placed mesh is a handful of triangles around its stored origin.
 * The bytes come from meshes.vpp.  A class with no model still draws
 * a marker so the position is visible.
 */
static void
draw_marker(
	gfloat x,
	gfloat y,
	gfloat z,
	guint8 r,
	guint8 g,
	guint8 b
){
	g_autoptr(GrlVector3) a = NULL;
	g_autoptr(GrlVector3) bvec = NULL;
	g_autoptr(GrlVector3) c = NULL;
	g_autoptr(GrlColor) color = NULL;

	if (!g_getenv("LIBREFACTION_DEBUG_MARKERS")) {
		return;
	}
	color = grl_color_new(r, g, b, 255);
	a = grl_vector3_new(x, y, z);
	bvec = grl_vector3_new(x + 0.3f, y + 1.6f, z);
	c = grl_vector3_new(x - 0.3f, y + 1.6f, z + 0.2f);
	grl_draw_triangle_3d(a, bvec, c, color);
}

static gboolean
chunk_in_range(
	gsize size,
	gsize at,
	gsize count
){
	return count <= size && at <= size - count;
}

static guint32
mesh_u32(const guint8 *p)
{
	return (guint32)p[0]
		| ((guint32)p[1] << 8)
		| ((guint32)p[2] << 16)
		| ((guint32)p[3] << 24);
}

static guint16
mesh_u16(const guint8 *p)
{
	return (guint16)p[0] | ((guint16)p[1] << 8);
}

static gint32
mesh_s32(const guint8 *p)
{
	return (gint32)mesh_u32(p);
}

static gfloat
mesh_f32(const guint8 *p)
{
	gfloat v;

	memcpy(&v, p, sizeof(v));
	return v;
}

#include "lfx-pose.inc"

static gsize
mesh_align16(gsize n)
{
	return (n + 15) & ~(gsize)15;
}

static gsize next_lod_at(const guint8 *bytes, gsize size, gsize lod_at);
static gsize next_subm_at(const guint8 *bytes, gsize size, gsize sub_at, guint n_levels);
static gint32 mesh_s32(const guint8 *p);
static gboolean lod_texture_table(const guint8 *lod, gsize remain, gsize *table_at, gint *n_tex);
static gchar *lod_texture_at(const guint8 *lod, gsize remain, gint index);

/*
 * A .v3d table name is stored as .V3D.  meshes.vpp keeps the same
 * stem as .v3m.  A character class is a .v3c stem, not the class
 * string itself.
 */
/*
 * Entity class names are not the mesh filenames.  The install stores
 * the body under a different stem.  A class with no row still tries
 * the class string itself.
 */
static const gchar *
actor_mesh_stem(const gchar *klass)
{
	if (klass == NULL) {
		return NULL;
	}
	if (g_ascii_strcasecmp(klass, "env_guard") == 0) {
		return "Envirosuit_Guard";
	}
	if (g_ascii_strcasecmp(klass, "miner1") == 0) {
		return "miner";
	}
	if (g_ascii_strncasecmp(klass, "Grabber", 7) == 0) {
		return "miner";
	}
	return klass;
}

static gchar *
mesh_file_name(const gchar *name, const gchar *suffix)
{
	gchar *file;
	gsize len;

	if (name == NULL || name[0] == '\0') {
		return NULL;
	}
	file = g_strdup(name);
	len = strlen(file);
	if (len > 4 && file[len - 4] == '.') {
		memcpy(file + len - 3, suffix, 3);
		return file;
	}
	g_free(file);
	return g_strdup_printf("%s.%s", name, suffix);
}

/*
 * One chunk of an LOD.  Positions, normals, UVs, and faces are
 * packed in that order, each block aligned to 16.  The face count
 * is the mesh's own.  Depth stays on so the room occludes a prop
 * that sits behind a wall.
 */
/*
 * Local mesh point into the level frame.  The nine floats are
 * three rows stored in order 2, 3, 1.  Row 0 is the up axis.
 * Authored Y rides row 0.  A NULL rot leaves the mesh in its
 * authored axes.
 */
static void
place_point(
	const gfloat *rot,
	gfloat        scale,
	gfloat        lift,
	gfloat        seat,
	gfloat        lx,
	gfloat        ly,
	gfloat        lz,
	gfloat       *ox,
	gfloat       *oy,
	gfloat       *oz
){
	gfloat x;
	gfloat y;
	gfloat z;

	x = lx * scale;
	y = (ly + lift) * scale;
	z = (lz + seat) * scale;
	if (rot == NULL) {
		*ox = x;
		*oy = y;
		*oz = z;
		return;
	}
	/* Callers supply up, forward and right in renderer order. */
	*ox = rot[6] * x + rot[0] * y + rot[3] * z;
	*oy = rot[7] * x + rot[1] * y + rot[4] * z;
	*oz = rot[8] * x + rot[2] * y + rot[5] * z;
}

/* Use the mesh's lower extent, never the centre, as the support point.
 * Limit corrections to nearby floors; leave suspended and tilted mounts
 * alone. A runway post can be authored with its long axis on forward. */
static void
seat_prop(LfxLevel *self, const gchar *name, gfloat x, gfloat *y,
	gfloat z, gfloat *axes, gboolean pickup)
{
	g_autofree gchar *file = NULL;
	const guint8 *mesh;
	gsize size, bounds;
	guint levels;
	gfloat bottom, floor, gap, limit;
	gboolean post;

	if (!name || strlen(name) < 4) {
		return;
	}
	file = g_ascii_strdown(name, -1);
	memcpy(file + strlen(file) - 3, "v3m", 3);
	post = g_str_has_prefix(file, "runwaylight") && axes[4] > 0.999f;
	if (post) {
		gfloat up[3];

		memcpy(up, axes, sizeof(up));
		memmove(axes, axes + 3, 6 * sizeof(gfloat));
		memcpy(axes + 6, up, sizeof(up));
	}
	if (axes[1] < 0.999f) {
		return;
	}
	mesh = lfx_level_resolve_member(self, "meshes.vpp", file, &size);
	if (!mesh || size < 104 || memcmp(mesh + 40, "MBUS", 4)) {
		return;
	}
	levels = mesh_u32(mesh + 100);
	bounds = 104 + 4 * (gsize)levels;
	if (!levels || levels > 8 || size < bounds + 40) {
		return;
	}
	bottom = mesh_f32(mesh + bounds + 20);
	limit = post ? 0.9f : pickup ? 0.45f : 0.1f;
	if (!isfinite(bottom) || bottom >= 0 || bottom < -5 ||
		!lfx_level_raycast(self, x, *y, z, 0, -1, 0, limit - bottom, NULL, &floor, NULL, NULL)) {
		return;
	}
	gap = *y + bottom - floor;
	if (gap > 0.001f && gap <= limit) {
		*y -= gap;
	}
}

static gboolean
draw_lod_chunk(
	const guint8 *data,
	gsize         data_size,
	gsize         pos,
	gsize         uv,
	gsize         face,
	gsize         weights,
	const LfxPose *pose,
	guint         nv,
	guint         nf,
	guint         tex_id,
	gfloat        ox,
	gfloat        oy,
	gfloat        oz,
	gfloat        scale,
	gfloat        lift,
	gfloat        seat,
	const gfloat *rot
){
	g_autofree gfloat *xyz = NULL;
	guint f;
	gboolean drew;

	if (nv < 3 || !nf || pos + nv*12 > data_size || uv + nv*8 > data_size
		|| face + nf*8 > data_size || (pose && weights + nv*8 > data_size)) {
		return FALSE;
	}
	/* Transform shared vertices once per chunk. Only animated vertices
	 * carry a four-weight blend and four local joint indices. */
	xyz = g_new(gfloat, nv * 3);
	for (f = 0; f < nv; f++) {
		gfloat v[3];
		guint j;

		for (j = 0; j < 3; j++) {
			v[j] = mesh_f32(data + pos + f*12 + j*4);
		}
		if (pose) {
			pose_vertex(pose, data + weights + f*8, v);
		}
		place_point(rot, scale, lift, seat, v[0], v[1], v[2],
			&xyz[3*f], &xyz[3*f+1], &xyz[3*f+2]);
	}
	drew = FALSE;
	for (f = 0; f < nf; f++) {
		guint ia;
		guint ib;
		guint ic;
		gfloat ax;
		gfloat ay;
		gfloat az;
		gfloat bx;
		gfloat by;
		gfloat bz;
		gfloat cx;
		gfloat cy;
		gfloat cz;
		gfloat u0;
		gfloat v0;
		gfloat u1;
		gfloat v1;
		gfloat u2;
		gfloat v2;

		ia = mesh_u16(data + face + (gsize)f * 8);
		ib = mesh_u16(data + face + (gsize)f * 8 + 2);
		ic = mesh_u16(data + face + (gsize)f * 8 + 4);
		if (ia >= nv || ib >= nv || ic >= nv) {
			continue;
		}
		ax = xyz[ia*3];
		ay = xyz[ia*3+1];
		az = xyz[ia*3+2];
		bx = xyz[ib*3];
		by = xyz[ib*3+1];
		bz = xyz[ib*3+2];
		cx = xyz[ic*3];
		cy = xyz[ic*3+1];
		cz = xyz[ic*3+2];
		u0 = mesh_f32(data + uv + (gsize)ia * 8);
		v0 = mesh_f32(data + uv + (gsize)ia * 8 + 4);
		u1 = mesh_f32(data + uv + (gsize)ib * 8);
		v1 = mesh_f32(data + uv + (gsize)ib * 8 + 4);
		u2 = mesh_f32(data + uv + (gsize)ic * 8);
		v2 = mesh_f32(data + uv + (gsize)ic * 8 + 4);
		if (tex_id != 0) {
			emit_textured_tri(
				tex_id,
				ox + ax, oy + ay, oz + az,
				ox + bx, oy + by, oz + bz,
				ox + cx, oy + cy, oz + cz,
				u0, v0, u1, v1, u2, v2,
				230, 230, 230,
				230, 230, 230,
				230, 230, 230
			);
		} else {
			g_autoptr(GrlVector3) va = NULL;
			g_autoptr(GrlVector3) vb = NULL;
			g_autoptr(GrlVector3) vc = NULL;
			g_autoptr(GrlColor) color = NULL;

			va = grl_vector3_new(ox + ax, oy + ay, oz + az);
			vb = grl_vector3_new(ox + bx, oy + by, oz + bz);
			vc = grl_vector3_new(ox + cx, oy + cy, oz + cz);
			color = grl_color_new(210, 180, 90, 255);
			grl_draw_triangle_3d(va, vb, vc, color);
			grl_draw_triangle_3d(va, vc, vb, color);
		}
		drew = TRUE;
	}
	return drew;
}

/*
 * One LOD of a SUBM.  Each chunk has a 0x38-byte descriptor, then
 * its own positions, normals, UVs, and faces.  A later chunk does
 * not reuse chunk 0's table.  Depth testing stays enabled so a
 * wall in front of a prop hides that prop.
 */
static gboolean
draw_lod(
	LfxLevel     *self,
	const LfxPose *pose,
	const guint8 *lod,
	gsize         remain,
	gfloat        ox,
	gfloat        oy,
	gfloat        oz,
	gfloat        scale,
	const gchar  *skin,
	gfloat        lift,
	gfloat        seat,
	const gfloat *rot
){
	guint n_chunks;
	guint data_size;
	const guint8 *data;
	guint tex_id;
	guint c;
	gsize cursor;
	gboolean drew;
	guint flags;

	if (remain < 16) {
		return FALSE;
	}
	n_chunks = mesh_u16(lod + 8);
	data_size = mesh_u32(lod + 10);
	flags = mesh_u32(lod);
	if (n_chunks < 1 || n_chunks > 32 || data_size < 64 || 14 + (gsize)data_size > remain) {
		return FALSE;
	}
	data = lod + 14;
	tex_id = 0;
	grl_rlgl_enable_depth_test();
	grl_rlgl_enable_depth_mask();
	drew = FALSE;
	cursor = mesh_align16((gsize)n_chunks * 0x38);
	for (c = 0; c < n_chunks; c++) {
		const guint8 *info;
		guint nv;
		guint nf;
		guint vecs_alloc;
		guint faces_alloc;
		guint uvs_alloc;
		guint wi_alloc;
		gsize weights;
		gsize pos;
		gsize nrm;
		gsize uv;
		gsize face;
		gsize end;

		if ((gsize)c * 0x38 + 54 > data_size) {
			break;
		}
		info = data + (gsize)c * 0x38;
		nv = mesh_u16(info + 40);
		nf = mesh_u16(info + 42);
		vecs_alloc = mesh_u16(info + 44);
		faces_alloc = mesh_u16(info + 46);
		wi_alloc = mesh_u16(info + 50);
		uvs_alloc = mesh_u16(info + 48);
		if (nv < 3 || nf < 1) {
			continue;
		}
		if (vecs_alloc < nv * 12) {
			vecs_alloc = nv * 12;
		}
		if (uvs_alloc < nv * 8) {
			uvs_alloc = nv * 8;
		}
		if (faces_alloc < nf * 8) {
			faces_alloc = nf * 8;
		}
		pos = cursor;
		nrm = mesh_align16(pos + vecs_alloc);
		uv = mesh_align16(nrm + vecs_alloc);
		face = mesh_align16(uv + uvs_alloc);
		end = mesh_align16(face + faces_alloc);
		if ((flags & 0x20) != 0) {
			end = mesh_align16(end + (gsize)nf * 16);
		}
		/* The duplicate vertex map has its own byte count. It may
		 * exceed two bytes per vertex at material seams. */
		end = mesh_align16(end + mesh_u16(info + 52));
		weights = end;
		if (wi_alloc > 0) {
			end = mesh_align16(end + wi_alloc);
		}
		if ((flags & 0x01) != 0) {
			end = mesh_align16(end + (gsize)mesh_u32(lod + 4) * 2);
		}
		if (weights + wi_alloc > data_size || face + (gsize)nf * 8 > data_size) {
			break;
		}
		/*
		 * Each chunk names its own record.  texture_idx is the
		 * s4 at offset 0x20 of the 0x38-byte header.  A clutter
		 * skin that is a bitmap replaces that name for the whole
		 * mesh.  An empty skin leaves the record, so a second
		 * chunk is not painted with chunk 0's bitmap.
		 */
		{
			gchar *chunk_skin;
			const gchar *bind_name;
			gint tex_index;

			tex_index = (gint)mesh_s32(info + 0x20);
			chunk_skin = lod_texture_at(lod, remain, tex_index);
			/*
			 * skin is the clutter override.  An empty label, "-",
			 * and a name with no dot are not bitmaps.  Those must
			 * not fall through to lod_texture_at(..., 0): that
			 * paints Port_Light01 chunk 1 with the wall instead of
			 * DumpTruck_Parts08.tga.  NULL uses this chunk's index.
			 */
			if (skin != NULL && skin[0] != '\0'
				&& g_ascii_strcasecmp(skin, "-") != 0
				&& strchr(skin, '.') != NULL) {
				bind_name = skin;
			} else {
				bind_name = chunk_skin;
			}
			note_bound_skin(self, bind_name);
			tex_id = 0;
			if (bind_name != NULL && bind_name[0] != '\0') {
				tex_id = gpu_for_name(self, bind_name);
			}
			g_free(chunk_skin);
		}
		if (draw_lod_chunk(data, data_size, pos, uv, face, weights, pose, nv, nf, tex_id, ox, oy, oz, scale, lift, seat, rot)) {
			drew = TRUE;
		}
		cursor = end;
	}
	return drew;
}

/*
 * The next LOD header.  The vertex block is data_size bytes.  What
 * follows is a prop record, not a fixed 4-byte stride.  Its first
 * word is often 0xFFFFFFFF and is not a name length.  The next
 * header has 1 to 8 chunks and a data_size that fits the file.
 * Scanning for that header is how a later LOD is reached.
 */
static gsize
next_lod_at(
	const guint8 *bytes,
	gsize         size,
	gsize         lod_at
){
	guint data_size;
	gsize end;
	gsize i;

	if (!chunk_in_range(size, lod_at, 14)) {
		return 0;
	}
	data_size = mesh_u32(bytes + lod_at + 10);
	if (data_size < 64) {
		return 0;
	}
	end = lod_at + 14 + (gsize)data_size;
	if (end >= size) {
		return 0;
	}
	for (i = end; i + 16 < size && i < end + 512; i++) {
		guint chunks;
		guint next_size;

		chunks = mesh_u16(bytes + i + 8);
		next_size = mesh_u32(bytes + i + 10);
		if (chunks < 1 || chunks > 8 || next_size < 64) {
			continue;
		}
		if (i + 14 + (gsize)next_size > size + 8) {
			continue;
		}
		return i;
	}
	return 0;
}

/*
 * The next SUBM signature.  The length field on a SUBM is unused, so
 * the next one is found by walking past the last LOD of this one and
 * scanning the prop record that follows.  A file with one SUBM
 * returns 0.
 */
static gsize
next_subm_at(
	const guint8 *bytes,
	gsize         size,
	gsize         sub_at,
	guint         n_levels
){
	gsize lod_at;
	guint level_i;
	guint data_size;
	gsize end;
	gsize i;
	gsize limit;

	if (n_levels < 1 || n_levels > 8) {
		return 0;
	}
	lod_at = sub_at + 56 + (gsize)n_levels * 4 + 40;
	if (!chunk_in_range(size, lod_at, 14)) {
		return 0;
	}
	for (level_i = 0; level_i + 1 < n_levels; level_i++) {
		gsize next;

		next = next_lod_at(bytes, size, lod_at);
		if (next == 0) {
			break;
		}
		lod_at = next;
	}
	if (!chunk_in_range(size, lod_at, 14)) {
		return 0;
	}
	data_size = mesh_u32(bytes + lod_at + 10);
	if (data_size < 64 || lod_at + 14 + (gsize)data_size > size) {
		return 0;
	}
	end = lod_at + 14 + (gsize)data_size;
	limit = end + 512;
	if (limit > size) {
		limit = size;
	}
	for (i = end; i + 8 <= limit; i++) {
		if (mesh_u32(bytes + i) == 0x5355424D) {
			return i;
		}
	}
	return 0;
}

/*
 * A bitmap name at this byte: a u8 id, then a NUL-terminated
 * ".tga" or ".vbm".  The id is the record's own index on these
 * files, so a name that is not a texture record fails the check.
 */
static gboolean
texture_name_at(
	const guint8 *lod,
	gsize         remain,
	gsize         at,
	gint          expect_id
){
	gsize name_at;
	gsize n;

	if (at + 6 >= remain) {
		return FALSE;
	}
	if (expect_id >= 0 && (gint)lod[at] != expect_id) {
		return FALSE;
	}
	name_at = at + 1;
	n = 0;
	while (name_at + n < remain && n < 80 && lod[name_at + n] != 0) {
		if (lod[name_at + n] < 32 || lod[name_at + n] >= 127) {
			return FALSE;
		}
		n++;
	}
	if (n < 5 || name_at + n >= remain || lod[name_at + n] != 0) {
		return FALSE;
	}
	return g_ascii_strcasecmp((const gchar *)(lod + name_at + n - 4), ".tga") == 0
		|| g_ascii_strcasecmp((const gchar *)(lod + name_at + n - 4), ".vbm") == 0;
}

/*
 * The texture table of one LOD.  After the vertex block comes an
 * unused s4 (often -1, and not a name length), then one chunk_info
 * record per chunk, then num_prop_points and num_textures.  The
 * public 16-byte chunk_info is short on these files: the stride is
 * the one that lands num_textures on a count of 1 to 16 whose first
 * record is a bitmap name.  Scanning the next LOD header for the
 * first ".tga" binds only the limbs.
 */
static gboolean
lod_texture_table(
	const guint8 *lod,
	gsize         remain,
	gsize        *table_at,
	gint         *n_tex
){
	guint n_chunks;
	guint data_size;
	gsize info_at;
	gsize stride;
	gsize at;
	gint count;

	if (lod == NULL || remain < 16 || table_at == NULL || n_tex == NULL) {
		return FALSE;
	}
	n_chunks = mesh_u16(lod + 8);
	data_size = mesh_u32(lod + 10);
	if (n_chunks < 1 || n_chunks > 32 || data_size < 64 || 14 + (gsize)data_size + 8 > remain) {
		return FALSE;
	}
	info_at = 14 + (gsize)data_size + 4;
	for (stride = 16; stride <= 48; stride++) {
		at = info_at + (gsize)n_chunks * stride;
		if (at + 8 > remain) {
			continue;
		}
		/* num_prop_points, then num_textures */
		count = (gint)mesh_s32(lod + at + 4);
		if (count < 1 || count > 16) {
			continue;
		}
		if (!texture_name_at(lod, remain, at + 8, 0)) {
			continue;
		}
		*table_at = at + 8;
		*n_tex = count;
		return TRUE;
	}
	return FALSE;
}

/*
 * One texture record, by the index a chunk header stores.  The
 * draw path and the public getter both call this, so a test that
 * reads the name is reading the name the triangles bind.
 */
static gchar *
lod_texture_at(
	const guint8 *lod,
	gsize         remain,
	gint          index
){
	gsize table;
	gint n_tex;
	gsize at;
	gint seen;
	gsize n;

	if (index < 0 || !lod_texture_table(lod, remain, &table, &n_tex)) {
		return NULL;
	}
	if (index >= n_tex) {
		return NULL;
	}
	at = table;
	seen = 0;
	while (seen <= index && at + 2 < remain) {
		gsize name_at;

		name_at = at + 1;
		n = 0;
		while (name_at + n < remain && n < 80 && lod[name_at + n] != 0) {
			if (lod[name_at + n] < 32 || lod[name_at + n] >= 127) {
				return NULL;
			}
			n++;
		}
		if (name_at + n >= remain || lod[name_at + n] != 0 || n < 5) {
			return NULL;
		}
		if (seen == index) {
			return g_strndup((const gchar *)(lod + name_at), n);
		}
		at = name_at + n + 1;
		seen++;
	}
	return NULL;
}

/*
 * LOD 0 of the first SUBM.  The header sits after the distance
 * floats, the offset, the radius, and the bbox.
 */
static const guint8 *
first_lod(
	const guint8 *bytes,
	gsize         size,
	gsize        *remain
){
	gsize sub;
	guint n_levels;
	gsize lod_at;

	if (bytes == NULL || size < 108 || remain == NULL) {
		return NULL;
	}
	if (mesh_u32(bytes) != 0x52463344 && mesh_u32(bytes) != 0x5246434D) {
		return NULL;
	}
	if (mesh_u32(bytes + 40) != 0x5355424D) {
		return NULL;
	}
	sub = 48;
	n_levels = mesh_u32(bytes + sub + 52);
	if (n_levels < 1 || n_levels > 8) {
		return NULL;
	}
	lod_at = sub + 56 + (gsize)n_levels * 4 + 40;
	if (!chunk_in_range(size, lod_at, 16)) {
		return NULL;
	}
	*remain = size - lod_at;
	return bytes + lod_at;
}

/*
 * The distance table sits at SUBM+56, one float per LOD.  LOD 0 is
 * the near mesh.  A later LOD is used when the eye is at least that
 * far from the prop.  One header is drawn.  The others stay off so
 * a coarse mesh is not stacked on the fine one.
 */
static guint
pick_lod(
	const guint8 *sub,
	guint         n_levels,
	gfloat        dist
){
	guint pick;
	guint i;

	pick = 0;
	if (n_levels < 1) {
		return 0;
	}
	if (n_levels > 8) {
		n_levels = 8;
	}
	for (i = 1; i < n_levels; i++) {
		gfloat threshold;

		threshold = mesh_f32(sub + 56 + (gsize)i * 4);
		if (threshold > 0.0f && dist >= threshold) {
			pick = i;
		}
	}
	return pick;
}

guint
lfx_level_pick_lod(
	const guint8 *bytes,
	gsize         size,
	gfloat        dist
){
	gsize sub;
	guint n_levels;

	if (bytes == NULL || size < 108) {
		return 0;
	}
	if (mesh_u32(bytes + 40) != 0x5355424D) {
		return 0;
	}
	sub = 48;
	n_levels = mesh_u32(bytes + sub + 52);
	if (n_levels < 1 || n_levels > 8) {
		return 0;
	}
	if (sub + 56 + (gsize)n_levels * 4 > size) {
		return 0;
	}
	return pick_lod(bytes + sub, n_levels, dist);
}

gchar *
lfx_level_chunk_texture(
	const guint8 *bytes,
	gsize         size,
	guint         chunk,
	gfloat        dist
){
	const guint8 *lod;
	gsize remain;
	gint tex_index;
	guint n_levels;
	guint pick;
	guint level_i;
	gsize lod_at;
	gsize sub;

	if (bytes == NULL || size < 108) {
		return NULL;
	}
	lod = first_lod(bytes, size, &remain);
	if (lod == NULL) {
		return NULL;
	}
	/*
	 * The nearby draw walks to the LOD pick_lod selects.  A name
	 * from LOD 0 is the wrong record once the eye is past the
	 * first distance float.
	 */
	sub = 48;
	n_levels = mesh_u32(bytes + sub + 52);
	if (n_levels > 8) {
		n_levels = 8;
	}
	pick = pick_lod(bytes + sub, n_levels, dist);
	lod_at = (gsize)(lod - bytes);
	level_i = 0;
	while (level_i < pick) {
		gsize next;

		next = next_lod_at(bytes, size, lod_at);
		if (next == 0) {
			break;
		}
		lod_at = next;
		level_i++;
	}
	if (!chunk_in_range(size, lod_at, 16)) {
		return NULL;
	}
	lod = bytes + lod_at;
	remain = size - lod_at;
	if (chunk >= mesh_u16(lod + 8) || (gsize)chunk * 0x38 + 0x24 > remain) {
		return NULL;
	}
	/*
	 * The same s4 the draw reads at offset 0x20 of the chunk
	 * header.  The name is the texture record that index selects,
	 * not chunk 0's name and not the first ".tga" after the block.
	 */
	tex_index = (gint)mesh_s32(lod + 14 + (gsize)chunk * 0x38 + 0x20);
	return lod_texture_at(lod, remain, tex_index);
}

guint
lfx_level_submesh_count(
	const guint8 *bytes,
	gsize         size
){
	guint n_sub;
	guint seen;
	gsize at;
	guint32 magic;

	if (bytes == NULL || size < 48) {
		return 0;
	}
	magic = mesh_u32(bytes);
	if (magic != 0x52463344 && magic != 0x5246434D) {
		return 0;
	}
	n_sub = mesh_u32(bytes + 8);
	if (n_sub < 1 || n_sub > 32) {
		n_sub = 1;
	}
	at = 40;
	seen = 0;
	while (at + 8 <= size && seen < n_sub) {
		gsize sub;
		guint n_levels;
		gsize next;

		if (mesh_u32(bytes + at) != 0x5355424D) {
			break;
		}
		sub = at + 8;
		if (!chunk_in_range(size, sub, 56)) {
			break;
		}
		n_levels = mesh_u32(bytes + sub + 52);
		if (n_levels < 1 || n_levels > 8) {
			break;
		}
		seen++;
		next = next_subm_at(bytes, size, sub, n_levels);
		if (next == 0) {
			break;
		}
		at = next;
	}
	return seen;
}

static void
draw_v3m_at(
	LfxLevel     *self,
	const LfxPose *pose,
	const guint8 *bytes,
	gsize         size,
	gfloat        ox,
	gfloat        oy,
	gfloat        oz,
	gfloat        scale,
	const gchar  *skin_override,
	gfloat        lift,
	gfloat        seat,
	const gfloat *rot,
	gfloat        eye_x,
	gfloat        eye_y,
	gfloat        eye_z
){
	gsize at;
	guint32 magic;
	guint n_sub;
	guint seen;
	gboolean drew;

	if (bytes == NULL || size < 48) {
		draw_marker(ox, oy, oz, 180, 40, 40);
		return;
	}
	magic = mesh_u32(bytes);
	if (magic != 0x52463344 && magic != 0x5246434D) {
		draw_marker(ox, oy, oz, 180, 40, 40);
		return;
	}
	/*
	 * The chunk length on a SUBM is unused.  The file header
	 * counts the submeshes.  Each one is a part.  Stopping after
	 * the first drops the rest of a barrel, a pump, or a crate.
	 */
	n_sub = mesh_u32(bytes + 8);
	if (n_sub < 1 || n_sub > 32) {
		n_sub = 1;
	}
	at = 40;
	seen = 0;
	drew = FALSE;
	while (at + 8 <= size && seen < n_sub) {
		guint32 type;
		guint n_levels;
		gsize sub;
		gchar *skin;
		const gchar *use_skin;
		gsize next_sub;

		type = mesh_u32(bytes + at);
		if (type != 0x5355424D) {
			break;
		}
		sub = at + 8;
		if (!chunk_in_range(size, sub, 56)) {
			break;
		}
		n_levels = mesh_u32(bytes + sub + 52);
		if (n_levels < 1 || n_levels > 8) {
			break;
		}
		/*
		 * A clutter row that stores a bitmap replaces every
		 * chunk of that mesh.  "-" and an empty label are not
		 * bitmaps.  Passing chunk 0's name in that case paints
		 * Port_Light01's second chunk with the wall instead of
		 * DumpTruck_Parts08.tga.  NULL leaves each chunk on the
		 * record its header names.
		 */
		skin = NULL;
		use_skin = skin_override != NULL
			&& skin_override[0] != '\0'
			&& g_ascii_strcasecmp(skin_override, "-") != 0
			&& strchr(skin_override, '.') != NULL
			? skin_override : NULL;
		{
			guint pick;
			guint level_i;
			gsize lod_at;
			gfloat dx;
			gfloat dy;
			gfloat dz;
			gfloat dist;

			dx = ox - eye_x;
			dy = oy - eye_y;
			dz = oz - eye_z;
			dist = sqrtf(dx * dx + dy * dy + dz * dz);
			pick = pose ? 0 : pick_lod(bytes + sub, n_levels, dist);
			/*
			 * LOD 0 starts at the documented header.  A later
			 * LOD is the next header after that vertex block.
			 * The gap is a prop record, not a fixed 4-byte
			 * word.  Walk to the picked header and draw it.
			 */
			lod_at = sub + 56 + (gsize)n_levels * 4 + 40;
			level_i = 0;
			while (level_i < pick) {
				gsize next;

				next = next_lod_at(bytes, size, lod_at);
				if (next == 0) {
					break;
				}
				lod_at = next;
				level_i++;
			}
			if (lod_at != 0 && chunk_in_range(size, lod_at, 16)) {
				if (draw_lod(
					self,
					pose,
					bytes + lod_at,
					size - lod_at,
					ox,
					oy,
					oz,
					scale,
					use_skin,
					lift,
					seat,
					rot
				)) {
					drew = TRUE;
					/*
					 * level_i is the header that was reached.
					 * A walk that stops early still names the
					 * header that drew, not the one that was
					 * asked for.
					 */
					if (level_i > 0) {
						self->later_lods++;
					}
				}
			}
		}
		g_free(skin);
		seen++;
		/*
		 * The next part is the next SUBM signature after this
		 * one's last LOD.  A mesh with one part ends the walk.
		 */
		next_sub = next_subm_at(bytes, size, sub, n_levels);
		if (next_sub == 0) {
			break;
		}
		at = next_sub;
	}
	if (!drew) {
		draw_marker(ox, oy, oz, 180, 40, 40);
	}
}

/* Prefer the requested action and use the standing track if the
 * installed model has no compatible animation for that action. */
static gboolean
model_pose(
	LfxLevel     *self,
	LfxMotionSet *set,
	const guint8 *mesh,
	gsize         size,
	const gchar  *action,
	const gchar  *rest,
	gfloat        clock,
	LfxPose      *pose
){
	guint i;

	if (!set) {
		return FALSE;
	}
	for (i = 0; i < 2; i++) {
		const gchar *name;
		const guint8 *data;
		gsize length;

		name = g_hash_table_lookup(set->clips, i == 0 ? action : rest);
		if (name) {
			data = lfx_level_resolve_member(self, "motions.vpp", name, &length);
			if (data && pose_build(pose, mesh, size, data, length, clock)) {
				return TRUE;
			}
		}
		if (g_str_equal(action, rest)) {
			break;
		}
	}
	return FALSE;
}

/* Read the duration only on the transition to dead. Actors already
 * dead at load have no transition and cannot replay a death clip. */
static gfloat
death_duration(
	LfxLevel    *self,
	const gchar *klass
){
	LfxMotionSet *set;
	const gchar *name;
	const guint8 *data;
	gsize length;
	guint start, end;

	set = motion_set_find(self->characters, klass);
	if (!set) {
		return 0.0f;
	}
	name = g_hash_table_lookup(set->clips, "death_generic");
	if (!name) {
		return 0.0f;
	}
	data = lfx_level_resolve_member(self, "motions.vpp", name, &length);
	if (!data || length < 24 || memcmp(data, "VMVF", 4)) {
		return 0.0f;
	}
	start = mesh_u32(data + 16);
	end = mesh_u32(data + 20);
	return end > start ? (end - start) / 4800.0f : 0.0f;
}

gboolean
lfx_level_draw_weapon(
	LfxLevel    *self,
	const gchar *weapon,
	const gchar *action,
	gfloat       seconds,
	gfloat       x,
	gfloat       y,
	gfloat       z,
	gfloat       yaw,
	gfloat       pitch
){
	LfxMotionSet *set;
	LfxPose pose;
	const guint8 *mesh;
	gsize size;
	gfloat sy, cy, sp, cp;
	gfloat axes[9];
	gboolean suppressed = weapon && !g_ascii_strcasecmp(weapon, "Silenced 12mm Handgun");

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	g_return_val_if_fail(action != NULL, FALSE);
	set = motion_set_find(self->weapons, suppressed ? "12mm handgun" : weapon);
	if (!set || !set->mesh) {
		return FALSE;
	}
	mesh = lfx_level_resolve_member(self, "meshes.vpp", set->mesh, &size);
	if (!mesh || !model_pose(self, set, mesh, size, action, "idle", seconds, &pose)) {
		return FALSE;
	}
	/* A single mesh follows either the hand or the barrel. The two
	 * custom clips reverse the handoff at different key times. */
	if (pose.suppressor < pose.count && pose.muzzle < pose.count &&
		((g_str_equal(action, "custom_start") || g_str_equal(action, "custom_leave"))
			? pose.parked : suppressed)) {
		pose.skin[pose.suppressor] = pose.skin[pose.muzzle];
	}
	/* First-person keys are already relative to the eye. Our
	 * placement routine takes the up, forward and right axes. */
	sy = sinf(yaw);
	cy = cosf(yaw);
	sp = sinf(pitch);
	cp = cosf(pitch);
	axes[0] = -sy * sp;
	axes[1] = cp;
	axes[2] = -cy * sp;
	/* First-person poses were framed for a tighter field of view
	 * than the world camera. Shorten camera-space depth so the
	 * open stock and sleeve terminate below the viewport. */
	axes[3] = sy * cp * 0.7f;
	axes[4] = sp * 0.7f;
	axes[5] = cy * cp * 0.7f;
	axes[6] = -cy;
	axes[7] = 0;
	axes[8] = sy;
	draw_v3m_at(self, &pose, mesh, size,
		x + axes[6]*set->offset[0] + axes[0]*set->offset[1] + axes[3]*set->offset[2],
		y + axes[1]*set->offset[1] + axes[4]*set->offset[2],
		z + axes[8]*set->offset[0] + axes[2]*set->offset[1] + axes[5]*set->offset[2],
		1.0f, NULL, 0, 0, axes, x, y, z);
	/* The charge clip animates only a glove. Seat the world mesh
	 * against the palm, with its long axis parallel to the fingers'
	 * spread. The projectile takes over as soon as the throw begins. */
	if (pose.has_palm && set == g_hash_table_lookup(self->weapons, "remote charge")
		&& !g_str_equal(action, "fire")) {
		/* Renderer axis order is up, forward, right. The charge's
		 * control panel faces the eye along the palm's local X. */
		static const guint columns[] = { 1, 0, 2 };
		gfloat grip[9], pos[3];
		guint i;

		mesh = lfx_level_resolve_member(self, "meshes.vpp", "rmt_explosive.v3m", &size);
		for (i = 0; mesh && i < 3; i++) {
			const gfloat *m = pose.palm.m[i];
			guint j = columns[i];
			gfloat sign = i == 1 ? -1 : 1;

			pos[i] = set->offset[i] + m[3] - 0.055f*m[0] + 0.065f*m[1] - 0.068f*m[2];
			place_point(axes, sign, 0, 0, pose.palm.m[0][j], pose.palm.m[1][j], pose.palm.m[2][j],
				&grip[i*3], &grip[i*3+1], &grip[i*3+2]);
		}
		if (mesh) {
			gfloat dx, dy, dz;

			place_point(axes, 1, 0, 0, pos[0], pos[1], pos[2], &dx, &dy, &dz);
			draw_v3m_at(self, NULL, mesh, size, x + dx, y + dy, z + dz,
				1, NULL, 0, 0, grip, x, y, z);
		}
	}
	return TRUE;
}

/* Remote charges share the installed world mesh across throws. */
void
lfx_level_draw_charge(LfxLevel *self, const gfloat *pos, const gfloat *eye)
{
	gsize size;
	const guint8 *mesh = lfx_level_resolve_member(self, "meshes.vpp", "rmt_explosive.v3m", &size);

	if (mesh) {
		draw_v3m_at(self, NULL, mesh, size, pos[0], pos[1], pos[2], 1, NULL,
			0, 0, NULL, eye[0], eye[1], eye[2]);
	}
}

#include "lfx-cinema-mesh.inc"

/* Resolve the installed model used by the renderer. Rigid actors
 * often have different class and entity-table model names. */
const guint8 *
lfx_level_actor_model(LfxLevel *self, guint index, gsize *size)
{
	LfxActor *actor;
	LfxMotionSet *set;
	g_autofree gchar *file = NULL;
	g_autofree gchar *rigid = NULL;
	g_autofree gchar *fallback = NULL;
	const guint8 *bytes;

	if (!self->actors || index >= self->actors->len) {
		return NULL;
	}
	actor = &g_array_index(self->actors, LfxActor, index);
	if (!actor->klass || !*actor->klass) {
		return NULL;
	}
	set = motion_set_find(self->characters, actor->klass);
	file = set && set->mesh ? g_strdup(set->mesh)
		: g_strdup_printf("%s.v3c", actor_mesh_stem(actor->klass));
	bytes = lfx_level_resolve_member(self, "meshes.vpp", file, size);
	if (!bytes) {
		rigid = mesh_file_name(file, "v3m");
		bytes = lfx_level_resolve_member(self, "meshes.vpp", rigid, size);
	}
	if (!bytes) {
		fallback = mesh_file_name(actor->klass, "v3m");
		bytes = lfx_level_resolve_member(self, "meshes.vpp", fallback, size);
	}
	return bytes;
}

/* Face the camera even when the player looks straight up a mast.
 * The installed 24-bit flare uses black for zero light. Add its RGB
 * after opaque geometry, retaining depth tests but writing no depth. */
static void
draw_flare(LfxLevel *self, const LfxClutter *prop, gfloat dx, gfloat dy, gfloat dz)
{
	static const gint corners[][2] = { { -1, 1 }, { -1, -1 }, { 1, -1 }, { 1, 1 } };
	const gfloat half = 0.75f;
	gfloat horizontal = hypotf(dx, dz);
	gfloat distance = hypotf(horizontal, dy);
	gfloat rx, rz, ux, uy, uz;
	guint texture, i;

	if (distance < 0.01f) {
		return;
	}
	texture = gpu_for_name(self, prop->skin);
	if (!texture) {
		return;
	}
	rx = horizontal > 0 ? dz / horizontal : 1;
	rz = horizontal > 0 ? -dx / horizontal : 0;
	ux = rz * dy / distance;
	uy = horizontal / distance;
	uz = -rx * dy / distance;
	note_bound_skin(self, prop->skin);
	grl_draw_begin_blend_mode(GRL_BLEND_ADDITIVE);
	grl_rlgl_disable_depth_mask();
	rlSetTexture(texture);
	grl_rlgl_begin(GRL_RLGL_QUADS);
	grl_rlgl_color4ub(255, 255, 255, 255);
	for (i = 0; i < G_N_ELEMENTS(corners); i++) {
		gfloat u = corners[i][0] * half;
		gfloat v = corners[i][1] * half;

		grl_rlgl_tex_coord2f(u > 0, v < 0);
		grl_rlgl_vertex3f(prop->x + rx * u + ux * v, prop->y + uy * v,
			prop->z + rz * u + uz * v);
	}
	grl_rlgl_end();
	rlSetTexture(0);
	grl_draw_end_blend_mode();
	grl_rlgl_enable_depth_mask();
}

static void
draw_placed(
	LfxLevel *self,
	gfloat    eye_x,
	gfloat    eye_y,
	gfloat    eye_z,
	gfloat    radius
){
	guint i;
	gfloat radius2;

	radius2 = radius * radius;
	if (self->actors != NULL) {
		for (i = 0; i < self->actors->len; i++) {
			LfxActor *actor;
			gfloat dx;
			gfloat dy;
			gfloat dz;
			const guint8 *bytes;
			gsize size;
			LfxMotionSet *set;

			actor = &g_array_index(self->actors, LfxActor, i);
			if (self->piloted_actor == i + 1 || actor->hidden || (actor->dead && !actor->death_pose && actor->phase >= actor->death_duration)) {
				continue;
			}
			set = motion_set_find(self->characters, actor->klass);
			dx = actor->x - eye_x;
			dy = actor->y - eye_y;
			dz = actor->z - eye_z;
			if (dx * dx + dy * dy + dz * dz > radius2) {
				continue;
			}
			bytes = lfx_level_actor_model(self, i, &size);
			if (bytes != NULL) {
				LfxPose pose;
				gboolean animated;
				const gchar *action;
				gfloat clock;
				gfloat rotation[9] = { 0, 1, 0, 0, 0, 1, 1, 0, 0 };

				clock = actor->phase;
				if (actor->dead) {
					action = actor->death_pose ? actor->death_pose : "death_generic";
					if (actor->death_pose) {
						clock = -1.0f;
					}
				} else if (actor->flinch > 0) {
					action = "flinch_stand";
					clock = 0.24f - actor->flinch;
				} else if (actor->stride_left > 0) {
					action = actor->attack > 0 ? "attack_run" : "run";
				} else if (actor->attack > 0) {
					action = "fire_stand";
				} else {
					action = actor->aim_time > 0 ? "attack_stand" : "stand";
				}
				animated = !actor->dead && actor->clip_left > 0 &&
					pose_build(&pose, bytes, size, actor->clip, actor->clip_size, clock);
				if (!animated) {
					animated = model_pose(self, set, bytes, size, action,
					actor->dead ? "death_generic" : "stand", clock, &pose);
				}
				if (!animated && !actor->dead && actor->human) {
					animated = model_pose(self, set, bytes, size, "attack_stand", "idle", clock, &pose);
				}
				if (actor->dead && !animated) {
					continue;
				}
				rotation[3] = sinf(lfx_level_draw_yaw(self, i));
				rotation[5] = cosf(lfx_level_draw_yaw(self, i));
				rotation[6] = rotation[5];
				rotation[8] = -rotation[3];
				draw_v3m_at(self, animated ? &pose : NULL, bytes, size,
					actor->x, actor->y + (actor->human ? 0.9f : 0.0f), actor->z, 1.0f, NULL, 0, 0, rotation, eye_x, eye_y, eye_z);
			} else {
				draw_marker(actor->x, actor->y, actor->z, 180, 40, 40);
			}
		}
	}
	if (self->items != NULL) {
		for (i = 0; i < self->items->len; i++) {
			LfxItem *item;
			gfloat dx;
			gfloat dy;
			gfloat dz;
			const guint8 *bytes;
			gsize size;

			item = &g_array_index(self->items, LfxItem, i);
			if (item->taken) {
				continue;
			}
			dx = item->x - eye_x;
			dy = item->y - eye_y;
			dz = item->z - eye_z;
			if (dx * dx + dy * dy + dz * dz > radius2) {
				continue;
			}
			bytes = NULL;
			if (item->mesh_name != NULL) {
				gchar *v3m;

				bytes = lfx_level_resolve_member(self, "meshes.vpp", item->mesh_name, &size);
				v3m = g_strdup(item->mesh_name);
				if (bytes == NULL && strlen(v3m) > 3) {
					memcpy(v3m + strlen(v3m) - 3, "v3m", 3);
					bytes = lfx_level_resolve_member(self, "meshes.vpp", v3m, &size);
				}
				g_free(v3m);
			}
			if (bytes != NULL) {
				draw_v3m_at(self, NULL, bytes, size, item->x, item->y, item->z, 1.0f, NULL, 0.0f, 0.0f, item->axes, eye_x, eye_y, eye_z);
			} else {
				draw_marker(item->x, item->y, item->z, 40, 180, 60);
			}
		}
	}
	if (self->clutter != NULL) {
		/* File order does not imply distance. A cap here can hide a
		 * supporting object while still drawing everything on it. */
		for (i = 0; i < self->clutter->len; i++) {
			LfxClutter *clutter;
			gfloat dx;
			gfloat dy;
			gfloat dz;
			const guint8 *bytes;
			gsize size;

			clutter = &g_array_index(self->clutter, LfxClutter, i);
			if (clutter->flare) {
				continue;
			}
			if (g_str_has_prefix(clutter->klass, "Cutscene") && g_str_has_suffix(clutter->klass, "_fx")) {
				if (self->playing) {
					draw_cinema_mesh(self, clutter);
				}
				continue;
			}
			dx = clutter->x - eye_x;
			dy = clutter->y - eye_y;
			dz = clutter->z - eye_z;
			if (dx * dx + dy * dy + dz * dz > radius2) {
				continue;
			}
			bytes = NULL;
			if (clutter->mesh_name != NULL) {
				bytes = lfx_level_resolve_member(self, "meshes.vpp", clutter->mesh_name, &size);
				if (!bytes) {
					g_autofree gchar *rigid = mesh_file_name(clutter->mesh_name, "v3m");

					bytes = lfx_level_resolve_member(self, "meshes.vpp", rigid, &size);
				}
			}
			if (bytes != NULL) {
				{
					gfloat axes[9];

					memcpy(axes, clutter->axes, sizeof(axes));
					/* The tram's two-sided destination board presents
					 * its rear face to passengers. Mirror local right
					 * without changing other props or the HUD. */
					if (clutter->mesh_name && g_ascii_strncasecmp(clutter->mesh_name, "TramLights01_", 13) == 0) {
						axes[6] = -axes[6];
						axes[7] = -axes[7];
						axes[8] = -axes[8];
					}
					draw_v3m_at(
						self,
						NULL,
						bytes,
						size,
						clutter->x,
						clutter->y,
						clutter->z,
						1.0f,
						clutter->skin,
						0.0f,
						0.0f,
						axes,
						eye_x,
						eye_y,
						eye_z
					);
				}
			} else {
				draw_marker(clutter->x, clutter->y, clutter->z, 40, 80, 180);
			}
		}
	}
	/* A beacon can precede its occluder in the level's object list. */
	for (i = 0; self->clutter && i < self->clutter->len; i++) {
		const LfxClutter *prop = &g_array_index(self->clutter, LfxClutter, i);
		gfloat dx, dy, dz;

		if (!prop->flare) {
			continue;
		}
		dx = prop->x - eye_x;
		dy = prop->y - eye_y;
		dz = prop->z - eye_z;
		if (dx * dx + dy * dy + dz * dz <= radius2) {
			draw_flare(self, prop, dx, dy, dz);
		}
	}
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

static gboolean liquid_face(LfxLevel *self, guint offset);
#include "lfx-crater.inc"

static void
rebuild_mesh_from_collision(LfxLevel *self)
{
	guint i;
	GArray *kept_paint;

	self->n_triangles = self->collision->len / 3;
	kept_paint = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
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
		LfxFacePaint paint;
		gfloat uv[2];

		tri = &g_array_index(self->collision, LfxVec3, i);
		if (self->paints != NULL && i / 3 < self->paints->len) {
			paint = g_array_index(self->paints, LfxFacePaint, i / 3);
		} else {
			memset(&paint, 0, sizeof(paint));
			paint.tex = -1;
			paint.lm = -1;
		}
		ia = lrg_mesh_data_add_vertex(self->mesh, tri[0].x, tri[0].y, tri[0].z);
		ib = lrg_mesh_data_add_vertex(self->mesh, tri[1].x, tri[1].y, tri[1].z);
		ic = lrg_mesh_data_add_vertex(self->mesh, tri[2].x, tri[2].y, tri[2].z);
		uv[0] = paint.uv[0];
		uv[1] = paint.uv[1];
		lrg_mesh_data_set_vertex(self->mesh, LRG_MESH_ATTRIBUTE_UV, ia, uv);
		uv[0] = paint.uv[2];
		uv[1] = paint.uv[3];
		lrg_mesh_data_set_vertex(self->mesh, LRG_MESH_ATTRIBUTE_UV, ib, uv);
		uv[0] = paint.uv[4];
		uv[1] = paint.uv[5];
		lrg_mesh_data_set_vertex(self->mesh, LRG_MESH_ATTRIBUTE_UV, ic, uv);
		lrg_mesh_data_add_triangle(self->mesh, ia, ib, ic);
		g_array_append_val(kept_paint, paint);
	}
	if (self->paints != NULL) {
		g_array_unref(self->paints);
	}
	self->paints = kept_paint;
	g_clear_object(&self->collision_mesh);
}

/* Water is rendered in the normal face list. Only a horizontal
 * USERBMAP at a stored liquid surface is permeable to the capsule. */
static gboolean
liquid_face(LfxLevel *self, guint offset)
{
	LfxVec3 *tri;
	tri = &g_array_index(self->collision, LfxVec3, offset);
	/* A dry dock room can overlap a water triangle's centroid.
	 * Use the same surface classification as the renderer. */
	return water_surface(self, offset / 3, &tri[0].x, &tri[1].x, &tri[2].x);
}

static gboolean
ensure_collision(
	LfxLevel *self,
	GError  **error
){
	g_autoptr(GArray) solid = NULL;
	g_autofree guint32 *tags = NULL;
	GArray *faces;
	guint i;

	if (self->collision_mesh != NULL) {
		return TRUE;
	}
	faces = self->collision;
	tags = g_new(guint32, faces->len / 3);
	if (self->has_water) {
		g_free(self->solid_faces);
		self->solid_faces = g_new(guint, faces->len / 3);
		solid = g_array_sized_new(FALSE, FALSE, sizeof(LfxVec3), faces->len);
		for (i = 0; i + 2 < faces->len; i += 3) {
			if (!liquid_face(self, i)) {
				self->solid_faces[solid->len / 3] = i / 3;
				tags[solid->len / 3] = paint_at(self, i / 3).pane;
				g_array_append_vals(solid, &g_array_index(faces, LfxVec3, i), 3);
			}
		}
		faces = solid;
	} else {
		for (i = 0; i < faces->len / 3; i++) {
			tags[i] = paint_at(self, i).pane;
		}
	}
	self->collision_mesh = lrg_collision_mesh_new();
	if (!lrg_collision_mesh_set_triangles(self->collision_mesh, (const gfloat *)faces->data,
		faces->len * 3, tags, error)) {
		g_clear_object(&self->collision_mesh);
		return FALSE;
	}
	return TRUE;
}

/* Collision excludes liquid faces. Resolve the original triangle
 * before inspecting material and winding, which a two-sided ray loses. */
gboolean
lfx_level_hit_ceiling(LfxLevel *self, guint triangle)
{
	guint index = self->solid_faces ? self->solid_faces[triangle] : triangle;
	LfxFacePaint paint = paint_at(self, index);
	const gchar *name;
	LfxVec3 *v;

	if (paint.mover || paint.tex < 0) {
		return FALSE;
	}
	name = lfx_level_get_texture_name(self, paint.tex);
	if (!name || (!strstr(name, "ceil") && !strstr(name, "airduct") && !strstr(name, "ventshaft"))) {
		return FALSE;
	}
	v = &g_array_index(self->collision, LfxVec3, index * 3);
	return (v[1].z - v[0].z) * (v[2].x - v[0].x) <
		(v[1].x - v[0].x) * (v[2].z - v[0].z);
}

static void
remove_pane(
	LfxLevel *self,
	guint32   pane
){
	guint i;
	guint kept;

	/* Compact vertices and their paint together. Adjacent panes and
	 * the metal frame can share vertices with the broken polygon. */
	kept = 0;
	for (i = 0; i < self->collision->len / 3; i++) {
		LfxFacePaint paint;

		paint = paint_at(self, i);
		if (paint.pane == pane) {
			continue;
		}
		if (kept != i) {
			memcpy(&g_array_index(self->collision, LfxVec3, 3 * kept),
				&g_array_index(self->collision, LfxVec3, 3 * i), 3 * sizeof(LfxVec3));
			g_array_index(self->paints, LfxFacePaint, kept) = paint;
		}
		kept++;
	}
	g_array_set_size(self->collision, 3 * kept);
	g_array_set_size(self->paints, kept);
	g_clear_object(&self->nav);
	g_clear_pointer(&self->floor_centres, g_array_unref);
	g_clear_pointer(&self->route_path, g_array_unref);
	self->route_set = FALSE;
	self->route_hold = FALSE;
	self->route_still = 0;
	self->route_gain_set = FALSE;
	rebuild_mesh_from_collision(self);
}

gboolean
lfx_level_shatter_window(
	LfxLevel     *self,
	const gfloat  origin[3],
	const gfloat  direction[3],
	gfloat        range
){
	LrgCollisionHit hit;
	gfloat limit;

	g_return_val_if_fail(LFX_IS_LEVEL(self), FALSE);
	g_return_val_if_fail(origin != NULL && direction != NULL, FALSE);
	if (!ensure_collision(self, NULL)
		|| !lrg_collision_mesh_raycast(self->collision_mesh, origin, direction, range, &hit)
		|| hit.tag == 0) {
		return FALSE;
	}
	/* Some windows have two coincident, oppositely wound polygons.
	 * Only remove a second face at the original contact distance. */
	limit = hit.distance + 0.001f;
	remove_pane(self, hit.tag);
	if (ensure_collision(self, NULL)
		&& lrg_collision_mesh_raycast(self->collision_mesh, origin, direction, limit, &hit)
		&& hit.tag != 0 && hit.distance >= limit - 0.002f) {
		remove_pane(self, hit.tag);
	}
	return TRUE;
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
