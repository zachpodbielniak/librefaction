/*
 * lfx-session.h - one windowed play of one level
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The session opens a window at the current monitor size (capped so a
 * huge display still leaves a border), loads one level, and runs until
 * the window closes.  Movement is a capsule against the level mesh.
 * Primary fire is a hitscan that reports the impact distance.
 *
 * Movement, fire, Geo-Mod, doors, vehicles, and saves do not open a
 * window.  Completing a level's exit loads the next campaign map.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_SESSION_H
#define LFX_SESSION_H

#include <glib-object.h>
#include "lfx-enums.h"
#include "formats/lfx-level.h"

typedef struct _LfxShell LfxShell;

G_BEGIN_DECLS

#define LFX_TYPE_SESSION (lfx_session_get_type())

G_DECLARE_FINAL_TYPE(LfxSession, lfx_session, LFX, SESSION, GObject)

/**
 * lfx_session_new:
 * @level: (transfer none): the level to play
 *
 * Returns: (transfer full): a session that has not opened a window yet
 */
LfxSession *
lfx_session_new(LfxLevel *level);

/**
 * lfx_session_new_menu:
 * @install: the detected install
 *
 * A session that opens on the front menu instead of one level.
 *
 * Returns: (transfer full): a menu session
 */
LfxSession *
lfx_session_new_menu(LfxInstall *install);

/**
 * lfx_session_get_shell:
 * @self: an #LfxSession
 *
 * Returns: (transfer none) (nullable): the front menu, when this
 *   session was created with #lfx_session_new_menu
 */
LfxShell *
lfx_session_get_shell(LfxSession *self);

/**
 * lfx_session_get_level:
 * @self: an #LfxSession
 *
 * Returns: (transfer none): the level the session is playing
 */
LfxLevel *
lfx_session_get_level(LfxSession *self);

/**
 * lfx_session_set_frames:
 * @self: an #LfxSession
 * @frames: maximum frames to run, or 0 to run until the window closes
 *
 * Tests and headless smoke runs pass a small count.  A normal launch
 * leaves this at 0.
 */
void
lfx_session_set_frames(
	LfxSession *self,
	gint        frames
);

/**
 * lfx_session_set_size:
 * @self: an #LfxSession
 * @width: window width, or 0 to use the monitor
 * @height: window height, or 0 to use the monitor
 */
void
lfx_session_set_size(
	LfxSession *self,
	gint        width,
	gint        height
);

/**
 * lfx_session_set_screenshot:
 * @self: an #LfxSession
 * @path: (nullable): PNG path written after the first presented frame
 *
 * Used by the private-display smoke so a person can inspect the frame
 * without a window on the session display.  %NULL writes nothing.
 */
void
lfx_session_set_screenshot(
	LfxSession  *self,
	const gchar *path
);

/**
 * lfx_session_prepare:
 * @self: an #LfxSession
 * @error: (nullable): return location for a #GError
 *
 * Builds the collision world and stands the capsule at the player
 * start.  Does not open a window.  A second call is a no-op.
 *
 * Returns: %TRUE when the capsule is standing on the level
 */
gboolean
lfx_session_prepare(
	LfxSession *self,
	GError    **error
);

/**
 * lfx_session_set_look:
 * @self: an #LfxSession
 * @yaw: look yaw in radians; 0 looks along +Z
 * @pitch: look pitch in radians; positive looks up
 */
void
lfx_session_set_look(
	LfxSession *self,
	gfloat      yaw,
	gfloat      pitch
);

/**
 * lfx_session_move:
 * @self: an #LfxSession
 * @move: a #LfxMove wish, relative to yaw
 * @dt: seconds for this step
 *
 * One walk step of the shipped capsule: wish direction, walk or
 * sprint speed, and gravity.  %LFX_MOVE_JUMP on the ground starts
 * an upward velocity.  A later step lands.  A wall stops the body.
 * Requires #lfx_session_prepare.
 */
void
lfx_session_move(
	LfxSession *self,
	LfxMove     move,
	gfloat      dt
);

/**
 * lfx_session_hitscan:
 * @self: an #LfxSession
 * @distance: (out) (optional): metres to the hit, when one lands
 *
 * A ray from the eye along the look, the same cast the fire button
 * uses.  Requires #lfx_session_prepare.
 *
 * Returns: %TRUE when a solid was hit inside the fire range
 */
gboolean
lfx_session_hitscan(
	LfxSession *self,
	gfloat     *distance
);

/**
 * lfx_session_get_health:
 * @self: an #LfxSession
 *
 * Returns: hit points.  Zero means dead.
 */
gfloat
lfx_session_get_health(LfxSession *self);

/**
 * lfx_session_get_weapon:
 * @self: an #LfxSession
 *
 * Returns: (transfer none): the class name of the held weapon
 */
const gchar *
lfx_session_get_weapon(LfxSession *self);

/**
 * lfx_session_get_rockets:
 * @self: an #LfxSession
 *
 * Returns: remote charges and rockets left
 */
gint
lfx_session_get_rockets(LfxSession *self);

/**
 * lfx_session_credits_done:
 * @self: an #LfxSession
 *
 * Returns: %TRUE when the last campaign map's finishing event has
 *   fired and the shell has returned to the menu
 */
gboolean
lfx_session_credits_done(LfxSession *self);

/**
 * lfx_session_get_ammo:
 * @self: an #LfxSession
 *
 * Returns: rounds in the current weapon
 */
gint
lfx_session_get_ammo(LfxSession *self);

/**
 * lfx_session_set_health:
 * @self: an #LfxSession
 * @health: hit points, clamped to 0..100
 */
void
lfx_session_set_health(
	LfxSession *self,
	gfloat      health
);

/**
 * lfx_session_damage:
 * @self: an #LfxSession
 * @amount: hit points to subtract
 *
 * The player can be damaged through to death.  A dead player does
 * not move.
 */
void
lfx_session_damage(
	LfxSession *self,
	gfloat      amount
);

/**
 * lfx_session_set_difficulty:
 * @self: an #LfxSession
 * @difficulty: Easy, Medium, or Hard
 *
 * Scales later incoming hits.  Easy is half, Medium is the stored
 * amount, Hard is one and a half.  A direct level launch stays Medium.
 */
void
lfx_session_set_difficulty(
	LfxSession   *self,
	LfxDifficulty difficulty
);

/**
 * lfx_session_is_dead:
 * @self: an #LfxSession
 *
 * Returns: %TRUE when health has reached zero
 */
gboolean
lfx_session_is_dead(LfxSession *self);

/**
 * lfx_session_fire:
 * @self: an #LfxSession
 *
 * One rifle shot.  Consumes one round, hitscans, and subtracts 25
 * from a hostile the ray hits.  A target at or below zero is dead.
 *
 * Returns: %TRUE when a round was fired and a solid was hit
 */
gboolean
lfx_session_fire(LfxSession *self);

/**
 * lfx_session_get_n_hostiles:
 * @self: an #LfxSession
 *
 * Returns: characters the loaded level stored
 */
guint
lfx_session_get_n_hostiles(LfxSession *self);

/**
 * lfx_session_hostile_life:
 * @self: an #LfxSession
 * @index: a character from #lfx_session_get_n_hostiles
 *
 * Returns: that character's remaining life
 */
gfloat
lfx_session_hostile_life(
	LfxSession *self,
	guint       index
);

/**
 * lfx_session_hostile_position:
 * @self: an #LfxSession
 * @index: a character from #lfx_session_get_n_hostiles
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 */
void
lfx_session_hostile_position(
	LfxSession *self,
	guint       index,
	gfloat     *x,
	gfloat     *y,
	gfloat     *z
);

/**
 * lfx_session_blast:
 * @self: an #LfxSession
 *
 * One explosive.  Consumes a rocket.  The level hardness decides the
 * cut: below 100 the hit becomes a hole the capsule and a later
 * hitscan both pass.  A hard solid is unchanged.  The tick calls this
 * with no extra flag.
 *
 * Returns: %TRUE when a rocket was spent and a solid was hit
 */
gboolean
lfx_session_blast(LfxSession *self);

/**
 * lfx_session_use_door:
 * @self: an #LfxSession
 * @door_closed: (inout): %TRUE while the door still blocks
 *
 * The use action.  A closed door in front of the eye opens.
 *
 * Returns: %TRUE when a closed door was opened
 */
gboolean
lfx_session_use_door(
	LfxSession *self,
	gboolean   *door_closed
);

/**
 * lfx_session_enter_vehicle:
 * @self: an #LfxSession
 *
 * Mounts the vehicle at the player's feet.  A segment that cannot
 * be left on foot is driven with #lfx_session_drive.
 */
void
lfx_session_enter_vehicle(LfxSession *self);

/**
 * lfx_session_drive:
 * @self: an #LfxSession
 * @dx: metres along X
 * @dy: metres along Y
 * @dz: metres along Z
 *
 * Moves the mounted vehicle.  A solid stops the step.  A lip
 * the low capsule cannot cross is climbed when a raised sweep
 * is clear.  The player's feet follow the vehicle.
 */
void
lfx_session_drive(
	LfxSession *self,
	gfloat      dx,
	gfloat      dy,
	gfloat      dz
);

/**
 * lfx_session_in_vehicle:
 * @self: an #LfxSession
 *
 * Returns: %TRUE when the player is mounted
 */
gboolean
lfx_session_in_vehicle(LfxSession *self);

/**
 * lfx_session_save:
 * @self: an #LfxSession
 * @level_name: the level file this position belongs to
 *
 * Returns: (transfer full): a save blob
 */
gchar *
lfx_session_save(
	LfxSession  *self,
	const gchar *level_name
);

/**
 * lfx_session_load_save:
 * @self: an #LfxSession
 * @blob: a blob from #lfx_session_save
 * @level_name: (out) (transfer full) (optional): restored level file
 * @error: (nullable): return location for a #GError
 *
 * Restores player state. The caller loads the named level. Use
 * lfx_session_read_save() to restore the map checkpoint as well.
 *
 * Returns: %TRUE when the blob was applied
 */
gboolean
lfx_session_load_save(
	LfxSession *self,
	const gchar *blob,
	gchar     **level_name,
	GError    **error
);

/**
 * lfx_session_load_level:
 * @self: an #LfxSession
 * @install: the install that ships the packs
 * @name: a level file, with or without `.rfl`
 * @error: (nullable): return location for a #GError
 *
 * Replaces the held level with @name and stands the capsule at that
 * file's player start.  The same function a stored exit calls when
 * its linked Load_Level names a file.
 *
 * Returns: %TRUE when the named level is loaded
 */
gboolean
lfx_session_load_level(
	LfxSession  *self,
	LfxInstall  *install,
	const gchar *name,
	GError     **error
);

/**
 * lfx_session_complete_exit:
 * @self: an #LfxSession
 * @install: the install that ships the campaign packs
 * @error: (nullable): return location for a #GError
 *
 * Loads the next campaign level after the level this session holds.
 * The order is #lfx_campaign_next_name, not the file's first
 * Load_Level string.  The capsule is stood at the new player start.
 * The last campaign map returns %FALSE and leaves the session as it
 * was.
 *
 * Returns: %TRUE when the next level is loaded
 */
gboolean
lfx_session_complete_exit(
	LfxSession *self,
	LfxInstall *install,
	GError    **error
);

/**
 * lfx_session_set_feet:
 * @self: an #LfxSession
 * @x: world X
 * @y: world Y
 * @z: world Z
 *
 * Moves the capsule to a point in the loaded level.  A test uses
 * this to stand inside a volume the loader stored, then ticks use.
 */
void
lfx_session_set_feet(
	LfxSession *self,
	gfloat      x,
	gfloat      y,
	gfloat      z
);

/**
 * lfx_session_get_feet:
 * @self: an #LfxSession
 * @x: (out) (optional): capsule bottom X
 * @y: (out) (optional): capsule bottom Y
 * @z: (out) (optional): capsule bottom Z
 */
void
lfx_session_get_feet(
	LfxSession *self,
	gfloat     *x,
	gfloat     *y,
	gfloat     *z
);

/**
 * lfx_session_run:
 * @self: an #LfxSession
 * @error: (nullable): return location for a #GError
 *
 * Opens the window, uploads the level, and runs the frame loop.
 *
 * Returns: %TRUE when the loop exited because the window closed or the
 *   frame cap was reached
 */
/**
 * lfx_session_set_install:
 * @self: an #LfxSession
 * @install: (nullable): the install that ships the next campaign map
 *
 * Use calls #lfx_session_complete_exit with this install when an
 * armed exit has no later Load_Level, and when the whole map stores
 * no later Load_Level.  A map that does store one stays until the
 * capsule is inside that armed volume.  A debug skip key is not an
 * exit.
 */
void
lfx_session_set_install(
	LfxSession *self,
	LfxInstall *install
);

/**
 * lfx_session_tick:
 * @self: an #LfxSession
 * @move: a #LfxMove wish for this step
 * @fire: %TRUE to fire the hitscan once
 * @use: %TRUE to use a door or an exit the capsule is inside
 * @blast: %TRUE to fire the explosive
 * @vehicle: %TRUE to enter a vehicle, %FALSE to leave it when @use is set
 * @dt: seconds for this step
 *
 * One step of the play loop.  The window calls this with the keys
 * that are down.  A test calls it with the same flags.  %LFX_MOVE_JUMP
 * on the ground starts a jump.  Gravity lands it.  Use opens a
 * door volume or finishes an exit volume.  It does not skip a map
 * the capsule has not reached.  A vehicle exit refuses on foot.
 * Living hostiles loaded with the level walk toward the player.
 * A clear line of sight inside 40 m deals ranged damage.  A solid
 * wall blocks that shot.  The walk routes around the wall on the
 * baked nav mesh.  Melee still applies inside 1.2 m.  A dead player
 * is not stepped.
 */
void
lfx_session_tick(
	LfxSession *self,
	LfxMove     move,
	gboolean    fire,
	gboolean    use,
	gboolean    blast,
	gboolean    vehicle,
	gfloat      dt
);

/**
 * lfx_session_hold_key:
 * @key: a #GrlKey, the same code the window reads
 * @down: %TRUE to hold, %FALSE to release
 *
 * Writes the key array #lfx_session_frame_loaded reads.  That is the
 * array the window's key reader reads.  A test that only sets a wish
 * does not exercise this path.
 */
void
lfx_session_hold_key(
	gint     key,
	gboolean down
);

/**
 * lfx_session_hold_mouse:
 * @button: a mouse button, 0 for the left button
 * @down: %TRUE to hold, %FALSE to release
 *
 * Writes the mouse array the fire key reads.
 */
void
lfx_session_hold_mouse(
	gint     button,
	gboolean down
);

/**
 * lfx_session_set_save_path:
 * @self: an #LfxSession
 * @path: file the F5 wish writes
 *
 * The play loop writes this path when save is down.  The default is
 * `librefaction-save.txt` in the working directory.
 */
void
lfx_session_set_save_path(
	LfxSession  *self,
	const gchar *path
);

/**
 * lfx_session_set_wish:
 * @self: an #LfxSession
 * @move: a #LfxMove wish for the next frame
 * @fire: %TRUE while holding primary fire, subject to the weapon timer
 * @use: %TRUE to use once
 * @blast: %TRUE to blast once
 * @vehicle: %TRUE to enter a vehicle once
 * @save: %TRUE to write the save once
 * @load: %TRUE to read the save once
 *
 * The next call of #lfx_session_frame_loaded still reads the
 * keyboard.  This wish only fills a key that is not already down.
 * %LFX_MOVE_JUMP in @move is Space.  The run loop calls that frame.
 */
void
lfx_session_set_wish(
	LfxSession *self,
	LfxMove     move,
	gboolean    fire,
	gboolean    use,
	gboolean    blast,
	gboolean    vehicle,
	gboolean    save,
	gboolean    load
);

/**
 * lfx_session_frame_loaded:
 * @self: an #LfxSession, including a menu session
 * @dt: seconds for this frame
 *
 * One frame of #lfx_session_run after New Game.  Steps the loaded
 * campaign session, not the menu session.  Always reads the keyboard
 * the window reads.  A wish fills a key that is not already down.
 *
 * Returns: (transfer none) (nullable): the session that was stepped
 */
LfxSession *
lfx_session_frame_loaded(
	LfxSession *self,
	gfloat      dt
);

/**
 * lfx_session_step_loaded:
 * @self: an #LfxSession, including a menu session
 * @move: a #LfxMove wish for this step
 * @fire: %TRUE to fire the hitscan once
 * @use: %TRUE to use a door or an exit the capsule is inside
 * @blast: %TRUE to fire the explosive
 * @vehicle: %TRUE to enter a vehicle
 * @save: %TRUE to write the save
 * @load: %TRUE to read the save
 * @dt: seconds for this step
 *
 * The frame the run loop applies after New Game.  When @self is the
 * menu session, this steps the loaded campaign session, not the menu
 * session.  A menu with no loaded map does nothing.
 *
 * Returns: (transfer none) (nullable): the session that was stepped
 */
LfxSession *
lfx_session_step_loaded(
	LfxSession *self,
	LfxMove     move,
	gboolean    fire,
	gboolean    use,
	gboolean    blast,
	gboolean    vehicle,
	gboolean    save,
	gboolean    load,
	gfloat      dt
);

/**
 * lfx_session_write_save:
 * @self: an #LfxSession
 * @path: a file to replace
 * @error: (nullable): return location for a #GError
 *
 * Writes the current level, feet, and health.  F5 in the play loop
 * calls this.
 *
 * Returns: %TRUE when the file was written
 */
gboolean
lfx_session_write_save(
	LfxSession  *self,
	const gchar *path,
	GError     **error
);

/**
 * lfx_session_read_save:
 * @self: an #LfxSession
 * @path: a file from #lfx_session_write_save
 * @error: (nullable): return location for a #GError
 *
 * Loads the named level from the session install and restores player
 * state, pickups, kills, fired events and doors. F9 uses this path.
 *
 * Returns: %TRUE when the save was applied
 */
gboolean
lfx_session_read_save(
	LfxSession  *self,
	const gchar *path,
	GError     **error
);

/**
 * lfx_session_get_shot:
 * @self: an #LfxSession
 *
 * Returns: (transfer none) (nullable): the last action text
 */
const gchar *
lfx_session_get_shot(LfxSession *self);

/**
 * lfx_session_present:
 * @self: an #LfxSession
 * @window: (type gpointer): the play window
 * @banner: HUD line
 * @dt: seconds since the last frame
 *
 * One play frame: look, walk, fire, then draw into the bound target.
 * The shell calls this after it has bound the owned framebuffer.
 */
void
lfx_session_present(
	LfxSession  *self,
	gpointer     window,
	const gchar *banner,
	gfloat       dt
);

gboolean
lfx_session_run(
	LfxSession *self,
	GError    **error
);

/**
 * lfx_session_get_width:
 * @self: an #LfxSession
 *
 * Returns: the width of the window that ran, or the requested width
 */
gint
lfx_session_get_width(LfxSession *self);

/**
 * lfx_session_get_height:
 * @self: an #LfxSession
 *
 * Returns: the height of the window that ran, or the requested height
 */
gint
lfx_session_get_height(LfxSession *self);

G_END_DECLS

#endif /* LFX_SESSION_H */
