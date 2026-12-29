/*
 * lfx-vpp.c - reader for version-1 VPP packfiles
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

#include <string.h>

typedef struct {
	gchar *name;
	gint32 size;
	gsize  offset;
} LfxVppEntry;

struct _LfxVpp {
	GObject   parent_instance;
	gchar    *path;
	guint8   *bytes;
	gsize     length;
	GArray   *entries;
};

G_DEFINE_FINAL_TYPE(LfxVpp, lfx_vpp, G_TYPE_OBJECT)

static void
lfx_vpp_finalize(GObject *object)
{
	LfxVpp *self;
	guint i;

	self = LFX_VPP(object);
	if (self->entries != NULL) {
		for (i = 0; i < self->entries->len; i++) {
			g_free(g_array_index(self->entries, LfxVppEntry, i).name);
		}
		g_array_unref(self->entries);
	}
	g_free(self->bytes);
	g_free(self->path);
	G_OBJECT_CLASS(lfx_vpp_parent_class)->finalize(object);
}

static void
lfx_vpp_class_init(LfxVppClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = lfx_vpp_finalize;
}

static void
lfx_vpp_init(LfxVpp *self)
{
	self->path = NULL;
	self->bytes = NULL;
	self->length = 0;
	self->entries = NULL;
}

static guint32
read_u32(const guint8 *bytes)
{
	return (guint32)bytes[0]
		| ((guint32)bytes[1] << 8)
		| ((guint32)bytes[2] << 16)
		| ((guint32)bytes[3] << 24);
}

static gint32
read_i32(const guint8 *bytes)
{
	return (gint32)read_u32(bytes);
}

static gsize
align_up(gsize value)
{
	return (value + (LFX_VPP_ALIGNMENT - 1)) & ~((gsize)LFX_VPP_ALIGNMENT - 1);
}

LfxVpp *
lfx_vpp_open(
	const gchar *path,
	GError     **error
){
	g_autoptr(LfxVpp) self = NULL;
	gchar *contents;
	gsize length;
	gint32 count;
	gint32 declared;
	gsize cursor;
	gint i;

	g_return_val_if_fail(path != NULL, NULL);

	if (!g_file_get_contents(path, &contents, &length, error)) {
		return NULL;
	}

	if (length < LFX_VPP_ALIGNMENT) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"%s is shorter than one VPP sector",
			path
		);
		g_free(contents);
		return NULL;
	}
	if (read_u32((const guint8 *)contents) != LFX_VPP_SIGNATURE) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"%s is not a version-1 VPP",
			path
		);
		g_free(contents);
		return NULL;
	}
	if (read_u32((const guint8 *)contents + 4) != 1) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_UNSUPPORTED,
			"%s is not VPP version 1",
			path
		);
		g_free(contents);
		return NULL;
	}

	count = read_i32((const guint8 *)contents + 8);
	declared = read_i32((const guint8 *)contents + 12);
	if (count < 0 || count > 65536) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"%s has an impossible file count %d",
			path,
			count
		);
		g_free(contents);
		return NULL;
	}
	if ((gsize)declared != length) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"%s declares size %d but is %zu bytes",
			path,
			declared,
			length
		);
		g_free(contents);
		return NULL;
	}

	self = g_object_new(LFX_TYPE_VPP, NULL);
	self->path = g_strdup(path);
	self->bytes = (guint8 *)contents;
	self->length = length;
	self->entries = g_array_sized_new(FALSE, TRUE, sizeof(LfxVppEntry), (guint)count);

	/*
	 * Directory starts at the second sector.  Member bytes start at
	 * the sector after the directory.
	 */
	cursor = LFX_VPP_ALIGNMENT;
	if (cursor + ((gsize)count * 64) > length) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"%s directory does not fit",
			path
		);
		return NULL;
	}
	for (i = 0; i < count; i++) {
		LfxVppEntry entry;
		const guint8 *raw;
		gchar name[61];

		raw = self->bytes + cursor;
		memcpy(name, raw, 60);
		name[60] = '\0';
		entry.name = g_strdup(name);
		entry.size = read_i32(raw + 60);
		entry.offset = 0;
		if (entry.size < 0) {
			g_set_error(
				error,
				LFX_ERROR,
				LFX_ERROR_INVALID_DATA,
				"%s entry %s has a negative size",
				path,
				entry.name
			);
			g_free(entry.name);
			return NULL;
		}
		g_array_append_val(self->entries, entry);
		cursor += 64;
	}

	cursor = align_up(cursor);
	for (i = 0; i < count; i++) {
		LfxVppEntry *entry;

		entry = &g_array_index(self->entries, LfxVppEntry, i);
		if (cursor + (gsize)entry->size > length) {
			g_set_error(
				error,
				LFX_ERROR,
				LFX_ERROR_INVALID_DATA,
				"%s entry %s runs past the end of the pack",
				path,
				entry->name
			);
			return NULL;
		}
		entry->offset = cursor;
		cursor = align_up(cursor + (gsize)entry->size);
	}

	return g_steal_pointer(&self);
}

gint
lfx_vpp_get_n_files(LfxVpp *self)
{
	g_return_val_if_fail(LFX_IS_VPP(self), 0);
	return (gint)self->entries->len;
}

const gchar *
lfx_vpp_get_name(
	LfxVpp *self,
	gint    index
){
	g_return_val_if_fail(LFX_IS_VPP(self), NULL);
	if (index < 0 || index >= (gint)self->entries->len) {
		return NULL;
	}
	return g_array_index(self->entries, LfxVppEntry, index).name;
}

gint
lfx_vpp_find(
	LfxVpp      *self,
	const gchar *name
){
	guint i;

	g_return_val_if_fail(LFX_IS_VPP(self), -1);
	g_return_val_if_fail(name != NULL, -1);
	for (i = 0; i < self->entries->len; i++) {
		if (g_ascii_strcasecmp(
			g_array_index(self->entries, LfxVppEntry, i).name,
			name
		) == 0) {
			return (gint)i;
		}
	}
	return -1;
}

const guint8 *
lfx_vpp_get_member(
	LfxVpp *self,
	gint    index,
	gsize  *size
){
	LfxVppEntry *entry;

	g_return_val_if_fail(LFX_IS_VPP(self), NULL);
	if (index < 0 || index >= (gint)self->entries->len) {
		return NULL;
	}
	entry = &g_array_index(self->entries, LfxVppEntry, index);
	if (size != NULL) {
		*size = (gsize)entry->size;
	}
	return self->bytes + entry->offset;
}
