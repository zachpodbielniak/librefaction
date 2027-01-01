/* SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

/* Physical positions are independent of the printed button glyphs. */
typedef struct {
	guint slot, held, pressed;
	gfloat side, forward, turn, pitch;
	gint navigation, stick_row;
} LfxPad;

#define LFX_PAD_BUTTON(name) (1u << GRL_GAMEPAD_BUTTON_##name)
#define LFX_PAD_HELD(p, name) (((p)->held & LFX_PAD_BUTTON(name)) != 0)
#define LFX_PAD_PRESS(p, name) (((p)->pressed & LFX_PAD_BUTTON(name)) != 0)

void lfx_pad_poll(LfxPad *pad);
void lfx_shell_input_pad(LfxShell *self, const LfxPad *pad);
