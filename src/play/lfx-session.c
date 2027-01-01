/*
 * lfx-session.c - one windowed play of one level
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The window is created at a small size so a graphics context exists,
 * then resized to the current monitor.  A 4K display is used as-is
 * when it fits; the cap is 3840x2160 so an ultrawide does not request
 * a context the driver rejects.
 *
 * The camera sits at eye height above the capsule feet.  WASD moves in
 * the look direction.  Mouse look uses the locked cursor delta.  Fire
 * casts a ray from the eye along the look vector.
 */

#include "librefaction.h"
#include "lfx-menu-layout-private.h"
#include "lfx-window-private.h"
#include "lfx-pad-private.h"
#include "formats/lfx-level-private.h"
#include "lfx-effects.inc"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/*
 * raylib's automation player writes the same key array IsKeyDown reads.
 * graylib has no key setter.  A test plays one event, then the frame
 * the window calls reads it.  A wish must not replace that read.
 */
#include <raylib.h>

#define LFX_INPUT_KEY_DOWN (2)
#define LFX_INPUT_KEY_UP (1)
#define LFX_INPUT_MOUSE_DOWN (6)
#define LFX_INPUT_MOUSE_UP (5)

/*
 * Color readback of the window framebuffer comes back as one solid color
 * on this driver.  The smoke frame is drawn into an FBO we own, then
 * read with glReadPixels while that FBO is still bound.  raylib's render
 * texture stores depth in a renderbuffer, so a depth read of it never
 * sees the draw.
 */
typedef unsigned int LfxGlEnum;
typedef int LfxGlInt;

#define LFX_GL_RGBA ((LfxGlEnum)0x1908)
#define LFX_GL_UNSIGNED_BYTE ((LfxGlEnum)0x1401)
#define LFX_GL_FLOAT ((LfxGlEnum)0x1406)
#define LFX_GL_DEPTH_COMPONENT ((LfxGlEnum)0x1902)
#define LFX_GL_PACK_ALIGNMENT ((LfxGlEnum)0x0D05)
#define LFX_GL_DRAW_FRAMEBUFFER_BINDING ((LfxGlEnum)0x8CA6)
#define LFX_GL_FRAMEBUFFER_BINDING LFX_GL_DRAW_FRAMEBUFFER_BINDING

extern void glDepthRange(double near_value, double far_value);
extern void glReadPixels(int x, int y, int width, int height, LfxGlEnum format, LfxGlEnum type, void *pixels);
extern void rlSetTexture(unsigned int id);
extern void rlDrawRenderBatchActive(void);
extern void SetTraceLogLevel(int log_level);
extern void glPixelStorei(LfxGlEnum pname, int param);
extern void glGetIntegerv(LfxGlEnum pname, LfxGlInt *data);
extern void glGenTextures(int n, unsigned int *textures);
extern void glBindTexture(LfxGlEnum target, unsigned int texture);
extern void glTexImage2D(LfxGlEnum target, int level, int internalformat, int width, int height, int border, LfxGlEnum format, LfxGlEnum type, const void *pixels);
extern void glTexParameteri(LfxGlEnum target, LfxGlEnum pname, int param);
extern void glDeleteTextures(int n, const unsigned int *textures);
extern void glBindFramebuffer(LfxGlEnum target, unsigned int framebuffer);
extern void glFramebufferTexture2D(LfxGlEnum target, LfxGlEnum attachment, LfxGlEnum textarget, unsigned int texture, int level);
extern LfxGlEnum glCheckFramebufferStatus(LfxGlEnum target);
#include "lfx-text.inc"
#include "lfx-options-private.h"
#include "lfx-movie.inc"

#define LFX_GL_TEXTURE_2D ((LfxGlEnum)0x0DE1)
#define LFX_GL_DEPTH_ATTACHMENT ((LfxGlEnum)0x8D00)
#define LFX_GL_FRAMEBUFFER ((LfxGlEnum)0x8D40)
#define LFX_GL_UNSIGNED_INT ((LfxGlEnum)0x1405)
#define LFX_GL_NEAREST ((LfxGlEnum)0x2600)
#define LFX_GL_CLAMP_TO_EDGE ((LfxGlEnum)0x812F)
#define LFX_GL_TEXTURE_MIN_FILTER ((LfxGlEnum)0x2801)
#define LFX_GL_TEXTURE_MAG_FILTER ((LfxGlEnum)0x2800)
#define LFX_GL_TEXTURE_WRAP_S ((LfxGlEnum)0x2802)
#define LFX_GL_TEXTURE_WRAP_T ((LfxGlEnum)0x2803)
#define LFX_GL_FRAMEBUFFER_COMPLETE ((LfxGlEnum)0x8CD5)

#define EYE_HEIGHT (1.6f)
#define CAPSULE_RADIUS (0.35f)
#define CAPSULE_HEIGHT (1.8f)
#define CROUCH_HEIGHT (1.1f)
#define WALK_SPEED (4.5f)
#define SPRINT_SPEED (7.5f)
#define GRAVITY (12.0f)
#define JUMP_SPEED (5.5f)
/*
 * A step this low does not climb a 0.6 m ledge.  Jump is what clears
 * that ledge.  The controller default would walk over it.
 */
/*
 * The L1S1 corridor ramp is steeper than the default 45 degree
 * limit and taller than a 0.2 m step.  60 degrees and 0.45 m clear
 * that ramp without treating a wall as a floor.
 */
#define STEP_HEIGHT (0.45f)
#define LEDGE_REACH (2.15f)
#define MAX_SLOPE (60.0f)
#define MOUSE_SENS (0.0025f)
#define MAX_PITCH (1.45f)
#define FIRE_RANGE (200.0f)
#define MAX_WIDTH (3840)
#define MAX_HEIGHT (2160)

/* Append only: checkpoint rows use these stable indices. */
static const gchar *const ammo_slots[] = {
	"Assault Rifle", "12mm handgun", "Machine Pistol", "Shotgun", "Sniper Rifle",
	"Rocket Launcher", "Grenade", "Flamethrower", "rail_gun", "heavy_machine_gun",
	"scope_assault_rifle", "shoulder_cannon", "Riot Stick", "riot shield", "Remote Charges"
};

typedef struct {
	gint loaded[G_N_ELEMENTS(ammo_slots)];
	gint spare[G_N_ELEMENTS(ammo_slots)];
} LfxAmmo;

/* A retry rebuilds the level from disk. Keep only what crossed the
 * boundary, including the alternate entrance and mounted equipment. */
typedef struct {
	gfloat feet[3];
	gfloat yaw, pitch;
	gboolean grounded;
	gboolean flying, apc, submarine;
	gfloat hull, max_hull;
	gint cannon_ammo, rockets;
	LfxAmmo bank;
	gboolean suppressed;
	gfloat armor;
	guint weapons;
	GHashTable *goals;
} LfxEntry;

typedef struct {
	gfloat pos[3], velocity[3];
	gboolean stuck;
} LfxCharge;

struct _LfxSession {
	GObject                 parent_instance;
	LfxPad                  pad;
	LfxOptions              options;
	gboolean                editing_options;
	gint                    option_row;
	gboolean                save_failed;
	gboolean                ending_shown;
	gboolean                interactive;
	gboolean                skip_click;
	LrgControllerFamily     family;
	gboolean                pad_help;
	gboolean                pad_staged;
	gboolean                analog_walk;
	gboolean                crouched;
	gboolean                holstered;
	gchar                   messages[5][128];
	LfxEntry                entry;
	LfxInstall             *install;
	LfxInstall             *campaign;
	LfxShell               *shell;
	LfxLevel               *level;
	gint                    frames;
	gint                    width;
	gint                    height;
	gint                    ran_width;
	gint                    ran_height;
	gchar                  *screenshot;
	gboolean                shot_written;
	LrgCharacterController *body;
	gfloat                  feet[3];
	gfloat                  yaw;
	gfloat                  pitch;
	gboolean                look_ready;
	gchar                  *shot;
	gfloat                  health;
	LfxDifficulty           difficulty;
	gint                    ammo;
	gint                    reserve;
	LfxAmmo                 bank;
	gfloat                  reload_wait;
	gfloat                  repeat_wait;
	gfloat                  view_time;
	gfloat                  shot_time;
	gfloat                  hit_time;
	gfloat                  notice_time;
	gint                    hud_xy[19][2];
	guint8                  hud_fill[3][4];
	gboolean                hud_ready;
	gfloat                  armor;
	gchar                   notice[128];
	GPtrArray              *effects; /* borrowed only during a window tick */
	gfloat                  pain_wait;
	gfloat                  stride;
	gboolean                left_step;
	gboolean                walking;
	gboolean                menu_play;
	gboolean                paused;
	gint                    pause_row;
	gint                    slot_action;
	gchar                   pause_status[128];
	gint                    rockets;
	GPtrArray              *inventory;
	guint                   weapon;
	const gchar            *weapon_name;
	gboolean                cycle_latch;
	gboolean                credits;
	gboolean                dead;
	gboolean                in_vehicle;
	gboolean                flying;
	gboolean                submarine;
	gboolean                aircraft;
	gboolean                driving;
	gboolean                apc;
	gboolean                driller;
	gboolean                parked;
	guint                   ground_index;
	gfloat                  hull;
	gfloat                  max_hull;
	gint                    cannon_ammo;
	gfloat                  cannon_wait;
	gfloat                  exit_delay;
	guint                   exit_trigger;
	gint                    train_event;
	GHashTable             *goals;
	gfloat                  vehicle[3];
	GArray                 *holes;
	gchar                  *save_path;
	gboolean                door_closed;
	gboolean                use_latch;
	gboolean                blast_latch;
	gboolean                vehicle_latch;
	gboolean                save_latch;
	gboolean                load_latch;
	LfxMove                 wish;
	gboolean                wish_fire;
	gboolean                wish_use;
	gboolean                wish_blast;
	gboolean                wish_vehicle;
	gboolean                wish_save;
	gboolean                wish_load;
	gboolean                wish_jump;
	gboolean                jump_latch;
	gboolean                fire_latch;
	gboolean                alt_latch, suppressed;
	gfloat                  switch_left, charge_wait, detonator_left;
	LfxCharge               charges[16];
	guint                   n_charges;
	gfloat                  vy;
	gboolean                grounded;
	gboolean                have_footing;
	gfloat                  footing[3];
	gboolean                have_previous;
	gfloat                  previous_footing[3];
	gboolean                climbing;
	gboolean                descending;
	gboolean                step_blocked;
	gboolean                mantle_set;
	gboolean                mantle_have;
	gfloat                  mantle_x;
	gfloat                  mantle_z;
	/*
	 * Life of each hostile at the end of the previous tick.  A
	 * When_Dead event fires only when a shot drops one of these
	 * from above zero.  A corpse the file already stored does not.
	 */
	GArray                 *hostile_life;

};

G_DEFINE_FINAL_TYPE(LfxSession, lfx_session, G_TYPE_OBJECT)

static void
rebind_body(LfxSession *self)
{
	LrgCollisionMesh *world;

	if (self->level == NULL) {
		return;
	}
	g_clear_object(&self->body);
	world = lfx_level_collision(self->level, NULL);
	if (world == NULL) {
		return;
	}
	self->body = lrg_character_controller_new(self->driving ? 0.9f : CAPSULE_RADIUS,
		self->crouched && !self->in_vehicle ? CROUCH_HEIGHT : CAPSULE_HEIGHT);
	lrg_character_controller_set_step_height(self->body, STEP_HEIGHT);
	lrg_character_controller_set_max_slope(self->body, MAX_SLOPE);
	lrg_character_controller_set_world(self->body, world);
}

static void
lfx_session_dispose(GObject *object)
{
	LfxSession *self;

	self = LFX_SESSION(object);

	g_clear_object(&self->body);
	g_clear_object(&self->shell);
	g_clear_object(&self->install);
	g_clear_object(&self->campaign);
	g_clear_pointer(&self->entry.goals, g_hash_table_unref);
	g_clear_pointer(&self->goals, g_hash_table_unref);
	g_clear_object(&self->level);
	G_OBJECT_CLASS(lfx_session_parent_class)->dispose(object);
}

static void
lfx_session_finalize(GObject *object)
{
	LfxSession *self;

	self = LFX_SESSION(object);
	g_free(self->shot);
	g_clear_pointer(&self->inventory, g_ptr_array_unref);
	g_free(self->save_path);
	g_free(self->screenshot);
	if (self->holes != NULL) {
		g_array_unref(self->holes);
	}
	if (self->hostile_life != NULL) {
		g_array_unref(self->hostile_life);
	}
	G_OBJECT_CLASS(lfx_session_parent_class)->finalize(object);
}

static void
lfx_session_class_init(LfxSessionClass *klass)
{
	G_OBJECT_CLASS(klass)->dispose = lfx_session_dispose;
	G_OBJECT_CLASS(klass)->finalize = lfx_session_finalize;
}

/* Keep one owned name per pickup class. The HUD, renderer and
 * hitscan all borrow the selected inventory entry. */
static gboolean
is_charge(const gchar *name)
{
	return name && (!g_ascii_strcasecmp(name, "Remote Charge") ||
		!g_ascii_strcasecmp(name, "Remote Charges"));
}

/* Pistol and machine pistol have independent clips but share 12mm rounds. */
static guint
ammo_slot(const gchar *name)
{
	guint i;

	for (i = 0; name && i < G_N_ELEMENTS(ammo_slots); i++) {
		if (!g_ascii_strcasecmp(name, ammo_slots[i])) {
			return i;
		}
	}
	return 0;
}

static guint
reserve_slot(guint slot)
{
	return slot == 2 ? 1 : slot;
}

/* Commit the live counters before looking at another weapon or saving. */
static void
store_ammo(LfxSession *self)
{
	if (self->weapon_name) {
		guint slot = ammo_slot(self->weapon_name);

		self->bank.loaded[slot] = self->ammo;
		self->bank.spare[reserve_slot(slot)] = self->reserve;
	}
}

static void
read_ammo(LfxSession *self)
{
	guint slot = ammo_slot(self->weapon_name);

	self->ammo = self->weapon_name ? self->bank.loaded[slot] : 0;
	self->reserve = self->weapon_name ? self->bank.spare[reserve_slot(slot)] : 0;
}

static void
select_weapon(
	LfxSession *self,
	guint       index
){
	if (!self->inventory->len) {
		self->weapon = 0;
		self->weapon_name = NULL;
		return;
	}
	if (self->weapon_name && self->weapon == index) {
		return;
	}
	store_ammo(self);
	self->weapon = index;
	self->weapon_name = g_ptr_array_index(self->inventory, index);
	read_ammo(self);
	self->switch_left = self->detonator_left = 0;
	self->shot_time = 0.0f;
	self->repeat_wait = 0.0f;
}

/* Slot 1 prefers a supplied rifle, then the first supplied firearm. */
static void
select_primary(LfxSession *self)
{
	guint i, primary = 0;
	gboolean found = FALSE;

	store_ammo(self);
	for (i = 0; i < self->inventory->len; i++) {
		const gchar *name = self->inventory->pdata[i];
		guint slot = ammo_slot(name);

		if (!self->bank.loaded[slot] && !self->bank.spare[reserve_slot(slot)]) {
			continue;
		}
		if (!g_ascii_strcasecmp(name, "Assault Rifle")) {
			primary = i;
			break;
		}
		if (!found && g_ascii_strcasecmp(name, "Riot Stick") &&
			!is_charge(name) && g_ascii_strcasecmp(name, "Rocket Launcher")) {
			primary = i;
			found = TRUE;
		}
	}
	select_weapon(self, primary);
}

/* Apply entry commands before the first simulation frame, including retry. */
static void
entry_loadout(LfxSession *self)
{
	if (lfx_level_starts_unarmed(self->level)) {
		self->weapon_name = NULL;
		g_ptr_array_set_size(self->inventory, 0);
		memset(&self->bank, 0, sizeof(self->bank));
		self->ammo = self->reserve = self->rockets = 0;
		self->suppressed = FALSE;
	}
	select_primary(self);
}

static void
equip_pickup(
	LfxSession  *self,
	const gchar *name
){
	guint i;

	for (i = 0; i < self->inventory->len; i++) {
		if (g_ascii_strcasecmp(g_ptr_array_index(self->inventory, i), name) == 0) {
			break;
		}
	}
	if (i == self->inventory->len) {
		g_ptr_array_add(self->inventory, g_strdup(name));
	}
	select_weapon(self, i);
}

static void
lfx_session_init(LfxSession *self)
{
	lfx_options_reset(&self->options);
	self->train_event = -1;
	self->goals = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	self->install = NULL;
	self->shell = NULL;
	self->level = NULL;
	self->frames = 0;
	self->width = 0;
	self->height = 0;
	self->ran_width = 0;
	self->ran_height = 0;
	self->screenshot = NULL;
	self->shot_written = FALSE;
	self->body = NULL;
	self->shot = NULL;
	self->yaw = 0.0f;
	self->pitch = 0.0f;
	self->look_ready = FALSE;
	self->health = 100.0f;
	self->difficulty = LFX_DIFFICULTY_MEDIUM;
	self->bank.loaded[0] = 30;
	self->bank.spare[0] = 200;
	self->reload_wait = 0.0f;
	self->rockets = 4;
	self->inventory = g_ptr_array_new_with_free_func(g_free);
	equip_pickup(self, "Assault Rifle");
	self->credits = FALSE;
	self->dead = FALSE;
	self->in_vehicle = FALSE;
	self->holes = g_array_new(FALSE, FALSE, sizeof(gfloat) * 4);
	self->hostile_life = g_array_new(FALSE, FALSE, sizeof(gfloat));
	self->save_path = g_strdup("librefaction-save.txt");
	self->door_closed = TRUE;
	self->use_latch = FALSE;
	self->blast_latch = FALSE;
	self->vehicle_latch = FALSE;
	self->save_latch = FALSE;
	self->load_latch = FALSE;
	self->wish = LFX_MOVE_NONE;
	self->wish_fire = FALSE;
	self->wish_use = FALSE;
	self->wish_blast = FALSE;
	self->wish_vehicle = FALSE;
	self->wish_save = FALSE;
	self->wish_load = FALSE;
	self->wish_jump = FALSE;
	self->jump_latch = FALSE;
	self->vy = 0.0f;
	self->grounded = TRUE;
	self->step_blocked = FALSE;
}

LfxSession *
lfx_session_new(LfxLevel *level)
{
	LfxSession *self;

	g_return_val_if_fail(LFX_IS_LEVEL(level), NULL);
	self = g_object_new(LFX_TYPE_SESSION, NULL);
	self->level = g_object_ref(level);
	entry_loadout(self);
	/*
	 * A direct --level launch has no menu, but the HUD still needs
	 * ui.vpp.  The level already knows the install root.
	 */
	if (lfx_level_from_install(level)) {
		g_autoptr(GError) error = NULL;
		const gchar *root;

		root = lfx_level_install_root(level);
		if (root != NULL) {
			self->install = lfx_install_new(root, LFX_INSTALL_SOURCE_CLI, "level", &error);
			if (self->install != NULL) {
				self->shell = lfx_shell_new(self->install);
			}
		}
	}
	return self;
}

LfxSession *
lfx_session_new_menu(LfxInstall *install)
{
	LfxSession *self;

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	self = g_object_new(LFX_TYPE_SESSION, NULL);
	self->install = g_object_ref(install);
	self->shell = lfx_shell_new(install);
	return self;
}

LfxShell *
lfx_session_get_shell(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	return self->shell;
}

LfxLevel *
lfx_session_get_level(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	return self->level;
}

void
lfx_session_set_frames(
	LfxSession *self,
	gint        frames
){
	g_return_if_fail(LFX_IS_SESSION(self));
	self->frames = frames;
}

void
lfx_session_set_size(
	LfxSession *self,
	gint        width,
	gint        height
){
	g_return_if_fail(LFX_IS_SESSION(self));
	self->width = width;
	self->height = height;
}

void
lfx_session_set_screenshot(
	LfxSession  *self,
	const gchar *path
){
	g_return_if_fail(LFX_IS_SESSION(self));
	g_free(self->screenshot);
	self->screenshot = g_strdup(path);
}

gint
lfx_session_get_width(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), 0);
	return self->ran_width > 0 ? self->ran_width : self->width;
}

gint
lfx_session_get_height(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), 0);
	return self->ran_height > 0 ? self->ran_height : self->height;
}

static void
look_vector(
	LfxSession *self,
	gfloat     *x,
	gfloat     *y,
	gfloat     *z
){
	*x = cosf(self->pitch) * sinf(self->yaw);
	*y = sinf(self->pitch);
	*z = cosf(self->pitch) * cosf(self->yaw);
}

static gchar *
banner_text(LfxSession *self)
{
	if (self->reload_wait > 0) {
		return g_strdup("Reloading...");
	}
	if (self->notice_time > 0) {
		return g_strdup(self->notice);
	}
	if (self->holstered && !self->in_vehicle) {
		return g_strdup("Holstered");
	}
	if (!self->in_vehicle && self->weapon_name && !is_charge(self->weapon_name) &&
		!self->ammo && g_ascii_strcasecmp(self->weapon_name, "Riot Stick")) {
		if (!self->reserve) {
			return g_strdup("Out of ammunition");
		}
		return g_strdup_printf("%s  Reload", self->family ?
			lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_UP) : "R");
	}
	return NULL;
}

/*
 * Read the bound framebuffer.  The caller must have cleared that target
 * and drawn into it.  Color and depth are both captured so a private
 * display smoke can be inspected without opening the session display.
 * The PNG is the color image; the log line records both ranges.
 */
static void
paint_rgba_into_mask(
	guint8       *dest,
	gint          dest_w,
	gint          dest_h,
	const guint8 *src,
	gint          src_w,
	gint          src_h,
	gint          dest_x,
	gint          dest_y,
	gint          box_w,
	gint          box_h,
	gboolean      honor_alpha
){
	gint y;
	gint x;

	if (dest == NULL || src == NULL || src_w <= 0 || src_h <= 0 || box_w <= 0 || box_h <= 0) {
		return;
	}
	for (y = 0; y < box_h; y++) {
		gint dy;
		gint sy;

		dy = dest_y + y;
		if (dy < 0 || dy >= dest_h) {
			continue;
		}
		sy = y * src_h / box_h;
		if (sy >= src_h) {
			sy = src_h - 1;
		}
		for (x = 0; x < box_w; x++) {
			gint dx;
			gint sx;
			const guint8 *texel;

			dx = dest_x + x;
			if (dx < 0 || dx >= dest_w) {
				continue;
			}
			sx = x * src_w / box_w;
			if (sx >= src_w) {
				sx = src_w - 1;
			}
			texel = src + ((gsize)sy * (gsize)src_w + (gsize)sx) * 4;
			/* Keep black shading black. Blend translucent button
			 * wells over the background and retain HUD transparency. */
			if (honor_alpha && texel[3] < 16) {
				continue;
			}
			{
				guint8 *pixel;
				guint alpha, j;

				pixel = dest + ((gsize)dy * (gsize)dest_w + (gsize)dx) * 4;
				alpha = honor_alpha ? texel[3] : 255;
				if (alpha < 255 && pixel[3] == 255) {
					for (j = 0; j < 3; j++) {
						pixel[j] = (texel[j] * alpha + pixel[j] * (255 - alpha)) / 255;
					}
				} else {
					memcpy(pixel, texel, 3);
					pixel[3] = alpha;
				}
			}
		}
	}
}

static void
paint_rgba_into(
	guint8       *dest,
	gint          dest_w,
	gint          dest_h,
	const guint8 *src,
	gint          src_w,
	gint          src_h,
	gint          dest_x,
	gint          dest_y,
	gint          box_w,
	gint          box_h
){
	paint_rgba_into_mask(dest, dest_w, dest_h, src, src_w, src_h, dest_x, dest_y, box_w, box_h, TRUE);
}

static void
composite_menu_art(
	LfxSession *self,
	guint8     *rgba,
	gint        width,
	gint        height
){
	const guint8 *art;
	gsize art_size;
	gint aw;
	gint ah;
	guint8 *decoded;

	if (self == NULL || self->shell == NULL || self->level != NULL) {
		return;
	}
	if (lfx_shell_get_mode(self->shell) != LFX_SHELL_MENU
		&& lfx_shell_get_mode(self->shell) != LFX_SHELL_DIFFICULTY
		&& lfx_shell_get_mode(self->shell) != LFX_SHELL_MULTI
		&& lfx_shell_get_mode(self->shell) != LFX_SHELL_LOAD) {
		return;
	}
	art = lfx_shell_menu_art(self->shell, "mars_background.tga", &art_size);
	decoded = art != NULL ? lfx_image_decode_rgba(art, art_size, &aw, &ah, NULL) : NULL;
	if (decoded != NULL) {
		paint_rgba_into(rgba, width, height, decoded, aw, ah, 0, 0, width, height);
		g_free(decoded);
	}
	/*
	 * Keep the choices on the left and the title on the right. The
	 * buttons are painted first.  The plate is painted next,
	 * opaque, because the 1555 high bit is clear on the metal.
	 * The words are stamped last so they stay readable on the
	 * part of each bar the plate does not cover.
	 */
	{
		const gchar *labels[6];
		gchar *owned[6];
		gint n_rows;
		gint selected;
		guint i;
		gint row_y0;
		gint row_y;
		gint row_x;
		gint row_w;
		gint row_h;
		LfxMenuLayout box;
		gint row_step;

		memset(owned, 0, sizeof(owned));
		n_rows = 6;
		selected = lfx_shell_get_cursor(self->shell);
		if (selected < 0) {
			selected = 0;
		}
		if (lfx_shell_get_mode(self->shell) == LFX_SHELL_LOAD) {
			n_rows = LFX_SAVE_SLOTS;
			selected = lfx_shell_get_sub_cursor(self->shell);
			for (i = 0; i < LFX_SAVE_SLOTS; i++) {
				labels[i] = owned[i] = lfx_slot_label(i);
			}
		} else if (lfx_shell_get_mode(self->shell) == LFX_SHELL_DIFFICULTY) {
			n_rows = 3;
			selected = lfx_shell_get_sub_cursor(self->shell);
			owned[0] = lfx_shell_menu_label(self->shell, 85);
			owned[1] = lfx_shell_menu_label(self->shell, 86);
			owned[2] = lfx_shell_menu_label(self->shell, 87);
			labels[0] = owned[0] != NULL ? owned[0] : "Easy";
			labels[1] = owned[1] != NULL ? owned[1] : "Medium";
			labels[2] = owned[2] != NULL ? owned[2] : "Hard";
		} else if (lfx_shell_get_mode(self->shell) == LFX_SHELL_MULTI) {
			n_rows = 2;
			selected = lfx_shell_get_sub_cursor(self->shell);
			owned[0] = lfx_shell_menu_label(self->shell, 974);
			owned[1] = lfx_shell_menu_label(self->shell, 975);
			labels[0] = owned[0] != NULL ? owned[0] : "Deathmatch";
			labels[1] = owned[1] != NULL ? owned[1] : "Capture the Flag";
		} else {
			owned[0] = lfx_shell_menu_label(self->shell, 42);
			owned[1] = lfx_shell_menu_label(self->shell, 986);
			owned[2] = lfx_shell_menu_label(self->shell, 845);
			owned[3] = lfx_shell_menu_label(self->shell, 48);
			owned[4] = lfx_shell_menu_label(self->shell, 791);
			labels[0] = owned[0] != NULL ? owned[0] : "NEW GAME";
			labels[1] = owned[1] != NULL ? owned[1] : "Load Game";
			labels[2] = owned[2] != NULL ? owned[2] : "Multiplayer";
			labels[3] = owned[3] != NULL ? owned[3] : "TRAINING";
			labels[4] = "Options";
			labels[5] = owned[4] != NULL ? owned[4] : "Quit Red Faction";
		}
		if (selected >= n_rows) {
			selected = 0;
		}
		/*
		 * button.tga is 204x61.  Keep that ratio.  The column
		 * starts under the plate's right edge. The well and the lamp
		 * stay on Mars, past that edge.
		 */
		box = lfx_menu_layout(width, height, n_rows);
		row_h = box.height;
		row_w = box.width;
		row_x = box.x;
		row_step = box.gap;
		row_y0 = box.y;
		row_y = row_y0;
		for (i = 0; i < (guint)n_rows; i++) {
			const guint8 *button;
			gsize button_size;
			guint8 *button_rgba;
			gint bw;
			gint bh;
			const gchar *button_name;

			/* The selected member is only the illuminated insert.
			 * The normal button supplies the bezel on every row. */
			if ((gint)i == selected) {
				button = lfx_shell_menu_art(self->shell, "button.tga", &button_size);
				button_rgba = button ? lfx_image_decode_rgba(button, button_size, &bw, &bh, NULL) : NULL;
				if (button_rgba) {
					paint_rgba_into(rgba, width, height, button_rgba, bw, bh,
						row_x, row_y, row_w, row_h);
					g_free(button_rgba);
				}
			}
			button_name = (gint)i == selected ? "button_selected.tga" : "button.tga";
			button = lfx_shell_menu_art(self->shell, button_name, &button_size);
			button_rgba = button != NULL
				? lfx_image_decode_rgba(button, button_size, &bw, &bh, NULL)
				: NULL;
			if (button_rgba != NULL) {
				/* The highlighted TGA has RGB only, with a black key. */
				if (button_size >= 18 && button[16] == 24) {
					gint p;

					for (p = 0; p < bw * bh; p++) {
						guint8 *pixel = button_rgba + p * 4;

						if (!(pixel[0] | pixel[1] | pixel[2])) {
							pixel[3] = 0;
						}
					}
				}
				paint_rgba_into(
					rgba,
					width,
					height,
					button_rgba,
					bw,
					bh,
					row_x,
					row_y,
					row_w,
					row_h
				);
				g_free(button_rgba);
			}
			row_y += row_h + row_step;
		}
		/*
		 * The plate covers the left of each bar.  Paint it before
		 * the words so the overlap stays and the stamp is not
		 * buried under the metal.
		 */
		art = lfx_shell_menu_art(self->shell, "main_title.vbm", &art_size);
		decoded = art != NULL ? lfx_image_decode_rgba(art, art_size, &aw, &ah, NULL) : NULL;
		if (decoded != NULL && aw > 0) {
			gint title_w;
			gint title_h;
			gint title_x;
			gint title_y;

			/*
			 * The decoder already has row 0 at the top.  The plate
			 * is painted opaque because the 1555 high bit is clear
			 * on the metal.  The pickaxe and the word stay the
			 * install texels.
			 */
			/*
			 * Cap the plate so its right edge lands on the left
			 * quarter of the button column.  A wider plate covers
			 * the wells.
			 */
			title_h = height;
			title_w = MIN(title_h * aw / ah, width - row_w);
			title_h = title_w * ah / aw;
			title_x = row_w;
			title_y = (height - title_h) / 2;
			paint_rgba_into_mask(
				rgba,
				width,
				height,
				decoded,
				aw,
				ah,
				title_x,
				title_y,
				title_w,
				title_h,
				FALSE
			);
			g_free(decoded);
			decoded = NULL;
		}
		/*
		 * Stamp into the well that remains past the plate and
		 * before the lamp.  The selected row uses the warm ink
		 * because white disappears on the red fill.
		 */
		row_y = row_y0;
		for (i = 0; i < (guint)n_rows; i++) {
			canvas_label(rgba, width, height, labels[i], row_x + row_w * 21 / 100,
				row_y + row_h / 4, row_w * 56 / 100, row_h / 2,
				(gint)i == selected ? (Color){ 255, 230, 180, 255 } : WHITE);
			row_y += row_h + row_step;
		}
		for (i = 0; i < G_N_ELEMENTS(owned); i++) {
			g_free(owned[i]);
		}
	}
}

/* The PC tables position the left and right clusters relative to the
 * respective screen edges. Read the base layout once per session. */
static void
read_hud_layout(LfxSession *self)
{
	const guint8 *bytes;
	gsize size;
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	gboolean active = FALSE;
	guint i;

	bytes = lfx_level_resolve_member(self->level, "tables.vpp", "hud.tbl", &size);
	if (!bytes) {
		return;
	}
	text = g_strndup((const gchar *)bytes, size);
	lines = g_strsplit(text, "\n", -1);
	for (i = 0; lines[i]; i++) {
		gchar *line = g_strstrip(lines[i]);
		gint id, x, y;
		gchar key[12];
		gint r, g, b, a;

		if (sscanf(line, "$HUD %11s color: { %d, %d, %d, %d", key, &r, &g, &b, &a) == 5) {
			id = !strcmp(key, "full") ? 0 : !strcmp(key, "mid") ? 1 : !strcmp(key, "low") ? 2 : -1;
			if (id >= 0) {
				self->hud_fill[id][0] = CLAMP(r, 0, 255);
				self->hud_fill[id][1] = CLAMP(g, 0, 255);
				self->hud_fill[id][2] = CLAMP(b, 0, 255);
				self->hud_fill[id][3] = CLAMP(a, 0, 255);
			}
		} else if (*line == '#') {
			active = g_str_has_prefix(line, "#640x480");
		} else if (active && sscanf(line, "%d%d%d", &id, &x, &y) == 3
			&& id >= 0 && id < 19 && x >= 0 && x <= 640 && y >= 0 && y <= 480) {
			self->hud_xy[id][0] = x;
			self->hud_xy[id][1] = y;
		}
	}
	self->hud_ready = TRUE;
}

/* A negative slot centres a reticle on the camera ray. */
static void
hud_bitmap(
	LfxSession *self,
	guint8 *rgba,
	gint width,
	gint height,
	const gchar *name,
	gint slot
){
	const guint8 *bytes;
	gsize size;
	g_autofree guint8 *pixels = NULL;
	gint w, h, x, y, scale;

	bytes = lfx_level_resolve_member(self->level, "ui.vpp", name, &size);
	if (!bytes) {
		return;
	}
	pixels = lfx_image_decode_rgba(bytes, size, &w, &h, NULL);
	if (!pixels) {
		return;
	}
	/* Yellow identifies the filled part of the gauge, including the
	 * backdrop behind the digits. Use the table's translucent tint. */
	if (slot == 0 || slot == 3 || slot == 6 || slot == 14) {
		gint clip, limit, value;
		const guint8 *color;
		gsize i;

		lfx_level_ammo_limits(self->level, self->weapon_name, &clip, &limit);
		value = slot == 0 ? (gint)lfx_session_get_health(self) :
			slot == 3 ? (gint)self->armor : slot == 14 ? self->rockets * 100 / MAX(1, limit) :
			MIN(1000000, lfx_session_get_ammo(self)) * 100 / MAX(1, clip ? clip : limit);
		color = self->hud_fill[value > 50 ? 0 : value > 20 ? 1 : 2];

		for (i = 0; color[3] && i < (gsize)w * h; i++) {
			guint8 *p = pixels + i * 4;

			if (p[0] > 200 && p[1] > 200 && p[2] < 32) {
				memcpy(p, color, 3);
				p[3] = p[3] * color[3] / 255;
			}
		}
	}
	scale = MAX(1, MIN(width / 640, height / 480));
	x = slot < 0 ? (width - w * scale) / 2 :
		(slot >= 6 ? width - 640 * scale : 0) + self->hud_xy[slot][0] * scale;
	y = slot < 0 ? (height - h * scale) / 2 : self->hud_xy[slot][1] * scale;
	paint_rgba_into(rgba, width, height, pixels, w, h, x, y, w * scale, h * scale);
}

/* Draw the suit, body, weapon-specific ammunition indicator and values
 * with the local font. The selection icon is not an ammunition glyph. */
static void
composite_hud_art(
	LfxSession *self,
	guint8     *rgba,
	gint        width,
	gint        height
){
	const gchar *icon, *weapon;
	gchar name[64];
	gint values[4], scale, i;
	gint slots[] = { 1, 4, 9, 11 };
	gboolean rocket, launcher, melee;

	if (self == NULL || self->level == NULL || self->shell == NULL) {
		return;
	}
	if (!self->hud_ready) {
		read_hud_layout(self);
	}
	scale = MAX(1, MIN(width / 640, height / 480));
	weapon = lfx_session_get_weapon(self);
	rocket = !self->in_vehicle && is_charge(weapon);
	launcher = rocket || !g_ascii_strcasecmp(weapon, "Rocket Launcher");
	melee = !self->in_vehicle && (!*weapon || !g_ascii_strcasecmp(weapon, "Riot Stick"));
	values[0] = (gint)ceilf(lfx_session_get_health(self));
	values[1] = (gint)ceilf(self->armor);
	values[2] = rocket ? self->rockets : lfx_session_get_ammo(self);
	values[3] = self->reserve;
	g_snprintf(name, sizeof(name), "health%d_0.tga", values[0] / 10 * 10);
	hud_bitmap(self, rgba, width, height, name, 0);
	g_snprintf(name, sizeof(name), "enviro%d_0.tga", values[1] / 10 * 10);
	hud_bitmap(self, rgba, width, height, name, 3);
	if (!melee) {
		icon = launcher ? "rocket_0.tga" : !g_ascii_strcasecmp(weapon, "Shotgun") ? "shotgun_0.tga" :
			!g_ascii_strcasecmp(weapon, "Sniper Rifle") ? "fifty_cal_0.tga" :
			!g_ascii_strcasecmp(weapon, "Flamethrower") ? "gas_canister_0.tga" :
			!g_ascii_strcasecmp(weapon, "rail_gun") ? "aluminum_slug_0.tga" : "bullet_icon_0.tga";
		hud_bitmap(self, rgba, width, height, rocket ? "noclip_ammo_bar_0.tga" : "ammo_bar_0.tga", rocket ? 14 : 6);
		hud_bitmap(self, rgba, width, height, values[2] ? "ammo_signal_green_0.tga" : "ammo_signal_red_0.tga", rocket ? 15 : 7);
		hud_bitmap(self, rgba, width, height, icon, rocket ? 16 : 8);
	}
	if (!self->dead && *weapon) {
		hud_bitmap(self, rgba, width, height, self->apc ? "reticle_apc_0.tga" :
			launcher ? "reticle_rocket_0.tga" : "reticle_0.tga", -1);
	}
	if (rocket) {
		slots[2] = 17;
	}
	for (i = 0; i < (melee ? 2 : rocket || self->in_vehicle ? 3 : 4); i++) {
		gint id = slots[i];
		gint h = self->hud_xy[id + 1][1] * scale;
		gint x, y;

		g_snprintf(name, sizeof(name), "%d", values[i]);
		x = (i < 2 ? 0 : width - 640 * scale) + self->hud_xy[id][0] * scale;
		y = self->hud_xy[id][1] * scale;
		canvas_label(rgba, width, height, name, x, y, self->hud_xy[id + 1][0] * scale, h,
			(Color){ 255, 255, 200, 255 });
	}
}

static gboolean
export_frame(
	LfxSession  *self,
	const gchar *path,
	gint         width,
	gint         height,
	GError     **error
){
	guint8 *rgba;
	gsize n;
	g_autoptr(GrlImage) image = NULL;
	LfxGlInt bound;
	gint row;

	bound = 0;
	glGetIntegerv(LFX_GL_DRAW_FRAMEBUFFER_BINDING, &bound);
	if (bound == 0) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_IO, "screenshot framebuffer is the window");
		return FALSE;
	}
	n = (gsize)width * (gsize)height;
	rgba = g_new(guint8, n * 4);
	glPixelStorei(LFX_GL_PACK_ALIGNMENT, 1);
	glReadPixels(0, 0, width, height, LFX_GL_RGBA, LFX_GL_UNSIGNED_BYTE, rgba);

	/*
	 * glReadPixels origin is the bottom left.  Flip so the PNG matches
	 * the view the player sees.
	 */
	for (row = 0; row < height / 2; row++) {
		gint top;
		gint bot;
		gint col;

		top = row * width;
		bot = (height - 1 - row) * width;
		for (col = 0; col < width; col++) {
			guint8 tmp[4];
			gsize a;
			gsize b;

			a = (gsize)(top + col) * 4;
			b = (gsize)(bot + col) * 4;
			memcpy(tmp, rgba + a, 4);
			memcpy(rgba + a, rgba + b, 4);
			memcpy(rgba + b, tmp, 4);
		}
	}

	/*
	 * draw_view already wrote the menu and the HUD into this
	 * framebuffer with the same composite.  Reading the pixels is
	 * the frame the player sees.  A second composite here would
	 * paint the plate twice.
	 */

	image = grl_image_new_from_pixels(
		width,
		height,
		GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
		rgba
	);
	g_free(rgba);
	if (image == NULL || !grl_image_export(image, path)) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_IO, "could not write %s", path);
		return FALSE;
	}
	/*
	 * The owned FBO's depth texture is the attachment we created.
	 * Read it while that FBO is still bound.  A window depth read on
	 * this driver is the uncleared 0.97 band and is not this value.
	 */
	{
		gfloat *depth;
		gfloat dmin;
		gfloat dmax;
		gsize i;
		guint drawn;
		gboolean have;

		depth = g_new(gfloat, n);
		glReadPixels(0, 0, width, height, LFX_GL_DEPTH_COMPONENT, LFX_GL_FLOAT, depth);
		dmin = 1.0f;
		dmax = 0.0f;
		have = FALSE;
		drawn = 0;
		for (i = 0; i < n; i++) {
			if (depth[i] >= 1.0f) {
				continue;
			}
			drawn++;
			if (!have || depth[i] < dmin) {
				dmin = depth[i];
			}
			if (!have || depth[i] > dmax) {
				dmax = depth[i];
			}
			have = TRUE;
		}
		g_free(depth);
		if (!have) {
			g_print("depth none (cleared far plane only)\n");
		} else {
			g_print("depth %.4f %.4f pixels %u/%u\n", dmin, dmax, drawn, (guint)n);
		}
	}
	/*
	 * The nearby draw counts LOD headers past the first one that
	 * emitted triangles.  A start-room shot of a mesh with more
	 * than one LOD prints a count above zero.
	 */
	if (self->level != NULL) {
		g_print("later-lods %u\n", lfx_level_get_later_lods(self->level));
	}
	g_print("screenshot %s %dx%d\n", path, width, height);
	return TRUE;
}

/* Keep the HUD texture in the owning window's scope. A 4K HUD costs
 * 32 MiB per upload even when only a few small gauges are visible. */
typedef struct {
	guint texture;
	GHashTable *labels;
	LfxMovie *movie;
	Texture2D screen;
	Shader grade;
	gint width, height;
	gint health, armor, ammo, reserve, rockets;
	gboolean dead, hit, vehicle, apc;
	gchar *weapon;
} LfxOverlay;

static void
overlay_clear(LfxOverlay *overlay)
{
	if (overlay->screen.id) {
		UnloadTexture(overlay->screen);
		overlay->screen.id = 0;
	}
	if (overlay->grade.id) {
		UnloadShader(overlay->grade);
		overlay->grade.id = 0;
	}
	if (overlay->texture) {
		grl_rlgl_unload_texture(overlay->texture);
		overlay->texture = 0;
	}
	g_clear_pointer(&overlay->weapon, g_free);
	g_clear_pointer(&overlay->labels, g_hash_table_unref);
}

G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(LfxOverlay, overlay_clear)

/* Menu hover changes every frame. Cache only the gameplay overlay,
 * whose inputs are the displayed numbers, weapon and status flags. */
static gboolean
overlay_changed(LfxOverlay *overlay, LfxSession *self)
{
	const gchar *weapon = lfx_session_get_weapon(self);
	gint health = (gint)ceilf(lfx_session_get_health(self));
	gint armor = (gint)ceilf(self->armor);
	gint ammo = lfx_session_get_ammo(self);

	if (!self->level) {
		g_clear_pointer(&overlay->weapon, g_free);
		return TRUE;
	}
	if (overlay->texture && overlay->health == health && overlay->armor == armor &&
		overlay->ammo == ammo && overlay->reserve == self->reserve && overlay->rockets == self->rockets &&
		overlay->dead == self->dead && overlay->hit == (self->hit_time > 0) &&
		overlay->vehicle == self->in_vehicle && overlay->apc == self->apc &&
		!g_strcmp0(overlay->weapon, weapon)) {
		return FALSE;
	}
	g_set_str(&overlay->weapon, weapon);
	overlay->health = health;
	overlay->armor = armor;
	overlay->ammo = ammo;
	overlay->reserve = self->reserve;
	overlay->rockets = self->rockets;
	overlay->dead = self->dead;
	overlay->hit = self->hit_time > 0;
	overlay->vehicle = self->in_vehicle;
	overlay->apc = self->apc;
	return TRUE;
}

#include "lfx-options.inc"
#include "lfx-pause.inc"

/* A short duct can put the standing eye through its roof. Older saves
 * can even rest on the back of that roof. Collision normals face the
 * ray, so use the stored winding to distinguish an underside from a
 * walkable floor. Require a second surface below before looking down
 * into the passage. Never change the saved position or move a vehicle. */
gfloat
lfx_session_eye_y(LfxSession *self)
{
	gfloat base = self->feet[1];
	gfloat eye = self->crouched ? 0.9f : EYE_HEIGHT;
	gfloat origin[3] = { self->feet[0], base + 0.1f, self->feet[2] };
	const gfloat down[3] = { 0, -1, 0 };
	LrgCollisionMesh *mesh;
	LrgCollisionHit hit;
	gfloat roof;

	if (!self->level || self->in_vehicle) {
		return base + EYE_HEIGHT;
	}
	mesh = lfx_level_collision(self->level, NULL);
	if (mesh && lrg_collision_mesh_raycast(mesh, origin, down, 1.6f, &hit)) {
		if (fabsf(hit.normal[1]) > 0.85f && lfx_level_hit_ceiling(self->level, hit.triangle)) {
			gfloat floor_y;

			roof = hit.position[1];
			if (lfx_level_raycast(self->level, origin[0], roof - 0.05f, origin[2],
				0, -1, 0, 4, NULL, &floor_y, NULL, NULL) && roof - floor_y > 0.8f &&
				base - floor_y <= 3.25f) {
				return MIN(floor_y + eye, roof - 0.35f);
			}
		}
	}
	if (mesh) {
		const gfloat up[3] = { 0, 1, 0 };

		if (lrg_collision_mesh_raycast(mesh, origin, up, eye + 0.1f, &hit) &&
			lfx_level_hit_ceiling(self->level, hit.triangle)) {
			return CLAMP(hit.position[1] - 0.2f, base + 0.35f, base + eye);
		}
	}
	return base + eye;
}

/* The final interaction runs inside a collision-only room. Present a
 * terminal with the actual trigger distance, keeping movement and use
 * under player control. */
static gboolean
draw_terminal(LfxSession *self, GHashTable *labels)
{
	g_autoptr(GrlColor) panel = NULL;
	g_autoptr(GrlColor) accent = NULL;
	g_autoptr(GrlColor) text = NULL;
	g_autofree gchar *status = NULL;
	gfloat x, z, distance, angle;
	gint left, top, width;
	gboolean ready;

	if (!self->level || g_strcmp0(lfx_level_get_file_name(self->level), "L20S3.rfl") ||
		!lfx_level_get_n_triggers(self->level) || !lfx_level_get_n_events(self->level) ||
		g_strcmp0(lfx_level_event_kind(self->level, 0), "Defuse_Nuke")) {
		return FALSE;
	}
	lfx_level_trigger_position(self->level, 0, &x, NULL, &z, NULL);
	x -= self->feet[0];
	z -= self->feet[2];
	distance = hypotf(x, z);
	angle = remainderf(atan2f(x, z) - self->yaw, 2 * G_PI);
	ready = lfx_level_trigger_at(self->level, self->feet[0], self->feet[1] + 0.9f,
		self->feet[2], FALSE, NULL);
	status = g_strdup_printf("Console distance: %.1f m", distance);
	width = MIN(460, self->ran_width - 24);
	left = (self->ran_width - width) / 2;
	top = MAX(4, self->ran_height / 2 - 92);
	panel = grl_color_new(29, 37, 40, 255);
	accent = ready ? grl_color_new(112, 223, 154, 255) : grl_color_new(248, 170, 72, 255);
	text = grl_color_new(230, 234, 226, 255);
	grl_rlgl_disable_depth_test();
	grl_draw_rectangle(left, top, width, 184, panel);
	grl_draw_rectangle(left, top, width, 4, accent);
	hud_text(labels, "WARHEAD CONTROL", left + 16, top + 22, 24, accent);
	hud_text(labels, status, left + 16, top + 68, 18, text);
	hud_text(labels, ready ? TextFormat("Press %s to disarm", self->family ?
		lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN) : "E") : fabsf(angle) < 0.16f ?
		"Move forward" : angle > 0 ? "Turn right" : "Turn left", left + 16, top + 116, 22, text);
	if (self->paused) {
		draw_pause(self, labels);
	}
	rlDrawRenderBatchActive();
	grl_rlgl_enable_depth_test();
	return TRUE;
}

static void
draw_view(
	LfxOverlay   *cache,
	GrlCamera3D  *camera,
	GrlColor     *sky,
	GrlColor     *hud,
	LfxSession   *self,
	const gchar  *banner
){
	LfxCameraPose pose;
	gboolean cinematic = self->level && lfx_level_camera(self->level, &pose);

	/*
	 * Clear whatever framebuffer is bound.  lrg_window_clear() always
	 * clears the window, so a screenshot drawn into a render texture
	 * would read uncleared depth (a smooth gradient behind the camera).
	 */
	/*
	 * A 2.6 m floor under the default far plane of 4000 lands past
	 * window-z 1.0.  Pull the far plane in so the start room has a
	 * depth range in front of the camera.
	 */
	grl_rlgl_set_clip_planes(0.05, 200.0);
	if (cache->width != self->ran_width || cache->height != self->ran_height) {
		overlay_clear(cache);
		cache->width = self->ran_width;
		cache->height = self->ran_height;
	}
	if (!cache->labels) {
		cache->labels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_label);
	}
	grl_draw_clear_background(sky);
	if (cache->movie && cache->movie->player) {
		Texture2D tex = cache->movie->picture;
		gfloat scale = MIN((gfloat)cache->width / tex.width, (gfloat)cache->height / tex.height);
		gfloat w = tex.width * scale, h = tex.height * scale;

		grl_rlgl_disable_depth_test();
		ClearBackground(BLACK);
		DrawTexturePro(tex, (Rectangle){ 0, 0, tex.width, tex.height },
			(Rectangle){ (cache->width - w) / 2, (cache->height - h) / 2, w, h }, (Vector2){ 0, 0 }, 0, WHITE);
		if (lrg_video_player_get_position(cache->movie->player) < 4) {
			ui_text(cache->labels, self->family ? TextFormat("%s: Skip",
				lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) :
				"Esc: Skip", 18, cache->height - 42, 20, WHITE);
		}
		rlDrawRenderBatchActive();
		return;
	}
	if (self->credits) {
		gint x;
		gint y;

		x = MAX(16, self->ran_width / 2 - 160);
		y = MAX(16, self->ran_height / 2 - 48);
		hud_text(cache->labels, "Campaign complete", x, y, 30, hud);
		hud_text(cache->labels, "librefaction", x, y + 46, 20, hud);
		hud_text(cache->labels, self->menu_play ? TextFormat("%s: Menu", self->family ?
			lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN) : "Enter") :
			TextFormat("%s: Exit", self->family ?
			lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_MIDDLE_RIGHT) : "Esc"),
			x, y + 100, 18, hud);
		rlDrawRenderBatchActive();
		return;
	}
	if (draw_terminal(self, cache->labels)) {
		return;
	}
	grl_camera3d_begin(camera);
	grl_rlgl_disable_backface_culling();
	/* The level has +X to the right when looking along +Z. Reflect
	 * the world projection once, leaving UVs, collision and HUD intact.
	 * The first-person model already uses camera-relative axes. */
	if (self->level != NULL) {
		grl_rlgl_matrix_mode(GRL_RLGL_PROJECTION);
		grl_rlgl_push_matrix();
		grl_rlgl_scalef(-1.0f, 1.0f, 1.0f);
		grl_rlgl_matrix_mode(GRL_RLGL_MODELVIEW);
		lfx_level_draw_nearby(
			self->level,
			cinematic ? pose.eye[0] : self->feet[0],
			cinematic ? pose.eye[1] : lfx_session_eye_y(self),
			cinematic ? pose.eye[2] : self->feet[2],
			/* The cable span is longer than the indoor draw radius. */
			g_strcmp0(lfx_level_get_file_name(self->level), "L12S1.rfl") == 0 ? 220.0f : 80.0f
		);
		if (self->n_charges) {
			guint n;

			for (n = 0; n < self->n_charges; n++) {
				lfx_level_draw_charge(self->level, self->charges[n].pos, self->feet);
			}
		}
		rlDrawRenderBatchActive();
		grl_rlgl_matrix_mode(GRL_RLGL_PROJECTION);
		grl_rlgl_pop_matrix();
		grl_rlgl_matrix_mode(GRL_RLGL_MODELVIEW);
		if (!cinematic && !self->in_vehicle && !self->dead && !self->holstered && self->weapon_name) {
			const gchar *action;
			gfloat seconds;

			action = self->walking ? "run" : "idle";
			seconds = self->view_time;
			if (self->switch_left > 0) {
				action = self->suppressed ? "custom_start" : "custom_leave";
				seconds = (self->suppressed ? 1.83333f : 2.23333f) - self->switch_left;
			} else if (self->detonator_left > 0) {
				action = "fire";
				seconds = 0.5f - self->detonator_left;
			} else if (is_charge(self->weapon_name) && self->charge_wait > 0.15f) {
				action = "fire";
				seconds = 0.75f - self->charge_wait;
			} else if (self->reload_wait > 0) {
				action = "reload";
				seconds = 1.35f - self->reload_wait;
			} else if (self->shot_time > 0) {
				action = "fire";
				seconds = 0.2f - self->shot_time;
			}
			/* Preserve depth within the weapon while keeping walls
			 * outside the near depth range used for the hands. */
			rlDrawRenderBatchActive();
			glDepthRange(0.0, 0.05);
			lfx_level_draw_weapon(self->level, self->detonator_left > 0 ||
				(is_charge(self->weapon_name) && !self->rockets && self->charge_wait <= 0.15f) ? "Remote Charge Detonator" :
				self->suppressed && !g_ascii_strcasecmp(self->weapon_name, "12mm handgun") ? "Silenced 12mm Handgun" :
				self->weapon_name, action, seconds,
				self->feet[0], lfx_session_eye_y(self), self->feet[2], self->yaw, self->pitch);
			rlDrawRenderBatchActive();
			glDepthRange(0.0, 1.0);
		}
	}
	grl_camera3d_end(camera);
	if (self->level) {
		/* Tint the camera before grading and drawing HUD elements. */
		if (lfx_level_liquid_surface(self->level, cinematic ? pose.eye[0] : self->feet[0],
			cinematic ? pose.eye[1] : lfx_session_eye_y(self),
			cinematic ? pose.eye[2] : self->feet[2], NULL)) {
			DrawRectangle(0, 0, self->ran_width, self->ran_height, (Color){ 28, 96, 120, 65 });
			rlDrawRenderBatchActive();
		}
		grade_view(cache, self);
	}
	if (cinematic) {
		grl_rlgl_disable_depth_test();
		ui_text(cache->labels, self->family ? TextFormat("%s: Skip",
			lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) :
			"Esc: Skip", 18, cache->height - 42, 20, WHITE);
		rlDrawRenderBatchActive();
		return;
	}
	/*
	 * The PNG is this same buffer.  The menu is the install plate
	 * and the menu buttons. The HUD is the install health, ammo, and
	 * weapon members.  A 3D texel grid and a 16-step stamp are not
	 * that paint.  DrawTexture writes the window, which the owned
	 * FBO does not see.  This quad is the same batch the room uses,
	 * so the readback and the window get the same pixels.  A
	 * transparent texel leaves the room.
	 */
	if (self->ran_width > 0 && self->ran_height > 0 && self->shell != NULL) {
		guint8 *overlay;
		gsize pixels;
		guint tex_id;

		if (!overlay_changed(cache, self)) {
			goto draw_overlay;
		}
		pixels = (gsize)self->ran_width * (gsize)self->ran_height;
		overlay = g_new0(guint8, pixels * 4);
		composite_menu_art(self, overlay, self->ran_width, self->ran_height);
		composite_hud_art(self, overlay, self->ran_width, self->ran_height);
		/* Draw in the same overlay as the HUD so the weapon depth
		 * buffer cannot hide the reticle. Red diagonals confirm damage. */
		if (self->level && !self->dead && self->ran_width >= 32 && self->ran_height >= 32) {
			gint x, y;

			for (y = -12; y <= 12; y++) {
				for (x = -12; x <= 12; x++) {
					guint8 *pixel;
					gint r;

					r = MAX(ABS(x), ABS(y));
					pixel = overlay + 4 * ((self->ran_height / 2 + y) * self->ran_width + self->ran_width / 2 + x);
					if (self->hit_time > 0 && ABS(ABS(x) - ABS(y)) <= 1 && r >= 6) {
						memcpy(pixel, "\xff\x55\x33\xff", 4);
					}
				}
			}
		}
		if (cache->texture) {
			grl_rlgl_update_texture(cache->texture, 0, 0, self->ran_width, self->ran_height,
				GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, overlay);
		} else {
			cache->texture = grl_rlgl_load_texture(overlay, self->ran_width, self->ran_height,
				GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1);
		}
		g_free(overlay);
draw_overlay:
		tex_id = cache->texture;
		if (tex_id != 0) {
			gfloat w;
			gfloat h;

			w = (gfloat)self->ran_width;
			h = (gfloat)self->ran_height;
			rlDrawRenderBatchActive();
			grl_rlgl_matrix_mode(GRL_RLGL_PROJECTION);
			grl_rlgl_push_matrix();
			grl_rlgl_load_identity();
			grl_rlgl_ortho(0.0, (double)self->ran_width, (double)self->ran_height, 0.0, -1.0, 1.0);
			grl_rlgl_matrix_mode(GRL_RLGL_MODELVIEW);
			grl_rlgl_load_identity();
			grl_rlgl_disable_depth_test();
			rlSetTexture(tex_id);
			grl_rlgl_begin(GRL_RLGL_QUADS);
			grl_rlgl_color4ub(255, 255, 255, 255);
			grl_rlgl_tex_coord2f(0.0f, 0.0f);
			grl_rlgl_vertex2f(0.0f, 0.0f);
			grl_rlgl_tex_coord2f(1.0f, 0.0f);
			grl_rlgl_vertex2f(w, 0.0f);
			grl_rlgl_tex_coord2f(1.0f, 1.0f);
			grl_rlgl_vertex2f(w, h);
			grl_rlgl_tex_coord2f(0.0f, 1.0f);
			grl_rlgl_vertex2f(0.0f, h);
			grl_rlgl_end();
			rlSetTexture(0);
			rlDrawRenderBatchActive();
			grl_rlgl_enable_depth_test();
			grl_rlgl_matrix_mode(GRL_RLGL_PROJECTION);
			grl_rlgl_pop_matrix();
			grl_rlgl_matrix_mode(GRL_RLGL_MODELVIEW);
		}
	}
	if (!self->level) {
		grl_rlgl_disable_depth_test();
		grade_view(cache, self);
		if (self->editing_options) {
			draw_options(self, cache->labels);
		} else if (lfx_shell_has_pending_start(self->shell)) {
			hud_text(cache->labels, "Loading...", 16, self->ran_height - 40, 20, hud);
		} else if (lfx_shell_get_mode(self->shell) == LFX_SHELL_LOAD) {
			hud_text(cache->labels, TextFormat("Load Game   %s: Back", self->family ?
				lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) : "Esc"),
				16, self->ran_height - 40, 20, hud);
		} else if (self->family) {
			hud_text(cache->labels, TextFormat("%s: Select    %s: Back",
				lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN),
				lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)),
				16, self->ran_height - 32, 18, hud);
		}
		rlDrawRenderBatchActive();
		return;
	}
	grl_rlgl_disable_depth_test();
	if (banner && *banner) {
		hud_text(cache->labels, banner, 16, self->ran_height - 48, 20, hud);
	}
	if (self->dead) {
		gint x, y;

		x = MAX(16, self->ran_width / 2 - 150);
		y = MAX(16, self->ran_height / 2 - 30);
		hud_text(cache->labels, "You died", x, y, 30, hud);
		hud_text(cache->labels, self->family ? TextFormat("%s: Retry    %s: Pause",
			lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_RIGHT_FACE_DOWN),
			lrg_controller_get_button_glyph(self->family, GRL_GAMEPAD_BUTTON_MIDDLE_RIGHT)) :
			"Enter to retry    F9 to load", x, y + 40, 20, hud);
	} else if (LFX_PAD_HELD(&self->pad, LEFT_FACE_RIGHT) && !self->paused) {
		guint row;

		DrawRectangle(10, 80, MIN(440, self->ran_width - 20), 152, (Color){ 0, 0, 0, 190 });
		hud_text(cache->labels, "Recent messages", 18, 88, 20, hud);
		for (row = 0; row < G_N_ELEMENTS(self->messages); row++) {
			hud_text(cache->labels, self->messages[row], 18, 116 + row * 22, 17, hud);
		}
	}
	if (self->paused) {
		draw_pause(self, cache->labels);
	}
	rlDrawRenderBatchActive();
	grl_rlgl_enable_depth_test();
}

static void
choose_size(
	LfxSession *self,
	GrlWindow  *window
){
	gint monitor;
	gint width;
	gint height;

	if (self->width > 0 && self->height > 0) {
		self->ran_width = self->width;
		self->ran_height = self->height;
		return;
	}
	monitor = grl_window_get_current_monitor(window);
	width = grl_window_get_monitor_width(window, monitor);
	height = grl_window_get_monitor_height(window, monitor);
	if (width < 640 || height < 480) {
		width = 1280;
		height = 720;
	}
	if (width > MAX_WIDTH) {
		width = MAX_WIDTH;
	}
	if (height > MAX_HEIGHT) {
		height = MAX_HEIGHT;
	}
	self->ran_width = width;
	self->ran_height = height;
}

static void
step_look(LfxSession *self)
{
	g_autoptr(GrlVector2) delta = NULL;

	delta = grl_input_get_mouse_delta();
	if (delta == NULL) {
		return;
	}
	/*
	 * The first delta after the cursor lock is the warp to the window
	 * centre (half the framebuffer).  Applying it aims the camera at
	 * the floor before the player has moved the mouse.
	 */
	if (!self->look_ready) {
		self->look_ready = TRUE;
		return;
	}
	self->yaw += grl_vector2_get_x(delta) * MOUSE_SENS * self->options.value[LFX_MOUSE] / 100;
	self->pitch -= grl_vector2_get_y(delta) * MOUSE_SENS * self->options.value[LFX_MOUSE] / 100 *
		(self->options.value[LFX_INVERT] ? -1 : 1);
	if (self->pitch > MAX_PITCH) {
		self->pitch = MAX_PITCH;
	}
	if (self->pitch < -MAX_PITCH) {
		self->pitch = -MAX_PITCH;
	}
}

static LfxMove
keys_to_move(void)
{
	LfxMove move;

	move = LFX_MOVE_NONE;
	if (grl_input_is_key_down(GRL_KEY_W)) {
		move |= LFX_MOVE_FORWARD;
	}
	if (grl_input_is_key_down(GRL_KEY_S)) {
		move |= LFX_MOVE_BACK;
	}
	if (grl_input_is_key_down(GRL_KEY_D)) {
		move |= LFX_MOVE_RIGHT;
	}
	if (grl_input_is_key_down(GRL_KEY_A)) {
		move |= LFX_MOVE_LEFT;
	}
	if (grl_input_is_key_pressed(GRL_KEY_R)) {
		move |= LFX_MOVE_RELOAD;
	}
	if (grl_input_is_key_down(GRL_KEY_LEFT_SHIFT)) {
		move |= LFX_MOVE_SPRINT;
	}
	return move;
}

static gboolean
keys_to_jump(void)
{
	return grl_input_is_key_down(GRL_KEY_SPACE);
}

/*
 * Hold or release one key in the array the window's IsKeyDown reads.
 * PlayAutomationEvent is the only setter that does not need a window.
 */
static void
hold_key(
	gint     key,
	gboolean down
){
	AutomationEvent event;

	memset(&event, 0, sizeof(event));
	event.type = down ? LFX_INPUT_KEY_DOWN : LFX_INPUT_KEY_UP;
	event.params[0] = key;
	PlayAutomationEvent(event);
}

static void
hold_mouse(
	gint     button,
	gboolean down
){
	AutomationEvent event;

	memset(&event, 0, sizeof(event));
	event.type = down ? LFX_INPUT_MOUSE_DOWN : LFX_INPUT_MOUSE_UP;
	event.params[0] = button;
	PlayAutomationEvent(event);
}

/* Snapshot goal names separately so switches hit after entry can
 * be rolled back without discarding earlier campaign decisions. */
static void
remember_entry(LfxSession *self)
{
	LfxEntry *entry;
	GHashTableIter iter;
	gpointer key;

	entry = &self->entry;
	memcpy(entry->feet, self->feet, sizeof(entry->feet));
	entry->yaw = self->yaw;
	entry->pitch = self->pitch;
	entry->grounded = self->grounded;
	entry->flying = self->flying;
	entry->submarine = self->flying && self->submarine;
	entry->apc = self->driving && self->apc;
	entry->hull = self->hull;
	entry->max_hull = self->max_hull;
	entry->cannon_ammo = self->cannon_ammo;
	entry->rockets = self->rockets;
	store_ammo(self);
	entry->bank = self->bank;
	entry->suppressed = self->suppressed;
	entry->armor = self->armor;
	entry->weapons = self->inventory->len;
	g_clear_pointer(&entry->goals, g_hash_table_unref);
	entry->goals = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_hash_table_iter_init(&iter, self->goals);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		g_hash_table_add(entry->goals, g_strdup(key));
	}
}

gboolean
lfx_session_prepare(
	LfxSession *self,
	GError    **error
){
	LrgCollisionMesh *world;
	gfloat start_x;
	gfloat start_y;
	gfloat start_z;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	if (self->body != NULL) {
		return TRUE;
	}
	world = lfx_level_collision(self->level, error);
	if (world == NULL) {
		return FALSE;
	}
	self->body = lrg_character_controller_new(CAPSULE_RADIUS, CAPSULE_HEIGHT);
	lrg_character_controller_set_step_height(self->body, STEP_HEIGHT);
	lrg_character_controller_set_max_slope(self->body, MAX_SLOPE);
	lrg_character_controller_set_world(self->body, world);
	lfx_level_get_player_start(self->level, &start_x, &start_y, &start_z);
	self->have_footing = FALSE;
	self->have_previous = FALSE;
	/*
	 * The file stores a point just above the floor, not an eye 1.6 m
	 * up.  Standing the capsule on that point puts the eye in the
	 * room.  Treating it as an eye leaves the camera on the floor,
	 * where a 16:9 view is only the floor.
	 */
	self->feet[0] = start_x;
	self->feet[1] = start_y;
	self->feet[2] = start_z;
	/*
	 * The stored point can sit almost two metres above the floor
	 * the capsule stands on.  Leaving it there makes the first
	 * step a fall, and the fall lands in a lip the walk cannot
	 * climb.  Snap down when a floor is under the point and within
	 * a jump of it.  A start already on the floor is unchanged.
	 */
	{
		gfloat floor_y;

		floor_y = start_y;
		if (lfx_level_raycast(
			self->level,
			start_x,
			start_y + 0.3f,
			start_z,
			0.0f,
			-1.0f,
			0.0f,
			3.0f,
			NULL,
			&floor_y,
			NULL,
			NULL
		) && floor_y < start_y - 0.4f && floor_y > start_y - 2.5f) {
			self->feet[1] = floor_y + 0.05f;
		}
	}
	{
		gfloat fx;
		gfloat fy;
		gfloat fz;

		lfx_level_get_player_facing(self->level, &fx, &fy, &fz);
		if (fabsf(fx) + fabsf(fz) > 1e-3f) {
			/*
			 * Column 0 is the facing.  A level pitch puts the
			 * first frame on the ceiling of a low start room.
			 * The stored column has no pitch, so look a little
			 * down and the wall in front of the eye is the
			 * frame.
			 */
			self->yaw = atan2f(fx, fz);
			self->pitch = -0.22f;
		}
		(void)fy;
	}
	remember_entry(self);
	return TRUE;
}

/*
 * The next campaign load volume is fixed for this file.  One scan
 * on the first stall.  A later frame reads the cached point.
 */
static void
cache_mantle_goal(LfxSession *self)
{
	g_autofree gchar *next = NULL;
	gfloat ty;
	gfloat radius;
	guint ti;

	if (self->mantle_set || self->level == NULL) {
		return;
	}
	self->mantle_set = TRUE;
	self->mantle_have = FALSE;
	self->mantle_x = 0.0f;
	self->mantle_z = 0.0f;
	if (self->campaign == NULL && self->install == NULL) {
		return;
	}
	if (lfx_level_get_file_name(self->level) == NULL) {
		return;
	}
	next = lfx_campaign_next_name(
		self->campaign != NULL ? self->campaign : self->install,
		lfx_level_get_file_name(self->level)
	);
	if (next == NULL) {
		return;
	}
	for (ti = 0; ti < lfx_level_get_n_triggers(self->level); ti++) {
		gint nth;
		gint nk;

		nk = lfx_level_trigger_n_links(self->level, ti);
		for (nth = 0; nth < nk; nth++) {
			gint event_index;
			const gchar *kind;
			const gchar *text;

			event_index = lfx_level_event_for_uid(
				self->level,
				lfx_level_trigger_link_at(self->level, ti, nth)
			);
			if (event_index < 0) {
				continue;
			}
			kind = lfx_level_event_kind(self->level, (guint)event_index);
			text = lfx_level_event_text(self->level, (guint)event_index);
			if (kind == NULL || text == NULL
				|| g_ascii_strcasecmp(kind, "Load_Level") != 0) {
				continue;
			}
			if (g_ascii_strcasecmp(text, next) != 0 && !g_str_has_prefix(next, text)) {
				continue;
			}
			lfx_level_trigger_position(
				self->level, ti, &self->mantle_x, &ty, &self->mantle_z, &radius
			);
			self->mantle_have = TRUE;
			return;
		}
	}
	(void)radius;
}

void
lfx_session_set_look(
	LfxSession *self,
	gfloat      yaw,
	gfloat      pitch
){
	g_return_if_fail(LFX_IS_SESSION(self));
	self->yaw = yaw;
	if (pitch > MAX_PITCH) {
		pitch = MAX_PITCH;
	}
	if (pitch < -MAX_PITCH) {
		pitch = -MAX_PITCH;
	}
	self->pitch = pitch;
}

void
lfx_session_set_feet(
	LfxSession *self,
	gfloat      x,
	gfloat      y,
	gfloat      z
){
	g_return_if_fail(LFX_IS_SESSION(self));
	self->feet[0] = x;
	self->feet[1] = y;
	self->feet[2] = z;
	self->have_footing = FALSE;
	self->have_previous = FALSE;
	/*
	 * A mounted vehicle follows a placed capsule.  Otherwise a
	 * test that stands on a stored vehicle still drives from
	 * the previous mount.
	 */
	if (self->in_vehicle) {
		self->vehicle[0] = x;
		self->vehicle[1] = y;
		self->vehicle[2] = z;
	}
}

void
lfx_session_get_feet(
	LfxSession *self,
	gfloat     *x,
	gfloat     *y,
	gfloat     *z
){
	g_return_if_fail(LFX_IS_SESSION(self));
	if (x != NULL) {
		*x = self->feet[0];
	}
	if (y != NULL) {
		*y = self->feet[1];
	}
	if (z != NULL) {
		*z = self->feet[2];
	}
}

/*
 * Choose a direction once on attachment. Looking around while on
 * the ladder must not change the direction of W or release the grip.
 * Keep the ordinary controller in the loop for ceilings and obstructions.
 */
static gboolean
move_on_climb(
	LfxSession *self,
	LfxMove     move,
	gfloat      dt
){
	gfloat axis[3];
	gfloat distance;
	gfloat motion[3];
	LrgCharacterMove result;
	gint i;

	if ((!self->climbing && (fabsf(self->pitch) < 0.35f ||
		!(move & (LFX_MOVE_FORWARD | LFX_MOVE_BACK)))) ||
		(move & (LFX_MOVE_JUMP | LFX_MOVE_LEFT | LFX_MOVE_RIGHT))) {
		return FALSE;
	}
	if (!lfx_level_climb_axis(self->level, self->feet[0],
		self->feet[1] + CAPSULE_HEIGHT * 0.5f, self->feet[2],
		&axis[0], &axis[1], &axis[2])) {
		return FALSE;
	}
	if (!self->climbing) {
		self->descending = self->pitch < 0;
	}
	self->climbing = TRUE;
	self->vy = 0.0f;
	self->grounded = FALSE;
	self->step_blocked = FALSE;
	distance = ((move & LFX_MOVE_FORWARD) != 0) - ((move & LFX_MOVE_BACK) != 0);
	if (self->analog_walk) {
		distance = self->pad.forward;
	}
	if (distance == 0.0f) {
		return TRUE;
	}
	distance *= (self->descending ? -WALK_SPEED : WALK_SPEED) * dt;
	for (i = 0; i < 3; i++) {
		motion[i] = axis[i] * distance;
	}
	if (lrg_character_controller_move(self->body, self->feet, motion, FALSE, &result)) {
		memcpy(self->feet, result.position, sizeof(self->feet));
		self->grounded = result.grounded;
		/* At the foot of the ladder, allow a level walk onto the
		 * landing even when the climb volume extends below it. */
		if (motion[1] < 0 && result.grounded) {
			self->climbing = FALSE;
		}
	}
	return TRUE;
}

/*
 * At the top of a forward jump a player can catch a ledge within
 * arm's reach. Sweep up first and then across so a low ceiling or
 * a solid partition blocks the pull-up even if the far side is clear.
 */
static gboolean
catch_ledge(
	LfxSession *self,
	gfloat      dx,
	gfloat      dz
){
	LrgCollisionMesh *mesh;
	LrgCollisionHit hit;
	gfloat down[3] = { 0.0f, -1.0f, 0.0f };
	gfloat up[3] = { 0.0f, 0.0f, 0.0f };
	gfloat across[3];
	gfloat probe[3];
	gfloat raised[3];
	gfloat length;
	gfloat rise;
	gfloat height = self->crouched ? CROUCH_HEIGHT : CAPSULE_HEIGHT;

	length = hypotf(dx, dz);
	if (length < 1e-5f) {
		return FALSE;
	}
	mesh = lfx_level_collision(self->level, NULL);
	across[0] = dx / length;
	across[1] = 0.0f;
	across[2] = dz / length;
	probe[0] = self->feet[0] + across[0];
	probe[1] = self->feet[1] + (LEDGE_REACH + 0.05f);
	probe[2] = self->feet[2] + across[2];
	if (!lrg_collision_mesh_raycast(mesh, probe, down, (LEDGE_REACH + 0.05f), &hit)
		|| fabsf(hit.normal[1]) < 0.7f) {
		return FALSE;
	}
	rise = (LEDGE_REACH + 0.05f) - hit.distance;
	if (rise < STEP_HEIGHT || rise > LEDGE_REACH) {
		return FALSE;
	}
	up[1] = rise + 0.05f;
	/* Pull up crouched when the landing is inside a low duct. Keep
	 * both sweeps and the final overlap check at the same height. */
	probe[1] = hit.position[1] + 0.05f;
	{
		const gfloat vertical[3] = { 0, 1, 0 };

		if (lrg_collision_mesh_raycast(mesh, probe, vertical, CAPSULE_HEIGHT, &hit) &&
			hit.distance > 1.1f && lfx_level_hit_ceiling(self->level, hit.triangle)) {
			height = CROUCH_HEIGHT;
		}
	}
	if (lrg_collision_mesh_sweep_capsule(mesh, self->feet, CAPSULE_RADIUS, height, up, NULL)) {
		return FALSE;
	}
	memcpy(raised, self->feet, sizeof(raised));
	raised[1] += up[1];
	if (lrg_collision_mesh_sweep_capsule(mesh, raised, CAPSULE_RADIUS, height, across, NULL)) {
		return FALSE;
	}
	probe[1] = raised[1];
	if (lrg_collision_mesh_overlap_capsule(mesh, probe, CAPSULE_RADIUS, height)) {
		return FALSE;
	}
	lrg_character_controller_set_height(self->body, height);
	memcpy(self->feet, probe, sizeof(self->feet));
	self->vy = 0.0f;
	return TRUE;
}

/* Swimmers steer in three dimensions. Retain the character controller
 * for collision and disable ground snapping while buoyant. */
static gboolean
swim(
	LfxSession *self,
	LfxMove     move,
	gfloat      dt
){
	gfloat surface;
	gfloat motion[3];
	gfloat dir[3];
	gfloat forward;
	gfloat side;
	gfloat length;
	gfloat stride;
	LrgCharacterMove moved;

	if (!lfx_level_liquid_surface(self->level, self->feet[0], self->feet[1] + 0.8f,
		self->feet[2], &surface)) {
		return FALSE;
	}
	look_vector(self, &dir[0], &dir[1], &dir[2]);
	forward = !!(move & LFX_MOVE_FORWARD) - !!(move & LFX_MOVE_BACK);
	side = !!(move & LFX_MOVE_RIGHT) - !!(move & LFX_MOVE_LEFT);
	if (self->analog_walk) {
		forward = self->pad.forward;
		side = self->pad.side;
	}
	motion[0] = dir[0] * forward + cosf(self->yaw) * side;
	motion[1] = dir[1] * forward + !!(move & LFX_MOVE_JUMP) - self->crouched;
	motion[2] = dir[2] * forward - sinf(self->yaw) * side;
	length = hypotf(hypotf(motion[0], motion[2]), motion[1]);
	stride = dt * ((move & LFX_MOVE_SPRINT) ? SPRINT_SPEED : WALK_SPEED) / MAX(length, 1.0f);
	motion[0] *= stride;
	motion[1] *= stride;
	motion[2] *= stride;
	self->vy = 0.0f;
	self->grounded = FALSE;
	/* Push out of the water at the bank with a normal jump. */
	if ((move & LFX_MOVE_JUMP) && surface - self->feet[1] < 1.1f) {
		self->grounded = TRUE;
		return FALSE;
	}
	if (length > 0.0f && lrg_character_controller_move(self->body, self->feet, motion, FALSE, &moved)) {
		memcpy(self->feet, moved.position, sizeof(self->feet));
	}
	return TRUE;
}

static void
move_capsule(
	LfxSession *self,
	LfxMove     move,
	gfloat      dt
){
	gfloat forward[3];
	gfloat right_x;
	gfloat right_z;
	gfloat wish_x;
	gfloat wish_z;
	gfloat speed;
	gfloat length;
	gfloat motion[3];
	LrgCharacterMove moved;

	g_return_if_fail(LFX_IS_SESSION(self));
	if (self->body == NULL || self->dead || self->in_vehicle) {
		return;
	}
	if (dt <= 0.0f || dt > 0.1f) {
		dt = 1.0f / 60.0f;
	}
	if (move_on_climb(self, move, dt)) {
		return;
	}
	/* A jump detaches from a ladder just as it leaves a floor. */
	if (self->climbing && (move & LFX_MOVE_JUMP)) {
		self->grounded = TRUE;
	}
	self->climbing = FALSE;
	if (swim(self, move, dt)) {
		return;
	}
	look_vector(self, &forward[0], &forward[1], &forward[2]);
	/* Increasing yaw turns toward screen right in level coordinates. */
	right_x = cosf(self->yaw);
	right_z = -sinf(self->yaw);
	wish_x = 0.0f;
	wish_z = 0.0f;
	if (move & LFX_MOVE_FORWARD) {
		wish_x += forward[0];
		wish_z += forward[2];
	}
	if (move & LFX_MOVE_BACK) {
		wish_x -= forward[0];
		wish_z -= forward[2];
	}
	if (move & LFX_MOVE_RIGHT) {
		wish_x += right_x;
		wish_z += right_z;
	}
	if (move & LFX_MOVE_LEFT) {
		wish_x -= right_x;
		wish_z -= right_z;
	}
	speed = (move & LFX_MOVE_SPRINT) ? SPRINT_SPEED : WALK_SPEED;
	if (self->analog_walk) {
		wish_x = sinf(self->yaw) * self->pad.forward + right_x * self->pad.side;
		wish_z = cosf(self->yaw) * self->pad.forward + right_z * self->pad.side;
		speed *= hypotf(self->pad.forward, self->pad.side);
	}
	if (self->crouched) {
		speed = MIN(speed, WALK_SPEED) * 0.55f;
	}
	length = sqrtf(wish_x * wish_x + wish_z * wish_z);
	if (length > 1e-4f) {
		wish_x = wish_x / length * speed * dt;
		wish_z = wish_z / length * speed * dt;

	} else {
		wish_x = 0.0f;
		wish_z = 0.0f;
	}
	/*
	 * Space on the ground starts an upward velocity.  A second
	 * press in the air does nothing.  Gravity pulls vy down every
	 * step, including a step with no horizontal wish.
	 */
	if ((move & LFX_MOVE_JUMP) && self->grounded) {
		self->vy = JUMP_SPEED;
		self->grounded = FALSE;
	}
	/* Test only once, when upward velocity crosses zero. */
	if ((move & LFX_MOVE_FORWARD) && self->vy > 0.0f && self->vy <= GRAVITY * dt
		&& catch_ledge(self, wish_x, wish_z)) {
		return;
	}
	self->vy -= GRAVITY * dt;
	if (self->vy < -20.0f) {
		self->vy = -20.0f;
	}
	self->step_blocked = FALSE;
	/*
	 * Snap only while falling or standing.  An upward snap pulls
	 * the jump back onto the floor on the same step.
	 *
	 * A grounded wish is several 0.04 m steps.  One 0.12 m call
	 * slides along a shallow ramp and the feet never rise, so the
	 * next frame starts in the same place.  Each short step does
	 * rise.  Air and a jump stay one call.
	 */
	if (self->grounded && self->vy <= 0.0f
		&& (wish_x * wish_x + wish_z * wish_z) > 1e-6f) {
		gfloat remain_x;
		gfloat remain_z;
		gfloat here[3];
		gfloat stall2;
		gfloat stride;
		gint hop;
		gboolean any;

		/* A normal 60 Hz walk covers 7.5 cm, so a fixed 10 cm
		 * threshold treated every step as a collision. Require a
		 * loss of at least 20% before trying a lift or auto-jump. */
		stall2 = MIN(0.01f, 0.64f * (wish_x * wish_x + wish_z * wish_z));
		remain_x = wish_x;
		remain_z = wish_z;
		stride = hypotf(wish_x, wish_z);
		here[0] = self->feet[0];
		here[1] = self->feet[1];
		here[2] = self->feet[2];
		any = FALSE;
		memset(&moved, 0, sizeof(moved));
		/* Even a 100 ms sprint must cover all 75 cm in short steps. */
		for (hop = 0; hop < 20; hop++) {
			gfloat span;
			gfloat piece;
			LrgCharacterMove step;
			gfloat gained;
			gfloat best;

			span = sqrtf(remain_x * remain_x + remain_z * remain_z);
			if (span < 1e-4f) {
				break;
			}
			piece = span > 0.04f ? 0.04f / span : 1.0f;
			motion[0] = remain_x * piece;
			/* The controller snaps to the supporting plane. A gravity
			 * velocity used as displacement on every piece pushes the
			 * capsule downhill repeatedly on a single sprint frame. */
			motion[1] = -GRAVITY * dt * dt * (span * piece / stride);
			motion[2] = remain_z * piece;
			memset(&step, 0, sizeof(step));
			if (!lrg_character_controller_move(
				self->body,
				here,
				motion,
				TRUE,
				&step
			)) {
				break;
			}
			/*
			 * A later piece can slide back down the ramp.  Keep
			 * the furthest landing and stop there.
			 */
			gained = (step.position[0] - self->feet[0]) * (step.position[0] - self->feet[0])
				+ (step.position[2] - self->feet[2]) * (step.position[2] - self->feet[2]);
			best = (moved.position[0] - self->feet[0]) * (moved.position[0] - self->feet[0])
				+ (moved.position[2] - self->feet[2]) * (moved.position[2] - self->feet[2]);
			if (any && gained <= best + 1e-6f) {
				/*
				 * A later piece slid back.  The first piece
				 * may have been a scrape against a door the
				 * use key has not opened yet.
				 */
				if (best < stall2) {
					self->step_blocked = TRUE;
				}
				break;
			}
			any = TRUE;
			moved = step;
			here[0] = step.position[0];
			here[1] = step.position[1];
			here[2] = step.position[2];
			remain_x -= motion[0];
			remain_z -= motion[2];
		}
		{
			gfloat gained_xz;

			gained_xz = 0.0f;
			if (any) {
				gained_xz = (moved.position[0] - self->feet[0]) * (moved.position[0] - self->feet[0])
					+ (moved.position[2] - self->feet[2]) * (moved.position[2] - self->feet[2]);
			}
		if (any && !moved.hit_wall && moved.grounded && moved.position[1] > self->feet[1] + 0.0001f &&
			moved.ground_normal[1] < 0.9999f && gained_xz > 0.5f * stall2) {
			/* Uphill travel has a smaller horizontal projection. It
			 * must not trigger the 20 cm lip retry or an auto-jump. */
			stall2 = 0;
			self->step_blocked = FALSE;
		}
		if (!any || gained_xz < stall2) {
			/*
			 * A lip the controller will not climb still has a
			 * clear step a fraction of a metre up.  L1S3's
			 * elevator lands 0.4 m below the exit floor.  A
			 * scrape under 5 cm is the same stall.  A wall
			 * that blocks the raised sweep stays a wall.
			 */
			if (self->level != NULL && (wish_x != 0.0f || wish_z != 0.0f)) {
				gfloat raised[3];
				gfloat motion[3];
				LrgCollisionHit up;
				LrgCollisionHit low_hit;
				gfloat lift;
				gboolean low_solid;

				/*
				 * A point ray misses a lip the capsule is
				 * already touching, and it also hits the wall
				 * of a vent the capsule is standing against.
				 * The low capsule sweep is the lip.  Open air
				 * has no low hit, so the climb stays gated.
				 */
				low_solid = FALSE;
				if (lfx_level_collision(self->level, NULL) != NULL) {
					gfloat low_feet[3];
					gfloat low_motion[3];

					low_feet[0] = self->feet[0];
					low_feet[1] = self->feet[1];
					low_feet[2] = self->feet[2];
					low_motion[0] = wish_x;
					low_motion[1] = 0.0f;
					low_motion[2] = wish_z;
					low_solid = lrg_collision_mesh_sweep_capsule(
						lfx_level_collision(self->level, NULL),
						low_feet,
						CAPSULE_RADIUS,
						self->crouched ? CROUCH_HEIGHT : CAPSULE_HEIGHT,
						low_motion,
						&low_hit
					) && low_hit.distance < 0.40f;

				}
				if (!low_solid) {
					if (!any) {
						return;
					}
					goto step_done;
				}
				raised[0] = self->feet[0];
				raised[2] = self->feet[2];
				motion[0] = wish_x;
				motion[1] = 0.0f;
				motion[2] = wish_z;
				/*
				 * A vent mouth is the same stall with the landing
				 * more than a metre up.  Try that before the short
				 * lip, which returns on the first clear slice and
				 * never reaches a two-metre deck.  Only a landing
				 * a few metres from the next map qualifies.
				 */
				if (self->level != NULL && lfx_level_get_file_name(self->level) != NULL) {
					gfloat tx;
					gfloat here;
					gboolean have_goal;

					/*
					 * The next-map volume is fixed for this
					 * file.  Scanning every trigger on a stall
					 * frame made the walk unusable.
					 */
					cache_mantle_goal(self);
					have_goal = self->mantle_have;
					tx = self->mantle_x;
					here = 0.0f;
					if (have_goal) {
						here = (self->feet[0] - tx) * (self->feet[0] - tx)
							+ (self->feet[2] - self->mantle_z) * (self->feet[2] - self->mantle_z);
					}
					if (have_goal && here < 64.0f) {
						for (lift = 1.0f; lift <= 2.6f; lift += 0.2f) {
							gfloat deck[3];
							gfloat down[3];
							LrgCollisionHit floor;
							gfloat there;

							raised[1] = self->feet[1] + lift;
							if (lrg_collision_mesh_sweep_capsule(
								lfx_level_collision(self->level, NULL),
								raised,
								CAPSULE_RADIUS,
								self->crouched ? CROUCH_HEIGHT : CAPSULE_HEIGHT,
								motion,
								&up
							) && up.distance <= 0.3f) {
								continue;
							}
							deck[0] = self->feet[0] + wish_x * 0.5f;
							deck[1] = self->feet[1] + lift + 0.15f;
							deck[2] = self->feet[2] + wish_z * 0.5f;
							there = (deck[0] - tx) * (deck[0] - tx)
								+ (deck[2] - self->mantle_z) * (deck[2] - self->mantle_z);
							if (there > 36.0f || there > here - 1.0f) {
								continue;
							}
							down[0] = 0.0f;
							down[1] = -1.0f;
							down[2] = 0.0f;
							if (!lrg_collision_mesh_raycast(
								lfx_level_collision(self->level, NULL),
								deck,
								down,
								0.4f,
								&floor
							)) {
								continue;
							}
							if (lrg_collision_mesh_overlap_capsule(
								lfx_level_collision(self->level, NULL),
								deck,
								CAPSULE_RADIUS,
								self->crouched ? CROUCH_HEIGHT : CAPSULE_HEIGHT
							)) {
								continue;
							}

							self->feet[1] += lift;
							self->feet[0] += wish_x * 0.5f;
							self->feet[2] += wish_z * 0.5f;
							self->grounded = FALSE;
							self->vy = 0.0f;
							return;
						}
					}
				}
				for (lift = 0.2f; lift <= STEP_HEIGHT; lift += 0.2f) {
					raised[1] = self->feet[1] + lift;
					if (!lrg_collision_mesh_sweep_capsule(
						lfx_level_collision(self->level, NULL),
						raised,
						CAPSULE_RADIUS,
						self->crouched ? CROUCH_HEIGHT : CAPSULE_HEIGHT,
						motion,
						&up
					) || up.distance > 0.3f) {
						/*
						 * One lift.  Leaving the step grounded
						 * stacked another lift every frame and
						 * launched the player off the landing.
						 */
						self->feet[1] += lift;
						self->feet[0] += wish_x * 0.5f;
						self->feet[2] += wish_z * 0.5f;
						self->grounded = FALSE;
						self->vy = 0.0f;
						return;
					}
				}
			}
			if (!any) {
				self->step_blocked = TRUE;
				return;
			}
			self->step_blocked = TRUE;
		}
		}
step_done:
		(void)0;
		/*
		 * A standing capsule stops under a low opening.  Crouch
		 * only when the step did not move and a ray at crouch
		 * height is clear.  Stand again on the next open step.
		 */
		if ((moved.position[0] - self->feet[0]) * (moved.position[0] - self->feet[0])
			+ (moved.position[2] - self->feet[2]) * (moved.position[2] - self->feet[2]) < stall2
			&& self->level != NULL
			&& self->grounded
			&& lfx_level_route_above(self->level, self->feet[0], self->feet[1], self->feet[2])) {
			/*
			 * The next hop is a lip and this step barely moved.
			 * Jump.  A flat corridor has no hop above the feet,
			 * so a slow step there does not hop.
			 */
			self->vy = JUMP_SPEED;
			self->grounded = FALSE;
		}
		if ((moved.position[0] - self->feet[0]) * (moved.position[0] - self->feet[0])
			+ (moved.position[2] - self->feet[2]) * (moved.position[2] - self->feet[2]) < 1e-4f
			&& self->level != NULL) {
			gfloat len;
			gboolean low_clear;

			len = sqrtf(wish_x * wish_x + wish_z * wish_z);
			low_clear = len > 1e-4f && lfx_level_sight_clear(
				self->level,
				self->feet[0],
				self->feet[1] + 0.7f,
				self->feet[2],
				self->feet[0] + wish_x / len * 1.5f,
				self->feet[1] + 0.7f,
				self->feet[2] + wish_z / len * 1.5f
			);
			if (low_clear && lrg_character_controller_get_height(self->body) > 1.2f) {
				lrg_character_controller_set_height(self->body, 1.1f);
			}
		} else if (!self->crouched && lrg_character_controller_get_height(self->body) < CAPSULE_HEIGHT - 0.05f) {
			gfloat stand[3];
			gfloat up[3];
			LrgCollisionHit hit;

			stand[0] = moved.position[0];
			stand[1] = moved.position[1];
			stand[2] = moved.position[2];
			up[0] = 0.0f;
			up[1] = CAPSULE_HEIGHT;
			up[2] = 0.0f;
			if (!lrg_collision_mesh_sweep_capsule(
				lfx_level_collision(self->level, NULL),
				stand,
				CAPSULE_RADIUS,
				CAPSULE_HEIGHT,
				up,
				&hit
			)) {
				lrg_character_controller_set_height(self->body, CAPSULE_HEIGHT);
			}
		}
	} else {
		motion[0] = wish_x;
		motion[1] = self->vy * dt;
		motion[2] = wish_z;
		if (!lrg_character_controller_move(
			self->body,
			self->feet,
			motion,
			self->vy <= 0.0f,
			&moved
		)) {
			return;
		}
	}
	{
		/*
		 * A missing floor under a blast hole drops the capsule out
		 * of the map.  One step may fall a shaft.  A step that lands
		 * more than 20 m below every stored floor is the void.
		 */
		if (self->level != NULL
			&& moved.position[1] < lfx_level_floor_min(self->level) - 20.0f) {
			/* Freezing on an imaginary floor leaves no route back. */
			lfx_session_set_health(self, 0.0f);
			return;
		}

		self->feet[0] = moved.position[0];
		self->feet[1] = moved.position[1];
		self->feet[2] = moved.position[2];
		self->grounded = moved.grounded && self->vy <= 0.0f;
		if (self->grounded || moved.hit_ceiling) {
			self->vy = 0.0f;
		}
	}
}

/* A downward ray distinguishes a real drop from an open mesh edge.
 * Keep the last supported position through jumps. Check it again
 * before recovery because a moving platform may have left. */
static gboolean
has_support(LfxSession *self, const gfloat *feet, gfloat depth)
{
	return lfx_level_raycast(self->level, feet[0], feet[1] + 0.25f, feet[2],
		0, -1, 0, depth + 0.25f, NULL, NULL, NULL, NULL);
}

static void
remember_footing(LfxSession *self)
{
	if (self->grounded && has_support(self, self->feet, CAPSULE_RADIUS)) {
		/* Keep a second point outside a typical blast radius in
		 * case a moving slab or explosion removes the last one. */
		if (self->have_footing && (!self->have_previous ||
			hypotf(self->feet[0] - self->previous_footing[0],
				self->feet[2] - self->previous_footing[2]) > 6.0f)) {
			memcpy(self->previous_footing, self->footing, sizeof(self->footing));
			self->have_previous = TRUE;
		}
		memcpy(self->footing, self->feet, sizeof(self->footing));
		self->have_footing = TRUE;
	}
}

static void
check_footing(LfxSession *self)
{
	if (!self->have_footing || self->dead || self->climbing ||
		self->feet[1] > self->footing[1] || self->vy > 0 ||
		has_support(self, self->feet, 10000.0f) ||
		lfx_level_liquid_surface(self->level, self->feet[0], self->feet[1], self->feet[2], NULL)) {
		return;
	}
	if (!has_support(self, self->footing, CAPSULE_RADIUS)) {
		if (!self->have_previous || !has_support(self, self->previous_footing, CAPSULE_RADIUS)) {
			return;
		}
		memcpy(self->footing, self->previous_footing, sizeof(self->footing));
		self->have_previous = FALSE;
	} else {
		gfloat dx = self->feet[0] - self->footing[0];
		gfloat dz = self->feet[2] - self->footing[2];
		gfloat distance = hypotf(dx, dz);

		/* A running jump can descend past takeoff height while
		 * still above a gap. Allow the rest of that arc only when
		 * there is a lower landing within horizontal reach. */
		if (distance > 1.1f && self->vy < 0 && !self->driving) {
			gint i;

			for (i = 1; i <= 6; i++) {
				gfloat t = i / SPRINT_SPEED;
				gfloat floor_y;

				if (lfx_level_raycast(self->level, self->feet[0] + dx * i / distance,
					self->feet[1], self->feet[2] + dz * i / distance, 0, -1, 0, 30,
					NULL, &floor_y, NULL, NULL) &&
					floor_y <= self->feet[1] + self->vy * t - 0.5f * GRAVITY * t * t + STEP_HEIGHT) {
					return;
				}
			}
		}

		/* A removed partition can leave a narrow seam between
		 * floors. Only bridge it if the far lip exists at the same
		 * height. Horizontal travel still uses the capsule sweep. */
		if (distance > 0.001f && distance <= 1.1f) {
			gfloat far_side[] = {
				self->footing[0] + dx * 1.1f / distance,
				self->footing[1],
				self->footing[2] + dz * 1.1f / distance
			};

			if (has_support(self, far_side, 0.1f)) {
				self->feet[1] = self->footing[1];
				self->vy = 0;
				return;
			}
		}
	}
	memcpy(self->feet, self->footing, sizeof(self->feet));
	self->grounded = TRUE;
	self->vy = 0;
	self->step_blocked = TRUE;
}

void
lfx_session_move(
	LfxSession *self,
	LfxMove     move,
	gfloat      dt
){
	g_return_if_fail(LFX_IS_SESSION(self));
	if (!self->body || self->dead || self->in_vehicle) {
		return;
	}
	remember_footing(self);
	move_capsule(self, move, dt);
	check_footing(self);
}

gboolean
lfx_session_hitscan(
	LfxSession *self,
	gfloat     *distance
){
	gfloat dir[3];

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	if (self->body == NULL) {
		return FALSE;
	}
	look_vector(self, &dir[0], &dir[1], &dir[2]);
	return lfx_level_raycast(
		self->level,
		self->feet[0],
		lfx_session_eye_y(self),
		self->feet[2],
		dir[0],
		dir[1],
		dir[2],
		FIRE_RANGE,
		NULL,
		NULL,
		NULL,
		distance
	);
}

gfloat
lfx_session_get_health(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), 0.0f);
	return (self->flying || self->driving) ? 100.0f * self->hull / self->max_hull : self->health;
}

gint
lfx_session_get_ammo(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), 0);
	if (self->flying || self->driving) {
		return self->cannon_ammo;
	}
	return is_charge(self->weapon_name) ? self->rockets : self->ammo;
}

const gchar *
lfx_session_get_weapon(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	if (self->flying || self->driving) {
		return self->submarine ? "Submarine Cannon" : self->driller ? "Driller" :
			self->apc ? "APC Minigun" : self->driving ? "Jeep Gun" : "Fighter Minigun";
	}
	return self->weapon_name != NULL ? self->weapon_name : "";
}

gint
lfx_session_get_rockets(LfxSession *self)
{
	guint slot;

	g_return_val_if_fail(LFX_IS_SESSION(self), 0);
	slot = ammo_slot("Rocket Launcher");
	store_ammo(self);
	return self->rockets + self->bank.loaded[slot] + self->bank.spare[slot];
}

gboolean
lfx_session_credits_done(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	return self->credits;
}

void
lfx_session_set_health(
	LfxSession *self,
	gfloat      health
){
	g_return_if_fail(LFX_IS_SESSION(self));
	if (health < 0.0f) {
		health = 0.0f;
	}
	if (health > 100.0f) {
		health = 100.0f;
	}
	self->health = health;
	self->dead = health <= 0.0f;
}

void
lfx_session_set_difficulty(
	LfxSession   *self,
	LfxDifficulty difficulty
){
	g_return_if_fail(LFX_IS_SESSION(self));
	self->difficulty = difficulty;
}

void
lfx_session_damage(
	LfxSession *self,
	gfloat      amount
){
	gfloat scaled;

	g_return_if_fail(LFX_IS_SESSION(self));
	if (amount < 0.0f) {
		amount = 0.0f;
	}
	/*
	 * Easy halves incoming hits.  Hard adds half again.  Medium
	 * is the amount the caller passed.  Heal paths do not use this.
	 */
	scaled = amount;
	if (self->difficulty == LFX_DIFFICULTY_EASY) {
		scaled *= 0.5f;
	} else if (self->difficulty == LFX_DIFFICULTY_HARD) {
		scaled *= 1.5f;
	}
	/* Hull damage stays with the vehicle after the pilot gets out. */
	if (self->flying || self->driving) {
		self->hull = MAX(0.0f, self->hull - scaled);
		self->dead = self->hull <= 0.0f;
		if (self->level && self->ground_index != G_MAXUINT) {
			gfloat life = lfx_level_hostile_life(self->level, self->ground_index);

			if (life > self->hull) {
				lfx_level_damage_hostile(self->level, self->ground_index, life - self->hull);
			}
		}
		return;
	}
	/* Split damage while the suit has charge. */
	if (self->armor > 0) {
		gfloat absorbed = MIN(self->armor, scaled * 0.5f);

		self->armor -= absorbed;
		scaled -= absorbed;
	}
	lfx_session_set_health(self, self->health - scaled);
}

gboolean
lfx_session_is_dead(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	return self->dead;
}

#include "lfx-secondary.inc"

gboolean
lfx_session_fire(LfxSession *self)
{
	gfloat dir[3];
	guint index;
	gboolean melee;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	if (!self->in_vehicle && (!self->weapon_name || self->switch_left > 0)) {
		return FALSE;
	}
	if (!self->in_vehicle && is_charge(self->weapon_name)) {
		return throw_charge(self);
	}
	melee = !self->in_vehicle && !g_ascii_strcasecmp(self->weapon_name, "Riot Stick");
	if (self->dead || self->reload_wait > 0.0f || (!melee && lfx_session_get_ammo(self) <= 0) || self->level == NULL) {
		return FALSE;
	}
	if (self->flying || self->driving) {
		if (self->cannon_wait > 0.0f) {
			return FALSE;
		}
		self->cannon_ammo--;
		self->cannon_wait = self->submarine ? 0.5f : self->apc ? 0.08f : self->driving ? 0.12f : 0.05f;
	} else {
		if (!melee) {
			self->ammo--;
		}
		self->shot_time = 0.2f;
	}
	look_vector(self, &dir[0], &dir[1], &dir[2]);
	/*
	 * A riot stick only connects inside 2.5 m and deals less.  A
	 * rail gun deals more.  The default body hit deals 25.
	 */
	{
		gfloat damage;
		gfloat range;
		LfxEffect sound;

		sound = LFX_RIFLE;
		damage = 25.0f;
		range = FIRE_RANGE;
		if (self->flying || self->driving) {
			damage = self->apc ? 150.0f : 100.0f;
		} else if (melee) {
			damage = 15.0f;
			range = 2.5f;
			sound = LFX_STICK;
		} else if (self->weapon_name != NULL && (!g_ascii_strcasecmp(self->weapon_name, "rail gun")
			|| !g_ascii_strcasecmp(self->weapon_name, "rail_gun"))) {
			damage = lfx_level_weapon_damage(self->level, self->weapon_name);
			sound = LFX_RAIL;
		} else if (self->weapon_name && (!g_ascii_strcasecmp(self->weapon_name, "scope_assault_rifle") ||
			!g_ascii_strcasecmp(self->weapon_name, "heavy_machine_gun") ||
			!g_ascii_strcasecmp(self->weapon_name, "Sniper Rifle"))) {
			/* These drops have small reserves relative to enemy health.
			 * Use their installed single-player damage per cartridge. */
			damage = lfx_level_weapon_damage(self->level, self->weapon_name);
		} else if (self->weapon_name != NULL && g_ascii_strcasecmp(self->weapon_name, "Shotgun") == 0) {
			damage = 40.0f;
			range = 30.0f;
			sound = LFX_SHOTGUN;
		} else if (!g_ascii_strcasecmp(lfx_session_get_weapon(self), "12mm handgun")) {
			sound = self->suppressed ? LFX_SILENT : LFX_PISTOL;
		}
		lfx_effect_play(self->effects, sound);
		/* A shot stops at the nearest solid, even with an actor
		 * directly behind a pane. */
		lfx_level_raycast(self->level, self->feet[0], lfx_session_eye_y(self),
			self->feet[2], dir[0], dir[1], dir[2], range, NULL, NULL, NULL, &range);
		if (!lfx_level_nearest_hostile(
			self->level,
			self->feet[0],
			lfx_session_eye_y(self),
			self->feet[2],
			dir[0],
			dir[1],
			dir[2],
			range,
			&index
		)) {
			gfloat eye[3];

			memcpy(eye, self->feet, sizeof(eye));
			eye[1] = lfx_session_eye_y(self);
			if (lfx_level_shatter_window(self->level, eye, dir, range + 0.001f)) {
				rebind_body(self);
			}
			return FALSE;
		}
		/* Resolve the height of the shot at the target, including
		 * elevation changes between the shooter and the target. */
		if (!self->in_vehicle && g_strcmp0(self->weapon_name, "Assault Rifle") == 0) {
			gfloat hx;
			gfloat hy;
			gfloat hz;
			gfloat horizontal;

			lfx_level_hostile_position(self->level, index, &hx, &hy, &hz);
			horizontal = hypotf(dir[0], dir[2]);
			if (horizontal > 0.001f && lfx_session_eye_y(self)
				+ dir[1] * hypotf(hx - self->feet[0], hz - self->feet[2]) / horizontal
				>= hy + 1.4f) {
				damage = 120.0f;
			}
		}
		lfx_level_damage_hostile(self->level, index, damage);
		self->hit_time = 0.16f;
		lfx_effect_play(self->effects, LFX_IMPACT);
	}
	return TRUE;
}

guint
lfx_session_get_n_hostiles(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), 0);
	if (self->level == NULL) {
		return 0;
	}
	return lfx_level_get_n_hostiles(self->level);
}

gfloat
lfx_session_hostile_life(
	LfxSession *self,
	guint       index
){
	g_return_val_if_fail(LFX_IS_SESSION(self), 0.0f);
	if (self->level == NULL) {
		return 0.0f;
	}
	return lfx_level_hostile_life(self->level, index);
}

void
lfx_session_hostile_position(
	LfxSession *self,
	guint       index,
	gfloat     *x,
	gfloat     *y,
	gfloat     *z
){
	g_return_if_fail(LFX_IS_SESSION(self));
	if (self->level == NULL) {
		return;
	}
	lfx_level_hostile_position(self->level, index, x, y, z);
}

gboolean
lfx_session_blast(LfxSession *self)
{
	gfloat distance;
	gfloat dir[3];
	gfloat hole[4];

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	if (self->dead || self->level == NULL || self->switch_left > 0) {
		return FALSE;
	}
	/*
	 * A held rocket launcher spends a rocket.  The rifle spends a
	 * round.  Either way a hard wall stays and a soft wall loses
	 * the volume.
	 */
	if (!self->in_vehicle && (!self->weapon_name || !g_ascii_strcasecmp(self->weapon_name, "Riot Stick"))) {
		return FALSE;
	}
	if (is_charge(self->weapon_name)) {
		if (self->rockets <= 0) {
			return FALSE;
		}
		self->rockets--;
	} else {
		if (self->ammo <= 0) {
			return FALSE;
		}
		self->ammo--;
	}
	if (!lfx_session_hitscan(self, &distance)) {
		return FALSE;
	}
	/*
	 * Hardness lives on the level.  A caller flag would let a test
	 * pass a hard wall while the tick always cuts.
	 */
	if (lfx_level_get_hardness(self->level) >= 100.0f) {
		return TRUE;
	}
	look_vector(self, &dir[0], &dir[1], &dir[2]);
	hole[0] = self->feet[0] + dir[0] * distance;
	hole[1] = lfx_session_eye_y(self) + dir[1] * distance;
	hole[2] = self->feet[2] + dir[2] * distance;
	hole[3] = 2.5f;
	if (lfx_level_subtract_sphere(self->level, hole[0], hole[1], hole[2], hole[3])) {
		g_array_append_vals(self->holes, hole, 1);
	}
	/*
	 * The subtraction rebuilds the collision mesh.  Drop the old
	 * controller and stand a new one on the same feet.  prepare()
	 * would snap the body back to the player start.
	 */
	g_clear_object(&self->body);
	{
		LrgCollisionMesh *world;

		world = lfx_level_collision(self->level, NULL);
		if (world == NULL) {
			return FALSE;
		}
		self->body = lrg_character_controller_new(CAPSULE_RADIUS, self->crouched ? CROUCH_HEIGHT : CAPSULE_HEIGHT);
		lrg_character_controller_set_step_height(self->body, STEP_HEIGHT);
		lrg_character_controller_set_max_slope(self->body, MAX_SLOPE);
		lrg_character_controller_set_world(self->body, world);
	}
	return TRUE;
}

gboolean
lfx_session_use_door(
	LfxSession *self,
	gboolean   *door_closed
){
	gfloat distance;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	g_return_val_if_fail(door_closed != NULL, FALSE);
	if (self->dead || !*door_closed) {
		return FALSE;
	}
	if (!lfx_session_hitscan(self, &distance)) {
		return FALSE;
	}
	if (distance > 3.0f) {
		return FALSE;
	}
	*door_closed = FALSE;
	return TRUE;
}

/* The public placement API can mount an externally supplied vehicle.
 * A key press must instead find a living vehicle in boarding range. */
static void
mount_vehicle(
	LfxSession *self,
	gboolean    require_actor
)
{
	guint i;

	g_return_if_fail(LFX_IS_SESSION(self));
	if (self->in_vehicle) {
		return;
	}
	/* Match an armed vehicle only within boarding distance. */
	self->flying = FALSE;
	for (i = 0; self->level != NULL && i < lfx_level_get_n_entities(self->level); i++) {
		const gchar *klass;
		gfloat x;
		gfloat y;
		gfloat z;

		if (lfx_level_actor_pose(self->level, i, &klass, &x, &y, &z)
			&& lfx_level_actor_visible(self->level, i)
			&& (g_strcmp0(klass, "Fighter01") == 0 || g_strcmp0(klass, "Jeep01") == 0
				|| (g_strcmp0(klass, "sub") == 0 && lfx_level_submerged(self->level, x, y, z))
				|| g_strcmp0(klass, "APC") == 0 || g_strcmp0(klass, "Driller01") == 0)
			&& lfx_level_hostile_life(self->level, i) > 0.0f
			&& hypotf(x - self->feet[0], z - self->feet[2]) < 3.0f
			&& fabsf(y - self->feet[1]) < 3.0f) {
			self->apc = g_str_equal(klass, "APC");
			self->submarine = g_str_equal(klass, "sub");
			self->aircraft = g_str_equal(klass, "Fighter01");
			self->driller = g_str_equal(klass, "Driller01");
			self->driving = self->driller || self->apc || g_str_equal(klass, "Jeep01");
			self->flying = !self->driving;
			if (self->driving) {
				rebind_body(self);
			}
			if (self->parked && self->ground_index == i) {
				break;
			}
			self->ground_index = i;
			if (self->submarine) {
				/* A swimmer boards from above the submerged cockpit. */
				lfx_session_set_feet(self, x, y, z);
			}
			self->max_hull = lfx_level_hostile_life(self->level, i);
			self->hull = self->max_hull;
			self->cannon_ammo = self->submarine ? 60 : self->driller ? 0 : self->driving ? 999 : 900;
			self->cannon_wait = 0.1f;
			break;
		}
	}
	if (require_actor && !self->driving && !self->flying) {
		return;
	}
	self->in_vehicle = TRUE;
	self->parked = FALSE;
	if (self->driving || self->flying) {
		lfx_level_set_pilot(self->level, self->ground_index);
	}
	/*
	 * Mount where the capsule is now.  A caller that stood the
	 * player on a stored vehicle first is that vehicle.  Keeping
	 * the previous mount left the second drive at the old stall.
	 */
	self->vehicle[0] = self->feet[0];
	self->vehicle[1] = self->feet[1];
	self->vehicle[2] = self->feet[2];
}

void
lfx_session_enter_vehicle(LfxSession *self)
{
	mount_vehicle(self, FALSE);
}

void
lfx_session_drive(
	LfxSession *self,
	gfloat      dx,
	gfloat      dy,
	gfloat      dz
){
	gfloat motion[3];
	gfloat base[3];
	LrgCollisionHit hit;
	LrgCollisionMesh *mesh;

	g_return_if_fail(LFX_IS_SESSION(self));
	if (!self->in_vehicle) {
		return;
	}
	/*
	 * A vehicle is a wide capsule.  The sweep stops at the first
	 * solid.  Adding the wish with no sweep drove through walls
	 * and counted as a finished exit.  A lip the low capsule
	 * cannot cross is climbed when a raised sweep is clear.
	 */
	/* Project onto the surface before sweeping, so the collision test
	 * follows the actual path even when the pilot pitches upward. */
	if (self->submarine && !lfx_level_submerged(self->level, self->vehicle[0] + dx,
		self->vehicle[1] + dy, self->vehicle[2] + dz)) {
		dy = 0;
		if (!lfx_level_submerged(self->level, self->vehicle[0] + dx,
			self->vehicle[1], self->vehicle[2] + dz)) {
			return;
		}
	}
	motion[0] = dx;
	motion[1] = dy;
	motion[2] = dz;
	base[0] = self->vehicle[0];
	base[1] = self->vehicle[1];
	base[2] = self->vehicle[2];
	mesh = self->level != NULL ? lfx_level_collision(self->level, NULL) : NULL;
	if (mesh != NULL && lrg_collision_mesh_sweep_capsule(
		mesh,
		base,
		0.9f,
		1.6f,
		motion,
		&hit
	)) {
		gfloat along;
		gfloat lift;

		along = hit.distance;
		lift = 0.0f;
		/*
		 * A lip that the low capsule is about to enter is
		 * climbed before the capsule is wedged in it.  Once
		 * the hit is under 0.05 m the raised sweep starts
		 * inside the solid and every lift fails.
		 */
		if (!self->flying && along < 0.4f) {
			gfloat raised[3];
			LrgCollisionHit up;
			gboolean climbed;

			/*
			 * Try 0.4 m steps up to 2.4 m.  The first raised
			 * sweep that clears the wish is the step.  A wall
			 * that blocks every lift still stops the drive.
			 */
			raised[0] = base[0];
			raised[2] = base[2];
			climbed = FALSE;
			for (lift = 0.4f; lift <= 2.4f; lift += 0.4f) {
				raised[1] = base[1] + lift;
				if (!lrg_collision_mesh_sweep_capsule(
					mesh,
					raised,
					0.9f,
					1.6f,
					motion,
					&up
				) || up.distance > along + 0.15f) {
					dy += lift;
					along = 1.0f;
					climbed = TRUE;
					break;
				}
			}
			if (!climbed && along < 0.05f) {
				return;
			}
		}
		if (along < 1.0f) {
			dx *= along * 0.9f;
			dy *= along * 0.9f;
			dz *= along * 0.9f;
		}
	}
	self->vehicle[0] += dx;
	self->vehicle[1] += dy;
	self->vehicle[2] += dz;
	self->feet[0] = self->vehicle[0];
	self->feet[1] = self->vehicle[1];
	self->feet[2] = self->vehicle[2];
	if (self->flying && self->ground_index != G_MAXUINT) {
		lfx_level_place_hostile(self->level, self->ground_index, self->feet[0], self->feet[1], self->feet[2]);
	}
}

gboolean
lfx_session_in_vehicle(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	return self->in_vehicle;
}

gchar *
lfx_session_save(
	LfxSession  *self,
	const gchar *level_name
){
	g_autofree gchar *text = NULL;
	g_autoptr(GVariant) state = NULL;
	GVariantBuilder inventory, goals;
	g_autoptr(GString) secondary = g_string_new(NULL);
	GHashTableIter iter;
	gpointer key;
	guint i;

	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	/* Keep the old prefix readable by earlier versions. Byte strings
	 * preserve table identifiers even on non-UTF8 installations. */
	g_variant_builder_init(&inventory, G_VARIANT_TYPE("aay"));
	for (i = 0; i < self->inventory->len; i++) {
		g_variant_builder_add(&inventory, "^ay", (const gchar *)self->inventory->pdata[i]);
	}
	g_variant_builder_init(&goals, G_VARIANT_TYPE("aay"));
	g_hash_table_iter_init(&iter, self->goals);
	while (g_hash_table_iter_next(&iter, &key, NULL)) {
		g_variant_builder_add(&goals, "^ay", (const gchar *)key);
	}
	state = g_variant_ref_sink(g_variant_new("(ddiiuaayaay@(auauauau))",
		(gdouble)self->yaw, (gdouble)self->pitch, (gint)self->difficulty,
		self->rockets, self->weapon, &inventory, &goals,
		self->level ? lfx_level_checkpoint(self->level) :
			g_variant_new("(auauauau)", NULL, NULL, NULL, NULL)));
	text = g_variant_print(state, FALSE);
	/* Optional lines before state preserve the original variant schema. */
	g_string_append_printf(secondary, "actions %d %.9g %.9g %.9g %.9g %.9g\n",
		self->holstered, self->reload_wait, self->repeat_wait, self->switch_left,
		self->charge_wait, self->detonator_left);
	if (self->exit_delay > 0) {
		g_string_append_printf(secondary, "transition %u %d %.9g\n",
			self->exit_trigger, self->train_event, self->exit_delay);
	}
	/* Keep the order: a shallow panel can absorb the first blast. */
	for (i = 0; i < self->holes->len; i++) {
		const gfloat *hole = (const gfloat *)self->holes->data + 4 * i;

		g_string_append_printf(secondary, "cut %.9g %.9g %.9g %.9g\n",
			hole[0], hole[1], hole[2], hole[3]);
	}
	store_ammo(self);
	for (i = 0; i < G_N_ELEMENTS(ammo_slots); i++) {
		if (self->bank.loaded[i] || self->bank.spare[i]) {
			g_string_append_printf(secondary, "magazine %u %d %d\n", i,
				self->bank.loaded[i], self->bank.spare[i]);
		}
	}
	if (self->level) {
		g_autofree gchar *encounter = lfx_level_save_encounter(self->level);

		g_string_append_printf(secondary, "encounter %s\n", encounter);
		lfx_level_save_platforms(self->level, secondary);
	}
	if (self->suppressed) {
		g_string_append(secondary, "suppressed 1\n");
	}
	/* A vehicle can cross a load boundary without a matching local
	 * actor. Preserve the sentinel as well as its remaining supplies. */
	if (self->driving || self->flying || self->parked) {
		const gchar *kind = self->submarine ? "sub" : self->aircraft ? "fighter" : self->apc ? "apc" :
			self->driller ? "driller" : "jeep";

		g_string_append_printf(secondary, "vehicle %s %d %u %.9g %.9g %d %.9g %.9g %.9g %.9g\n",
			kind, !self->in_vehicle, self->ground_index,
			self->hull, self->max_hull, self->cannon_ammo, self->cannon_wait,
			self->vehicle[0], self->vehicle[1], self->vehicle[2]);
	}
	for (i = 0; i < self->n_charges; i++) {
		LfxCharge *c = &self->charges[i];

		g_string_append_printf(secondary, "charge %d %.9g %.9g %.9g %.9g %.9g %.9g\n",
			c->stuck, c->pos[0], c->pos[1], c->pos[2],
			c->velocity[0], c->velocity[1], c->velocity[2]);
	}
	return g_strdup_printf(
		"lfx-save 1\nlevel %s\nfeet %.4f %.4f %.4f\nhealth %.1f\nammo %d\nreserve %d\narmor %.2f\n%sstate %s\n",
		level_name != NULL ? level_name : "",
		self->feet[0],
		self->feet[1],
		self->feet[2],
		self->health,
		self->ammo,
		self->reserve, self->armor, secondary->str, text
	);
}

/* The disk reader stages the player before it opens the destination map.
 * Resolve the trigger index and train event UID only against that map. */
static gboolean
valid_transition(LfxLevel *level, guint trigger, gint event, GError **error)
{
	if (trigger >= lfx_level_get_n_triggers(level) ||
		(event >= 0 && lfx_level_event_for_uid(level, event) < 0)) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Saved transition does not match level");
		return FALSE;
	}
	return TRUE;
}

/* Validate the complete extension before modifying the active player. */
static gboolean
parse_save(
	LfxSession  *self,
	const gchar *blob,
	gchar      **level_name,
	GVariant   **world,
	GError     **error
){
	gchar level[128];
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat health;
	gint ammo;
	gint reserve;
	const gchar *extension;
	gfloat armor = 0;
	LfxCharge charges[G_N_ELEMENTS(self->charges)];
	guint n_charges = 0;
	LfxAmmo bank = { { 0 }, { 0 } };
	gchar kind[16] = { 0 };
	gint parked = 0, rounds = 0;
	gint holstered = 0, train = -1;
	guint trigger = 0;
	gfloat delay = 0, reload = 0, repeat = 0, switching = 0, charge = 0, detonator = 0;
	guint ground = G_MAXUINT;
	gfloat hull = 0, maximum = 0, cooldown = 0, position[3] = { 0 };

	reserve = 200;
	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	g_return_val_if_fail(blob != NULL, FALSE);
	if (sscanf(
		blob,
		"lfx-save 1\nlevel %127s\nfeet %f %f %f\nhealth %f\nammo %d\nreserve %d\n",
		level,
		&x,
		&y,
		&z,
		&health,
		&ammo,
		&reserve
	) < 6 || !isfinite(x) || !isfinite(y) || !isfinite(z) || !isfinite(health)
		|| ammo < 0 || ammo > 1000000) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "save blob is not a librefaction save");
		return FALSE;
	}
	extension = strstr(blob, "\nactions ");
	if (extension && (sscanf(extension, "\nactions %d %f %f %f %f %f",
		&holstered, &reload, &repeat, &switching, &charge, &detonator) != 6 ||
		(holstered != 0 && holstered != 1) ||
		!(reload >= 0 && reload <= 1.35f && repeat >= 0 && repeat <= 0.1f &&
		  switching >= 0 && switching <= 2.23333f && charge >= 0 && charge <= 0.75f &&
		  detonator >= 0 && detonator <= 0.5f))) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid saved weapon timers");
		return FALSE;
	}
	extension = strstr(blob, "\ntransition ");
	if (extension && (sscanf(extension, "\ntransition %u %d %f", &trigger, &train, &delay) != 3 ||
		train < -1 || !isfinite(delay) || delay <= 0)) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid saved transition");
		return FALSE;
	}
	if (delay > 0 && self->level && !valid_transition(self->level, trigger, train, error)) {
		return FALSE;
	}
	extension = strstr(blob, "\narmor ");
	if (extension && (sscanf(extension, "\narmor %f", &armor) != 1 || !isfinite(armor))) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid suit value");
		return FALSE;
	}
	extension = strstr(blob, "\nvehicle ");
	if (extension && (sscanf(extension, "\nvehicle %15s %d %u %f %f %d %f %f %f %f",
		kind, &parked, &ground, &hull, &maximum, &rounds, &cooldown,
		position, position + 1, position + 2) != 10 ||
		(strcmp(kind, "apc") && strcmp(kind, "driller") && strcmp(kind, "jeep") && strcmp(kind, "fighter") && strcmp(kind, "sub")) ||
		(parked != 0 && parked != 1) ||
		!isfinite(hull) || !isfinite(maximum) || hull <= 0 || hull > maximum || maximum > 1000000 ||
		rounds < 0 || rounds > 1000000 || !isfinite(cooldown) || fabsf(cooldown) > 1 ||
		!isfinite(position[0]) || !isfinite(position[1]) || !isfinite(position[2]) ||
		fabsf(position[0]) > 100000 || fabsf(position[1]) > 100000 || fabsf(position[2]) > 100000)) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid vehicle state");
		return FALSE;
	}
	/* Bound both the number of objects and their simulation inputs. */
	extension = blob;
	while ((extension = strstr(extension, "\ncharge "))) {
		LfxCharge c;
		guint axis;

		extension += 8;
		if (n_charges == G_N_ELEMENTS(charges) ||
			sscanf(extension, "%d %f %f %f %f %f %f", &c.stuck,
				c.pos, c.pos + 1, c.pos + 2, c.velocity, c.velocity + 1, c.velocity + 2) != 7 ||
			(c.stuck != 0 && c.stuck != 1)) {
			g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid saved charge");
			return FALSE;
		}
		for (axis = 0; axis < 3; axis++) {
			if (!isfinite(c.pos[axis]) || fabsf(c.pos[axis]) > 100000 ||
				!isfinite(c.velocity[axis]) || fabsf(c.velocity[axis]) > 1000) {
				g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid charge trajectory");
				return FALSE;
			}
		}
		charges[n_charges++] = c;
	}
	extension = blob;
	while ((extension = strstr(extension, "\nmagazine "))) {
		guint slot;
		gint loaded, spare;

		extension += 10;
		if (sscanf(extension, "%u %d %d", &slot, &loaded, &spare) != 3 ||
			slot >= G_N_ELEMENTS(ammo_slots) || loaded < 0 || loaded > 1000000 ||
			spare < 0 || spare > 1000000) {
			g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid ammunition");
			return FALSE;
		}
		bank.loaded[slot] = loaded;
		bank.spare[slot] = spare;
	}
	extension = strstr(blob, "\nstate ");
	if (extension) {
		g_autoptr(GVariant) state = NULL;
		g_auto(GStrv) weapons = NULL;
		g_auto(GStrv) goals = NULL;
		gdouble yaw, pitch;
		gint difficulty, rockets;
		guint weapon, i;

		state = g_variant_parse(G_VARIANT_TYPE("(ddiiuaayaay(auauauau))"),
			extension + 7, NULL, NULL, error);
		if (!state) {
			return FALSE;
		}
		g_variant_get(state, "(ddiiu^aay^aay@(auauauau))", &yaw, &pitch,
			&difficulty, &rockets, &weapon, &weapons, &goals, world);
		if (!isfinite(yaw) || fabs(yaw) > G_MAXFLOAT || !isfinite(pitch) ||
			difficulty < 0 || difficulty > LFX_DIFFICULTY_HARD ||
			rockets < 0 || rockets > 1000000 || (weapons[0] ? weapon >= g_strv_length(weapons) : weapon != 0)) {
			g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid saved player state");
			return FALSE;
		}
		self->difficulty = (LfxDifficulty)difficulty;
		self->rockets = rockets;
		lfx_session_set_look(self, yaw, pitch);
		self->weapon_name = NULL;
		g_ptr_array_set_size(self->inventory, 0);
		for (i = 0; weapons[i]; i++) {
			g_ptr_array_add(self->inventory, g_strdup(weapons[i]));
		}
		select_weapon(self, weapon);
		g_hash_table_remove_all(self->goals);
		for (i = 0; goals[i]; i++) {
			g_hash_table_add(self->goals, g_strdup(goals[i]));
		}
	}
	self->n_charges = n_charges;
	self->parked = parked;
	self->in_vehicle = *kind && !parked;
	self->aircraft = !strcmp(kind, "fighter");
	self->submarine = !strcmp(kind, "sub");
	self->flying = !parked && (self->aircraft || self->submarine);
	self->apc = !strcmp(kind, "apc");
	self->driller = !strcmp(kind, "driller");
	self->driving = self->in_vehicle && !self->flying;
	self->ground_index = ground;
	self->hull = hull;
	self->max_hull = maximum;
	self->cannon_ammo = rounds;
	self->cannon_wait = cooldown;
	memcpy(self->vehicle, position, sizeof(position));
	if (self->body) {
		rebind_body(self);
	}
	memcpy(self->charges, charges, n_charges * sizeof(LfxCharge));
	self->suppressed = strstr(blob, "\nsuppressed 1\n") != NULL;
	self->holstered = holstered;
	self->switch_left = switching;
	self->charge_wait = charge;
	self->detonator_left = detonator;
	self->repeat_wait = repeat;
	self->exit_delay = delay;
	self->exit_trigger = trigger;
	self->train_event = train;
	if (delay > 0 && self->level) {
		lfx_level_trigger_arm(self->level, trigger);
	}
	self->feet[0] = x;
	self->feet[1] = y;
	self->feet[2] = z;
	self->have_footing = self->have_previous = FALSE;
	lfx_session_set_health(self, health);
	self->ammo = ammo;
	self->reserve = CLAMP(reserve, 0, 1000000);
	self->bank = bank;
	store_ammo(self);
	self->armor = CLAMP(armor, 0, 100);
	self->reload_wait = reload;
	if (level_name != NULL) {
		*level_name = g_strdup(level);
	}
	return TRUE;
}

gboolean
lfx_session_load_save(
	LfxSession  *self,
	const gchar *blob,
	gchar      **level_name,
	GError     **error
){
	g_autoptr(GVariant) world = NULL;

	if (!parse_save(self, blob, level_name, &world, error)) {
		return FALSE;
	}
	if (self->level) {
		lfx_level_set_pilot(self->level, self->in_vehicle ? self->ground_index : G_MAXUINT);
	}
	return TRUE;
}

static gboolean
swap_level(
	LfxSession *self,
	LfxLevel   *loaded,
	GError    **error
){
	/* Validate collision before replacing a playable map, including on F9. */
	if (lfx_level_collision(loaded, error) == NULL) {
		return FALSE;
	}
	g_clear_object(&self->body);
	g_set_object(&self->level, loaded);
	self->exit_delay = 0.0f;
	self->train_event = -1;
	self->notice_time = 0;
	self->crouched = FALSE;
	self->holstered = FALSE;
	self->hit_time = 0;
	self->shot_time = 0.0f;
	self->repeat_wait = 0.0f;
	self->cannon_wait = 0.0f;
	self->vy = 0.0f;
	self->climbing = FALSE;
	self->grounded = TRUE;
	self->step_blocked = FALSE;
	g_array_set_size(self->holes, 0);
	self->n_charges = 0;
	self->switch_left = self->charge_wait = self->detonator_left = 0;
	self->dead = FALSE;
	self->health = 100.0f;
	/* Carry the actual magazines and reserves across map boundaries. */
	self->reload_wait = 0.0f;
	entry_loadout(self);
	self->in_vehicle = FALSE;
	self->flying = FALSE;
	self->submarine = self->aircraft = FALSE;
	self->driving = FALSE;
	self->apc = FALSE;
	self->driller = FALSE;
	self->parked = FALSE;
	self->credits = FALSE;
	self->mantle_set = FALSE;
	self->mantle_have = FALSE;
	/*
	 * The previous map's shot must not survive the load.  A test
	 * that reads the shot after use otherwise sees "next level"
	 * from the map that was just left.
	 */
	g_clear_pointer(&self->shot, g_free);
	if (self->hostile_life != NULL) {
		g_array_set_size(self->hostile_life, 0);
	}
	return lfx_session_prepare(self, error);
}

gboolean
lfx_session_load_level(
	LfxSession  *self,
	LfxInstall  *install,
	const gchar *name,
	GError     **error
){
	g_autoptr(LfxLevel) loaded = NULL;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	g_return_val_if_fail(LFX_IS_INSTALL(install), FALSE);
	g_return_val_if_fail(name != NULL, FALSE);
	loaded = lfx_level_load_named_file(install, name, error);
	if (loaded == NULL) {
		return FALSE;
	}
	return swap_level(self, loaded, error);
}

gboolean
lfx_session_complete_exit(
	LfxSession *self,
	LfxInstall *install,
	GError    **error
){
	g_autofree gchar *next = NULL;
	g_autoptr(LfxLevel) loaded = NULL;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	g_return_val_if_fail(LFX_IS_INSTALL(install), FALSE);
	/*
	 * A trigger marked in-vehicle means this segment cannot be left
	 * on foot.  The play loop and the test call this same function.
	 */
	/*
	 * Refuse only when the capsule is standing in a vehicle exit.
	 * A level that also has a foot exit still advances on foot when
	 * the caller is not inside the vehicle volume.
	 */
	if (self->level != NULL && !self->in_vehicle) {
		gfloat x;
		gfloat y;
		gfloat z;
		guint index;

		lfx_session_get_feet(self, &x, &y, &z);
		if (lfx_level_trigger_at(self->level, x, y + 0.9f, z, TRUE, &index)
			&& lfx_level_trigger_needs_vehicle(self->level, index)) {
			g_set_error(error, LFX_ERROR, LFX_ERROR_FAILED, "this exit requires a vehicle");
			return FALSE;
		}
	}
	next = lfx_campaign_next_name(install, lfx_level_get_file_name(self->level));
	if (next == NULL) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_NOT_FOUND,
			"no campaign level follows %s",
			lfx_level_get_file_name(self->level)
		);
		return FALSE;
	}
	loaded = lfx_level_load_named(install, next, error);
	if (loaded == NULL) {
		return FALSE;
	}
	return swap_level(self, loaded, error);
}

static gboolean
edge_down(
	gboolean down,
	gboolean *latch
){
	gboolean edge;

	edge = down && !*latch;
	*latch = down;
	return edge;
}

/*
 * The window and a test both call lfx_session_tick.  This reads the
 * keys that are down and turns a press into one edge so a held key
 * does not fire every frame.
 */
static LfxSession *
loaded_session(LfxSession *self)
{
	LfxSession *loaded;

	if (self->shell == NULL || lfx_shell_get_mode(self->shell) == LFX_SHELL_MENU) {
		return NULL;
	}
	loaded = lfx_shell_session(self->shell);
	if (loaded == NULL || loaded->level == NULL) {
		return NULL;
	}
	return loaded;
}

static void
apply_keys(
	LfxSession *self,
	LfxMove     move,
	gboolean    fire,
	gboolean    use,
	gboolean    blast,
	gboolean    vehicle,
	gboolean    save,
	gboolean    load,
	gfloat      dt
){
	g_autoptr(GError) error = NULL;

	/* Divide long presentation frames into small simulation steps.
	 * Sample input once: an edge must never fire twice or carry
	 * through a transition into a different map. */
	if (self->level && dt > 0.025f && dt <= 0.1f && !self->in_vehicle && !vehicle) {
		LfxLevel *level = self->level;
		gint steps = (gint)ceilf(dt * 60.0f);
		gint i;

		for (i = 0; i < steps; i++) {
			lfx_session_tick(self, move, fire && !i, use && !i, blast && !i, FALSE, dt / steps);
			if (self->level != level || self->dead || self->credits) {
				break;
			}
			move &= ~LFX_MOVE_RELOAD;
			if (!lfx_level_liquid_surface(level, self->feet[0], self->feet[1] + 0.8f, self->feet[2], NULL)) {
				move &= ~LFX_MOVE_JUMP;
			}
		}
	} else {
		lfx_session_tick(self, move, fire, use, blast, vehicle, dt);
	}
	if (save && self->save_path != NULL) {
		if (!lfx_session_write_save(self, self->save_path, &error)) {
			g_printerr("Cannot save %s (%s)\n", self->save_path, error->message);
			g_clear_error(&error);
		}
	}
	if (load && self->save_path != NULL) {
		if (!lfx_session_read_save(self, self->save_path, &error)) {
			g_printerr("Cannot load %s (%s)\n", self->save_path, error->message);
		}
	}
}

/* Reload before changing any live state. swap_level prepares a new
 * default entry, so retain the previous entry until restoration ends. */
static void
retry_entry(LfxSession *self)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GHashTable) goals = NULL;
	LfxInstall *install;
	const gchar *name;
	LfxEntry entry;

	install = self->campaign ? self->campaign : self->install;
	if (!install || !self->level || !self->entry.goals) {
		return;
	}
	name = lfx_level_get_file_name(self->level);
	entry = self->entry;
	goals = g_hash_table_ref(entry.goals);
	if (!name || !lfx_session_load_level(self, install, name, &error)) {
		g_printerr("Cannot retry level (%s)\n", error ? error->message : "missing file name");
		return;
	}
	g_hash_table_unref(self->goals);
	self->goals = g_steal_pointer(&goals);
	memcpy(self->feet, entry.feet, sizeof(self->feet));
	lfx_session_set_look(self, entry.yaw, entry.pitch);
	self->grounded = entry.grounded;
	self->rockets = entry.rockets;
	self->bank = entry.bank;
	read_ammo(self);
	self->suppressed = entry.suppressed;
	self->armor = entry.armor;
	/* Pickups only append; roll back acquisitions made after entry. */
	if (entry.weapons < self->inventory->len) {
		g_ptr_array_set_size(self->inventory, entry.weapons);
		self->weapon_name = NULL;
		select_primary(self);
	}
	if (entry.flying || entry.apc) {
		self->in_vehicle = TRUE;
		self->flying = entry.flying;
		self->submarine = entry.submarine;
		self->aircraft = entry.flying && !entry.submarine;
		self->driving = entry.apc;
		self->apc = entry.apc;
		self->ground_index = G_MAXUINT;
		self->hull = entry.hull;
		self->max_hull = entry.max_hull;
		self->cannon_ammo = entry.cannon_ammo;
		memcpy(self->vehicle, self->feet, sizeof(self->vehicle));
		rebind_body(self);
	}
	remember_entry(self);
}

/* Raising a crouched player must not put the capsule through a duct.
 * Sweep only the additional height, including while standing still. */
static void
pad_stance(LfxSession *self)
{
	const gfloat up[] = { 0, CAPSULE_HEIGHT - CROUCH_HEIGHT, 0 };

	if (!self->body || self->in_vehicle || self->dead) {
		self->crouched = FALSE;
		return;
	}
	if (LFX_PAD_HELD(&self->pad, LEFT_TRIGGER_1) || grl_input_is_key_down(GRL_KEY_C)) {
		self->crouched = TRUE;
		lrg_character_controller_set_height(self->body, CROUCH_HEIGHT);
	} else if (self->crouched && !lrg_collision_mesh_sweep_capsule(
		lfx_level_collision(self->level, NULL), self->feet, CAPSULE_RADIUS, CROUCH_HEIGHT, up, NULL)) {
		self->crouched = FALSE;
		lrg_character_controller_set_height(self->body, CAPSULE_HEIGHT);
	}
}

/* Keep movement flags for the existing traversal checks. The movement
 * integrator uses the original stick vector for direction and speed. */
static LfxMove
pad_motion(LfxSession *self, LfxMove move, gfloat dt)
{
	const LfxPad *pad = &self->pad;
	gfloat scale = CLAMP(dt, 0.0f, 0.1f) * (LFX_PAD_HELD(pad, LEFT_FACE_UP) ? 0.3f : 1.0f);

	scale *= self->options.value[LFX_STICK_SPEED] / 100.0f;
	self->yaw += pad->turn * scale * 3.6f;
	self->pitch = CLAMP(self->pitch + pad->pitch * scale *
		(self->options.value[LFX_INVERT] ? -2.7f : 2.7f), -MAX_PITCH, MAX_PITCH);
	if (LFX_PAD_PRESS(pad, LEFT_FACE_DOWN)) {
		self->pitch = 0;
	}
	self->analog_walk = !(move & (LFX_MOVE_FORWARD | LFX_MOVE_BACK | LFX_MOVE_LEFT | LFX_MOVE_RIGHT))
		&& (pad->side || pad->forward);
	if (self->analog_walk) {
		if (pad->forward) {
			move |= pad->forward > 0 ? LFX_MOVE_FORWARD : LFX_MOVE_BACK;
		}
		if (pad->side && (fabsf(pad->side) > 0.2f || !pad->forward)) {
			move |= pad->side > 0 ? LFX_MOVE_RIGHT : LFX_MOVE_LEFT;
		}
	}
	if (LFX_PAD_HELD(pad, LEFT_THUMB)) {
		move |= LFX_MOVE_SPRINT;
	}
	if (LFX_PAD_PRESS(pad, RIGHT_FACE_UP)) {
		move |= LFX_MOVE_RELOAD;
	}
	return move;
}

static void
step_play(
	LfxSession *self,
	gfloat      dt
){
	LfxMove move;
	gboolean fire;
	gboolean use;
	gboolean blast;
	gboolean vehicle;
	gboolean save;
	gboolean load;
	gboolean jump;
	const LfxPad *pad = &self->pad;

	if (!self->pad_staged) {
		lfx_pad_poll(&self->pad);
	}
	self->pad_staged = FALSE;
	pad_stance(self);

	/*
	 * Always read the key array the window reads.  A wish used to
	 * skip this branch, so a test could pass while E, G, V, F5, and
	 * F9 were unbound.  The wish only fills a key the array does
	 * not already hold.
	 */
	if (!self->dead && !self->in_vehicle && self->inventory->len &&
		self->reload_wait <= 0.0f && self->switch_left <= 0) {
		if (grl_input_is_key_down(GRL_KEY_ONE)) {
			self->holstered = FALSE;
			select_primary(self);
		} else if (edge_down(grl_input_is_key_down(GRL_KEY_Q), &self->cycle_latch) ||
			LFX_PAD_PRESS(pad, RIGHT_FACE_LEFT)) {
			self->holstered = FALSE;
			select_weapon(self, self->weapon ? self->weapon - 1 : self->inventory->len - 1);
		} else if (LFX_PAD_PRESS(pad, RIGHT_FACE_RIGHT)) {
			self->holstered = FALSE;
			select_weapon(self, (self->weapon + 1) % self->inventory->len);
		} else if (LFX_PAD_PRESS(pad, LEFT_FACE_LEFT)) {
			self->holstered = !self->holstered;
		}
	}
	move = keys_to_move();
	jump = edge_down(keys_to_jump() || self->wish_jump || LFX_PAD_HELD(pad, RIGHT_TRIGGER_1), &self->jump_latch);
	/* Flight thrust and the mounted gun accept held controls. */
	if ((keys_to_jump() || LFX_PAD_HELD(pad, RIGHT_TRIGGER_1)) && (self->flying || lfx_level_liquid_surface(self->level,
		self->feet[0], self->feet[1] + 0.8f, self->feet[2], NULL))) {
		jump = TRUE;
	}
	/* Each new press fires immediately. Holding the rifle repeats
	 * at a fixed interval independent of the display refresh rate. */
	self->skip_click &= grl_input_is_mouse_button_down(GRL_MOUSE_BUTTON_LEFT);
	fire = edge_down((!self->skip_click && grl_input_is_mouse_button_down(GRL_MOUSE_BUTTON_LEFT)) || self->wish_fire ||
		LFX_PAD_HELD(pad, RIGHT_TRIGGER_2),
		&self->fire_latch);
	if (edge_down(grl_input_is_mouse_button_down(GRL_MOUSE_BUTTON_RIGHT) ||
		LFX_PAD_HELD(pad, LEFT_TRIGGER_2), &self->alt_latch) && !self->holstered) {
		secondary_fire(self);
	}
	self->repeat_wait = MAX(0.0f, self->repeat_wait - dt);
	if (self->fire_latch) {
		if (self->flying || self->driving) {
			fire = TRUE;
		} else if (g_strcmp0(self->weapon_name, "Assault Rifle") == 0) {
			fire = fire || self->repeat_wait <= 0.0001f;
			if (fire) {
				self->repeat_wait = 0.1f;
			}
		}
	} else {
		self->repeat_wait = 0.0f;
	}
	if (self->holstered && !self->in_vehicle) {
		fire = FALSE;
	}
	use = edge_down(
		grl_input_is_key_down(GRL_KEY_E)
			|| grl_input_is_key_down(GRL_KEY_F)
			|| self->wish_use,
		&self->use_latch
	) || LFX_PAD_PRESS(pad, RIGHT_FACE_DOWN);
	blast = edge_down(
		grl_input_is_key_down(GRL_KEY_G) || self->wish_blast || LFX_PAD_HELD(pad, RIGHT_THUMB),
		&self->blast_latch
	);
	vehicle = edge_down(
		grl_input_is_key_down(GRL_KEY_V) || self->wish_vehicle || LFX_PAD_HELD(pad, MIDDLE_LEFT),
		&self->vehicle_latch
	);
	save = edge_down(
		grl_input_is_key_down(GRL_KEY_F5) || self->wish_save,
		&self->save_latch
	);
	load = edge_down(
		grl_input_is_key_down(GRL_KEY_F9) || self->wish_load,
		&self->load_latch
	);
	if (self->wish != LFX_MOVE_NONE) {
		move |= self->wish;
	}
	self->wish = LFX_MOVE_NONE;
	self->wish_fire = FALSE;
	self->wish_use = FALSE;
	self->wish_blast = FALSE;
	self->wish_vehicle = FALSE;
	self->wish_save = FALSE;
	self->wish_load = FALSE;
	self->wish_jump = FALSE;
	if (jump) {
		move |= LFX_MOVE_JUMP;
	}
	if (self->dead) {
		/* Never overwrite a usable save with a dead player. */
		if (!load && (grl_input_is_key_pressed(GRL_KEY_ENTER) || LFX_PAD_PRESS(pad, RIGHT_FACE_DOWN))) {
			self->holstered = FALSE;
			retry_entry(self);
			return;
		}
		save = FALSE;
	}
	if (!self->dead && pad->slot) {
		move = pad_motion(self, move, dt);
	}
	apply_keys(self, move, fire, use, blast, vehicle, save, load, dt);
	self->analog_walk = FALSE;
	/* Keep recent pickup and interaction notices after their HUD timer
	 * expires. Repeated fire diagnostics do not belong in this list. */
	if (self->notice_time > 0 && self->notice[0] && strcmp(self->notice, self->messages[0])) {
		memmove(self->messages + 1, self->messages, sizeof(self->messages) - sizeof(self->messages[0]));
		g_strlcpy(self->messages[0], self->notice, sizeof(self->messages[0]));
	}
}

void
lfx_session_hold_key(
	gint     key,
	gboolean down
){
	hold_key(key, down);
}

void
lfx_session_hold_mouse(
	gint     button,
	gboolean down
){
	hold_mouse(button, down);
}

void
lfx_session_set_save_path(
	LfxSession  *self,
	const gchar *path
){
	g_return_if_fail(LFX_IS_SESSION(self));
	g_return_if_fail(path != NULL);
	g_set_str(&self->save_path, path);
}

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
){
	g_return_if_fail(LFX_IS_SESSION(self));
	self->wish = move;
	self->wish_fire = fire;
	self->wish_use = use;
	self->wish_blast = blast;
	self->wish_vehicle = vehicle;
	self->wish_save = save;
	self->wish_load = load;
	self->wish_jump = (move & LFX_MOVE_JUMP) != 0;
}

LfxSession *
lfx_session_frame_loaded(
	LfxSession *self,
	gfloat      dt
){
	LfxSession *play;

	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	play = loaded_session(self);
	if (play == NULL) {
		if (self->level == NULL) {
			return NULL;
		}
		play = self;
	}
	/*
	 * Copy a wish set on the menu session onto the loaded session.
	 * The run loop calls step_play on that loaded session.
	 */
	if (play != self && (
		self->wish != LFX_MOVE_NONE
		|| self->wish_fire
		|| self->wish_use
		|| self->wish_blast
		|| self->wish_vehicle
		|| self->wish_save
		|| self->wish_load
		|| self->wish_jump
	)) {
		lfx_session_set_wish(
			play,
			self->wish,
			self->wish_fire,
			self->wish_use,
			self->wish_blast,
			self->wish_vehicle,
			self->wish_save,
			self->wish_load
		);
		self->wish = LFX_MOVE_NONE;
		self->wish_fire = FALSE;
		self->wish_use = FALSE;
		self->wish_blast = FALSE;
		self->wish_vehicle = FALSE;
		self->wish_save = FALSE;
		self->wish_load = FALSE;
		self->wish_jump = FALSE;
	}
	/* Freeze the finished level until the shell handles Enter. */
	if (play->credits) {
		return play;
	}
	step_play(play, dt);
	/*
	 * Use inside an exit loads the next campaign file on the session.
	 * The shell's map list has to follow that file or the banner and
	 * the next launch stay on the map the player already left.
	 */
	if (self->shell != NULL && (g_strcmp0(play->shot, "next level") == 0
		|| g_strcmp0(play->shot, "loaded") == 0)) {
		lfx_shell_note_advanced(self->shell);
		/* The shell releases the campaign when its map list ends. */
		if (play != self && !loaded_session(self)) {
			return NULL;
		}
	}
	return play;
}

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
){
	LfxSession *play;

	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	/*
	 * Same choice the run loop makes.  A menu session with a loaded
	 * campaign steps that campaign.  Stepping the menu session would
	 * walk a NULL level.
	 */
	play = loaded_session(self);
	if (play == NULL) {
		if (self->level == NULL) {
			return NULL;
		}
		play = self;
	}
	apply_keys(play, move, fire, use, blast, vehicle, save, load, dt);
	return play;
}

void
lfx_session_set_install(
	LfxSession *self,
	LfxInstall *install
){
	g_return_if_fail(LFX_IS_SESSION(self));
	g_set_object(&self->campaign, install);
}

static void
note_shot(
	LfxSession  *self,
	const gchar *text
){
	g_free(self->shot);
	self->shot = g_strdup(text);
	/* Keep diagnostics available to callers; surface useful feedback
	 * briefly without overwriting pickups during automatic fire. */
	if (!strcmp(text, "saved") || !strcmp(text, "loaded") || !strcmp(text, "locked")
		|| !strcmp(text, "need a vehicle") || !strcmp(text, "no vehicle nearby")) {
		g_strlcpy(self->notice, text, sizeof(self->notice));
		self->notice_time = 1.6f;
	}
}

/*
 * Fire, blast, and use already wrote the action.  A pickup or a heal
 * on that same tick still applies, but it does not hide the action.
 */
static gboolean
shot_is_action(LfxSession *self)
{
	return self->shot != NULL && (
		g_strcmp0(self->shot, "blast") == 0
		|| g_strcmp0(self->shot, "hostile hit") == 0
		|| g_strcmp0(self->shot, "hit") == 0
		|| g_strcmp0(self->shot, "miss") == 0
		|| g_strcmp0(self->shot, "next level") == 0
		|| g_strcmp0(self->shot, "door open") == 0
		|| g_strcmp0(self->shot, "credits") == 0
		|| g_strcmp0(self->shot, "in vehicle") == 0
		|| g_strcmp0(self->shot, "need a vehicle") == 0
		|| g_strcmp0(self->shot, "saved") == 0
		|| g_strcmp0(self->shot, "loaded") == 0
	);
}

/* Health and suit repairs have separate capacities. */
static gboolean
kind_is_health(const gchar *kind)
{
	return kind != NULL && (
		g_ascii_strcasecmp(kind, "Medical Kit") == 0
		|| g_ascii_strcasecmp(kind, "First Aid Kit") == 0
	);
}

static gboolean
kind_is_suit(const gchar *kind)
{
	return kind && !g_ascii_strcasecmp(kind, "Suit Repair");
}

static gboolean
kind_is_kit(const gchar *kind)
{
	return kind_is_health(kind) || kind_is_suit(kind);
}

/* Keep full pickups on the ground without hiding another item nearby. */
static gboolean
skip_pickup(const gchar *kind, gpointer data)
{
	LfxSession *self = data;
	const LfxPickup *item = lfx_level_pickup(self->level, kind);
	const gchar *weapon;
	gint clip, limit;
	guint slot;

	if (kind_is_health(kind)) {
		return self->health >= 100;
	}
	if (kind_is_suit(kind)) {
		return self->armor >= 100;
	}
	if (!item || (!item->weapon && !item->ammo_for)) {
		return FALSE;
	}
	weapon = item->weapon ? item->weapon : item->ammo_for;
	if (is_charge(weapon)) {
		weapon = "Remote Charges";
	}
	if (item->weapon && !g_ptr_array_find_with_equal_func(self->inventory, weapon, g_str_equal, NULL)) {
		return FALSE;
	}
	lfx_level_ammo_limits(self->level, weapon, &clip, &limit);
	slot = ammo_slot(weapon);
	if (is_charge(weapon)) {
		return self->rockets >= limit;
	}
	if (item->weapon && (!g_ascii_strcasecmp(weapon, "Riot Stick") || !limit)) {
		return TRUE;
	}
	return (clip ? self->bank.spare[reserve_slot(slot)] : self->bank.loaded[slot]) >= limit;
}

static void
apply_pickup(LfxSession *self)
{
	guint index;
	const gchar *kind;
	const LfxPickup *item;
	const gchar *weapon;
	gint count;

	if (self->level == NULL || self->dead) {
		return;
	}
	store_ammo(self);
	/* Reach from the torso; a kit stays available until needed. */
	if (!lfx_level_find_pickup(
		self->level,
		self->feet[0],
		self->feet[1] + 0.9f,
		self->feet[2],
		1.65f,
		&index,
		skip_pickup, self
	)) {
		return;
	}
	kind = lfx_level_item_kind(self->level, index);
	count = lfx_level_item_count(self->level, index);
	if (!lfx_level_take_item(self->level, index)) {
		return;
	}
	item = lfx_level_pickup(self->level, kind);
	weapon = item ? item->weapon : lfx_level_item_weapon(self->level, index);
	if (item && item->sound) {
		play_scene_sound(self->level, item->sound, self->effects);
	} else {
		lfx_effect_play(self->effects, item && (weapon || item->ammo_for) ? LFX_PICKUP : LFX_POWERUP);
	}
	self->notice_time = 1.6f;
	if (kind_is_kit(kind)) {
		gfloat before = kind_is_suit(kind) ? self->armor : self->health;
		gfloat after = MIN(100.0f, before + count);

		g_snprintf(self->notice, sizeof(self->notice), "%s  +%d", kind, (gint)ceilf(after - before));
		if (kind_is_suit(kind)) {
			self->armor = after;
		} else {
			lfx_session_set_health(self, after);
		}
		if (!shot_is_action(self)) {
			note_shot(self, "healed");
		}
		return;
	}
	g_strlcpy(self->notice, kind, sizeof(self->notice));
	if (!item && !g_ascii_strcasecmp(kind, "ammo")) {
		/* Synthetic levels have no item table. */
		self->ammo += count;
	} else if (weapon || (item && item->ammo_for)) {
		const gchar *target = weapon ? weapon : item->ammo_for;
		guint slot;
		gboolean acquired;
		gint clip, limit, loaded = 0, added;
		gint *pool;

		if (is_charge(target)) {
			target = "Remote Charges";
		}
		slot = ammo_slot(target);
		acquired = weapon && !g_ptr_array_find_with_equal_func(self->inventory, target, g_str_equal, NULL);
		lfx_level_ammo_limits(self->level, target, &clip, &limit);
		/* Only a newly acquired gun arrives loaded. Duplicate weapons
		 * and loose ammunition feed the appropriate reserve. */
		pool = is_charge(target) ? &self->rockets :
			clip ? &self->bank.spare[reserve_slot(slot)] : &self->bank.loaded[slot];
		if (weapon && (!g_ascii_strcasecmp(target, "Riot Stick") || !limit)) {
			count = 0;
		}
		if (acquired && clip) {
			loaded = MIN(clip, count);
			self->bank.loaded[slot] = loaded;
		}
		added = MIN(count - loaded, MAX(0, limit - *pool));
		*pool += added;
		read_ammo(self);
		if (acquired) {
			if (self->switch_left > 0 || self->reload_wait > 0) {
				g_ptr_array_add(self->inventory, g_strdup(target));
			} else {
				equip_pickup(self, target);
			}
		}
		if (!g_ascii_strcasecmp(kind, "Silenced 12mm Handgun")) {
			self->suppressed = TRUE;
		}
		if (loaded + added) {
			g_snprintf(self->notice, sizeof(self->notice), "%s  +%d", kind, loaded + added);
		}
	}
	if (!shot_is_action(self)) {
		note_shot(self, "pickup");
	}
}

/*
 * When_Dead on a character that is now dead loads the next map.
 * Defuse_Nuke is the last map's finish and ends the campaign.
 * Heal restores the amount in the event string when the player is
 * near that event. Scripted grants run only on trigger activation.
 */
static void
apply_events(
	LfxSession *self,
	gboolean    shot
){
	guint i;
	guint n;
	gboolean killed;

	if (self->level == NULL) {
		return;
	}
	n = lfx_level_get_n_events(self->level);
	/*
	 * A corpse already in the file is not a kill.  When_Dead fires
	 * only when this shot dropped a living character to zero.  Life
	 * before the shot is the note from the previous tick.
	 */
	killed = FALSE;
	if (shot && self->hostile_life != NULL) {
		guint n_hostiles;

		n_hostiles = lfx_level_get_n_hostiles(self->level);
		if (n_hostiles > self->hostile_life->len) {
			n_hostiles = self->hostile_life->len;
		}
		for (i = 0; i < n_hostiles; i++) {
			gfloat before;

			before = g_array_index(self->hostile_life, gfloat, i);
			if (before > 0.0f && lfx_level_hostile_life(self->level, i) <= 0.0f) {
				killed = TRUE;
				break;
			}
		}
	}
	for (i = 0; i < n; i++) {
		const gchar *kind;
		const gchar *text;

		if (lfx_level_event_fired(self->level, i)) {
			continue;
		}
		kind = lfx_level_event_kind(self->level, i);
		text = lfx_level_event_text(self->level, i);
		if (kind == NULL) {
			continue;
		}
		if (shot && g_ascii_strcasecmp(kind, "When_Dead") == 0 && killed) {
			LfxInstall *install;
			gint watched;
			gboolean watched_died;

			/*
			 * The first link is the actor this event watches.
			 * Any other corpse does not finish the map.  A
			 * planted event with no link still fires, which is
			 * what the play test plants.
			 */
			watched = lfx_level_event_link(self->level, i);
			watched_died = watched < 0;
			if (!watched_died) {
				guint hi;

				for (hi = 0; hi < self->hostile_life->len; hi++) {
					gfloat before;

					before = g_array_index(self->hostile_life, gfloat, hi);
					if (before > 0.0f
						&& lfx_level_hostile_life(self->level, hi) <= 0.0f
						&& lfx_level_hostile_uid(self->level, hi) == watched) {
						watched_died = TRUE;
						break;
					}
				}
			}
			if (!watched_died) {
				continue;
			}
			lfx_level_mark_event(self->level, i);
			/* An actor UID identifies the watched death, not a map exit. */
			if (watched >= 0) {
				continue;
			}
			install = self->campaign != NULL ? self->campaign : self->install;
			if (install != NULL && lfx_session_complete_exit(self, install, NULL)) {
				note_shot(self, "next level");
			}
			return;
		}

		if (g_ascii_strcasecmp(kind, "Heal") == 0) {
			gfloat hx;
			gfloat hy;
			gfloat hz;
			gfloat dx;
			gfloat dy;
			gfloat dz;

			lfx_level_event_position(self->level, i, &hx, &hy, &hz);
			dx = hx - self->feet[0];
			dy = hy - (self->feet[1] + 0.9f);
			dz = hz - self->feet[2];
			if (dx * dx + dy * dy + dz * dz > 4.0f) {
				continue;
			}
			if (text != NULL && text[0] != '\0') {
				lfx_session_set_health(self, self->health + (gfloat)g_ascii_strtod(text, NULL));
			} else {
				lfx_session_set_health(self, self->health + 25.0f);
			}
			lfx_level_mark_event(self->level, i);
			if (!shot_is_action(self)) {
				note_shot(self, "healed");
			}
		}
	}
}

/*
 * Strip a trailing .rfl or .d4l so a link string and a file name
 * compare as the same map.
 */
static void
stem_name(
	const gchar *text,
	gchar       *out,
	gsize        out_len
){
	gsize n;
	const gchar *dot;

	if (out_len == 0) {
		return;
	}
	out[0] = '\0';
	if (text == NULL) {
		return;
	}
	n = strlen(text);
	dot = strrchr(text, '.');
	if (dot != NULL && (
		g_ascii_strcasecmp(dot, ".rfl") == 0
		|| g_ascii_strcasecmp(dot, ".d4l") == 0
	)) {
		n = (gsize)(dot - text);
	}
	if (n >= out_len) {
		n = out_len - 1;
	}
	memcpy(out, text, n);
	out[n] = '\0';
}

/*
 * Index of a map stem in the campaign list, or -1.  A checkpoint
 * Load_Level names an earlier file.  That is not a finish.
 */
static gint
campaign_stem_index(
	GPtrArray   *names,
	const gchar *stem
){
	guint n;

	for (n = 0; n < names->len; n++) {
		gchar listed[64];

		stem_name(g_ptr_array_index(names, n), listed, sizeof(listed));
		if (g_ascii_strcasecmp(listed, stem) == 0) {
			return (gint)n;
		}
	}
	return -1;
}

/* Some side passages return to an earlier map through a different
 * entrance. A paired boundary or objective with no forward
 * destination distinguish a return route from a spawn checkpoint. */
static gint
return_destination(
	LfxLevel  *level,
	GPtrArray *names,
	gint       here
){
	gint earlier = -1;
	gboolean objective = FALSE;
	guint count = 0;
	guint i;

	/* A scripted onward exit may have no direct trigger link. Count
	 * distinct events so overlapping vehicle triggers count once. */
	for (i = 0; i < lfx_level_get_n_events(level); i++) {
		gint dest;
		gchar linked[64];

		if (g_strcmp0(lfx_level_event_kind(level, i), "Goal_Set") == 0) {
			objective = TRUE;
		}
		if (g_strcmp0(lfx_level_event_kind(level, i), "Load_Level") != 0) {
			continue;
		}
		stem_name(lfx_level_event_text(level, i), linked, sizeof(linked));
		dest = campaign_stem_index(names, linked);
		if (dest < 0 || dest == here) {
			continue;
		}
		if (dest > here || (earlier >= 0 && earlier != dest)) {
			return -1;
		}
		earlier = dest;
		count++;
	}
	return (count > 1 || objective) ? earlier : -1;
}

static gboolean
link_advances(
	LfxSession *self,
	guint       index
){
	gchar current[64];
	gint here;
	gint nth;
	LfxInstall *install;
	g_autoptr(GPtrArray) names = NULL;

	install = self->campaign != NULL ? self->campaign : self->install;
	if (install == NULL || self->level == NULL) {
		return FALSE;
	}
	stem_name(lfx_level_get_file_name(self->level), current, sizeof(current));
	names = lfx_campaign_level_names(install);
	here = campaign_stem_index(names, current);
	for (nth = 0; nth < lfx_level_trigger_n_links(self->level, index); nth++) {
		gint event_index;
		const gchar *kind;
		const gchar *text;
		gchar linked[64];
		gint dest;

		event_index = lfx_level_exit_event(
			self->level,
			lfx_level_trigger_link_at(self->level, index, nth), NULL
		);
		if (event_index < 0) {
			continue;
		}
		kind = lfx_level_event_kind(self->level, (guint)event_index);
		text = lfx_level_event_text(self->level, (guint)event_index);
		if (kind == NULL
			|| g_ascii_strcasecmp(kind, "Load_Level") != 0
			|| text == NULL) {
			continue;
		}
		stem_name(text, linked, sizeof(linked));
		dest = campaign_stem_index(names, linked);
		if (dest > here || (dest >= 0 && dest < here
			&& dest == return_destination(self->level, names, here))) {
			return TRUE;
		}
	}
	return FALSE;
}

/*
 * An aircraft crossing a vertical boundary can have different load
 * identifiers on either side. Match the hatch by its mover keys and
 * horizontal offset from the shaft before carrying flight across.
 */
static gboolean
shared_hatch(
	LfxLevel *from,
	LfxLevel *to,
	gfloat    x,
	gfloat    z,
	gfloat    tx,
	gfloat    tz
){
	guint i;

	for (i = 0; i < lfx_level_get_n_movers(from); i++) {
		gfloat a, b, c, dx, dy, dz;
		gint key;
		guint j;

		key = lfx_level_mover_key(from, i, 0);
		if (key < 0 || !lfx_level_mover_travel(from, i, &a, &b, &c, &dx, &dy, &dz)
			|| hypotf(a - x, c - z) > 4.0f) {
			continue;
		}
		for (j = 0; j < lfx_level_get_n_movers(to); j++) {
			gfloat u, v, w;

			if (lfx_level_mover_key(to, j, 0) == key
				&& lfx_level_mover_travel(to, j, &u, &v, &w, &dx, &dy, &dz)
				&& hypotf((a - x) - (u - tx), (c - z) - (w - tz)) < 0.2f) {
				return TRUE;
			}
		}
	}
	return FALSE;
}

/*
 * Some junctions share corridors with more than one incoming map.
 * When the default spawn is in another corridor, check that the new
 * map repeats the Load_Level boundary and has room for the body.
 * An unset spawn can also belong to a translated corridor. Require
 * the same event UID for those so unrelated exits cannot match.
 */
static gboolean
shared_entry(
	LfxSession *self,
	guint       index,
	gint        uid,
	LfxLevel   *next,
	gfloat      feet[3]
){
	gfloat x;
	gfloat y;
	gfloat z;
	gfloat radius;
	gfloat sx;
	gfloat sy;
	gfloat sz;
	guint i;

	lfx_level_trigger_position(self->level, index, &x, &y, &z, &radius);
	lfx_level_get_player_start(next, &sx, &sy, &sz);
	if (hypotf(hypotf(sx - x, sz - z), sy - y) <= 2.0f * radius) {
		return FALSE;
	}
	for (i = 0; i < lfx_level_get_n_triggers(next); i++) {
		gfloat tx;
		gfloat ty;
		gfloat tz;
		gfloat r;
		LrgCollisionMesh *world;
		gint n;
		gboolean match;
		gboolean translated;
		gboolean hatch;

		lfx_level_trigger_position(next, i, &tx, &ty, &tz, &r);

		if (fabsf(r - radius) > 0.01f) {
			continue;
		}
		translated = fabsf(tx - x) > 0.01f || fabsf(ty - y) > 0.01f || fabsf(tz - z) > 0.01f;
		hatch = self->flying && shared_hatch(self->level, next, x, z, tx, tz);
		/* Stacked station modules share XZ and a boundary UID. */
		if (translated && !hatch && (sx != 0.0f || sy != 0.0f || sz != 0.0f)
			&& (fabsf(tx - x) > 0.01f || fabsf(tz - z) > 0.01f || ty <= y)) {
			continue;
		}
		match = FALSE;
		for (n = 0; n < lfx_level_trigger_n_links(next, i); n++) {
			gint link;
			gint event;
			gchar dest[64];
			gchar name[64];

			link = lfx_level_trigger_link_at(next, i, n);
			if (translated && !hatch && link != uid) {
				continue;
			}
			event = lfx_level_event_for_uid(next, link);
			if (event < 0 || g_strcmp0(lfx_level_event_kind(next, event), "Load_Level") != 0) {
				continue;
			}
			stem_name(lfx_level_event_text(next, event), dest, sizeof(dest));
			stem_name(lfx_level_get_file_name(next), name, sizeof(name));
			if (g_ascii_strcasecmp(dest, name) == 0) {
				match = TRUE;
				break;
			}
		}
		if (!match) {
			continue;
		}
		feet[0] = self->feet[0] + (tx - x);
		feet[1] = self->feet[1] + (ty - y);
		feet[2] = self->feet[2] + (tz - z);
		world = lfx_level_collision(next, NULL);
		return world != NULL
			&& !lrg_collision_mesh_overlap_capsule(world, feet,
				self->flying ? 0.9f : CAPSULE_RADIUS, self->flying ? 1.6f : CAPSULE_HEIGHT)
			&& lfx_level_raycast(next, feet[0], feet[1] + 0.2f, feet[2],
				0.0f, -1.0f, 0.0f, 32.0f, NULL, NULL, NULL, NULL);
	}
	return FALSE;
}

/*
 * Follow the volume's stored destination. A same-file checkpoint
 * or a failed load leaves the current map active.
 */
static gboolean
fire_exit(
	LfxSession *self,
	guint       index,
	gboolean    elapsed
){
	LfxInstall *install;
	gint event_index;
	const gchar *kind;
	const gchar *text;
	const gchar *current;

	if (lfx_level_trigger_needs_vehicle(self->level, index) && !self->in_vehicle) {
		note_shot(self, "need a vehicle");
		return FALSE;
	}
	/*
	 * A volume the spawn already sits in is not an exit the player
	 * reached.  Arming happens after the capsule has stood outside
	 * it.  Use at the start of L1S1 sits in a volume that links the
	 * next file; that use must not load it.  A planted use-key exit
	 * is armed by the same leave-and-return the campaign volumes use.
	 */
	if (self->train_event < 0 && !lfx_level_trigger_armed(self->level, index)) {
		return FALSE;
	}
	install = self->campaign != NULL ? self->campaign : self->install;
	if (install == NULL) {
		/*
		 * A door with no install still opens.  Noting "no campaign"
		 * here hid that open.  An exit with no install is the case
		 * that has nowhere to load.
		 */
		if (!lfx_level_trigger_is_door(self->level, index)) {
			note_shot(self, "no campaign");
		}
		return FALSE;
	}
	current = lfx_level_get_file_name(self->level);
	/*
	 * The first link is often a message.  A later link is the
	 * Load_Level that names the next file.  Walk every stored link.
	 */
	{
		gint n_links;
		gint nth;
		gfloat delay;

		n_links = self->train_event >= 0 ? 1 : lfx_level_trigger_n_links(self->level, index);
		for (nth = 0; nth < n_links; nth++) {
			event_index = lfx_level_exit_event(
				self->level,
				self->train_event >= 0 ? self->train_event : lfx_level_trigger_link_at(self->level, index, nth), &delay
			);
			if (event_index < 0) {
				continue;
			}
			kind = lfx_level_event_kind(self->level, (guint)event_index);
			text = lfx_level_event_text(self->level, (guint)event_index);
			if (kind != NULL && g_ascii_strcasecmp(kind, "Defuse_Nuke") == 0) {
				lfx_level_mark_event(self->level, (guint)event_index);
				self->credits = TRUE;
				note_shot(self, "credits");
				return TRUE;
			}
			if (kind == NULL || g_ascii_strcasecmp(kind, "Load_Level") != 0 || text == NULL || text[0] == '\0') {
				continue;
			}
			{
				g_autoptr(LfxLevel) named = NULL;
				gboolean shared;
				gboolean flying, submarine;
				gboolean carry_apc;
				gfloat feet[3];
				gfloat yaw;
				gfloat pitch;

				/* Repeated use must not restart a running countdown. */
				if (!elapsed && delay > 0.0f) {
					if (self->exit_delay <= 0.0f) {
						self->exit_trigger = index;
						self->exit_delay = delay;
					}
					note_shot(self, "exit pending");
					return TRUE;
				}
				named = lfx_level_load_named_file(install, text, NULL);
				if (named == NULL) {
					continue;
				}
				if (current != NULL
					&& g_ascii_strcasecmp(lfx_level_get_file_name(named), current) == 0) {
					continue;
				}
				flying = self->flying;
				submarine = self->submarine;
				carry_apc = self->driving && self->apc
					&& lfx_level_trigger_needs_vehicle(self->level, index);
				shared = self->train_event < 0 && shared_entry(self, index,
					lfx_level_trigger_link_at(self->level, index, nth), named, feet);
				yaw = self->yaw;
				pitch = self->pitch;
				if (swap_level(self, named, NULL)) {
					/* Keep the hull and magazine across vehicle exits.
					 * Actor indices are local to the previous file. */
					if (carry_apc) {
						self->in_vehicle = TRUE;
						self->driving = TRUE;
						self->apc = TRUE;
						self->ground_index = G_MAXUINT;
						memcpy(self->vehicle, self->feet, sizeof(self->feet));
						rebind_body(self);
					}
					if (shared) {
						memcpy(self->feet, feet, sizeof(feet));
						if (flying) {
							memcpy(self->vehicle, feet, sizeof(feet));
							self->in_vehicle = TRUE;
							self->flying = TRUE;
							self->submarine = submarine;
							self->aircraft = !submarine;
							self->ground_index = G_MAXUINT;
						}
						lfx_session_set_look(self, yaw, pitch);
						self->grounded = FALSE;
					}
					remember_entry(self);
					note_shot(self, "next level");
					return TRUE;
				}
			}
		}
	}
	/* Only an explicit linkless exit can request campaign order.
	 * A vehicle check, door or failed load must never skip the map. */
	if (!lfx_level_trigger_is_exit(self->level, index)
		|| lfx_level_trigger_n_links(self->level, index) != 0) {
		return FALSE;
	}
	if (lfx_session_complete_exit(self, install, NULL)) {
		note_shot(self, "next level");
		return TRUE;
	}
	return FALSE;
}

/* A landing switch can link both the door and the car. Check the
 * stored span because the car may already be at its open keyframe.
 */
static gboolean
switch_calls_lift(
	LfxLevel *level,
	guint     index
){
	guint mi;
	gint count;

	count = lfx_level_trigger_n_links(level, index);
	for (mi = 0; mi < lfx_level_get_n_movers(level); mi++) {
		gint nth;

		if (!lfx_level_mover_is_lift(level, mi)) {
			continue;
		}
		for (nth = 0; nth < count; nth++) {
			gint link;
			gint key;

			link = lfx_level_trigger_link_at(level, index, nth);
			for (key = 0; link >= 0 && key < 4; key++) {
				if (link == lfx_level_mover_key(level, mi, key)) {
					return TRUE;
				}
			}
		}
	}
	return FALSE;
}

static void
apply_use(LfxSession *self)
{
	guint index;
	gfloat x;
	gfloat y;
	gfloat z;

	if (self->level == NULL || self->dead) {
		return;
	}
	lfx_session_get_feet(self, &x, &y, &z);
	/* A remote switch brings an empty train to the platform. Only
	 * passengers reach the terminal key's delayed load event. */
	{
		gint stop;

		stop = lfx_level_train_stop(self->level);
		if (stop >= 0) {
			gfloat feet[3] = { x, y, z };
			gint event;

			if (lfx_level_train_use(self->level, stop, feet, &event)) {
				lfx_session_set_feet(self, feet[0], feet[1], feet[2]);
				rebind_body(self);
				note_shot(self, "train moved");
				if (event >= 0) {
					self->train_event = event;
					fire_exit(self, stop, FALSE);
				}
				return;
			}
		}
	}
	/*
	 * Overlapping door volumes share a doorway.  The slab the look
	 * hits is the door.  The nearest centre is a different volume.
	 * An exit the capsule is standing in still finishes the map.
	 * The slab pick only replaces another door.
	 */
	/* A nearby control takes precedence over a different visible slab. */
	if (lfx_level_trigger_at(self->level, x, y + 0.9f, z, self->in_vehicle, &index)
		&& lfx_level_trigger_needs_use(self->level, index)
		&& !lfx_level_trigger_is_exit(self->level, index)) {
		goto door_chosen;
	}
	if (lfx_level_trigger_at(self->level, x, y + 0.9f, z, self->in_vehicle, &index)
		&& lfx_level_trigger_is_door(self->level, index)) {
		gfloat dir[3];
		guint faced;

		if (switch_calls_lift(self->level, index)
			|| (lfx_level_trigger_armed(self->level, index) && link_advances(self, index))) {
			goto door_chosen;
		}
		look_vector(self, &dir[0], &dir[1], &dir[2]);
		if (lfx_level_door_in_front(
			self->level,
			x,
			y + 1.2f,
			z,
			dir[0],
			dir[1],
			dir[2],
			&faced
		)) {
			index = faced;
		}
		goto door_chosen;
	}
	/*
	 * A call volume covers the platform and the doorway past it.
	 * Standing on the car and pressing use would recall the lift
	 * before the landing door opened.  A closed door the look hits
	 * is that doorway.  The facing pick is only for a step that
	 * already stopped on the slab.  Use in an open room must not
	 * open a door the player has not walked up to.
	 */
	{
		gfloat dir[3];
		guint faced;

		look_vector(self, &dir[0], &dir[1], &dir[2]);
		/*
		 * A ray that hits a closed slab is the door the player
		 * is standing against. A stationary use press can reach a
		 * visible door, but cannot activate an exit from a distance.
		 */
		if (lfx_level_door_in_front(
			self->level,
			x,
			y + 1.2f,
			z,
			dir[0],
			dir[1],
			dir[2],
			&faced
		) && (self->step_blocked || (!lfx_level_trigger_is_exit(self->level, faced)
			&& !link_advances(self, faced) && !switch_calls_lift(self->level, faced)))) {
			index = faced;
			goto door_chosen;
		}
		if (self->step_blocked && lfx_level_door_facing(
			self->level,
			x,
			y + 1.2f,
			z,
			dir[0],
			dir[1],
			dir[2],
			&faced
		)) {
			index = faced;
			goto door_chosen;
		}
	}
	/*
	 * A door in front of the look still opens.  An exit only finishes
	 * the map when the capsule is inside that volume.  Standing in
	 * the start room and pressing use does not skip the file.
	 */
	if (!lfx_level_trigger_at(self->level, x, y + 0.9f, z, self->in_vehicle, &index)) {
		/*
		 * A ridden platform stops a fraction short of the call
		 * volume.  Use while standing on that platform is the
		 * return trip.  The volume is the one that links it.
		 */
		{
			guint mi;
			gboolean on_platform;

			on_platform = FALSE;
			for (mi = 0; mi < lfx_level_get_n_movers(self->level); mi++) {
				gfloat mx;
				gfloat my;
				gfloat mz;
				gfloat mdx;
				gfloat mdy;
				gfloat mdz;

				if (!lfx_level_mover_travel(
					self->level, mi, &mx, &my, &mz, &mdx, &mdy, &mdz
				)) {
					continue;
				}
				/* Nearby rising doors are not passenger decks. */
				if (!lfx_level_mover_is_lift(self->level, mi)) {
					continue;
				}
				if ((x - mx) * (x - mx) + (z - mz) * (z - mz) < 16.0f
					&& y > my - 1.5f && y < my + 3.0f) {
					on_platform = TRUE;
					break;
				}
			}
			if (on_platform) {
				guint ti;

				for (ti = 0; ti < lfx_level_get_n_triggers(self->level); ti++) {
					gint nk;
					gint nth;

					nk = lfx_level_trigger_n_links(self->level, ti);
					for (nth = 0; nth < nk; nth++) {
						if (lfx_level_mover_key(self->level, mi, 0)
							== lfx_level_trigger_link_at(self->level, ti, nth)
							|| lfx_level_mover_key(self->level, mi, 1)
							== lfx_level_trigger_link_at(self->level, ti, nth)) {
							index = ti;
							goto door_chosen;
						}
					}
				}
			}
		}

		note_shot(self, "no exit");
		return;
	}
door_chosen:
	if (lfx_level_trigger_needs_use(self->level, index) &&
		!lfx_level_trigger_is_exit(self->level, index) &&
		!link_advances(self, index) &&
		!lfx_level_switch_available(self->level, index, self->in_vehicle)) {
		note_shot(self, "locked");
		return;
	}
	/* Store switch objectives across loads. A Goal_Check links the
	 * key of the shutter it controls on the return trip. */
	{
		gint n;

		for (n = 0; n < lfx_level_trigger_n_links(self->level, index); n++) {
			gint link;
			gint event;
			guint i;

			link = lfx_level_trigger_link_at(self->level, index, n);
			event = lfx_level_event_for_uid(self->level, link);
			if (event >= 0 && g_strcmp0(lfx_level_event_kind(self->level, event), "Goal_Set") == 0) {
				const gchar *goal;

				goal = lfx_level_event_text(self->level, event);
				if (goal != NULL && *goal != '\0') {
					g_hash_table_add(self->goals, g_strdup(goal));
					lfx_level_mark_event(self->level, event);
				}
			}
			for (i = 0; link >= 0 && i < lfx_level_get_n_events(self->level); i++) {
				const gchar *goal;

				if (lfx_level_event_link(self->level, i) != link
					|| g_strcmp0(lfx_level_event_kind(self->level, i), "Goal_Check") != 0) {
					continue;
				}
				goal = lfx_level_event_text(self->level, i);
				if (goal != NULL && *goal != '\0' && !g_hash_table_contains(self->goals, goal)) {
					note_shot(self, "locked");
					return;
				}
			}
		}
	}
	/*
	 * A door opens in place.  Its later Load_Level is the map past
	 * the door, not this doorway.  Finishing here skipped L1S1 when
	 * the capsule walked into the first door volume.  Use on a
	 * door that is already open still follows the link.
	 */
	/*
	 * A switch that is not marked as a door still slides the mover
	 * it links.  L1S3's elevator call is that switch.  Opening only
	 * door-flagged volumes left the platform at the top of the shaft.
	 */
	if (lfx_level_trigger_needs_use(self->level, index) && switch_calls_lift(self->level, index)
		&& lfx_level_open_companion_doors(self->level, index, self->in_vehicle)) {
		rebind_body(self);
	}
	if (!lfx_level_trigger_is_exit(self->level, index)
		&& (!lfx_level_trigger_is_door(self->level, index) || switch_calls_lift(self->level, index))) {
		gfloat rise;

		rise = 0.0f;
		{
			gfloat plat_x;
			gfloat plat_z;

			plat_x = 0.0f;
			plat_z = 0.0f;
		if (lfx_level_slide_linked(self->level, index, &rise, &plat_x, &plat_z)) {
			note_shot(self, "door open");
			if (rise != 0.0f) {
				gfloat px;
				gfloat py;
				gfloat pz;
				/* Recover the departure height from the moved deck. */
				lfx_session_get_feet(self, &px, &py, &pz);
				{
					guint mi;
					gboolean on_platform;
					gfloat deck_y;
					gfloat deck_z;

					on_platform = FALSE;
					deck_y = 0.0f;
					deck_z = pz;
					for (mi = 0; mi < lfx_level_get_n_movers(self->level); mi++) {
						gfloat mx;
						gfloat my;
						gfloat mz;
						gfloat mdx;
						gfloat mdy;
						gfloat mdz;
						gfloat left_y;

						if (!lfx_level_mover_travel(
							self->level, mi, &mx, &my, &mz, &mdx, &mdy, &mdz
						)) {
							continue;
						}
						if (fabsf(mdy) < 2.0f || mx != plat_x || mz != plat_z) {
							continue;
						}
						left_y = my - rise;
						/* A call from the destination brings the car to
						 * the caller. Only riders at the departure height
						 * travel with it, in either direction.
						 */
						if ((px - mx) * (px - mx) + (pz - mz) * (pz - mz) < 144.0f
							&& py > left_y - 1.5f && py < left_y + 3.0f) {
							on_platform = TRUE;
							deck_y = my;
							deck_z = mz;
							break;
						}
					}
					if (on_platform && fabsf(rise) < 8.0f) {
						/* Step onto the centre of the short platform.
						 * The long-shaft landing search can overshoot it. */
						lfx_session_set_feet(self, plat_x, py + rise, plat_z);
					} else if (on_platform && rise < 0.0f) {
						/* Keep the rider above the descending deck. */
						lfx_session_set_feet(self, px, py + rise, deck_z);
					} else if (on_platform) {
						gfloat land;
						gfloat hx;
						gfloat hy;
						gfloat hz;
						gfloat hd;

						/*
						 * The brush origin is not the floor
						 * the player stands on.  A downward
						 * ray from above the arrival finds
						 * the hall or the car.  Landing on
						 * the origin left the feet in the air
						 * beside the shaft.
						 */
						land = py + rise;
						{
							gfloat sample;
							gboolean floored;

							floored = FALSE;
							/*
							 * The switch is beside the shaft, not
							 * on the hall the exit uses.  Land on
							 * the platform's own Z so the walk
							 * meets the doorway.  A sample that
							 * misses the floor stays the arrival.
							 */
							pz = deck_z;
							/*
							 * The car sits over the shaft.  The
							 * static hall floor starts about nine
							 * metres west of the switch and holds
							 * a capsule.  A short sample lands on
							 * the shaft and the next step falls.
							 * Walk both ways until a capsule fits.
							 */
							for (sample = -14.0f; sample <= 6.0f && !floored; sample += 0.5f) {
								gfloat sx;
								gfloat sz;

								sx = px + sample;
								sz = pz;
								if (lfx_level_raycast(
									self->level,
									sx,
									land + 3.0f,
									sz,
									0.0f,
									-1.0f,
									0.0f,
									6.0f,
									&hx,
									&hy,
									&hz,
									&hd
								) && fabsf(hy - land) < 1.5f) {
									gfloat stand[3];

									stand[0] = sx;
									stand[1] = hy;
									stand[2] = sz;
									/*
									 * A ray can hit a lip over the
									 * shaft.  The landing has to
									 * hold a capsule, or the next
									 * step falls.
									 */
									if (lrg_collision_mesh_overlap_capsule(
										lfx_level_collision(self->level, NULL),
										stand,
										CAPSULE_RADIUS,
										CAPSULE_HEIGHT
									)) {
										continue;
									}
									px = sx;
									pz = sz;
									land = hy;
									floored = TRUE;
								}
							}
							if (!floored && deck_y > land && deck_y - land < 1.2f) {
								land = deck_y;
							}
						}
						lfx_session_set_feet(self, px, land, pz);
					}
				}
			}
			if (lfx_level_mover_moved(self->level)) {
				rebind_body(self);
			}
			/* A local mover switch never completes the map. */
			return;
		}
		}
	}
	if (lfx_level_trigger_is_door(self->level, index)
		&& lfx_level_door_is_open(self->level, index)
		&& !link_advances(self, index)) {
		/*
		 * The door is already open and its link is this file
		 * or none.  A second use must not finish the map.
		 * L7S1's doorway reloads L7S1.  A later link still
		 * falls through to the exit below.  The first use
		 * may have marked the door without sliding the slab,
		 * so slide it again.  An already-open slab is a no-op.
		 */
		if (lfx_level_open_door(self->level, index)) {
			if (lfx_level_mover_moved(self->level)) {
				rebind_body(self);
			} else if (lfx_level_door_cut(self->level, index)) {
				rebind_body(self);
			}
		}
		note_shot(self, "door open");
		return;
	}
	if (lfx_level_trigger_is_door(self->level, index)
		&& !lfx_level_door_is_open(self->level, index)) {
		if (lfx_level_open_door(self->level, index)) {
			self->door_closed = FALSE;
			note_shot(self, "door open");
			/*
			 * The cut replaces the collision mesh.  The body
			 * still holds the closed door, so the walk stops
			 * on geometry that is no longer in the level.
			 * A door with no wall triangles does not rebind.
			 */
			/*
			 * A slid slab is the doorway.  Cutting the trigger
			 * sphere on top of that slide deleted the ramp
			 * beside L7S1's door and the walk fell.  Cut only
			 * when no mover moved, which is a compiled wall
			 * with no slab of its own.
			 */
			if (lfx_level_mover_moved(self->level)) {
				rebind_body(self);
			} else if (lfx_level_door_cut(self->level, index)) {
				rebind_body(self);
			}
		}
		/* A same-file checkpoint only opens its door. */
		if (!link_advances(self, index)) {
			note_shot(self, "door open");
			return;
		}
	}
	if (!lfx_level_walk_exit(self->level, index) && fire_exit(self, index, FALSE)) {
		return;
	}
	if (lfx_level_trigger_is_door(self->level, index)
		&& lfx_level_open_door(self->level, index)) {
		self->door_closed = FALSE;
		note_shot(self, "door open");
	}
}

void
lfx_session_tick(
	LfxSession *self,
	LfxMove     move,
	gboolean    fire,
	gboolean    use,
	gboolean    blast,
	gboolean    vehicle,
	gfloat      dt
){
	gint clip = 0, limit;
	gfloat before[3];

	g_return_if_fail(LFX_IS_SESSION(self));
	if (self->level == NULL || self->dead) {
		return;
	}
	if (self->body == NULL) {
		lfx_session_prepare(self, NULL);
	}
	if (dt <= 0.0f) {
		dt = 1.0f / 60.0f;
	}
	/*
	 * A walking step longer than a tenth of a second is a stalled
	 * frame.  A vehicle step may be a full second so a held key
	 * covers the exit.
	 */
	if (!self->in_vehicle && !vehicle && dt > 0.1f) {
		dt = 1.0f / 60.0f;
	}
	self->view_time += dt;
	memcpy(before, self->feet, sizeof(before));
	self->switch_left = MAX(0.0f, self->switch_left - dt);
	self->detonator_left = MAX(0.0f, self->detonator_left - dt);
	self->charge_wait = MAX(0.0f, self->charge_wait - dt);
	step_charges(self, dt);
	self->walking = (move & (LFX_MOVE_FORWARD | LFX_MOVE_BACK | LFX_MOVE_LEFT | LFX_MOVE_RIGHT)) != 0;
	self->shot_time = MAX(0.0f, self->shot_time - dt);
	self->hit_time = MAX(0.0f, self->hit_time - dt);
	self->notice_time = MAX(0.0f, self->notice_time - dt);
	self->pain_wait = MAX(0.0f, self->pain_wait - dt);
	/* The player can leave the volume after starting a timed exit. */
	if (self->exit_delay > 0.0f) {
		self->exit_delay -= dt;
		if (self->exit_delay <= 0.0f && fire_exit(self, self->exit_trigger, TRUE)) {
			return;
		}
	}
	if (vehicle && self->parked && !self->in_vehicle
		&& (self->ground_index == G_MAXUINT || (lfx_level_actor_visible(self->level, self->ground_index)
			&& lfx_level_hostile_life(self->level, self->ground_index) > 0))
		&& hypotf(self->feet[0] - self->vehicle[0], self->feet[2] - self->vehicle[2]) < 3.0f
		&& fabsf(self->feet[1] - self->vehicle[1]) < 3.0f) {
		self->in_vehicle = TRUE;
		self->flying = self->aircraft || self->submarine;
		self->driving = !self->flying;
		lfx_level_set_pilot(self->level, self->ground_index);
		memcpy(self->feet, self->vehicle, sizeof(self->feet));
		self->parked = FALSE;
		rebind_body(self);
	} else if (vehicle && (self->driving || self->flying)) {
		lfx_level_set_pilot(self->level, G_MAXUINT);
		self->in_vehicle = FALSE;
		self->driving = FALSE;
		self->flying = FALSE;
		self->vy = 0;
		self->parked = TRUE;
		rebind_body(self);
		note_shot(self, "on foot");
	} else if (vehicle && !self->in_vehicle) {
		mount_vehicle(self, TRUE);
		note_shot(self, self->in_vehicle ? "in vehicle" : "no vehicle nearby");
	}
	/*
	 * Use on the same step as enter still finishes an exit.  The
	 * vehicle note is replaced when the exit loads.
	 */
	if (self->driving) {
		gfloat motion[3];
		gfloat distance;
		LrgCharacterMove moved;

		/* Snap to slopes. Pitch aims the gun independently of travel. */
		distance = 12.0f * dt * (!!(move & LFX_MOVE_FORWARD) - !!(move & LFX_MOVE_BACK));
		if (self->analog_walk) {
			distance = 12.0f * dt * self->pad.forward;
		}
		self->vy = MAX(-20.0f, self->vy - GRAVITY * dt);
		motion[0] = sinf(self->yaw) * distance;
		motion[1] = self->vy * dt;
		motion[2] = cosf(self->yaw) * distance;
		remember_footing(self);
		if (lrg_character_controller_move(self->body, self->feet, motion, TRUE, &moved)) {
			memcpy(self->feet, moved.position, sizeof(self->feet));
			self->grounded = moved.grounded;
			check_footing(self);
			memcpy(self->vehicle, self->feet, sizeof(self->feet));
			if (moved.grounded) {
				self->vy = 0.0f;
			}
			lfx_level_place_hostile(self->level, self->ground_index,
				self->feet[0], self->feet[1], self->feet[2]);
		}
		self->cannon_wait = MAX(0.0f, self->cannon_wait - dt);
	} else if (self->in_vehicle) {
		gfloat dir[3];
		gfloat step;

		look_vector(self, &dir[0], &dir[1], &dir[2]);
		step = (self->submarine ? 5.0f : 8.0f) * dt;
		/* Pitch steers a fighter. Space lifts it vertically in a shaft. */
		if (self->flying) {
			self->cannon_wait = MAX(0.0f, self->cannon_wait - dt);
		}
		if (self->flying && (move & LFX_MOVE_JUMP)) {
			lfx_session_drive(self, 0.0f, step, 0.0f);
		} else if (self->flying && LFX_PAD_HELD(&self->pad, LEFT_TRIGGER_1)) {
			lfx_session_drive(self, 0.0f, -step, 0.0f);
		}
		if (self->analog_walk) {
			step *= fabsf(self->pad.forward);
		}
		if (!self->flying) {
			dir[1] = 0.0f;
		}
		if (move & LFX_MOVE_FORWARD) {
			lfx_session_drive(self, dir[0] * step, dir[1] * step, dir[2] * step);
		}
		if (move & LFX_MOVE_BACK) {
			lfx_session_drive(self, -dir[0] * step, -dir[1] * step, -dir[2] * step);
		}
	} else {
		gfloat x, z;

		/* Actual travel keeps a blocked walk silent. */
		x = self->feet[0];
		z = self->feet[2];
		lfx_session_move(self, move, dt);
		if (self->walking && self->grounded) {
			self->stride += hypotf(self->feet[0] - x, self->feet[2] - z);
			if (self->stride >= 1.65f) {
				self->stride = 0;
				self->left_step = !self->left_step;
				lfx_effect_play(self->effects, self->left_step ? LFX_STEP : LFX_STEP_ALT);
			}
		}
	}
	/* Reload only the selected magazine. */
	if ((move & LFX_MOVE_RELOAD) || self->reload_wait > 0) {
		lfx_level_ammo_limits(self->level, self->weapon_name, &clip, &limit);
	}
	if (!self->in_vehicle && self->weapon_name && g_ascii_strcasecmp(self->weapon_name, "Riot Stick")
		&& (move & LFX_MOVE_RELOAD) && self->reload_wait <= 0.0f && self->switch_left <= 0
		&& self->ammo < clip && self->reserve > 0) {
		self->reload_wait = 1.35f;
		lfx_effect_play(self->effects, LFX_RELOAD);
	}
	if (self->reload_wait > 0.0f) {
		self->reload_wait = MAX(0.0f, self->reload_wait - dt);
		if (self->reload_wait <= 0.0f) {
			gint rounds;

			rounds = CLAMP(clip - self->ammo, 0, self->reserve);
			self->ammo += rounds;
			self->reserve -= rounds;
		}
	}
	if (fire && (self->in_vehicle || self->weapon_name) && self->reload_wait <= 0.0f &&
		self->switch_left <= 0 && (self->in_vehicle || is_charge(self->weapon_name) ||
			!g_ascii_strcasecmp(self->weapon_name, "Riot Stick") || self->ammo > 0)) {
		if (!self->in_vehicle && is_charge(self->weapon_name)) {
			if (throw_charge(self)) {
				note_shot(self, "charge thrown");
			}
		} else if (lfx_session_fire(self)) {
			note_shot(self, "hostile hit");
		} else if (lfx_session_hitscan(self, NULL)) {
			note_shot(self, "hit");
		} else {
			note_shot(self, "miss");
		}
	}
	if (blast) {
		if (lfx_session_blast(self)) {
			lfx_effect_play(self->effects, LFX_BLAST);
			note_shot(self, "blast");
		}
	}
	if (self->level != NULL && !self->dead && !self->in_vehicle) {
		gfloat rx;
		gfloat ry;
		gfloat rz;
		gfloat ox;
		gfloat oy;
		gfloat oz;

		/* A remote call changes collision even when the operator
		 * stays at the switch. Rebind after empty trips as well. */
		lfx_session_get_feet(self, &ox, &oy, &oz);
		if (lfx_level_step_platforms(self->level, ox, oy, oz, &rx, &ry, &rz, dt)) {
			lfx_session_set_feet(self, rx, ry, rz);
		}
		if (self->body && lrg_character_controller_get_world(self->body) != lfx_level_collision(self->level, NULL)) {
			rebind_body(self);
		}
	}
	if (self->level != NULL && !self->dead) {
		guint n;
		guint i;
		gfloat ax;
		gfloat ay;
		gfloat az;
		gboolean inside_any;
		guint inside;

		/*
		 * A volume the capsule is not standing in becomes armed, so
		 * the next time the player walks into it the exit can fire.
		 * The volume under the spawn stays unarmed until they leave.
		 */
		lfx_session_get_feet(self, &ax, &ay, &az);
		n = lfx_level_get_n_triggers(self->level);
		inside_any = lfx_level_trigger_at(self->level, ax, ay + 0.9f, az, self->in_vehicle, &inside);
		for (i = 0; i < n; i++) {
			gfloat tx;
			gfloat ty;
			gfloat tz;
			gfloat radius;
			gfloat dx;
			gfloat dy;
			gfloat dz;

			lfx_level_trigger_position(self->level, i, &tx, &ty, &tz, &radius);
			dx = ax - tx;
			dy = (ay + 0.9f) - ty;
			dz = az - tz;
			if ((!inside_any || inside != i) && dx * dx + dy * dy + dz * dz > radius * radius) {
				lfx_level_trigger_arm(self->level, i);
			}
		}
	}
	if (self->level && !self->dead && self->exit_delay <= 0) {
		gint exit_index = lfx_level_crossing(self->level, before, self->feet, self->in_vehicle,
			self->driving ? 0.9f : CAPSULE_RADIUS,
			self->crouched && !self->in_vehicle ? CROUCH_HEIGHT : CAPSULE_HEIGHT);

		/* The approach overlaps a nearer, linkless door. Dispatch
		 * the actual loading plane before the ordinary Use picker. */
		if (exit_index < 0 && !self->in_vehicle) {
			exit_index = lfx_level_gate_exit(self->level, self->feet);
		}
		if (exit_index >= 0) {
			lfx_level_trigger_arm(self->level, exit_index);
			if (fire_exit(self, exit_index, FALSE)) {
				return;
			}
		}
		if (!self->in_vehicle && lfx_level_open_proximity_doors(self->level, self->feet)) {
			rebind_body(self);
		}
	}
	/*
	 * A landing door sits in front of the elevator.  The call volume
	 * covers the car, so a use there recalls the lift and the walk
	 * never asks for the door.  A step that did not move, aimed at a
	 * closed door within a step, is that doorway.  Opening it is the
	 * same use the player presses once they are against the slab.
	 */
	if (!use && self->step_blocked && self->level != NULL && !self->dead && !self->in_vehicle
		&& (move & (LFX_MOVE_FORWARD | LFX_MOVE_BACK | LFX_MOVE_LEFT | LFX_MOVE_RIGHT)) != 0) {
		gfloat dir[3];
		guint faced;
		gfloat sx;
		gfloat sy;
		gfloat sz;

		lfx_session_get_feet(self, &sx, &sy, &sz);
		look_vector(self, &dir[0], &dir[1], &dir[2]);
		if (lfx_level_door_in_front(self->level, sx, sy + 1.2f, sz,
			dir[0], dir[1], dir[2], &faced) || lfx_level_door_facing(
			self->level,
			sx,
			sy + 1.2f,
			sz,
			dir[0],
			dir[1],
			dir[2],
			&faced
		)) {
			/* Walking into a manual door cannot press its button. */
			use = !lfx_level_trigger_needs_use(self->level, faced);
		}
	}
	if (use) {
		/*
		 * A shot left by the map just loaded must not count as this
		 * use.  apply_use writes a fresh one when it advances.
		 */
		g_clear_pointer(&self->shot, g_free);
		apply_use(self);
	} else if (self->level != NULL && !self->dead) {
		/*
		 * An automatic volume fires when the capsule walks into it.
		 * A use-key volume still waits for E.
		 */
		guint index;
		gfloat x;
		gfloat y;
		gfloat z;

		lfx_session_get_feet(self, &x, &y, &z);
		if (lfx_level_trigger_at(self->level, x, y + 0.9f, z, self->in_vehicle, &index)
			&& lfx_level_trigger_is_automatic(self->level, index)
			&& lfx_level_trigger_armed(self->level, index)) {
			gint nth;
			gint n_links;

			if (lfx_level_trigger_is_exit(self->level, index) && fire_exit(self, index, FALSE)) {
				/* The old trigger index is invalid after a map change. */
				return;
			}
			/*
			 * An automatic volume that links Explode is the
			 * charge on the corridor wall.  The blast point is
			 * the event position the file stored.  A volume
			 * with no explode leaves the mesh alone.
			 */
			n_links = lfx_level_trigger_n_links(self->level, index);
			for (nth = 0; nth < n_links; nth++) {
				gint event_index;
				const gchar *kind;
				gfloat ex;
				gfloat ey;
				gfloat ez;

				event_index = lfx_level_event_for_uid(
					self->level,
					lfx_level_trigger_link_at(self->level, index, nth)
				);
				if (event_index < 0) {
					continue;
				}
				kind = lfx_level_event_kind(self->level, (guint)event_index);
				if (kind == NULL || g_ascii_strcasecmp(kind, "Explode") != 0) {
					continue;
				}
				if (lfx_level_event_fired(self->level, (guint)event_index)) {
					continue;
				}
				lfx_level_event_position(self->level, (guint)event_index, &ex, &ey, &ez);
				lfx_level_mark_event(self->level, (guint)event_index);
				if (lfx_level_get_hardness(self->level) < 100.0f
					&& lfx_level_subtract_sphere(self->level, ex, ey, ez, 2.5f) > 0) {
					gfloat hole[] = { ex, ey, ez, 2.5f };

					g_array_append_vals(self->holes, hole, 1);
					rebind_body(self);
				}
			}
		}
	}
	/*
	 * Walking onto a placed pickup grants it.  When_Dead only runs
	 * after a shot on this tick, so a corpse already in the file
	 * does not skip the map.  Heal and a granted item still run.
	 */
	if (self->level) {
		lfx_level_cinema_enable(self->level, self->interactive);
		if (lfx_level_step_scripts(self->level, self->feet, use, self->in_vehicle, dt,
			play_scene_sound, self->effects)) {
			rebind_body(self);
		}
	}
	apply_pickup(self);
	apply_events(self, fire || blast);
	/*
	 * Remember life after the shot so the next tick can tell a
	 * fresh kill from a corpse the file already stored.
	 */
	if (self->level != NULL && self->hostile_life != NULL) {
		guint hi;
		guint hn;

		hn = lfx_level_get_n_hostiles(self->level);
		g_array_set_size(self->hostile_life, (gint)hn);
		for (hi = 0; hi < hn; hi++) {
			g_array_index(self->hostile_life, gfloat, hi) = lfx_level_hostile_life(self->level, hi);
		}
	}
	/*
	 * Hostiles pursue and strike on the same tick the window calls.
	 * A test that injects damage does not exercise this path.
	 */
	if (!self->dead && self->level != NULL) {
		gfloat dealt;

		if (lfx_level_step_combat(
			self->level,
			self->feet[0],
			self->feet[1],
			self->feet[2],
			dt,
			&dealt, enemy_shot, self->effects
		)) {
			lfx_session_damage(self, dealt);
			if (dealt > 0 && self->pain_wait <= 0) {
				lfx_effect_play(self->effects, LFX_HURT);
				self->pain_wait = 0.75f;
			}
			/*
			 * A player shot on this same tick already noted the
			 * hit.  Do not replace that with the hostile's reply
			 * unless the reply killed the player.
			 */
			/*
			 * Fire, blast, and use already wrote the action note.
			 * Replace it only when the player did none of those.
			 */
			if (!fire && !blast && !use) {
				note_shot(self, self->dead ? "killed" : "hurt");
			}
		}
	}
}

gboolean
lfx_session_write_save(
	LfxSession  *self,
	const gchar *path,
	GError     **error
){
	g_autofree gchar *blob = NULL;
	const gchar *name;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	g_return_val_if_fail(path != NULL, FALSE);
	/* Never replace a usable slot with a checkpoint beyond the replay
	 * limit enforced by restore_cuts(). */
	if (self->holes->len > 4096) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_FAILED, "Too many terrain cuts to save");
		return FALSE;
	}
	name = self->level != NULL ? lfx_level_get_file_name(self->level) : "";
	blob = lfx_session_save(self, name);
	if (!g_file_set_contents(path, blob, -1, error)) {
		return FALSE;
	}
	g_set_str(&self->save_path, path);
	note_shot(self, "saved");
	return TRUE;
}

/* Validate all cuts before touching collision. A disk load normally has
 * a fresh map; an embedded caller may already have applied a prefix. */
static gboolean
restore_cuts(LfxLevel *level, GArray *prior, GArray *cuts, const gchar *blob, GError **error)
{
	const gchar *line = blob;
	guint i;

	while ((line = strstr(line, "\ncut "))) {
		gfloat hole[4];

		line += 5;
		if (!level || cuts->len >= 4096 ||
			sscanf(line, "%f %f %f %f", hole, hole + 1, hole + 2, hole + 3) != 4 ||
			!(fabsf(hole[0]) <= 100000 && fabsf(hole[1]) <= 100000 && fabsf(hole[2]) <= 100000) ||
			(hole[3] != 2.5f && hole[3] != 5.0f)) {
			g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Invalid terrain cut");
			return FALSE;
		}
		g_array_append_vals(cuts, hole, 1);
	}
	if (prior && prior->len && (prior->len > cuts->len ||
		memcmp(prior->data, cuts->data, prior->len * 4 * sizeof(gfloat)))) {
		g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Terrain rollback requires a fresh level");
		return FALSE;
	}
	for (i = prior ? prior->len : 0; i < cuts->len; i++) {
		const gfloat *hole = (const gfloat *)cuts->data + 4 * i;

		lfx_level_subtract_sphere(level, hole[0], hole[1], hole[2], hole[3]);
	}
	return TRUE;
}

gboolean
lfx_session_read_save(
	LfxSession  *self,
	const gchar *path,
	GError     **error
){
	g_autofree gchar *blob = NULL;
	g_autofree gchar *name = NULL;
	g_autoptr(LfxSession) saved = NULL;
	g_autoptr(GVariant) world = NULL;
	LfxInstall *install;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);
	g_return_val_if_fail(path != NULL, FALSE);
	if (!g_file_get_contents(path, &blob, NULL, error)) {
		return FALSE;
	}
	/* Stage the saved values until the named map and collision world load. */
	saved = g_object_new(LFX_TYPE_SESSION, NULL);
	if (!parse_save(saved, blob, &name, &world, error)) {
		return FALSE;
	}
	install = self->campaign != NULL ? self->campaign : self->install;
	if (saved->exit_delay > 0 && !install && (!self->level ||
		!valid_transition(self->level, saved->exit_trigger, saved->train_event, error))) {
		if (!self->level) {
			g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "No level for saved transition");
		}
		return FALSE;
	}
	if (install) {
		g_autoptr(LfxLevel) loaded = lfx_level_load_named_file(install, name, error);

		if (!loaded) {
			return FALSE;
		}
		if (saved->exit_delay > 0 && !valid_transition(loaded, saved->exit_trigger, saved->train_event, error)) {
			return FALSE;
		}
		/* Recreate drops before applying the consumed-item indices. */
		if (!lfx_level_load_encounter(loaded, blob, error)) {
			return FALSE;
		}
		if (saved->ground_index != G_MAXUINT && (saved->driving || saved->flying || saved->parked)) {
			const gchar *expected = saved->submarine ? "sub" : saved->aircraft ? "Fighter01" :
				saved->apc ? "APC" : saved->driller ? "Driller01" : "Jeep01";

			if (saved->ground_index >= lfx_level_get_n_entities(loaded) ||
				g_strcmp0(lfx_level_entity_class(loaded, saved->ground_index), expected)) {
				g_set_error_literal(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "Vehicle does not match level");
				return FALSE;
			}
		}
		if (world) {
			lfx_level_restore_checkpoint(loaded, world);
		}
		if (!lfx_level_load_platforms(loaded, blob, error) ||
			!restore_cuts(loaded, NULL, saved->holes, blob, error) || !swap_level(self, loaded, error)) {
			return FALSE;
		}
	} else if (!restore_cuts(self->level, self->holes, saved->holes, blob, error)) {
		return FALSE;
	}
	g_array_unref(self->holes);
	self->holes = g_steal_pointer(&saved->holes);
	if (world) {
		self->difficulty = saved->difficulty;
		self->rockets = saved->rockets;
		self->suppressed = saved->suppressed;
		self->n_charges = saved->n_charges;
		memcpy(self->charges, saved->charges, sizeof(self->charges));
		g_hash_table_unref(self->goals);
		self->goals = g_steal_pointer(&saved->goals);
		g_ptr_array_unref(self->inventory);
		self->inventory = g_steal_pointer(&saved->inventory);
		self->weapon_name = NULL;
		select_weapon(self, saved->weapon);
		lfx_session_set_look(self, saved->yaw, saved->pitch);
	}
	memcpy(self->feet, saved->feet, sizeof(self->feet));
	self->in_vehicle = saved->in_vehicle;
	self->parked = saved->parked;
	self->flying = saved->flying;
	self->submarine = saved->submarine;
	self->aircraft = saved->aircraft;
	if (self->level) {
		lfx_level_set_pilot(self->level, self->in_vehicle ? saved->ground_index : G_MAXUINT);
	}
	self->driving = saved->driving;
	self->apc = saved->apc;
	self->driller = saved->driller;
	self->ground_index = saved->ground_index;
	self->hull = saved->hull;
	self->max_hull = saved->max_hull;
	self->cannon_ammo = saved->cannon_ammo;
	self->cannon_wait = saved->cannon_wait;
	memcpy(self->vehicle, saved->vehicle, sizeof(self->vehicle));
	if (self->driving || (!install && self->holes->len)) {
		rebind_body(self);
	}
	lfx_session_set_health(self, saved->health);
	self->armor = saved->armor;
	self->ammo = saved->ammo;
	self->reserve = saved->reserve;
	self->bank = saved->bank;
	self->reload_wait = saved->reload_wait;
	self->repeat_wait = saved->repeat_wait;
	self->holstered = saved->holstered;
	self->switch_left = saved->switch_left;
	self->charge_wait = saved->charge_wait;
	self->detonator_left = saved->detonator_left;
	self->exit_delay = saved->exit_delay;
	self->exit_trigger = saved->exit_trigger;
	self->train_event = saved->train_event;
	if (self->exit_delay > 0) {
		lfx_level_trigger_arm(self->level, self->exit_trigger);
	}
	self->have_footing = self->have_previous = FALSE;
	if (world) {
		remember_entry(self);
	}
	note_shot(self, "loaded");
	return TRUE;
}

const gchar *
lfx_session_get_shot(LfxSession *self)
{
	g_return_val_if_fail(LFX_IS_SESSION(self), NULL);
	return self->shot;
}

void
lfx_session_present(
	LfxSession  *self,
	gpointer     window,
	const gchar *banner,
	gfloat       dt
){
	g_autoptr(GrlCamera3D) camera = NULL;
	g_autoptr(GrlColor) sky = NULL;
	g_autoptr(GrlColor) hud = NULL;
	gfloat look[3];
	g_auto(LfxOverlay) overlay = { 0 };

	g_return_if_fail(LFX_IS_SESSION(self));
	g_return_if_fail(window != NULL);
	if (self->body == NULL) {
		lfx_session_prepare(self, NULL);
	}
	if (dt <= 0.0f || dt > 0.1f) {
		dt = 1.0f / 60.0f;
	}
	step_look(self);
	step_play(self, dt);
	look_vector(self, &look[0], &look[1], &look[2]);
	camera = grl_camera3d_new();
	grl_camera3d_set_fovy(camera, 75.0f);
	{
		g_autoptr(GrlVector3) up = NULL;

		up = grl_vector3_new(0.0f, 1.0f, 0.0f);
		grl_camera3d_set_up(camera, up);
	}
	grl_camera3d_set_position_xyz(
		camera,
		self->feet[0],
		lfx_session_eye_y(self),
		self->feet[2]
	);
	grl_camera3d_set_target_xyz(
		camera,
		self->feet[0] + look[0],
		lfx_session_eye_y(self) + look[1],
		self->feet[2] + look[2]
	);
	sky = grl_color_new(18, 16, 14, 255);
	hud = grl_color_new(220, 200, 160, 255);
	draw_view(&overlay, camera, sky, hud, self, banner != NULL ? banner : "");
}

#include "lfx-control.inc"

/* Keep the body parked. A skip advances the same sequence of cues in
 * bounded steps, without playing the remaining speech all at once. */
static void
step_cinema(LfxSession *owner, LfxSession *play, GPtrArray *effects, gfloat dt, gboolean skip)
{
	guint i;
	gint exit_index = lfx_level_cinema_exit(play->level);

	if (skip && effects) {
		for (i = LFX_N_EFFECTS; i < effects->len; i++) {
			grl_sound_stop(effects->pdata[i]);
		}
	}
	do {
		gfloat step = lfx_level_cinema_step(play->level, skip ? 1.0f / 15 : dt);

		if (lfx_level_step_scripts(play->level, play->feet, FALSE, play->in_vehicle, step,
			play_scene_sound, skip ? NULL : effects)) {
			rebind_body(play);
		}
		if (lfx_level_camera(play->level, NULL)) {
			lfx_level_step_combat(play->level, play->feet[0], play->feet[1], play->feet[2],
				step, NULL, NULL, NULL);
		}
		if (exit_index >= 0 && !lfx_level_camera(play->level, NULL)) {
			/* Automatic cinematic loads may start inside the spawn volume. */
			lfx_level_trigger_arm(play->level, (guint)exit_index);
			play->exit_delay = 0;
			fire_exit(play, (guint)exit_index, TRUE);
			break;
		}
		if (exit_index < 0 && play->exit_delay > 0) {
			play->exit_delay -= step;
			if (play->exit_delay <= 0.001f) {
				play->exit_delay = 0;
				fire_exit(play, play->exit_trigger, TRUE);
				break;
			}
		}
	} while (skip && lfx_level_camera(play->level, NULL));
	play->look_ready = FALSE;
	play->skip_click = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
	play->jump_latch = IsKeyDown(KEY_SPACE);
	if (owner != play && !lfx_level_camera(play->level, NULL) && !g_strcmp0(play->shot, "next level")) {
		lfx_shell_note_advanced(owner->shell);
	}
}

gboolean
lfx_session_run(
	LfxSession *self,
	GError    **error
){
	return lfx_window_run(self, FALSE, NULL, NULL, error);
}

gboolean
lfx_window_run(LfxSession *self, gboolean silent, const gchar *control, const gchar *brain, GError **error)
{
	g_auto(LfxControl) ctl = { 0 };
	gboolean controlled = control || brain;
	gboolean audio_ready = FALSE;
	g_autoptr(LrgInput) gamepads = NULL;
	g_autoptr(LrgControllerMonitor) monitor = NULL;
	guint monitored = 0;
	LfxPad pad = { 0 };
	guint blocked = 0;
	g_autoptr(LrgGrlWindow) window = NULL;
	g_auto(LfxOverlay) overlay = { 0 };
	g_autoptr(GPtrArray) effects = NULL;
	g_auto(LfxMovie) movie = { 0 };
	g_autofree gchar *options_path = g_build_filename(g_get_user_config_dir(), "librefaction", "options.ini", NULL);
	g_autoptr(GrlCamera3D) camera = NULL;
	g_autoptr(GrlColor) sky = NULL;
	g_autoptr(GrlColor) hud = NULL;
	GrlWindow *grl;
	gint frame;

	g_return_val_if_fail(LFX_IS_SESSION(self), FALSE);

	if (control) {
		ctl.input = !strcmp(control, "-") ? stdin : fopen(control, "r");
		if (!ctl.input) {
			g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s: %s", control, g_strerror(errno));
			return FALSE;
		}
	} else if (brain && strcmp(brain, "local")) {
		ctl.judge = lrg_decider_new(brain, error);
		if (!ctl.judge) {
			return FALSE;
		}
		lrg_decider_set_timeout_ms(ctl.judge, 10000);
	}
	/*
	 * Wayland does not honour a later set_size.  When no size was
	 * requested, a 1x1 window reads the monitor and is closed before
	 * the real window opens at that size.
	 */
	/*
	 * raylib prints one INFO line per uploaded member.  That is
	 * the "loading 1 texture at a time" the window shows.  Mute
	 * it before either window exists.  Warnings still print.
	 */
	SetTraceLogLevel(4);
	if (self->width <= 0 || self->height <= 0) {
		g_autoptr(LrgGrlWindow) probe = NULL;

		probe = lrg_grl_window_new(1, 1, "librefaction");
		if (probe == NULL) {
			g_set_error(error, LFX_ERROR, LFX_ERROR_FAILED, "could not open a window");
			return FALSE;
		}
		choose_size(self, lrg_grl_window_get_grl_window(probe));
	} else {
		self->ran_width = self->width;
		self->ran_height = self->height;
	}
	window = lrg_grl_window_new(self->ran_width, self->ran_height, "librefaction");
	if (window == NULL) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_FAILED, "could not open a window");
		return FALSE;
	}
	grl = lrg_grl_window_get_grl_window(window);
	overlay.movie = &movie;
	if (!controlled) {
		lfx_options_load(&self->options, options_path);
	}
	/* Movie soundtracks are independent of the optional effects pack. */
	if (!silent && !g_getenv("LIBREFACTION_MUTE") && self->install) {
		audio_ready = grl_audio_device_is_ready(grl_audio_device_get_default());
		effects = lfx_effects_open(self->install);
		if (audio_ready) {
			SetMasterVolume(self->options.value[LFX_VOLUME] / 100.0f);
		}
	}
	lrg_window_set_target_fps(LRG_WINDOW(window), 60);
	/*
	 * A direct --level launch has a GL context now.  Upload the
	 * decoded members before the loop so the log is not one
	 * texture per face inside the first present.
	 */
	if (self->level != NULL) {
		lfx_level_upload_decoded(self->level);
	}
	/* Let the shell consume Escape before the window backend does. */
	grl_input_set_exit_key(GRL_KEY_NULL);
	if (!controlled && g_getenv("SDL_GAMECONTROLLERCONFIG")) {
		grl_input_set_gamepad_mappings(g_getenv("SDL_GAMECONTROLLERCONFIG"));
	}
	if (self->level) {
		grl_window_disable_cursor(grl);
	}

	if (self->shell != NULL) {
		const gchar *start_mode;

		lfx_shell_set_size(self->shell, self->ran_width, self->ran_height);
		/*
		 * Read the packs on a side thread while the menu presents.
		 * Enter used to be the first reader, and that pause is
		 * what closed the window.
		 */
		if (self->install != NULL) {
			lfx_vpp_preload_dir(lfx_install_get_path(self->install));
		}
		/*
		 * New Game from the menu used to load the map inside the
		 * frame loop.  That hitch is the pause, and a compositor
		 * that stops presenting closes the window.  Load the named
		 * mode before the loop so the first present is the room.
		 * Unset stays the front menu.
		 */
		start_mode = g_getenv("LIBREFACTION_START");
		if (start_mode != NULL && start_mode[0] != '\0') {
			g_autoptr(GError) start_error = NULL;
			guint front;
			guint sub;
			gboolean started;

			/*
			 * New Game is front row 0, then Medium (1) into
			 * L1S1.  Training is front row 3.  Multi is front
			 * row 2, then Deathmatch (0) or Capture the Flag (1).
			 */
			front = 0;
			sub = 1;
			if (g_ascii_strcasecmp(start_mode, "training") == 0) {
				front = 3;
				sub = 0;
			} else if (g_ascii_strcasecmp(start_mode, "easy") == 0) {
				sub = 0;
			} else if (g_ascii_strcasecmp(start_mode, "hard") == 0) {
				sub = 2;
			} else if (g_ascii_strcasecmp(start_mode, "deathmatch") == 0) {
				front = 2;
				sub = 0;
			} else if (g_ascii_strcasecmp(start_mode, "ctf") == 0) {
				front = 2;
				sub = 1;
			}
			started = lfx_shell_choose_front(self->shell, front, &start_error);
			g_clear_error(&start_error);
			if (started && lfx_shell_get_pending_mode(self->shell) == LFX_SHELL_TRAINING) {
				started = lfx_shell_select(self->shell, 1, &start_error);
			} else if (started) {
				started = lfx_shell_choose_sub(self->shell, sub, &start_error);
			}
			if (!started) {
				g_printerr(
					"start failed: %s\n",
					start_error != NULL ? start_error->message : "could not start"
				);
			} else {
				LfxSession *play;

				play = loaded_session(self);
				if (play != NULL && play->level != NULL) {
					grl_window_disable_cursor(grl);
					lfx_level_upload_decoded(play->level);
				}
			}
		}
	}
	if (self->level && !lfx_session_prepare(self, error)) {
		return FALSE;
	}

	camera = grl_camera3d_new();
	grl_camera3d_set_fovy(camera, 75.0f);
	{
		g_autoptr(GrlVector3) up = NULL;

		up = grl_vector3_new(0.0f, 1.0f, 0.0f);
		grl_camera3d_set_up(camera, up);
	}
	sky = grl_color_new(18, 16, 14, 255);
	hud = grl_color_new(220, 200, 160, 255);

	frame = 0;
	while (!lrg_window_should_close(LRG_WINDOW(window))) {
		gfloat dt;
		gfloat look[3];
		LfxSession *play;

		if (self->frames > 0 && frame >= self->frames) {
			break;
		}
		/* Wayland may tile or resize the requested monitor-sized
		 * window. Mouse positions are logical client coordinates.
		 * Use the live logical size for both layout and hit testing. */
		if (grl_window_get_width(grl) > 0 && grl_window_get_height(grl) > 0) {
			self->ran_width = grl_window_get_width(grl);
			self->ran_height = grl_window_get_height(grl);
			if (self->shell) {
				lfx_shell_set_size(self->shell, self->ran_width, self->ran_height);
			}
		}
		dt = lrg_window_get_frame_time(LRG_WINDOW(window));
		dt = dt > 0 ? MIN(dt, 0.1f) : 1.0f / 60.0f;
		/* Poll once across menu transitions. A held confirm must not
		 * activate a switch on the first frame of the loaded game. */
		if (!controlled) {
			lfx_pad_poll(&pad);
			blocked &= pad.held;
			/* Keep the last player's labels while the sticks rest. The
			 * monitor resolves USB IDs, virtual devices and host overrides. */
			if (pad.slot && monitored != pad.slot) {
				if (!gamepads) {
					gamepads = lrg_input_gamepad_new();
				}
				g_clear_object(&monitor);
				monitored = pad.slot;
				monitor = lrg_controller_monitor_new(gamepads, (gint)monitored - 1);
			}
			if (monitor) {
				lrg_controller_monitor_poll(monitor);
				self->family = lrg_controller_monitor_get_family(monitor);
			}
		}
		if (self->level == NULL && self->shell != NULL && !movie.player) {
			/* Only menu sessions own the front-end input loop. */
			gboolean playing;
			LfxShellMode mode;
			gint row, sub;

			playing = loaded_session(self) != NULL;
			mode = lfx_shell_get_mode(self->shell);
			row = lfx_shell_get_cursor(self->shell);
			sub = lfx_shell_get_sub_cursor(self->shell);
			if (self->editing_options) {
				options_input(self, &pad, options_path);
			} else {
				lfx_shell_apply_script(self->shell, frame);
				lfx_shell_input_pad(self->shell, &pad);
				if (lfx_shell_take_options(self->shell)) {
					self->editing_options = TRUE;
					self->option_row = 0;
				}
			}
			if (!playing) {
				blocked = pad.held;
			}
			if (mode != lfx_shell_get_mode(self->shell)) {
				lfx_effect_play(effects, LFX_SELECT);
			} else if (row != lfx_shell_get_cursor(self->shell)
				|| sub != lfx_shell_get_sub_cursor(self->shell)) {
				lfx_effect_play(effects, LFX_SCROLL);
			}
			if (playing && !loaded_session(self)) {
				grl_window_enable_cursor(grl);
			} else if (!playing && loaded_session(self)) {
				grl_window_disable_cursor(grl);
			}
			if (lfx_shell_wants_quit(self->shell)) {
				break;
			}
		}
		/*
		 * After New Game the loaded map lives on the shell session.
		 * Stepping this menu session would walk a NULL level and
		 * never fire, use, or blast the campaign.  step_play is the
		 * same function lfx_session_step_loaded calls.
		 */
		play = loaded_session(self);
		if (play == NULL) {
			play = self;
		}
		play->options = self->options;
		if (movie.player) {
			play->ran_width = self->ran_width;
			play->ran_height = self->ran_height;
			play->family = self->family;
			movie_step(&movie, dt, skip_pressed(&pad));
			blocked = pad.held;
			play->look_ready = FALSE;
			play->skip_click = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
			play->jump_latch = IsKeyDown(KEY_SPACE);
			goto present;
		}
		if (controlled && !play->level) {
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "No active playtest level");
			return FALSE;
		}
		if (play->level != NULL) {
			gboolean was_paused = play->paused;

			play->interactive = !controlled;
			play->pad = pad;
			play->family = self->family;
			play->pad.held &= ~blocked;
			play->pad.pressed &= ~blocked;
			play->pad_staged = TRUE;
			/* The window belongs to the menu. Its active level needs
			 * the same viewport for the HUD and completion screen. */
			play->menu_play = play != self;
			play->ran_width = self->ran_width;
			play->ran_height = self->ran_height;
			if (!controlled && lfx_level_camera(play->level, NULL)) {
				step_cinema(self, play, effects, dt, !play->options.value[LFX_CINEMATICS] || skip_pressed(&pad));
				if (play != self && !loaded_session(self)) {
					play = self;
				}
				blocked = pad.held;
				goto present;
			}
			/* Start the observer and renderer at the same proof location. */
			if (!frame && g_getenv("LIBREFACTION_PROOF_FEET")) {
				gfloat px, py, pz, yaw, pitch;
				gint n = sscanf(g_getenv("LIBREFACTION_PROOF_FEET"), "%f %f %f %f %f",
					&px, &py, &pz, &yaw, &pitch);

				if (n >= 3) {
					lfx_session_set_feet(play, px, py, pz);
				}
				if (n == 5) {
					lfx_session_set_look(play, yaw, pitch);
				}
			}
			if (controlled) {
				dt = 1.0f / 60;
				if (!ctl.remaining) {
					const gchar *scene;
					g_autofree gchar *state = observe_play(play, frame, &scene);
					g_autoptr(GError) failure = NULL;

					g_print("%s status=%s\n", state, play->paused ? play->pause_status : play->shot ? play->shot : "");
					fflush(stdout);
					if ((brain && play->dead) || !control_turn(&ctl, play, state, scene, &failure)) {
						if (failure) {
							g_propagate_error(error, g_steal_pointer(&failure));
							return FALSE;
						}
						break;
					}
				}
				ctl.remaining--;
			}
			if (play->editing_options) {
				options_input(play, &pad, options_path);
				self->options = play->options;
			} else if (play->credits ? (IsKeyPressed(KEY_ESCAPE) || LFX_PAD_PRESS(&pad, MIDDLE_RIGHT) ||
				LFX_PAD_PRESS(&pad, RIGHT_FACE_DOWN)) : pause_input(play, ctl.first ? ctl.action : "")) {
				if (play == self || controlled) {
					break;
				}
				lfx_shell_leave_game(self->shell);
				grl_window_enable_cursor(grl);
				play = self;
			}
			if (play->level && was_paused != play->paused) {
				blocked = pad.held;
				if (play->paused) {
					grl_window_enable_cursor(grl);
				} else {
					grl_window_disable_cursor(grl);
					play->look_ready = FALSE;
					play->fire_latch = TRUE;
				}
			}
			/*
			 * Same frame a test drives with lfx_session_frame_loaded.
			 * Use, blast, vehicle, and save are read inside that frame.
			 * Call it on the menu session so a loaded campaign is the
			 * one that moves.
			 */
			if (play->level && !play->paused && !was_paused) {
				if (controlled) {
					control_input(play, ctl.action, ctl.first);
				} else {
					step_look(play);
				}
				play->effects = effects;
				if (!lfx_session_frame_loaded(self, dt)) {
					play = self;
					goto present;
				}
				play->effects = NULL;
				if (play->level && !play->options.value[LFX_CINEMATICS] && lfx_level_camera(play->level, NULL)) {
					step_cinema(self, play, effects, dt, TRUE);
					if (play != self && !loaded_session(self)) {
						play = self;
					}
				}
			}
			ctl.first = FALSE;
			if (play->credits && !controlled && !play->ending_shown && play->options.value[LFX_CINEMATICS]) {
				play->ending_shown = TRUE;
				movie_open(&movie, self->install, "end.bik", audio_ready);
			}
		}
present:
		if (play->level != NULL && frame == 0) {
			/*
			 * The face bitmaps were decoded when the install
			 * was bound.  Upload them before the first present
			 * so the window is not stalling on one texture.
			 */
			lfx_level_upload_decoded(play->level);
		}

		{
			LfxCameraPose pose;
			g_autoptr(GrlVector3) up = NULL;

			if (!play->level || !lfx_level_camera(play->level, &pose)) {
				pose.eye[0] = play->feet[0];
				pose.eye[1] = lfx_session_eye_y(play);
				pose.eye[2] = play->feet[2];
				look_vector(play, &look[0], &look[1], &look[2]);
				memcpy(pose.forward, look, sizeof(look));
				pose.up[0] = pose.up[2] = 0;
				pose.up[1] = 1;
				pose.fov = play->options.value[LFX_FOV];
			}
			up = grl_vector3_new(pose.up[0], pose.up[1], pose.up[2]);
			grl_camera3d_set_up(camera, up);
			grl_camera3d_set_fovy(camera, pose.fov);
			grl_camera3d_set_position_xyz(camera, pose.eye[0], pose.eye[1], pose.eye[2]);
			grl_camera3d_set_target_xyz(camera, pose.eye[0] + pose.forward[0],
				pose.eye[1] + pose.forward[1], pose.eye[2] + pose.forward[2]);
		}

		lrg_window_begin_frame(LRG_WINDOW(window));
		/*
		 * glReadPixels of the window comes back as one solid color on
		 * this GL path.  The first smoke frame is drawn into an
		 * offscreen target and that texture is exported instead.
		 */
		if (self->screenshot && (controlled ? (!ctl.remaining || frame + 1 == self->frames)
			: (!self->shot_written && frame + 1 >= self->frames))) {
			g_autoptr(GError) shot_error = NULL;
			guint color_tex;
			guint depth_tex;
			guint fbo;

			/*
			 * Own the framebuffer.  A raylib render texture keeps depth
			 * in a renderbuffer, and reading that (or the window) does
			 * not return the draw on this driver.  Color and depth are
			 * both textures, the bound target is cleared inside
			 * draw_view(), and the read happens before the FBO is
			 * released.
			 */
			color_tex = grl_rlgl_load_texture(
				NULL,
				self->ran_width,
				self->ran_height,
				GRL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
				1
			);
			/*
			 * graylib has no depth-texture loader.  A color texture
			 * cannot be the depth attachment, so this one is created
			 * the same way raylib's rlLoadTextureDepth() does.
			 */
			glGenTextures(1, &depth_tex);
			glBindTexture(LFX_GL_TEXTURE_2D, depth_tex);
			glTexImage2D(
				LFX_GL_TEXTURE_2D,
				0,
				(int)LFX_GL_DEPTH_COMPONENT,
				self->ran_width,
				self->ran_height,
				0,
				LFX_GL_DEPTH_COMPONENT,
				LFX_GL_UNSIGNED_INT,
				NULL
			);
			glTexParameteri(LFX_GL_TEXTURE_2D, LFX_GL_TEXTURE_MIN_FILTER, (int)LFX_GL_NEAREST);
			glTexParameteri(LFX_GL_TEXTURE_2D, LFX_GL_TEXTURE_MAG_FILTER, (int)LFX_GL_NEAREST);
			glTexParameteri(LFX_GL_TEXTURE_2D, LFX_GL_TEXTURE_WRAP_S, (int)LFX_GL_CLAMP_TO_EDGE);
			glTexParameteri(LFX_GL_TEXTURE_2D, LFX_GL_TEXTURE_WRAP_T, (int)LFX_GL_CLAMP_TO_EDGE);
			glBindTexture(LFX_GL_TEXTURE_2D, 0);
			fbo = grl_rlgl_load_framebuffer();
			if (color_tex == 0 || depth_tex == 0 || fbo == 0) {
				g_printerr("screenshot failed: no render target\n");
			} else {
				g_autofree gchar *banner = NULL;

				banner = banner_text(play);
				grl_rlgl_framebuffer_attach(
					fbo,
					color_tex,
					GRL_RLGL_ATTACHMENT_COLOR_CHANNEL0,
					GRL_RLGL_ATTACHMENT_TEXTURE2D,
					0
				);
				/*
				 * rlFramebufferAttach unbinds the FBO.  Rebind before
				 * the depth attach so the completeness check and the
				 * later read see the same target.
				 */
				glBindFramebuffer(LFX_GL_FRAMEBUFFER, fbo);
				glFramebufferTexture2D(
					LFX_GL_FRAMEBUFFER,
					LFX_GL_DEPTH_ATTACHMENT,
					LFX_GL_TEXTURE_2D,
					depth_tex,
					0
				);
				if (glCheckFramebufferStatus(LFX_GL_FRAMEBUFFER) != LFX_GL_FRAMEBUFFER_COMPLETE) {
					g_printerr("screenshot failed: incomplete framebuffer\n");
					glBindFramebuffer(LFX_GL_FRAMEBUFFER, 0);
				} else {
					/*
					 * Bind again after the completeness check.  raylib's
					 * attach helper unbinds, and a later helper may too.
					 * The draw and the read both require this FBO.
					 */
					glBindFramebuffer(LFX_GL_FRAMEBUFFER, fbo);
					grl_rlgl_enable_framebuffer(fbo);
					grl_rlgl_viewport(0, 0, self->ran_width, self->ran_height);
					grl_rlgl_set_framebuffer_width(self->ran_width);
					grl_rlgl_set_framebuffer_height(self->ran_height);
					grl_rlgl_enable_depth_test();
					grl_rlgl_enable_depth_mask();
					/*
					 * The loaded campaign session holds the level.
					 * The menu session holds the shell that opens
					 * the packs.  The HUD composite needs both, and
					 * it runs inside draw_view.
					 */
					if (play->shell == NULL && self->shell != NULL) {
						play->shell = g_object_ref(self->shell);
					}
					if (self->shell != NULL && play->level == NULL && (
						lfx_shell_get_mode(self->shell) == LFX_SHELL_MENU
						|| lfx_shell_get_mode(self->shell) == LFX_SHELL_DIFFICULTY
						|| lfx_shell_get_mode(self->shell) == LFX_SHELL_MULTI
						|| lfx_shell_get_mode(self->shell) == LFX_SHELL_LOAD
					)) {
						draw_view(&overlay, camera, sky, hud, self, "LIBREFACTION  New Game");
					} else {
						draw_view(&overlay, camera, sky, hud, play, banner);
					}
					if (!export_frame(
						play,
						self->screenshot,
						self->ran_width,
						self->ran_height,
						&shot_error
					)) {
						g_printerr("screenshot failed: %s\n", shot_error->message);
					} else {
						self->shot_written = TRUE;
					}
					grl_rlgl_disable_framebuffer();
				}
			}
			if (fbo != 0) {
				/*
				 * Unload deletes every attachment, including the depth
				 * texture.  Do not delete that texture a second time.
				 */
				grl_rlgl_unload_framebuffer(fbo);
			} else {
				if (color_tex != 0) {
					grl_rlgl_unload_texture(color_tex);
				}
				if (depth_tex != 0) {
					glDeleteTextures(1, &depth_tex);
				}
			}
		}
		{
			g_autofree gchar *banner = NULL;

			banner = banner_text(play);
			if (play->shell == NULL && self->shell != NULL) {
				play->shell = g_object_ref(self->shell);
			}
			if (self->shell != NULL && play->level == NULL && (
				lfx_shell_get_mode(self->shell) == LFX_SHELL_MENU
				|| lfx_shell_get_mode(self->shell) == LFX_SHELL_DIFFICULTY
				|| lfx_shell_get_mode(self->shell) == LFX_SHELL_MULTI
				|| lfx_shell_get_mode(self->shell) == LFX_SHELL_LOAD
			)) {
				draw_view(&overlay, camera, sky, hud, self, "menu");
			} else {
				draw_view(&overlay, camera, sky, hud, play, banner);
			}
		}
		lrg_window_end_frame(LRG_WINDOW(window));
		/*
		 * Enter on Training or Campaign was remembered during
		 * input.  The frame above has presented.  Load now so
		 * the compositor is not waiting on the pack read.
		 */
		/*
		 * Enter is pending until the pack thread finishes.  Do
		 * not consume it early: the load would miss the cache
		 * and stall the window again.
		 */
		if (self->shell != NULL
			&& lfx_shell_has_pending_start(self->shell)
			&& lfx_vpp_preload_done()
			&& lfx_shell_take_pending_start(self->shell)) {
			g_autoptr(GError) start_error = NULL;
			gboolean started;

			/*
			 * Training is a front-page row.  New Game's pending
			 * start is the difficulty row, then L1S1.
			 */
			if (lfx_shell_get_pending_mode(self->shell) == LFX_SHELL_TRAINING) {
				started = lfx_shell_select(self->shell, 1, &start_error);
			} else {
				started = lfx_shell_choose_sub(
					self->shell,
					(guint)lfx_shell_get_sub_cursor(self->shell),
					&start_error
				);
			}
			if (!started) {
				g_printerr(
					"start failed: %s\n",
					start_error != NULL ? start_error->message : "could not start"
				);
			} else {
				LfxSession *started_play;

				started_play = loaded_session(self);
				if (started_play != NULL && started_play->level != NULL) {
					grl_window_disable_cursor(grl);
					lfx_session_set_difficulty(
						started_play,
						lfx_shell_get_difficulty(self->shell)
					);
					lfx_level_upload_decoded(started_play->level);
					if (!controlled && self->options.value[LFX_CINEMATICS] &&
						lfx_shell_get_mode(self->shell) == LFX_SHELL_CAMPAIGN) {
						movie_open(&movie, self->install, "intro.bik", audio_ready);
					}
					g_print(
						"started %s difficulty %d\n",
						lfx_level_get_file_name(started_play->level),
						(gint)lfx_shell_get_difficulty(self->shell)
					);
				}
			}
		}
		frame++;
		if (controlled && frame == self->frames && play->level) {
			const gchar *scene;
			g_autofree gchar *state = observe_play(play, frame, &scene);

			g_print("%s\n", state);
		}
	}
	return TRUE;
}
