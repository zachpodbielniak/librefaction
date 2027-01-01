/*
 * lfx-level.h - a playable slice of one level
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The slice is the compiled static geometry and the player start.
 * Faces become triangles.  A face whose texture index is negative is a
 * portal and is kept out of the visible mesh.  Collision uses the same
 * solid triangles.
 *
 * Coordinates stay in the file's frame: X right, Y up, Z forward, in
 * metres.  That matches libregnum.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_LEVEL_H
#define LFX_LEVEL_H

#include <glib-object.h>
#include <libregnum.h>

G_BEGIN_DECLS

/*
 * Single-player traversal order. L4S3 leads through L4S5 to L4S4.  Training is not
 * in this list.  L20 is the bonus mission after the credits.
 */
#define LFX_CAMPAIGN_LEVELS \
	"L1S1.rfl", "L1S2.rfl", "L1S3.rfl", \
	"L2S1.rfl", "L2S2a.rfl", "L2S3.rfl", \
	"L3S1.rfl", "L3S2.rfl", "L3S3.rfl", "L3S4.rfl", \
	"L4S1a.rfl", "L4S1b.rfl", "L4S2.rfl", "L4S3.rfl", "L4S5.rfl", "L4S4.rfl", \
	"L5S1.rfl", "L5S2.rfl", "L5S3.rfl", "L5S4.rfl", \
	"L6S1.rfl", "L6S2.rfl", "L6S3.rfl", \
	"L7S1.rfl", "L7S2.rfl", "L7S3.rfl", "L7S4.rfl", \
	"L8S1.rfl", "L8S2.rfl", "L8S3.rfl", "L8S4.rfl", \
	"L9S1.rfl", "L9S2.rfl", "L9S3.rfl", "L9S4.rfl", \
	"L10S1.rfl", "L10S2.rfl", "L10S3.rfl", "L10S4.rfl", \
	"L11S1.rfl", "L11S2.rfl", "L11S3.rfl", \
	"L12S1.rfl", "L12S2.rfl", \
	"L13S1.rfl", "L13S3.rfl", \
	"L14S1.rfl", "L14S2.rfl", "L14S3.rfl", \
	"L15S1.rfl", "L15S2.rfl", "L15S4.rfl", \
	"L17S1.rfl", "L17S2.rfl", "L17S3.rfl", "L17S4.rfl", \
	"L18S1.rfl", "L18S2.rfl", "L18S3.rfl", \
	"L19S1.rfl", "L19S2A.rfl", "L19S2B.rfl", "L19S3.rfl", \
	"L20S1.rfl", "L20S2.rfl", "L20S3.rfl"

#define LFX_TRAINING_LEVELS "train01.rfl", "train02.rfl"

#define LFX_TYPE_LEVEL (lfx_level_get_type())

G_DECLARE_FINAL_TYPE(LfxLevel, lfx_level, LFX, LEVEL, GObject)

/**
 * lfx_level_load:
 * @bytes: (array length=length): a level file
 * @length: byte length of @bytes
 * @error: (nullable): return location for a #GError
 *
 * Reads version 0xB4 static geometry.  Other versions fail with
 * %LFX_ERROR_UNSUPPORTED.
 *
 * Returns: (transfer full) (nullable): the level
 */
LfxLevel *
lfx_level_load(
	const guint8 *bytes,
	gsize         length,
	GError      **error
);

/**
 * lfx_level_load_named:
 * @install: an #LfxInstall
 * @name: a level file name, for example `L1S1.rfl`
 * @error: (nullable): return location for a #GError
 *
 * Searches `levels1.vpp`, `levels2.vpp`, `levels3.vpp` and
 * `levelsm.vpp` for @name.
 *
 * Returns: (transfer full) (nullable): the level
 */
LfxLevel *
lfx_level_load_named(
	LfxInstall  *install,
	const gchar *name,
	GError     **error
);

/**
 * lfx_level_get_name:
 * @self: an #LfxLevel
 *
 * Returns: (transfer none): the name stored in the file header
 */
const gchar *
lfx_level_get_name(LfxLevel *self);

/**
 * lfx_level_get_file_name:
 * @self: an #LfxLevel
 *
 * The pack member name, such as `L1S1.rfl`.  #lfx_level_get_name is
 * the display title stored in the file.
 *
 * Returns: (transfer none): the file name
 */
const gchar *
lfx_level_get_file_name(LfxLevel *self);

/**
 * lfx_level_set_file_name:
 * @self: an #LfxLevel
 * @name: the pack member, such as `L1S1.rfl`
 *
 * A level loaded from a pack already has this.  A fixture sets it so
 * the campaign order can name the next file.
 */
void
lfx_level_set_file_name(
	LfxLevel    *self,
	const gchar *name
);

/**
 * lfx_level_from_install:
 * @self: an #LfxLevel
 *
 * Returns: %TRUE when this level was loaded from an install pack.
 *   A synthetic room that borrows a campaign file name is not.
 */
gboolean
lfx_level_from_install(LfxLevel *self);

/**
 * lfx_level_liquid_surface:
 * @self: a level
 * @x: world X
 * @y: world Y
 * @z: world Z
 * @surface: (out) (optional): height of the liquid surface
 *
 * Returns: %TRUE if the point lies below a liquid room's surface
 */
gboolean
lfx_level_liquid_surface(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat   *surface
);

/**
 * lfx_level_climb_axis:
 * @self: an #LfxLevel
 * @x: body centre X
 * @y: body centre Y
 * @z: body centre Z
 * @dx: (out) (optional): climb direction X
 * @dy: (out) (optional): climb direction Y
 * @dz: (out) (optional): climb direction Z
 *
 * Returns: %TRUE if the point is in a climbing region
 */
gboolean
lfx_level_climb_axis(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat   *dx,
	gfloat   *dy,
	gfloat   *dz
);

/**
 * lfx_level_install_root:
 * @self: an #LfxLevel
 *
 * The install directory bound by #lfx_level_bind_install.  A level
 * that was not loaded from a pack has none.
 *
 * Returns: (transfer none) (nullable): the install directory
 */
const gchar *
lfx_level_install_root(LfxLevel *self);

/**
 * lfx_level_set_hardness:
 * @self: an #LfxLevel
 * @hardness: 0 cuts, 100 does not
 *
 * Geo-Mod reads this.  A fixture wall that must stay solid sets 100.
 * A loaded campaign level stays at the default, which cuts.
 */
void
lfx_level_set_hardness(
	LfxLevel *self,
	gfloat    hardness
);

/**
 * lfx_level_get_hardness:
 * @self: an #LfxLevel
 *
 * Returns: 0 when a blast may cut this solid, 100 when it may not
 */
gfloat
lfx_level_get_hardness(LfxLevel *self);

/**
 * lfx_level_get_player_start:
 * @self: an #LfxLevel
 * @x: (out): start X
 * @y: (out): start Y
 * @z: (out): start Z
 */
void
lfx_level_get_player_start(
	LfxLevel *self,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
);

/**
 * lfx_level_get_player_facing:
 * @self: an #LfxLevel
 * @x: (out): facing X
 * @y: (out): facing Y
 * @z: (out): facing Z
 *
 * The first column of the player-start orientation.  A zero vector
 * means the file did not store a facing.
 */
void
lfx_level_get_player_facing(
	LfxLevel *self,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
);

/**
 * lfx_level_get_n_entities:
 * @self: an #LfxLevel
 *
 * Returns: placed characters and vehicles
 */
guint
lfx_level_get_n_entities(LfxLevel *self);

/**
 * lfx_level_get_n_hostiles:
 * @self: an #LfxLevel
 *
 * Returns: placed characters the loader stored with a life value
 */
/**
 * lfx_level_add_hostile:
 * @self: an #LfxLevel
 * @x: world X
 * @y: world Y
 * @z: world Z
 * @life: starting hit points
 *
 * Stores one fightable character.  The campaign loader calls the same
 * store when it reads an entity.  Tests use this so a shot changes a
 * record the level holds.
 *
 * Returns: the index of the new character
 */
guint
lfx_level_add_hostile(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    life
);

guint
lfx_level_get_n_hostiles(LfxLevel *self);

/**
 * lfx_level_hostile_life:
 * @self: an #LfxLevel
 * @index: a hostile from #lfx_level_get_n_hostiles
 *
 * Returns: that character's remaining life, or 0 when the index is
 *   out of range or the character is dead
 */
void
lfx_level_place_hostile(
	LfxLevel *self,
	guint     index,
	gfloat    x,
	gfloat    y,
	gfloat    z
);

/**
 * lfx_level_hostile_position:
 * @self: an #LfxLevel
 * @index: a hostile from #lfx_level_get_n_hostiles
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 *
 * The position the loader stored for that character.
 */
void
lfx_level_hostile_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
);

/**
 * lfx_level_entity_class:
 * @self: an #LfxLevel
 * @index: an entity from #lfx_level_get_n_hostiles
 *
 * The class name the install stored for that entity.  A planted
 * hostile has no class.
 *
 * Returns: (transfer none) (nullable): the class name
 */
const gchar *
lfx_level_entity_class(
	LfxLevel *self,
	guint     index
);

gfloat
lfx_level_hostile_life(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_hostile_uid:
 * @self: an #LfxLevel
 * @index: a hostile from #lfx_level_get_n_hostiles
 *
 * The entity uid the loader stored.  A When_Dead event's first link
 * names this uid.  A planted hostile has uid -1.
 *
 * Returns: that uid, or -1
 */
gint
lfx_level_hostile_uid(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_damage_hostile:
 * @self: an #LfxLevel
 * @index: a hostile from #lfx_level_get_n_hostiles
 * @amount: hit points to subtract
 *
 * Returns: the life left after the hit
 */
gfloat
lfx_level_damage_hostile(
	LfxLevel *self,
	guint     index,
	gfloat    amount
);

/**
 * lfx_level_nearest_hostile:
 * @self: an #LfxLevel
 * @x: eye X
 * @y: eye Y
 * @z: eye Z
 * @dx: look X
 * @dy: look Y
 * @dz: look Z
 * @max_distance: longest accepted hit
 * @index: (out) (optional): the hostile that was hit
 *
 * A living character whose position lies near the ray.
 *
 * Returns: %TRUE when a stored character was hit
 */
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
);

/**
 * lfx_level_sight_clear:
 * @self: an #LfxLevel
 * @x0: start X
 * @y0: start Y
 * @z0: start Z
 * @x1: end X
 * @y1: end Y
 * @z1: end Z
 *
 * A solid triangle between the two points blocks the line.  An empty
 * level is clear.  The session tick uses this for hostile shots.
 *
 * Returns: %TRUE when nothing solid lies on the segment
 */
gboolean
lfx_level_sight_clear(
	LfxLevel *self,
	gfloat    x0,
	gfloat    y0,
	gfloat    z0,
	gfloat    x1,
	gfloat    y1,
	gfloat    z1
);

/**
 * lfx_level_step_hostiles:
 * @self: an #LfxLevel
 * @px: player feet X
 * @py: player feet Y
 * @pz: player feet Z
 * @dt: seconds for this step
 * @damage: (out) (optional): hit points a hostile dealt this step
 *
 * Living hostiles walk toward the player.  A clear line walks
 * straight.  A solid between them asks the baked nav mesh for a
 * route around the wall, then walks that corner.  One inside melee
 * range deals 15 hit points a second.  One with a clear line of
 * sight inside 40 m deals 8 hit points a second.  A wall still
 * blocks the shot.  Friendly records do not move or hit.
 *
 * Returns: %TRUE when a hostile hit the player this step
 */
gboolean
lfx_level_step_hostiles(
	LfxLevel *self,
	gfloat    px,
	gfloat    py,
	gfloat    pz,
	gfloat    dt,
	gfloat   *damage
);

/**
 * lfx_level_get_n_triggers:
 * @self: an #LfxLevel
 *
 * Returns: placed triggers, including disabled ones
 */
guint
lfx_level_get_n_triggers(LfxLevel *self);

/**
 * lfx_level_get_n_events:
 * @self: an #LfxLevel
 *
 * Returns: placed events
 */
guint
lfx_level_get_n_events(LfxLevel *self);

/**
 * lfx_level_get_n_items:
 * @self: an #LfxLevel
 *
 * Returns: placed pickups
 */
guint
lfx_level_get_n_items(LfxLevel *self);

/**
 * lfx_level_add_item:
 * @self: an #LfxLevel
 * @kind: class name the install stores, such as `Medical Kit`
 * @x: world X
 * @y: world Y
 * @z: world Z
 * @count: rounds, or hit points for a kit
 *
 * Stores one pickup.  The level loader calls the same store for each
 * item it reads.
 *
 * Returns: the index of the new pickup
 */
guint
lfx_level_add_item(
	LfxLevel    *self,
	const gchar *kind,
	gfloat       x,
	gfloat       y,
	gfloat       z,
	gint         count
);

/**
 * lfx_level_item_at:
 * @self: an #LfxLevel
 * @x: world X
 * @y: world Y
 * @z: world Z
 * @radius: metres
 * @index: (out) (optional): the pickup that contains the point
 *
 * Taken pickups and pickups behind solid geometry are excluded.
 *
 * Returns: %TRUE when an untaken pickup is inside the radius
 */
gboolean
lfx_level_item_at(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius,
	guint    *index
);

/**
 * lfx_level_item_weapon:
 * @self: a level
 * @index: pickup index
 *
 * Returns: (transfer none) (nullable): weapon granted by this pickup
 */
const gchar *
lfx_level_item_weapon(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_item_kind:
 * @self: an #LfxLevel
 * @index: a pickup from #lfx_level_item_at
 *
 * Returns: (transfer none) (nullable): the class name
 */
const gchar *
lfx_level_item_kind(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_item_mesh:
 * @self: an #LfxLevel
 * @index: a pickup index
 *
 * The model file `items.tbl` names for that class, after
 * #lfx_level_bind_install.  The bytes stay in `meshes.vpp`.
 *
 * Returns: (transfer none) (nullable): the model file name
 */
const gchar *
lfx_level_item_mesh(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_item_position:
 * @self: an #LfxLevel
 * @index: a pickup index
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 *
 * A taken pickup still reports the position it was placed at.
 */
void
lfx_level_item_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
);

/**
 * lfx_level_item_count:
 * @self: an #LfxLevel
 * @index: a pickup index
 *
 * Returns: the count stored with that pickup
 */
gint
lfx_level_item_count(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_take_item:
 * @self: an #LfxLevel
 * @index: a pickup index
 *
 * Marks the pickup taken so a second step does not grant it again.
 *
 * Returns: %TRUE when it was still available
 */
gboolean
lfx_level_take_item(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_add_event:
 * @self: an #LfxLevel
 * @kind: class name, such as `Load_Level` or `When_Dead`
 * @script: script name, or %NULL
 * @text: the event string, or %NULL
 * @x: world X
 * @y: world Y
 * @z: world Z
 * @link: first linked uid, or -1
 *
 * Stores one event the session tick can fire.  The loader calls the
 * same store.
 *
 * Returns: the index of the new event
 */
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
);

/**
 * lfx_level_event_kind:
 * @self: an #LfxLevel
 * @index: an event index
 *
 * Returns: (transfer none) (nullable): the class name
 */
const gchar *
lfx_level_event_kind(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_event_text:
 * @self: an #LfxLevel
 * @index: an event index
 *
 * Returns: (transfer none) (nullable): the first string
 */
const gchar *
lfx_level_event_text(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_event_position:
 * @self: an #LfxLevel
 * @index: an event index
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 */
void
lfx_level_event_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
);

/**
 * lfx_level_event_link:
 * @self: an #LfxLevel
 * @index: an event index
 *
 * Returns: the first linked uid, or -1
 */
gint
lfx_level_event_link(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_event_fired:
 * @self: an #LfxLevel
 * @index: an event index
 *
 * Returns: %TRUE when the session tick already fired that event
 */
gboolean
lfx_level_event_fired(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_mark_event:
 * @self: an #LfxLevel
 * @index: an event index
 *
 * Marks the event fired so a second step does not repeat it.
 */
void
lfx_level_mark_event(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_get_exit_name:
 * @self: an #LfxLevel
 *
 * The next level named by a Load_Level event, or %NULL when this
 * level is a terminal map.
 *
 * Returns: (transfer none) (nullable): a file name such as `L1S2.rfl`
 */
const gchar *
lfx_level_get_exit_name(LfxLevel *self);

/**
 * lfx_level_requires_vehicle:
 * @self: an #LfxLevel
 *
 * Returns: %TRUE when a trigger is marked activated only from a vehicle
 */
gboolean
lfx_level_requires_vehicle(LfxLevel *self);

/**
 * lfx_level_add_trigger:
 * @self: an #LfxLevel
 * @x: centre X
 * @y: centre Y
 * @z: centre Z
 * @radius: metres
 * @use_key: %TRUE when the use key is required
 * @in_vehicle: %TRUE when only a vehicle can trip it
 * @is_exit: %TRUE when tripping it finishes the level
 * @door: %TRUE when tripping it opens a door
 *
 * Stores one volume the use key can trip.  The level loader calls
 * the same store for each trigger it reads.
 *
 * Returns: the index of the new trigger
 */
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
);

/**
 * lfx_level_trigger_at:
 * @self: an #LfxLevel
 * @x: world X
 * @y: world Y
 * @z: world Z
 * @in_vehicle: ignored; a vehicle volume is still a hit on foot
 * @index: (out) (optional): the trigger that contains the point
 *
 * Returns: %TRUE when a stored volume contains the point
 */
gboolean
lfx_level_trigger_at(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gboolean  in_vehicle,
	guint    *index
);

/**
 * lfx_level_trigger_n_links:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: how many event uids this volume links, up to 8
 */
gint
lfx_level_trigger_n_links(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_link_at:
 * @self: an #LfxLevel
 * @index: a trigger index
 * @nth: which linked uid, from 0
 *
 * Returns: that uid, or -1
 */
gint
lfx_level_trigger_link_at(
	LfxLevel *self,
	guint     index,
	gint      nth
);

/**
 * lfx_level_trigger_link:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: the first linked event uid, or -1
 */
gint
lfx_level_trigger_link(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_arm:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Marks a volume the player has entered after standing outside it.
 * Use at the spawn does not arm a volume the start already sits in.
 */
void
lfx_level_trigger_arm(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_armed:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: %TRUE when the player has entered that volume
 */
gboolean
lfx_level_trigger_armed(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_needs_use:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: %TRUE when the volume only fires from the use key
 */
gboolean
lfx_level_trigger_needs_use(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_is_automatic:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: %TRUE when walking into the volume fires it
 */
gboolean
lfx_level_trigger_is_automatic(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_exit_event:
 * @self: a level
 * @uid: event identifier linked by a trigger
 * @delay: (out) (optional): seconds before the load takes effect
 *
 * Resolve direct loads, particle timers and timed camera or Delay links. Other events retain
 * their own identity so ordinary switches and objectives still fire.
 *
 * Returns: resolved event index or -1 for an unknown identifier
 */
gint
lfx_level_exit_event(
	LfxLevel *self,
	gint      uid,
	gfloat   *delay
);

/**
 * lfx_level_train_stop:
 * @self: an #LfxLevel
 *
 * Returns: the current call or boarding trigger for an exit train, or -1
 */
gint
lfx_level_train_stop(LfxLevel *self);

/**
 * lfx_level_train_use:
 * @self: an #LfxLevel
 * @index: the call or boarding trigger occupied by the player
 * @feet: (inout) (array fixed-size=3): passenger position
 * @event: (out): terminal event UID or -1 at intermediate stops
 *
 * Returns: whether the train moved
 */
gboolean
lfx_level_train_use(
	LfxLevel *self,
	guint     index,
	gfloat   *feet,
	gint     *event
);

/**
 * lfx_level_event_for_uid:
 * @self: an #LfxLevel
 * @uid: an event uid stored by the loader
 *
 * Returns: the event index, or -1 when no event has that uid
 */
gint
lfx_level_event_for_uid(
	LfxLevel *self,
	gint      uid
);

/**
 * lfx_level_load_named_file:
 * @install: the install that ships the packs
 * @name: a level file, with or without `.rfl`
 * @error: (nullable): return location for a #GError
 *
 * Loads @name from the install.  A `.d4l` suffix is tried as `.rfl`.
 *
 * Returns: (transfer full) (nullable): the loaded level
 */
LfxLevel *
lfx_level_load_named_file(
	LfxInstall  *install,
	const gchar *name,
	GError     **error
);

/**
 * lfx_level_trigger_is_exit:
 * @self: an #LfxLevel
 * @index: a trigger from #lfx_level_add_trigger or the loader
 *
 * Returns: %TRUE when that volume finishes the level
 */
gboolean
lfx_level_trigger_is_exit(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_is_door:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: %TRUE when that volume opens a door
 */
gboolean
lfx_level_trigger_is_door(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_trigger_needs_vehicle:
 * @self: an #LfxLevel
 * @index: a trigger index
 *
 * Returns: %TRUE when that volume can be tripped only from a vehicle
 */
gboolean
lfx_level_trigger_needs_vehicle(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_open_door:
 * @self: an #LfxLevel
 * @index: a door trigger
 *
 * Marks that door open and cuts its volume from the solid, so a
 * walk and a shot pass the opening.  A hard level is not cut.
 *
 * Returns: %TRUE when the door changed from closed to open
 */
gboolean
lfx_level_open_door(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_slide_linked:
 * @self: an #LfxLevel
 * @index: a trigger the player used
 * @dy: (out) (optional): how far a ridden platform moved
 * @px: (out) (optional): platform X after the ride
 * @pz: (out) (optional): platform Z after the ride
 *
 * Slides a mover whose keyframe uid is one of this volume's links.
 * A door still uses #lfx_level_open_door.  This is the elevator and
 * the other switch that is not marked as a door.  A second use finds
 * the slab already open.
 *
 * Returns: %TRUE when a slab moved
 */
gboolean
lfx_level_slide_linked(
	LfxLevel *self,
	guint     index,
	gfloat   *dy,
	gfloat   *px,
	gfloat   *pz
);

/**
 * lfx_level_ride_movers:
 * @self: an #LfxLevel
 * @x: feet X
 * @y: feet Y
 * @z: feet Z
 * @out_x: (out) (optional): feet X after the ride
 * @out_y: (out) (optional): feet Y after the ride
 * @out_z: (out) (optional): feet Z after the ride
 *
 * Advances a platform that use already called.  A vertical travel
 * longer than a step is ridden over several frames.  Feet standing
 * on that platform move with it.  A sideways door is unchanged.
 *
 * Returns: %TRUE when the feet moved with a platform
 */
gboolean
lfx_level_ride_movers(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat   *out_x,
	gfloat   *out_y,
	gfloat   *out_z
);

/**
 * lfx_level_door_is_open:
 * @self: an #LfxLevel
 * @index: a door trigger
 *
 * Returns: %TRUE when that door has been opened
 */
gboolean
lfx_level_door_is_open(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_door_cut:
 * @self: an #LfxLevel
 * @index: a door trigger
 *
 * Cuts static doorway triangles in caller-built geometry or L4S4.
 * Other named levels rely on the moving door alone.
 * The floor under the doorway stays.  A second call is a no-op.
 *
 * Returns: %TRUE when the collision mesh changed
 */
gboolean
lfx_level_door_cut(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_mover_moved:
 * @self: an #LfxLevel
 *
 * Returns: %TRUE when the last door open slid a slab out of the
 * solid.  The session rebuilds the body on that change.  A door
 * whose wall was already open returns %FALSE.
 */
gboolean
lfx_level_mover_moved(LfxLevel *self);

/**
 * lfx_level_door_in_front:
 * @self: an #LfxLevel
 * @x: eye X
 * @y: eye Y
 * @z: eye Z
 * @dx: look X
 * @dy: look Y
 * @dz: look Z
 * @index: (out) (optional): the closed door the look hits
 *
 * A look ray that hits a closed mover slab names that door.  Overlapping
 * trigger spheres are not the slab.  Use opens this door.
 *
 * Returns: %TRUE when a closed door slab is in front of the look
 */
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
);

/**
 * lfx_level_door_facing:
 * @self: an #LfxLevel
 * @x: eye X
 * @y: eye Y
 * @z: eye Z
 * @dx: look X
 * @dy: look Y
 * @dz: look Z
 * @index: (out) (optional): the closed door in front of the look
 *
 * Picks a closed door whose centre lies along the look, within a
 * step of the eyes.  A door beside the player, or behind them, is
 * not that doorway.  The ray pick in #lfx_level_door_in_front can
 * miss a slab the capsule is already touching.
 *
 * Returns: %TRUE when a closed door sits in front of the look
 */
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
);

/**
 * lfx_level_get_n_movers:
 * @self: an #LfxLevel
 *
 * Door slabs from the movers section.  A level with no movers
 * returns zero.  Opening a door that links one slides that slab.
 *
 * Returns: the number of loaded mover brushes
 */
guint
lfx_level_get_n_movers(LfxLevel *self);

/**
 * lfx_level_mover_travel:
 * @self: an #LfxLevel
 * @index: a mover from #lfx_level_get_n_movers
 * @x: (out) (optional): closed origin X
 * @y: (out) (optional): closed origin Y
 * @z: (out) (optional): closed origin Z
 * @dx: (out) (optional): open-keyframe delta X
 * @dy: (out) (optional): open-keyframe delta Y
 * @dz: (out) (optional): open-keyframe delta Z
 *
 * The closed pose and the slide the group stored.  A brush with no
 * keyframes reports a zero delta.
 *
 * Returns: %TRUE when the index names a stored mover
 */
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
);

/**
 * lfx_level_mover_key:
 * @self: an #LfxLevel
 * @index: a mover from #lfx_level_get_n_movers
 * @nth: which stored keyframe uid, from 0
 *
 * A trigger that links this uid is the switch that slides the brush.
 *
 * Returns: that uid, or -1
 */
gint
lfx_level_mover_key(
	LfxLevel *self,
	guint     index,
	gint      nth
);

/**
 * lfx_level_mover_is_lift:
 * @self: an #LfxLevel
 * @index: moving brush index
 *
 * Returns: whether a linked switch calls a passenger platform
 */
gboolean
lfx_level_mover_is_lift(LfxLevel *self, guint index);

/**
 * lfx_level_mover_span:
 * @self: an #LfxLevel
 * @index: a mover from the level
 * @dy: (out) (optional): stored vertical travel, not the remaining delta
 *
 * The travel query reports the delta still to be ridden.  After a
 * call that delta is the return trip, so a sideways door and a shaft
 * can look the same.  This is the span the file stored.
 *
 * Returns: %TRUE when the mover exists
 */
gboolean
lfx_level_mover_span(
	LfxLevel *self,
	guint     index,
	gfloat   *dy
);

/**
 * lfx_level_mover_owns:
 * @self: an #LfxLevel
 * @x: world X
 * @y: world Y
 * @z: world Z
 *
 * Returns the mover whose placed brush contains this point, or -1.
 * A static triangle is not a mover.
 */
gint
lfx_level_mover_owns(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z
);

/**
 * lfx_level_floor_min:
 * @self: an #LfxLevel
 *
 * The lowest floor-triangle centre in the solid.  A walk that lands
 * well below this has left the map.
 *
 * Returns: that height, or 0 when the level has no floor
 */
gfloat
lfx_level_floor_min(LfxLevel *self);

/**
 * lfx_level_near_floor:
 * @self: an #LfxLevel
 * @x: from X
 * @y: from Y
 * @z: from Z
 * @tx: toward X
 * @tz: toward Z
 * @ox: (out): a floor point
 * @oy: (out): a floor point
 * @oz: (out): a floor point
 *
 * A floor triangle centre within 6 m that is closer to the goal than
 * the start is.  The walk uses it when the baked route cannot cross
 * a region break.
 *
 * Returns: %TRUE when such a floor point exists
 */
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
);

/**
 * lfx_level_route_above:
 * @self: an #LfxLevel
 * @ax: feet X
 * @ay: feet Y
 * @az: feet Z
 *
 * %TRUE when the stored route's next hop is between half a metre
 * and two metres above the feet.  The walk jumps onto that lip.
 * A ceiling and a flat corridor return %FALSE.
 *
 * Returns: %TRUE when the next hop is a climb
 */
gboolean
lfx_level_route_above(
	LfxLevel *self,
	gfloat    ax,
	gfloat    ay,
	gfloat    az
);

/**
 * lfx_level_route_corner:
 * @self: an #LfxLevel
 * @ax: start X
 * @ay: start Y
 * @az: start Z
 * @px: goal X
 * @py: goal Y
 * @pz: goal Z
 * @wx: (out): next corner X
 * @wz: (out): next corner Z
 *
 * The next corner of the baked floor route the hostiles already walk.
 * A missing bake or an unreachable goal returns %FALSE.
 *
 * Returns: %TRUE when a corner farther than 0.2 m was found
 */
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
);

/**
 * lfx_level_trigger_position:
 * @self: an #LfxLevel
 * @index: a stored trigger
 * @x: (out) (optional): volume centre X
 * @y: (out) (optional): volume centre Y
 * @z: (out) (optional): volume centre Z
 * @radius: (out) (optional): volume radius
 */
void
lfx_level_trigger_position(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z,
	gfloat   *radius
);

/**
 * lfx_level_get_n_triangles:
 * @self: an #LfxLevel
 *
 * Returns: the number of visible triangles
 */
guint
lfx_level_get_n_triangles(LfxLevel *self);

/**
 * lfx_level_get_n_lamps:
 * @self: an #LfxLevel
 *
 * Lamps from section 0x300 that are enabled and whose initial state
 * is on.  The draw adds their colour on top of the lightmap.
 *
 * Returns: the number of lamps that contribute at draw time
 */
guint
lfx_level_get_n_lamps(LfxLevel *self);

/**
 * lfx_level_get_lamp:
 * @self: an #LfxLevel
 * @index: a lamp from #lfx_level_get_n_lamps
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 * @range: (out) (optional): falloff distance in metres
 * @r: (out) (optional): red
 * @g: (out) (optional): green
 * @b: (out) (optional): blue
 *
 * One enabled lamp whose initial state is on.
 *
 * Returns: %FALSE when the index is past the lamp list
 */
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
);

/**
 * lfx_level_collision_triangle:
 * @self: an #LfxLevel
 * @index: a triangle in the collision soup
 * @ax: (out) (optional): first vertex X
 * @ay: (out) (optional): first vertex Y
 * @az: (out) (optional): first vertex Z
 * @bx: (out) (optional): second vertex X
 * @by: (out) (optional): second vertex Y
 * @bz: (out) (optional): second vertex Z
 * @cx: (out) (optional): third vertex X
 * @cy: (out) (optional): third vertex Y
 * @cz: (out) (optional): third vertex Z
 *
 * Copies one solid triangle.  The index is the one a sweep reports.
 *
 * Returns: %FALSE when the index is past the soup
 */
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
);

/**
 * lfx_level_get_n_textures:
 * @self: an #LfxLevel
 *
 * Returns: texture names stored in the static and moving geometry sections
 */
guint
lfx_level_get_n_textures(LfxLevel *self);

/**
 * lfx_level_get_texture_name:
 * @self: an #LfxLevel
 * @index: an index from #lfx_level_get_n_textures
 *
 * Returns: (transfer none) (nullable): the name the face stores
 */
const gchar *
lfx_level_get_texture_name(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_bind_install:
 * @self: an #LfxLevel
 * @install: the detected install
 *
 * Remembers the install root so a later sample can open `maps*.vpp`
 * and `meshes.vpp` without copying those members into the tree.
 * Clutter class names are matched to model file names in `clutter.tbl`.
 */
void
lfx_level_bind_install(
	LfxLevel   *self,
	LfxInstall *install
);

/**
 * lfx_level_face_texture:
 * @self: an #LfxLevel
 * @triangle: a visible triangle index
 * @name: (out) (transfer none) (optional): texture name, or %NULL
 * @u0: (out) (optional): first vertex U
 * @v0: (out) (optional): first vertex V
 * @u1: (out) (optional): second vertex U
 * @v1: (out) (optional): second vertex V
 * @u2: (out) (optional): third vertex U
 * @v2: (out) (optional): third vertex V
 *
 * The coordinates are the ones stored on that face.  A portal that
 * was not drawn has no entry.
 *
 * Returns: %FALSE when @triangle is past the drawn mesh
 */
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
);

/**
 * lfx_level_face_lightmap:
 * @self: an #LfxLevel
 * @triangle: a visible triangle index
 * @u0: (out) (optional): first vertex lightmap U
 * @v0: (out) (optional): first vertex lightmap V
 * @u1: (out) (optional): second vertex lightmap U
 * @v1: (out) (optional): second vertex lightmap V
 * @u2: (out) (optional): third vertex lightmap U
 * @v2: (out) (optional): third vertex lightmap V
 *
 * The lightmap coordinates stored on that face.  A face with no
 * lightmap returns %FALSE and does not write the outputs.
 *
 * Returns: %TRUE when the face has a lightmap
 */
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
);

/**
 * lfx_level_sample_lightmap:
 * @self: an #LfxLevel
 * @triangle: a visible triangle index
 * @u: lightmap U
 * @v: lightmap V
 * @r: (out): lightmap red, 255 when the face has none
 * @g: (out): lightmap green
 * @b: (out): lightmap blue
 *
 * Bilinear atlas sample clamped to this surface's tile. The draw path
 * multiplies the member texel by this value and divides by 255.
 *
 * Returns: %FALSE when @triangle is past the drawn mesh
 */
gboolean
lfx_level_sample_lightmap(
	LfxLevel *self,
	guint     triangle,
	gfloat    u,
	gfloat    v,
	guint8   *r,
	guint8   *g,
	guint8   *b
);

/**
 * lfx_level_sample_face:
 * @self: an #LfxLevel
 * @triangle: a visible triangle index
 * @u: texture U, in the face's stored space
 * @v: texture V
 * @r: (out): red after the lightmap
 * @g: (out): green after the lightmap
 * @b: (out): blue after the lightmap
 *
 * Opens the install member named by that face and samples one texel.
 * Passing 0,0 samples the face UV centroid and multiplies by the
 * lightmap UV centroid.  Any other UV is the member texel only.
 * The draw path applies the cell lightmap itself.  Each modulated
 * channel is `(texel * lightmap) / 255`.  The member bytes stay in
 * the pack.
 *
 * Returns: %FALSE when the face has no resolvable member
 */
gboolean
lfx_level_sample_face(
	LfxLevel *self,
	guint     triangle,
	gfloat    u,
	gfloat    v,
	guint8   *r,
	guint8   *g,
	guint8   *b
);

/**
 * lfx_level_actor_pose:
 * @self: an #LfxLevel
 * @index: a placed character
 * @klass: (out) (transfer none) (optional): class name
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 *
 * The pose the entity section stored.  The class name is the key a
 * caller uses to open that character's mesh in `meshes.vpp`.
 *
 * Returns: %FALSE when the index is past the placed cast
 */
gboolean
lfx_level_actor_pose(
	LfxLevel     *self,
	guint         index,
	const gchar **klass,
	gfloat       *x,
	gfloat       *y,
	gfloat       *z
);

/**
 * lfx_level_resolve_member:
 * @self: an #LfxLevel
 * @pack_name: a pack file in the bound install, such as `meshes.vpp`
 * @member: a member name
 * @size: (out) (optional): byte length
 *
 * Returns: (transfer none) (nullable): the member bytes, valid until
 *   the level is rebound or released
 */
const guint8 *
lfx_level_resolve_member(
	LfxLevel     *self,
	const gchar  *pack_name,
	const gchar  *member,
	gsize        *size
);

/**
 * lfx_level_get_n_clutter:
 * @self: an #LfxLevel
 *
 * Returns: placed clutter objects
 */
guint
lfx_level_get_n_clutter(LfxLevel *self);

/**
 * lfx_level_clutter_at:
 * @self: an #LfxLevel
 * @index: a clutter index
 * @klass: (out) (transfer none) (optional): class name
 * @mesh: (out) (transfer none) (optional): model file from the table
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 *
 * @mesh is filled after #lfx_level_bind_install.  The model bytes stay
 * in `meshes.vpp`.
 *
 * Returns: %FALSE when the index is past the clutter list
 */
gboolean
lfx_level_clutter_at(
	LfxLevel     *self,
	guint         index,
	const gchar **klass,
	const gchar **mesh,
	gfloat       *x,
	gfloat       *y,
	gfloat       *z
);

/**
 * lfx_level_clutter_skin:
 * @self: an #LfxLevel
 * @index: a clutter index
 *
 * The skin the nearby draw binds for this clutter.  A label such as
 * Yellowish is rewritten to the bitmap named in the class row of
 * clutter.tbl when the install is bound.  A label that is already a
 * bitmap name is unchanged.
 *
 * Returns: (transfer none) (nullable): the skin member name
 */
const gchar *
lfx_level_clutter_skin(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_clutter_facing:
 * @self: an #LfxLevel
 * @index: a clutter index
 * @x: (out) (optional): facing X, column 0 of the stored matrix
 * @y: (out) (optional): facing Y
 * @z: (out) (optional): facing Z
 *
 * Column 0 of the orientation the clutter record stored.  The nearby
 * draw turns the mesh by the whole matrix.  A lamp whose file column
 * 0 is near zero still has its turn in a later column.  The nearby
 * draw keeps clutter vertices at the mesh's own metre scale.
 *
 * Returns: %FALSE when the index is past the clutter list
 */
gboolean
lfx_level_clutter_facing(
	LfxLevel *self,
	guint     index,
	gfloat   *x,
	gfloat   *y,
	gfloat   *z
);

/**
 * lfx_level_clutter_matrix:
 * @self: an #LfxLevel
 * @index: a clutter index
 * @rot: (out) (array fixed-size=9): the nine stored floats
 *
 * The orientation the clutter record stored, in file order.  The nine
 * floats are three rows stored in order 2, 3, 1.  Row 0 is up.  The
 * nearby draw puts authored mesh Y on that row.
 *
 * Returns: %FALSE when the index is past the clutter list
 */
gboolean
lfx_level_clutter_matrix(
	LfxLevel *self,
	guint     index,
	gfloat    rot[9]
);

/**
 * lfx_level_upload_decoded:
 * @self: an #LfxLevel
 *
 * Uploads every bitmap already decoded from the install packs.
 * Needs a graphics context.  The nearby draw then binds those ids
 * instead of uploading one member at a time.
 */
void
lfx_level_upload_decoded(LfxLevel *self);

/**
 * lfx_level_draw_weapon:
 * @self: a level with a bound install
 * @weapon: weapon table name
 * @action: first-person state or action
 * @seconds: playback position in seconds
 * @x: eye X
 * @y: eye Y
 * @z: eye Z
 * @yaw: view yaw in radians
 * @pitch: view pitch in radians
 *
 * Draws the installed first-person mesh inside the active camera.
 *
 * Returns: whether a compatible mesh and pose were available
 */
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
);

/**
 * lfx_level_draw_nearby:
 * @self: an #LfxLevel
 * @x: world X of the eye
 * @y: world Y of the eye
 * @z: world Z of the eye
 * @radius: keep a triangle when any vertex is within this distance
 *
 * Draws the visible triangles near the eye with immediate triangles.
 * Needs a graphics context and an open 3D camera.  Positions stay in
 * the level frame.  Each face is shaded from a fixed light and its
 * normal, so a floor and a wall are different colors, and two walls
 * that face different ways are different too.  Both sides are drawn.
 */
void
lfx_level_draw_nearby(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius
);

/**
 * lfx_level_get_later_lods:
 * @self: an #LfxLevel
 *
 * How many LOD headers past the first one emitted triangles on the
 * last #lfx_level_draw_nearby.  A mesh with one LOD does not add to
 * this count.  Zero before the first draw.
 *
 * Returns: later LOD emits from the last nearby draw
 */
guint
lfx_level_get_later_lods(LfxLevel *self);

/**
 * lfx_level_get_n_bound_skins:
 * @self: an #LfxLevel
 *
 * How many chunk binds the last #lfx_level_draw_nearby recorded.
 * Zero before the first draw.  Each emitted chunk adds one name,
 * in the order the nearby draw walked them.
 *
 * Returns: binds from the last nearby draw
 */
guint
lfx_level_get_n_bound_skins(LfxLevel *self);

/**
 * lfx_level_get_bound_skin:
 * @self: an #LfxLevel
 * @index: a bind from the last nearby draw
 *
 * The bitmap name that draw bound for that chunk.  The string is
 * owned by the level and is valid until the next nearby draw.
 * An empty clutter skin records the chunk's own texture record.
 * A bitmap skin records that override on every chunk of the mesh.
 *
 * Returns: (transfer none) (nullable): the bound name, or %NULL
 */
const gchar *
lfx_level_get_bound_skin(
	LfxLevel *self,
	guint     index
);

/**
 * lfx_level_pick_lod:
 * @bytes: (array length=size): a V3M or V3C member
 * @size: byte length of @bytes
 * @dist: eye distance from the prop, in the level frame
 *
 * The LOD the nearby draw would emit for the first SUBM at @dist.
 * The distance floats before the first LOD header pick it.  LOD 0
 * is the near mesh.  A mesh with one LOD returns 0.
 *
 * Returns: the picked LOD index, or 0 when the member has no table
 */
guint
lfx_level_pick_lod(
	const guint8 *bytes,
	gsize         size,
	gfloat        dist
);

/**
 * lfx_level_chunk_texture:
 * @bytes: (array length=size): a V3M or V3C member
 * @size: byte length of @bytes
 * @chunk: a chunk of the LOD the nearby draw picks
 * @dist: eye distance, the same value #lfx_level_pick_lod uses
 *
 * The bitmap the nearby draw binds for that chunk when the level
 * stored no skin.  The chunk header stores a texture index.  The
 * texture table after the vertex block is one record per index: a
 * u8 id and a NUL-terminated name.  A character mesh uses a different
 * name on each chunk.  A clutter skin that is a bitmap replaces this
 * name for the whole mesh.  An empty skin does not.
 *
 * Returns: (transfer full) (nullable): the bitmap name, or %NULL
 */
gchar *
lfx_level_chunk_texture(
	const guint8 *bytes,
	gsize         size,
	guint         chunk,
	gfloat        dist
);

/**
 * lfx_level_submesh_count:
 * @bytes: (array length=size): a V3M or V3C member
 * @size: byte length of @bytes
 *
 * How many SUBM parts the nearby draw walks.  The length field is
 * unused, so the count is the number of SUBM signatures reached by
 * walking past each part's last LOD.  A member that is not a mesh
 * returns 0.
 *
 * Returns: parts the draw path emits
 */
guint
lfx_level_submesh_count(
	const guint8 *bytes,
	gsize         size
);

/*
 * Built on the first call.  Not part of the introspected API: the
 * collision type lives in libregnum, which this GIR does not include.
 */
#ifndef __GI_SCANNER__
LrgCollisionMesh *
lfx_level_collision(
	LfxLevel *self,
	GError  **error
);

LrgMeshData *
lfx_level_mesh(LfxLevel *self);
#endif

/**
 * lfx_level_subtract_sphere:
 * @self: an #LfxLevel
 * @x: sphere centre X
 * @y: sphere centre Y
 * @z: sphere centre Z
 * @radius: sphere radius in metres
 *
 * Clips static faces against an inscribed convex brush and lines
 * exposed rock. Moving brushes retain their original geometry.
 * Rendering and collision share the resulting geometry.
 *
 * Returns: the number of source triangles affected
 */
guint
lfx_level_subtract_sphere(
	LfxLevel *self,
	gfloat    x,
	gfloat    y,
	gfloat    z,
	gfloat    radius
);

/**
 * lfx_level_shatter_window:
 * @self: a level
 * @origin: (array fixed-size=3): shot origin
 * @direction: (array fixed-size=3): unit direction
 * @range: maximum travel in metres
 *
 * Returns: %TRUE if the first solid hit was a glass polygon and it broke
 */
gboolean
lfx_level_shatter_window(
	LfxLevel     *self,
	const gfloat  origin[3],
	const gfloat  direction[3],
	gfloat        range
);

/**
 * lfx_level_raycast:
 * @self: an #LfxLevel
 * @ox: origin X
 * @oy: origin Y
 * @oz: origin Z
 * @dx: direction X
 * @dy: direction Y
 * @dz: direction Z
 * @max_distance: longest accepted hit
 * @hit_x: (out) (optional): hit X
 * @hit_y: (out) (optional): hit Y
 * @hit_z: (out) (optional): hit Z
 * @hit_distance: (out) (optional): distance along the ray
 *
 * Nearest hit against the solid triangles.  The collision mesh is
 * built on the first call and kept.
 *
 * Returns: %TRUE when something was hit
 */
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
);

G_END_DECLS

#endif /* LFX_LEVEL_H */
