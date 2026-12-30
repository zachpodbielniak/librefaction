/*
 * lfx-image.c - decode install bitmaps without copying them
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * TGA members in the 1.20 packs are uncompressed type 2, 24 or 32
 * bits, little-endian, often with a zero origin.  VBM is the Volition
 * bitmap: signature ".vbm", then width, height, a 16-bit pixel format,
 * and one or more frames of mipmaps.  Only the full-size mip of the
 * first frame is decoded.  The caller owns the RGBA buffer.
 */

#include "librefaction.h"

#include <math.h>
#include <string.h>

#define VBM_SIGNATURE ((guint32)0x6D62762E)

static guint16
read_u16(const guint8 *p)
{
	return (guint16)p[0] | ((guint16)p[1] << 8);
}

static guint32
read_u32(const guint8 *p)
{
	return (guint32)p[0]
		| ((guint32)p[1] << 8)
		| ((guint32)p[2] << 16)
		| ((guint32)p[3] << 24);
}

static gboolean
need_span(
	gsize   length,
	gsize   at,
	gsize   count,
	GError **error
){
	if (count > length || at > length - count) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "image runs past its member");
		return FALSE;
	}
	return TRUE;
}

/*
 * 1555 is one alpha bit and five bits per colour.  4444 is four bits
 * each.  565 has no alpha.  The expand keeps the high bits so a full
 * channel stays 255.
 */
static void
expand_565(
	guint16 pixel,
	guint8 *r,
	guint8 *g,
	guint8 *b,
	guint8 *a
){
	guint8 red;
	guint8 green;
	guint8 blue;

	red = (guint8)((pixel >> 11) & 31);
	green = (guint8)((pixel >> 5) & 63);
	blue = (guint8)(pixel & 31);
	*r = (guint8)((red << 3) | (red >> 2));
	*g = (guint8)((green << 2) | (green >> 4));
	*b = (guint8)((blue << 3) | (blue >> 2));
	*a = 255;
}

static void
expand_1555(
	guint16 pixel,
	guint8 *r,
	guint8 *g,
	guint8 *b,
	guint8 *a
){
	guint8 red;
	guint8 green;
	guint8 blue;

	red = (guint8)((pixel >> 10) & 31);
	green = (guint8)((pixel >> 5) & 31);
	blue = (guint8)(pixel & 31);
	*r = (guint8)((red << 3) | (red >> 2));
	*g = (guint8)((green << 3) | (green >> 2));
	*b = (guint8)((blue << 3) | (blue >> 2));
	*a = (pixel & 0x8000) != 0 ? 255 : 0;
}

static void
expand_4444(
	guint16 pixel,
	guint8 *r,
	guint8 *g,
	guint8 *b,
	guint8 *a
){
	guint8 red;
	guint8 green;
	guint8 blue;
	guint8 alpha;

	alpha = (guint8)((pixel >> 12) & 15);
	red = (guint8)((pixel >> 8) & 15);
	green = (guint8)((pixel >> 4) & 15);
	blue = (guint8)(pixel & 15);
	*a = (guint8)((alpha << 4) | alpha);
	*r = (guint8)((red << 4) | red);
	*g = (guint8)((green << 4) | green);
	*b = (guint8)((blue << 4) | blue);
}

static guint8 *
decode_tga(
	const guint8 *bytes,
	gsize         length,
	gint         *width,
	gint         *height,
	GError      **error
){
	guint16 w;
	guint16 h;
	guint8 id_len;
	guint8 image_type;
	guint8 bpp;
	guint8 desc;
	gsize header;
	gsize pixels;
	gint channels;
	guint8 *rgba;
	gint y;
	gboolean top;

	if (!need_span(length, 0, 18, error)) {
		return NULL;
	}
	id_len = bytes[0];
	image_type = bytes[2];
	bpp = bytes[16];
	desc = bytes[17];
	w = read_u16(bytes + 12);
	h = read_u16(bytes + 14);
	if (image_type != 2 || (bpp != 24 && bpp != 32) || w == 0 || h == 0) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_UNSUPPORTED, "TGA is not uncompressed 24 or 32 bit");
		return NULL;
	}
	if (w > 8192 || h > 8192) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "TGA is larger than 8192");
		return NULL;
	}
	channels = bpp / 8;
	header = 18 + (gsize)id_len;
	pixels = (gsize)w * (gsize)h * (gsize)channels;
	if (!need_span(length, header, pixels, error)) {
		return NULL;
	}
	rgba = g_malloc((gsize)w * (gsize)h * 4);
	/* bit 5 of the descriptor is the top-left origin */
	top = (desc & 0x20) != 0;
	for (y = 0; y < (gint)h; y++) {
		gint src_y;
		gint x;

		src_y = top ? y : ((gint)h - 1 - y);
		for (x = 0; x < (gint)w; x++) {
			const guint8 *src;
			guint8 *dst;

			src = bytes + header + ((gsize)src_y * (gsize)w + (gsize)x) * (gsize)channels;
			dst = rgba + ((gsize)y * (gsize)w + (gsize)x) * 4;
			dst[0] = src[2];
			dst[1] = src[1];
			dst[2] = src[0];
			dst[3] = channels == 4 ? src[3] : 255;
		}
	}
	*width = (gint)w;
	*height = (gint)h;
	return rgba;
}

static guint8 *
decode_vbm(
	const guint8 *bytes,
	gsize         length,
	gint         *width,
	gint         *height,
	GError      **error
){
	gint32 ver;
	gint32 w;
	gint32 h;
	gint32 format;
	gint32 frames;
	gint32 mips;
	gsize at;
	gint mw;
	gint mh;
	gint mip;
	guint8 *rgba;
	gint y;
	gint x;

	if (!need_span(length, 0, 32, error)) {
		return NULL;
	}
	if (read_u32(bytes) != VBM_SIGNATURE) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "not a VBM");
		return NULL;
	}
	ver = (gint32)read_u32(bytes + 4);
	w = (gint32)read_u32(bytes + 8);
	h = (gint32)read_u32(bytes + 12);
	format = (gint32)read_u32(bytes + 16);
	frames = (gint32)read_u32(bytes + 24);
	mips = (gint32)read_u32(bytes + 28);
	if ((ver != 1 && ver != 2) || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_UNSUPPORTED, "VBM version or size is not used by 1.20");
		return NULL;
	}
	if (format < 0 || format > 2 || frames < 1 || mips < 0 || mips > 16) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "bad VBM pixel format");
		return NULL;
	}
	at = 32;
	mw = w;
	mh = h;
	/*
	 * Mip 0 is the nominal size.  Later mips are half, floored at 1.
	 * Only mip 0 is copied.  The rest are skipped so the next frame
	 * would start in the right place if a caller ever asked for it.
	 */
	rgba = g_malloc((gsize)w * (gsize)h * 4);
	for (mip = 0; mip <= mips; mip++) {
		gsize count;

		if (mw < 1) {
			mw = 1;
		}
		if (mh < 1) {
			mh = 1;
		}
		count = (gsize)mw * (gsize)mh * 2;
		if (!need_span(length, at, count, error)) {
			g_free(rgba);
			return NULL;
		}
		if (mip == 0) {
			for (y = 0; y < h; y++) {
				for (x = 0; x < w; x++) {
					guint16 pixel;
					guint8 *dst;

					pixel = read_u16(bytes + at + ((gsize)y * (gsize)w + (gsize)x) * 2);
					dst = rgba + ((gsize)y * (gsize)w + (gsize)x) * 4;
					if (format == 0) {
						expand_1555(pixel, &dst[0], &dst[1], &dst[2], &dst[3]);
					} else if (format == 1) {
						expand_4444(pixel, &dst[0], &dst[1], &dst[2], &dst[3]);
					} else {
						expand_565(pixel, &dst[0], &dst[1], &dst[2], &dst[3]);
					}
				}
			}
		}
		at += count;
		mw /= 2;
		mh /= 2;
	}
	(void)frames;
	*width = w;
	*height = h;
	return rgba;
}

guint8 *
lfx_image_decode_rgba(
	const guint8 *bytes,
	gsize         length,
	gint         *width,
	gint         *height,
	GError      **error
){
	g_return_val_if_fail(bytes != NULL, NULL);
	g_return_val_if_fail(width != NULL, NULL);
	g_return_val_if_fail(height != NULL, NULL);

	if (length >= 4 && read_u32(bytes) == VBM_SIGNATURE) {
		return decode_vbm(bytes, length, width, height, error);
	}
	if (length >= 18 && bytes[2] == 2) {
		return decode_tga(bytes, length, width, height, error);
	}
	g_set_error(error, LFX_ERROR, LFX_ERROR_UNSUPPORTED, "member is not a TGA or VBM image");
	return NULL;
}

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
){
	gint x;
	gint y;
	const guint8 *texel;

	g_return_if_fail(rgba != NULL);
	g_return_if_fail(width > 0 && height > 0);
	u = u - floorf(u);
	v = v - floorf(v);
	if (u < 0.0f) {
		u += 1.0f;
	}
	if (v < 0.0f) {
		v += 1.0f;
	}
	x = (gint)(u * (gfloat)width);
	y = (gint)(v * (gfloat)height);
	if (x >= width) {
		x = width - 1;
	}
	if (y >= height) {
		y = height - 1;
	}
	if (x < 0) {
		x = 0;
	}
	if (y < 0) {
		y = 0;
	}
	texel = rgba + ((gsize)y * (gsize)width + (gsize)x) * 4;
	if (r != NULL) {
		*r = texel[0];
	}
	if (g != NULL) {
		*g = texel[1];
	}
	if (b != NULL) {
		*b = texel[2];
	}
	if (a != NULL) {
		*a = texel[3];
	}
}

/*
 * A version-1 `.vf` is VFNT, then format, character count, first
 * ASCII, default spacing, height, kern count, and pixel-data size.
 * Character records are 16 bytes: spacing, width, pixel offset,
 * first kern index, user data.  Indexed pixels are one byte each
 * and a 256-entry BGRA palette sits after the pixel buffer.
 */
#define VFNT_SIGNATURE ((guint32)0x544E4656)
#define VF_FMT_INDEXED ((guint32)0xFFFFFFF0)

static gboolean
font_layout(
	const guint8 *font,
	gsize         font_size,
	gint32       *height,
	gint32       *def_space,
	gint32       *n_chars,
	gint32       *first_ascii,
	gsize        *chars_at
){
	gint32 version;
	guint32 format;
	gint32 n_kern;
	guint32 pixel_bytes;
	gsize pixels_at;
	gsize palette_at;

	if (font == NULL || font_size < 36 || read_u32(font) != VFNT_SIGNATURE) {
		return FALSE;
	}
	version = (gint32)read_u32(font + 4);
	if (version != 1) {
		return FALSE;
	}
	format = read_u32(font + 8);
	*n_chars = (gint32)read_u32(font + 12);
	*first_ascii = (gint32)read_u32(font + 16);
	*def_space = (gint32)read_u32(font + 20);
	*height = (gint32)read_u32(font + 24);
	n_kern = (gint32)read_u32(font + 28);
	pixel_bytes = read_u32(font + 32);
	if (format != VF_FMT_INDEXED || *n_chars < 1 || *height < 1 || *height > 256) {
		return FALSE;
	}
	if (n_kern < 0 || n_kern > 4096 || pixel_bytes > font_size) {
		return FALSE;
	}
	*chars_at = 36 + (gsize)n_kern * 4;
	pixels_at = *chars_at + (gsize)*n_chars * 16;
	palette_at = pixels_at + (gsize)pixel_bytes;
	if (palette_at + 256 * 4 > font_size) {
		return FALSE;
	}
	return TRUE;
}

gint
lfx_image_font_width(
	const guint8 *font,
	gsize         font_size,
	const gchar  *text,
	gint          pixel_h
){
	gint32 height;
	gint32 def_space;
	gint32 n_chars;
	gint32 first_ascii;
	gsize chars_at;
	gint cursor;
	const gchar *p;

	if (text == NULL || !font_layout(font, font_size, &height, &def_space, &n_chars, &first_ascii, &chars_at)) {
		return 0;
	}
	if (pixel_h < 1) {
		pixel_h = height;
	}
	cursor = 0;
	for (p = text; *p != '\0'; p++) {
		gint code;
		gint index;
		gint spacing;
		gint gw;

		code = (guchar)*p;
		if (code < first_ascii || code >= first_ascii + n_chars) {
			cursor += def_space * pixel_h / height;
			continue;
		}
		index = code - first_ascii;
		spacing = (gint)read_u32(font + chars_at + (gsize)index * 16);
		gw = (gint)read_u32(font + chars_at + (gsize)index * 16 + 4);
		if (spacing == 0) {
			spacing = gw > 0 ? gw : def_space;
		}
		cursor += spacing * pixel_h / height;
	}
	return cursor;
}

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
){
	gint32 n_chars;
	gint32 first_ascii;
	gint32 def_space;
	gint32 height;
	guint32 pixel_bytes;
	gsize chars_at;
	gsize pixels_at;
	gsize palette_at;
	gint cursor;
	gint painted;
	const gchar *p;

	if (dest == NULL || font == NULL || text == NULL || dest_w <= 0 || dest_h <= 0) {
		return 0;
	}
	if (!font_layout(font, font_size, &height, &def_space, &n_chars, &first_ascii, &chars_at)) {
		return 0;
	}
	/*
	 * Header is 36 bytes.  Each kern pair is 4 bytes.  Each
	 * character record is 16.  Pixels follow.  The palette is
	 * 256 BGRA entries after the pixels.  font_layout already
	 * checked that this span fits.
	 */
	pixel_bytes = read_u32(font + 32);
	pixels_at = chars_at + (gsize)n_chars * 16;
	palette_at = pixels_at + (gsize)pixel_bytes;
	if (pixel_h < 1) {
		pixel_h = height;
	}
	cursor = x;
	painted = 0;
	for (p = text; *p != '\0'; p++) {
		gint code;
		gint index;
		gint spacing;
		gint gw;
		guint32 offset;
		gint row;
		gint col;
		gint scale_num;
		gint scale_den;

		code = (guchar)*p;
		if (code < first_ascii || code >= first_ascii + n_chars) {
			cursor += def_space * pixel_h / height;
			continue;
		}
		index = code - first_ascii;
		spacing = (gint)read_u32(font + chars_at + (gsize)index * 16);
		gw = (gint)read_u32(font + chars_at + (gsize)index * 16 + 4);
		offset = read_u32(font + chars_at + (gsize)index * 16 + 8);
		if (gw < 0 || gw > 256 || spacing < -64 || spacing > 256) {
			cursor += def_space * pixel_h / height;
			continue;
		}
		scale_num = pixel_h;
		scale_den = height;
		if (gw > 0 && offset + (guint32)gw * (guint32)height <= pixel_bytes) {
			for (row = 0; row < pixel_h; row++) {
				gint src_y;
				gint dy;

				src_y = row * scale_den / scale_num;
				if (src_y >= height) {
					src_y = height - 1;
				}
				dy = y + row;
				if (dy < 0 || dy >= dest_h) {
					continue;
				}
				for (col = 0; col < gw * scale_num / scale_den; col++) {
					gint src_x;
					guint8 index_byte;
					const guint8 *pal;
					gint dx;
					guint8 alpha;
					guint8 *dst;

					src_x = col * scale_den / scale_num;
					if (src_x >= gw) {
						src_x = gw - 1;
					}
					index_byte = font[pixels_at + offset + (gsize)src_y * (gsize)gw + (gsize)src_x];
					pal = font + palette_at + (gsize)index_byte * 4;
					alpha = pal[3];
					if (alpha < 16) {
						continue;
					}
					dx = cursor + col;
					if (dx < 0 || dx >= dest_w) {
						continue;
					}
					dst = dest + ((gsize)dy * (gsize)dest_w + (gsize)dx) * 4;
					dst[0] = (guint8)(((guint)r * alpha + (guint)dst[0] * (255 - alpha)) / 255);
					dst[1] = (guint8)(((guint)g * alpha + (guint)dst[1] * (255 - alpha)) / 255);
					dst[2] = (guint8)(((guint)b * alpha + (guint)dst[2] * (255 - alpha)) / 255);
					dst[3] = 255;
				}
			}
			painted++;
		}
		if (spacing == 0) {
			spacing = gw > 0 ? gw : def_space;
		}
		cursor += spacing * scale_num / scale_den;
	}
	return painted;
}
