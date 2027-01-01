/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include <cairo.h>

/* Rasterize at the final pixel size. An A8 coverage mask works both on
 * the CPU menu/HUD canvas and as a tinted, straight-alpha GL texture. */
static cairo_surface_t *
text_mask(const gchar *text, gint height, gint limit)
{
	g_autofree gchar *valid = g_utf8_make_valid(text, -1);
	cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
	cairo_t *cr = cairo_create(surface);
	cairo_text_extents_t ext;
	cairo_font_options_t *options = cairo_font_options_create();
	cairo_scaled_font_t *font;
	gint width;
	gdouble size = height;

	cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_font_options_set_antialias(options, CAIRO_ANTIALIAS_GRAY);
	cairo_set_font_options(cr, options);
	cairo_font_options_destroy(options);
	do {
		cairo_set_font_size(cr, size);
		cairo_text_extents(cr, valid, &ext);
		size -= 1;
	} while (size > 1 && (ext.width > limit - 2 || ext.height > height));
	width = MAX(1, MIN(limit, (gint)ceil(ext.width) + 2));
	font = cairo_scaled_font_reference(cairo_get_scaled_font(cr));
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
	surface = cairo_image_surface_create(CAIRO_FORMAT_A8, width, height);
	cr = cairo_create(surface);
	cairo_set_scaled_font(cr, font);
	cairo_scaled_font_destroy(font);
	cairo_move_to(cr, 1 - ext.x_bearing, floor((height - ext.height) / 2) - ext.y_bearing);
	cairo_show_text(cr, valid);
	cairo_destroy(cr);
	cairo_surface_flush(surface);
	return surface;
}

/* Centre text in the original button or readout, keeping partially covered
 * edge pixels translucent where the underlying HUD is transparent. */
static void
canvas_label(guint8 *rgba, gint width, gint height, const gchar *text,
	gint x, gint y, gint w, gint h, Color tint)
{
	cairo_surface_t *mask;
	gint i, j, stride, span;
	const guint8 *pixels;

	if (h < 1 || w < 1 || h > height || !text || !*text) {
		return;
	}
	mask = text_mask(text, h, w);
	span = cairo_image_surface_get_width(mask);
	stride = cairo_image_surface_get_stride(mask);
	pixels = cairo_image_surface_get_data(mask);
	x += (w - span) / 2;
	for (j = 0; pixels && j < h; j++) {
		for (i = 0; i < span; i++) {
			gint a = pixels[j * stride + i];
			guint8 *dst;
			gint bg;

			if (!a || i + x < 0 || i + x >= width || j + y < 0 || j + y >= height) {
				continue;
			}
			dst = rgba + 4 * ((y + j) * width + x + i);
			bg = dst[3] * (255 - a) / 255;
			dst[0] = (tint.r * a + dst[0] * bg) / (a + bg);
			dst[1] = (tint.g * a + dst[1] * bg) / (a + bg);
			dst[2] = (tint.b * a + dst[2] * bg) / (a + bg);
			dst[3] = a + bg;
		}
	}
	cairo_surface_destroy(mask);
}

static void
free_label(gpointer data)
{
	Texture2D *texture = data;

	UnloadTexture(*texture);
	g_free(texture);
}

/* The window owns this bounded cache. Flush pending draws before
 * invalidating textures on a long sequence of changing labels. */
static void
ui_text(GHashTable *cache, const gchar *text, gint x, gint y, gint size, Color tint)
{
	g_autofree gchar *key = NULL;
	Texture2D *texture;
	gint limit = MAX(1, GetScreenWidth() - x - 4);

	if (!text || !*text) {
		return;
	}
	key = g_strdup_printf("%d:%d:%s", size, limit, text);
	texture = g_hash_table_lookup(cache, key);
	if (!texture) {
		cairo_surface_t *mask = text_mask(text, size, limit);
		gint w = cairo_image_surface_get_width(mask);
		gint stride = cairo_image_surface_get_stride(mask);
		const guint8 *pixels = cairo_image_surface_get_data(mask);
		g_autofree Color *data = g_new(Color, w * size);
		Image image = { data, w, size, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 };
		gint i;

		if (!pixels) {
			cairo_surface_destroy(mask);
			return;
		}
		for (i = 0; i < w * size; i++) {
			data[i] = (Color){ 255, 255, 255, pixels[i / w * stride + i % w] };
		}
		cairo_surface_destroy(mask);
		if (g_hash_table_size(cache) >= 192) {
			rlDrawRenderBatchActive();
			g_hash_table_remove_all(cache);
		}
		texture = g_new(Texture2D, 1);
		*texture = LoadTextureFromImage(image);
		SetTextureFilter(*texture, TEXTURE_FILTER_BILINEAR);
		g_hash_table_insert(cache, g_steal_pointer(&key), texture);
	}
	DrawTexture(*texture, x, y, tint);
}

static void
hud_text(GHashTable *cache, const gchar *text, gint x, gint y, gint size, GrlColor *ink)
{
	Color tint = { grl_color_get_r(ink), grl_color_get_g(ink), grl_color_get_b(ink), grl_color_get_a(ink) };

	ui_text(cache, text, x, y, size, tint);
}
