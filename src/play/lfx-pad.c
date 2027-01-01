/* Single-player gamepad input. SPDX-License-Identifier: AGPL-3.0-or-later */
#include "librefaction.h"
#include "lfx-pad-private.h"
#include <math.h>

/* Preserve diagonal direction across the radial dead zone. Square the
 * aim response for small corrections near the centre. */
static void
read_stick(
	gint            slot,
	GrlGamepadAxis  axis,
	gboolean        aim,
	gfloat         *x,
	gfloat         *y
){
	gfloat length, magnitude;

	*x = grl_input_get_gamepad_axis_movement(slot, axis);
	*y = -grl_input_get_gamepad_axis_movement(slot, (GrlGamepadAxis)(axis + 1));
	length = hypotf(*x, *y);
	if (!isfinite(length) || length <= 0.18f) {
		*x = *y = 0;
		return;
	}
	magnitude = (MIN(length, 1.0f) - 0.18f) / 0.82f;
	if (aim) {
		magnitude *= magnitude;
	}
	*x *= magnitude / length;
	*y *= magnitude / length;
}

/* An idle device in slot zero must not mask a later controller.
 * Never combine two players' axes or button chords. */
void
lfx_pad_poll(LfxPad *pad)
{
	LfxPad next = { 0 };
	gint slot;

	for (slot = 0; slot < 4; slot++) {
		gint button;

		if (!grl_input_is_gamepad_available(slot)) {
			continue;
		}
		read_stick(slot, GRL_GAMEPAD_AXIS_LEFT_X, FALSE, &next.side, &next.forward);
		read_stick(slot, GRL_GAMEPAD_AXIS_RIGHT_X, TRUE, &next.turn, &next.pitch);
		for (button = GRL_GAMEPAD_BUTTON_LEFT_FACE_UP; button <= GRL_GAMEPAD_BUTTON_RIGHT_THUMB; button++) {
			if (grl_input_is_gamepad_button_down(slot, (GrlGamepadButton)button)) {
				next.held |= 1u << button;
			}
		}
		/* Accept signed axes as well as digital triggers. Missing
		 * axes read zero and must never count as shots. */
		if (grl_input_get_gamepad_axis_movement(slot, GRL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.1f) {
			next.held |= LFX_PAD_BUTTON(RIGHT_TRIGGER_2);
		}
		if (grl_input_get_gamepad_axis_movement(slot, GRL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.1f) {
			next.held |= LFX_PAD_BUTTON(LEFT_TRIGGER_2);
		}
		if (next.held || next.side || next.forward || next.turn || next.pitch) {
			next.slot = (guint)slot + 1;
			break;
		}
	}
	if (next.slot != pad->slot) {
		pad->held = 0;
		pad->stick_row = 0;
	}
	next.pressed = next.held & ~pad->held;
	/* Require a return toward centre before stepping another row. */
	if (fabsf(next.forward) > 0.55f) {
		next.stick_row = next.forward > 0 ? -1 : 1;
	} else if (fabsf(next.forward) > 0.25f) {
		next.stick_row = pad->stick_row;
	}
	if (next.stick_row != pad->stick_row) {
		next.navigation = next.stick_row;
	}
	if (LFX_PAD_PRESS(&next, LEFT_FACE_UP)) {
		next.navigation = -1;
	} else if (LFX_PAD_PRESS(&next, LEFT_FACE_DOWN)) {
		next.navigation = 1;
	}
	*pad = next;
}
