/* Secondary controls and map-local explosives. SPDX-License-Identifier: AGPL-3.0-or-later */

/* Throw from the eye so a nearby wall cannot be skipped at launch. */
static gboolean
throw_charge(LfxSession *self)
{
	LfxCharge *charge;
	guint j;

	if (self->dead || !self->level || self->reload_wait > 0 || self->charge_wait > 0 ||
		self->detonator_left > 0 || self->rockets <= 0 || self->n_charges == G_N_ELEMENTS(self->charges)) {
		return FALSE;
	}
	charge = &self->charges[self->n_charges++];
	memcpy(charge->pos, self->feet, sizeof(charge->pos));
	charge->pos[1] = lfx_session_eye_y(self);
	charge->stuck = FALSE;
	look_vector(self, charge->velocity, charge->velocity + 1, charge->velocity + 2);
	for (j = 0; j < 3; j++) {
		charge->velocity[j] *= 10.0f;
	}
	self->rockets--;
	self->charge_wait = 0.75f;
	lfx_effect_play(self->effects, LFX_THROW);
	return TRUE;
}

/* Sweep the complete path each tick. Keep the centre just outside the
 * struck surface so visibility rays start on the exposed side. */
static void
step_charges(LfxSession *self, gfloat dt)
{
	guint i, j;

	for (i = 0; i < self->n_charges; i++) {
		LfxCharge *charge = &self->charges[i];
		gfloat *p = charge->pos, *v = charge->velocity;
		gfloat speed, distance, hit;

		if (charge->stuck) {
			continue;
		}
		v[1] -= 9.81f * dt;
		speed = hypotf(hypotf(v[0], v[2]), v[1]);
		if (speed < 0.0001f) {
			continue;
		}
		distance = speed * dt;
		if (lfx_level_raycast(self->level, p[0], p[1], p[2], v[0] / speed, v[1] / speed,
			v[2] / speed, distance + 0.051f, NULL, NULL, NULL, &hit)) {
			distance = MAX(0.0f, hit - 0.051f);
			charge->stuck = TRUE;
		}
		for (j = 0; j < 3; j++) {
			p[j] += v[j] * distance / speed;
		}
	}
}

/* Test cover before cutting the wall. */
static gfloat
blast_damage(LfxLevel *level, const gfloat *p, gfloat x, gfloat y, gfloat z)
{
	gfloat distance = hypotf(hypotf(x - p[0], z - p[2]), y - p[1]);

	if (distance >= 5 || !lfx_level_sight_clear(level, p[0], p[1], p[2], x, y, z)) {
		return 0;
	}
	return 100.0f * (5.0f - distance);
}

/* One button edge triggers the entire group even with no ammo left. */
static void
secondary_fire(LfxSession *self)
{
	guint i, j;
	gboolean changed = FALSE;

	if (!self->level || !self->weapon_name || self->dead || self->in_vehicle ||
		self->reload_wait > 0 || self->switch_left > 0) {
		return;
	}
	if (!g_ascii_strcasecmp(self->weapon_name, "12mm handgun")) {
		self->suppressed = !self->suppressed;
		self->switch_left = self->suppressed ? 1.83333f : 2.23333f;
		lfx_effect_play(self->effects, self->suppressed ? LFX_ATTACH : LFX_REMOVE);
		g_strlcpy(self->notice, self->suppressed ? "Suppressor on" : "Suppressor off", sizeof(self->notice));
		self->notice_time = self->switch_left;
		return;
	}
	if (!is_charge(self->weapon_name) || !self->n_charges) {
		return;
	}
	self->detonator_left = 0.5f;
	lfx_effect_play(self->effects, LFX_DETONATE);
	lfx_effect_play(self->effects, LFX_BLAST);
	for (i = 0; i < self->n_charges; i++) {
		const gfloat *p = self->charges[i].pos;
		gfloat hole[] = { p[0], p[1], p[2], 5 };

		for (j = 0; j < lfx_level_get_n_hostiles(self->level); j++) {
			gfloat x, y, z, damage;

			lfx_level_hostile_position(self->level, j, &x, &y, &z);
			damage = blast_damage(self->level, p, x, y + 0.9f, z);
			if (damage > 0) {
				lfx_level_damage_hostile(self->level, j, damage);
			}
		}
		lfx_session_damage(self, blast_damage(self->level, p,
			self->feet[0], self->feet[1] + 0.9f, self->feet[2]));
		if (lfx_level_get_hardness(self->level) < 100 &&
			lfx_level_subtract_sphere(self->level, p[0], p[1], p[2], hole[3])) {
			g_array_append_vals(self->holes, hole, 1);
			changed = TRUE;
		}
	}
	self->n_charges = 0;
	if (changed) {
		rebind_body(self);
	}
}
