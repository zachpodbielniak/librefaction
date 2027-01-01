/* Shared pixel bounds for the menu painter and pointer input.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

typedef struct {
	gint x, y, width, height, gap;
} LfxMenuLayout;

/* Keep the button well clear of the plate on narrow displays. */
static inline LfxMenuLayout
lfx_menu_layout(
	gint width,
	gint height,
	gint rows
){
	LfxMenuLayout box;

	box.height = MAX(28, height / 10);
	box.width = MIN(box.height * 204 / 61, width * 42 / 100);
	box.height = box.width * 61 / 204;
	box.x = width * 53 / 100;
	box.gap = height / 36;
	/* Keep the original pointer targets when appending the sixth row. */
	rows = MIN(rows, 5);
	box.y = (height - rows * box.height - (rows - 1) * box.gap) / 2;
	return box;
}
