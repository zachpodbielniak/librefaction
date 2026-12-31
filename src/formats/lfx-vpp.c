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
	GObject     parent_instance;
	gchar      *path;
	GMappedFile *mapping;
	const guint8 *bytes;
	gsize       length;
	GArray     *entries;
	/*
	 * Build the immutable name index before publishing the pack to
	 * the preload thread and the main loop.
	 */
	GHashTable *by_name;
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
	g_clear_pointer(&self->mapping, g_mapped_file_unref);
	g_free(self->path);
	if (self->by_name != NULL) {
		g_hash_table_unref(self->by_name);
	}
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
	self->by_name = NULL;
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

static LfxVpp *
lfx_vpp_open_file(
	const gchar *path,
	GError     **error
){
	g_autoptr(LfxVpp) self = NULL;
	g_autoptr(GMappedFile) mapping = NULL;
	const gchar *contents;
	gsize length;
	gint32 count;
	gint32 declared;
	gsize cursor;
	gint i;

	g_return_val_if_fail(path != NULL, NULL);

	/* Archive members are immutable for the duration of a session.
	 * Leave unused audio, levels and textures on disk until accessed. */
	mapping = g_mapped_file_new(path, FALSE, error);
	if (!mapping) {
		return NULL;
	}
	contents = g_mapped_file_get_contents(mapping);
	length = g_mapped_file_get_length(mapping);

	if (length < LFX_VPP_ALIGNMENT) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INVALID_DATA,
			"%s is shorter than one VPP sector",
			path
		);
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
		return NULL;
	}

	self = g_object_new(LFX_TYPE_VPP, NULL);
	self->path = g_strdup(path);
	self->mapping = g_steal_pointer(&mapping);
	self->bytes = (const guint8 *)contents;
	self->by_name = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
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
		/* The first occurrence wins even for differently cased names. */
		{
			g_autofree gchar *lower = g_ascii_strdown(entry.name, -1);

			if (!g_hash_table_contains(self->by_name, lower)) {
				g_hash_table_insert(self->by_name, g_steal_pointer(&lower), GINT_TO_POINTER(i + 1));
			}
		}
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

static GMutex cache_lock;
static GCond cache_cond;
static GHashTable *pack_cache;
static GOnce cache_once = G_ONCE_INIT;
static gint preload_started;
static gint preload_done;

static void
cache_value_free(gpointer data)
{
	/*
	 * NULL is the in-progress marker.  g_object_unref on that
	 * marker aborts.  A finished pack is a real object.
	 */
	if (data != NULL) {
		g_object_unref(data);
	}
}

static gpointer
cache_init(gpointer unused)
{
	(void)unused;
	g_mutex_init(&cache_lock);
	g_cond_init(&cache_cond);
	pack_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cache_value_free);
	return NULL;
}

/*
 * The menu presents while a thread reads every pack once.  A later
 * open of the same path is a ref of that object, not another read
 * of maps1.vpp.  The lock is not held across the read, so the menu
 * frame can open ui.vpp while the thread reads a maps pack.
 */
LfxVpp *
lfx_vpp_open(
	const gchar *path,
	GError     **error
){
	LfxVpp *found;
	LfxVpp *loaded;

	g_return_val_if_fail(path != NULL, NULL);
	g_once(&cache_once, cache_init, NULL);
	g_mutex_lock(&cache_lock);
	if (g_hash_table_contains(pack_cache, path)) {
		while (g_hash_table_lookup(pack_cache, path) == NULL
			&& g_hash_table_contains(pack_cache, path)) {
			g_cond_wait(&cache_cond, &cache_lock);
		}
		found = g_hash_table_lookup(pack_cache, path);
		if (found != NULL) {
			g_object_ref(found);
			g_mutex_unlock(&cache_lock);
			return found;
		}
	}
	/*
	 * A second opener of the same path waits.  Publishing a pack
	 * that is still being read would let a find walk a half-built
	 * directory.  NULL means the read is in progress.
	 */
	g_hash_table_insert(pack_cache, g_strdup(path), NULL);
	g_mutex_unlock(&cache_lock);
	loaded = lfx_vpp_open_file(path, error);
	g_mutex_lock(&cache_lock);
	if (loaded == NULL) {
		g_hash_table_remove(pack_cache, path);
	} else {
		g_hash_table_insert(pack_cache, g_strdup(path), g_object_ref(loaded));
	}
	g_cond_broadcast(&cache_cond);
	g_mutex_unlock(&cache_lock);
	return loaded;
}

static gpointer
preload_thread(gpointer data)
{
	gchar *dir;
	GDir *listing;
	const gchar *name;

	dir = data;
	listing = g_dir_open(dir, 0, NULL);
	if (listing != NULL) {
		while ((name = g_dir_read_name(listing)) != NULL) {
			gchar *path;
			LfxVpp *pack;

			if (!g_str_has_suffix(name, ".vpp") && !g_str_has_suffix(name, ".VPP")) {
				continue;
			}
			path = g_build_filename(dir, name, NULL);
			pack = lfx_vpp_open(path, NULL);
			g_clear_object(&pack);
			g_free(path);
		}
		g_dir_close(listing);
	}
	g_free(dir);
	g_atomic_int_set(&preload_done, 1);
	return NULL;
}

void
lfx_vpp_preload_dir(const gchar *dir)
{
	GThread *thread;
	GError *error;

	if (dir == NULL || dir[0] == '\0') {
		g_atomic_int_set(&preload_done, 1);
		return;
	}
	if (!g_atomic_int_compare_and_exchange(&preload_started, 0, 1)) {
		return;
	}
	error = NULL;
	{
		gchar *directory = g_strdup(dir);

		thread = g_thread_try_new("lfx-vpp", preload_thread, directory, &error);
		if (!thread) {
			g_free(directory);
		}
	}
	if (thread == NULL) {
		g_clear_error(&error);
		g_atomic_int_set(&preload_done, 1);
		return;
	}
	g_thread_unref(thread);
}

gboolean
lfx_vpp_preload_done(void)
{
	return g_atomic_int_get(&preload_done) != 0;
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
	gchar *key;
	gpointer found;

	g_return_val_if_fail(LFX_IS_VPP(self), -1);
	g_return_val_if_fail(name != NULL, -1);
	key = g_ascii_strdown(name, -1);
	found = g_hash_table_lookup(self->by_name, key);
	g_free(key);
	if (found == NULL) {
		return -1;
	}
	return GPOINTER_TO_INT(found) - 1;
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
