/* Internal queries shared by the level and session.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

typedef struct {
	gfloat eye[3], forward[3], up[3], fov;
} LfxCameraPose;

gboolean lfx_level_camera(LfxLevel *level, LfxCameraPose *pose);
void lfx_level_cinema_enable(LfxLevel *level, gboolean enabled);
gfloat lfx_level_cinema_step(LfxLevel *level, gfloat dt);
gboolean lfx_level_cinema_start(LfxLevel *level, gint uid);
gint lfx_level_cinema_exit(LfxLevel *level);

typedef struct {
	gchar *kind, *weapon, *ammo_for, *sound;
	gint count;
} LfxPickup;

const LfxPickup *lfx_level_pickup(LfxLevel *self, const gchar *kind);
void lfx_level_ammo_limits(LfxLevel *self, const gchar *weapon, gint *clip, gint *reserve);
gfloat lfx_level_weapon_damage(LfxLevel *self, const gchar *weapon);
gboolean lfx_level_hit_ceiling(LfxLevel *self, guint triangle);

gfloat lfx_level_draw_yaw(LfxLevel *self, guint index);
gboolean lfx_level_step_combat(LfxLevel *self, gfloat px, gfloat py, gfloat pz,
	gfloat dt, gfloat *damage, void (*shot)(const gchar *, gpointer), gpointer data);
void lfx_level_draw_charge(LfxLevel *self, const gfloat *pos, const gfloat *eye);

GVariant *lfx_level_checkpoint(LfxLevel *self);
gchar *lfx_level_save_encounter(LfxLevel *self);
void lfx_level_save_platforms(LfxLevel *self, GString *lines);
gboolean lfx_level_load_platforms(LfxLevel *self, const gchar *blob, GError **error);
gboolean lfx_level_open_proximity_doors(LfxLevel *self, const gfloat *feet);
gint lfx_level_gate_exit(LfxLevel *self, const gfloat *feet);
gboolean lfx_level_walk_exit(LfxLevel *self, guint index);
gint lfx_level_crossing(LfxLevel *self, const gfloat *before, const gfloat *feet,
	gboolean vehicle, gfloat radius, gfloat height);
gboolean lfx_level_load_encounter(LfxLevel *self, const gchar *blob, GError **error);
gboolean lfx_level_starts_unarmed(LfxLevel *self);
gboolean lfx_level_actor_is_threat(LfxLevel *self, guint index);
gboolean lfx_level_actor_visible(LfxLevel *self, guint index);
const guint8 *lfx_level_actor_model(LfxLevel *self, guint index, gsize *size);
gboolean lfx_level_submerged(LfxLevel *self, gfloat x, gfloat y, gfloat z);
gboolean lfx_level_step_platforms(LfxLevel *self, gfloat x, gfloat y, gfloat z,
	gfloat *out_x, gfloat *out_y, gfloat *out_z, gfloat dt);
void lfx_level_set_pilot(LfxLevel *self, guint index);
gboolean lfx_level_switch_available(LfxLevel *self, guint index, gboolean vehicle);
gint lfx_level_switch_part(LfxLevel *self, guint index, gint nth);
gint lfx_level_face_mover(LfxLevel *self, guint triangle);
gboolean lfx_level_open_companion_doors(LfxLevel *self, guint index, gboolean vehicle);
gboolean lfx_level_step_scripts(LfxLevel *self, const gfloat *feet, gboolean use,
	gboolean vehicle, gfloat dt, void (*sound)(LfxLevel *, const gchar *, gpointer),
	gpointer data);
void lfx_level_restore_checkpoint(LfxLevel *self, GVariant *state);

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
);
