/* Window-owned effect voices. SPDX-License-Identifier: AGPL-3.0-or-later */

typedef enum {
	LFX_SCROLL, LFX_SELECT, LFX_RIFLE, LFX_PISTOL, LFX_SHOTGUN,
	LFX_RAIL, LFX_STICK, LFX_RELOAD, LFX_IMPACT, LFX_HURT,
	LFX_PICKUP, LFX_POWERUP, LFX_BLAST, LFX_STEP, LFX_STEP_ALT,
	LFX_SILENT, LFX_ATTACH, LFX_REMOVE, LFX_THROW, LFX_DETONATE,
	LFX_N_EFFECTS
} LfxEffect;

/* Keep overlapping lines alive until playback ends. The window owns all
 * decoded sounds and closes them before releasing the audio device. */
static void
play_scene_sound(LfxLevel *level, const gchar *name, gpointer data)
{
	GPtrArray *bank = data;
	const guint8 *bytes;
	gsize size;
	GrlSound *sound;
	guint i;

	if (!bank) {
		return;
	}
	for (i = bank->len; i > LFX_N_EFFECTS; i--) {
		if (!grl_sound_is_playing(bank->pdata[i - 1])) {
			g_ptr_array_remove_index_fast(bank, i - 1);
		}
	}
	bytes = lfx_level_resolve_member(level, "audio.vpp", name, &size);
	sound = bytes && size ? grl_sound_new_from_memory(".wav", bytes, size, NULL) : NULL;
	if (!sound) {
		g_printerr("Cannot play scene audio: %s\n", name);
		return;
	}
	g_ptr_array_add(bank, sound);
	grl_sound_play(sound);
}

/* Partial packs can have empty slots. */
static void
release_effect(gpointer sound)
{
	if (sound) {
		g_object_unref(sound);
	}
}

/* Decode short effects once. Simulation-only sessions never acquire an
 * audio device. Keep absent entries silent for partial installations. */
static GPtrArray *
lfx_effects_open(LfxInstall *install)
{
	static const gchar *const names[LFX_N_EFFECTS] = {
		"menu_highlight.wav", "menu_select.wav", "Assault_Attack.wav",
		"HandGun_Fire01.wav", "FP_shotgun_fire_slow.wav", "Rail_Fire_01.wav",
		"FP_riot_attack.wav", "Fp_asslt_reload.wav", "Impact_Flesh_01.wav",
		"Player_Smpain_01.wav", "weapon_pickup.wav", "powerup_pickup.wav",
		"explosion.wav", "Walk_Gravel_01.wav", "Walk_Gravel_02.wav",
		"silencer_01.wav", "fp_glock_silencer_on.wav", "fp_glock_silencer_off.wav",
		"fp_charge_throw.wav", "fp_detonator_fire.wav"
	};
	g_autofree gchar *path = NULL;
	g_autoptr(LfxVpp) pack = NULL;
	GPtrArray *bank;
	guint i;

	if (!install || g_getenv("LIBREFACTION_MUTE")) {
		return NULL;
	}
	path = g_build_filename(lfx_install_get_path(install), "audio.vpp", NULL);
	pack = lfx_vpp_open(path, NULL);
	if (!pack || !grl_audio_device_is_ready(grl_audio_device_get_default())) {
		g_printerr("Sound effects unavailable: check audio.vpp and the audio device\n");
		return NULL;
	}
	bank = g_ptr_array_new_with_free_func(release_effect);
	for (i = 0; i < G_N_ELEMENTS(names); i++) {
		const guint8 *data;
		gsize size;
		gint index;
		GrlSound *sound;

		index = lfx_vpp_find(pack, names[i]);
		data = index < 0 ? NULL : lfx_vpp_get_member(pack, index, &size);
		sound = data && size ? grl_sound_new_from_memory(".wav", data, size, NULL) : NULL;
		if (sound) {
			grl_sound_set_volume(sound, i == LFX_STEP || i == LFX_STEP_ALT ? 0.18f : 0.55f);
		} else {
			g_printerr("Missing or invalid effect: %s\n", names[i]);
		}
		g_ptr_array_add(bank, sound);
	}
	return bank;
}

static void
lfx_effect_play(
	GPtrArray *bank,
	LfxEffect  effect
){
	if (bank && bank->pdata[effect]) {
		grl_sound_play(bank->pdata[effect]);
	}
}

/* Use the existing decoded bank even when several guards fire together. */
static void
enemy_shot(const gchar *weapon, gpointer bank)
{
	LfxEffect effect = LFX_RIFLE;

	if (!g_ascii_strcasecmp(weapon, "12mm handgun")) {
		effect = LFX_PISTOL;
	} else if (!g_ascii_strcasecmp(weapon, "Shotgun")) {
		effect = LFX_SHOTGUN;
	} else if (!g_ascii_strcasecmp(weapon, "rail_gun")) {
		effect = LFX_RAIL;
	}
	lfx_effect_play(bank, effect);
}
