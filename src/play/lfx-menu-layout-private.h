/* Shared pixel bounds for the menu painter and pointer input.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#pragma once

typedef struct {
	gint x, y, width, height, gap;
} LfxMenuLayout;

#define LFX_SAVE_SLOTS (5)

/* Preserve the original checkpoint as the first selectable slot. */
static inline const gchar *
lfx_slot_path(guint slot)
{
	static const gchar *paths[LFX_SAVE_SLOTS] = {
		"librefaction-save.txt", "librefaction-save-2.txt", "librefaction-save-3.txt",
		"librefaction-save-4.txt", "librefaction-save-5.txt"
	};

	return paths[slot];
}

static inline gchar *
lfx_slot_label(guint slot)
{
	return g_strdup_printf("Slot %u: %s", slot + 1,
		g_file_test(lfx_slot_path(slot), G_FILE_TEST_IS_REGULAR) ? "Saved" : "Empty");
}

/* The choice column sits to the left of the title plate. */
static inline LfxMenuLayout
lfx_menu_layout(
	gint width,
	gint height,
	gint rows
){
	LfxMenuLayout box;

	box.height = MAX(28, height / 8);
	box.width = MIN(box.height * 204 / 61, width * 34 / 100);
	box.height = box.width * 61 / 204;
	box.x = 0;
	box.gap = height / 120;
	box.y = (height - rows * box.height - (rows - 1) * box.gap) / 2;
	return box;
}
