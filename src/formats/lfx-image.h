/*
 * lfx-image.h - decode install bitmaps without copying them
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Uncompressed TGA type 2 and Volition VBM frames become RGBA8.  The
 * bytes stay in the caller's buffer.  Nothing is written into the
 * repository.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_IMAGE_H
#define LFX_IMAGE_H

#include <glib.h>

G_BEGIN_DECLS

/**
 * lfx_image_decode_rgba:
 * @bytes: (array length=length): a TGA or VBM member
 * @length: byte length of @bytes
 * @width: (out): image width
 * @height: (out): image height
 * @error: (nullable): return location for a #GError
 *
 * Decodes the first frame at full size.  TGA origin bits flip the
 * rows so row 0 is the top.  VBM 1555, 4444 and 565 expand to 8-bit
 * channels.  A VBM with mipmaps uses only the full-size mip.
 *
 * Returns: (transfer full) (nullable): width * height * 4 RGBA bytes
 */
guint8 *
lfx_image_decode_rgba(
	const guint8 *bytes,
	gsize         length,
	gint         *width,
	gint         *height,
	GError      **error
);

/**
 * lfx_image_sample:
 * @rgba: (array): tightly packed RGBA8, row 0 at the top
 * @width: image width
 * @height: image height
 * @u: texture U, wraps
 * @v: texture V, wraps, 0 at the top after decode
 * @r: (out): red
 * @g: (out): green
 * @b: (out): blue
 * @a: (out): alpha
 *
 * Nearest texel.  Out-of-range coordinates wrap, which is how a
 * tiled wall samples a member.
 */
void
lfx_image_sample(
	const guint8 *rgba,
	gint          width,
	gint          height,
	gfloat        u,
	gfloat        v,
	guint8       *r,
	guint8       *g,
	guint8       *b,
	guint8       *a
);

/**
 * lfx_image_blit_font:
 * @dest: (array): RGBA8 destination, row 0 at the top
 * @dest_w: destination width
 * @dest_h: destination height
 * @font: (array length=font_size) (nullable): a `.vf` member
 * @font_size: byte length of @font
 * @text: (nullable): the line to stamp
 * @x: left of the first glyph
 * @y: top of the line
 * @pixel_h: glyph height in destination pixels
 * @r: ink red
 * @g: ink green
 * @b: ink blue
 *
 * Stamps one line from an install Volition font.  Version 1 indexed
 * fonts are the PC menu face (`rfpc-medium.vf`).  A missing glyph
 * advances by the font's default spacing.  Nothing is copied out of
 * the install.
 *
 * Returns: the number of glyphs that painted at least one texel
 */
/**
 * lfx_image_font_width:
 * @font: (array length=font_size) (nullable): a `.vf` member
 * @font_size: byte length of @font
 * @text: (nullable): the line to measure
 * @pixel_h: glyph height in destination pixels
 *
 * The advance of @text at @pixel_h, using the same spacing
 * #lfx_image_blit_font uses.  A font that is not version 1
 * returns 0.
 *
 * Returns: the width in destination pixels
 */
gint
lfx_image_font_width(
	const guint8 *font,
	gsize         font_size,
	const gchar  *text,
	gint          pixel_h
);

gint
lfx_image_blit_font(
	guint8       *dest,
	gint          dest_w,
	gint          dest_h,
	const guint8 *font,
	gsize         font_size,
	const gchar  *text,
	gint          x,
	gint          y,
	gint          pixel_h,
	guint8        r,
	guint8        g,
	guint8        b
);

G_END_DECLS

#endif /* LFX_IMAGE_H */
