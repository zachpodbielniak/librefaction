/*
 * lfx-install-locator.c - find the original game directory
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Steam libraries come from libraryfolders.vdf when that file exists,
 * then from the default steamapps directory.  The app manifest names
 * the installdir.  A directory named "Red Faction" is the fallback
 * when the manifest is missing.
 *
 * Lutris and Heroic are scanned by directory shape, not by a full
 * parser of every YAML dialect those launchers have used.  A prefix
 * that holds the game under a known relative path is enough.
 */

#include "librefaction.h"

#include <string.h>

#define STEAM_FALLBACK_DIR "Red Faction"

typedef struct {
	LfxInstallSource  source;
	gchar            *path;
	gchar            *detail;
} Candidate;

struct _LfxInstallLocator {
	GObject   parent_instance;
	gchar    *home_dir;
	gchar    *explicit_path;
	gboolean  autodetect;
};

G_DEFINE_FINAL_TYPE(LfxInstallLocator, lfx_install_locator, G_TYPE_OBJECT)

static void
candidate_free(gpointer data)
{
	Candidate *candidate;

	candidate = data;
	g_free(candidate->path);
	g_free(candidate->detail);
	g_free(candidate);
}

static void
lfx_install_locator_finalize(GObject *object)
{
	LfxInstallLocator *self;

	self = LFX_INSTALL_LOCATOR(object);
	g_free(self->home_dir);
	g_free(self->explicit_path);
	G_OBJECT_CLASS(lfx_install_locator_parent_class)->finalize(object);
}

static void
lfx_install_locator_class_init(LfxInstallLocatorClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = lfx_install_locator_finalize;
}

static void
lfx_install_locator_init(LfxInstallLocator *self)
{
	self->home_dir = NULL;
	self->explicit_path = NULL;
	self->autodetect = TRUE;
}

LfxInstallLocator *
lfx_install_locator_new(const gchar *home_dir)
{
	LfxInstallLocator *self;

	self = g_object_new(LFX_TYPE_INSTALL_LOCATOR, NULL);
	if (home_dir != NULL) {
		self->home_dir = g_strdup(home_dir);
	} else {
		self->home_dir = g_strdup(g_get_home_dir());
	}
	if (g_getenv(LFX_INSTALL_NO_AUTODETECT_ENV) != NULL &&
	    g_strcmp0(g_getenv(LFX_INSTALL_NO_AUTODETECT_ENV), "0") != 0) {
		self->autodetect = FALSE;
	}
	return self;
}

void
lfx_install_locator_set_explicit(
	LfxInstallLocator *self,
	const gchar       *path
){
	g_return_if_fail(LFX_IS_INSTALL_LOCATOR(self));
	g_free(self->explicit_path);
	self->explicit_path = g_strdup(path);
}

void
lfx_install_locator_set_autodetect(
	LfxInstallLocator *self,
	gboolean           autodetect
){
	g_return_if_fail(LFX_IS_INSTALL_LOCATOR(self));
	self->autodetect = autodetect;
}

static void
add_candidate(
	GPtrArray        *out,
	LfxInstallSource  source,
	const gchar      *path,
	const gchar      *detail
){
	Candidate *candidate;
	guint i;

	g_autofree gchar *real = NULL;
	gchar *slash;

	if (path == NULL || path[0] == '\0') {
		return;
	}
	real = g_canonicalize_filename(path, NULL);
	/* ~/.var and /var/home are the same tree on this host */
	slash = strstr(real, "/.var/");
	if (slash != NULL && g_str_has_prefix(real, "/home/")) {
		gchar *rewritten;

		rewritten = g_strdup_printf("/var/home/%s", slash);
		g_free(real);
		real = rewritten;
	}
	path = real;
	for (i = 0; i < out->len; i++) {
		candidate = g_ptr_array_index(out, i);
		if (g_strcmp0(candidate->path, path) == 0) {
			return;
		}
	}
	candidate = g_new0(Candidate, 1);
	candidate->source = source;
	candidate->path = g_strdup(path);
	candidate->detail = g_strdup(detail);
	g_ptr_array_add(out, candidate);
}

/*
 * libraryfolders.vdf is a nested text map.  The "path" values are the
 * library roots.  A full VDF parser is not required: every quoted path
 * that contains a steamapps directory is a library.
 */
static void
steam_libraries_from_vdf(
	const gchar *vdf_path,
	GPtrArray   *libraries
){
	gchar *text;
	gchar *cursor;
	gsize len;

	if (!g_file_get_contents(vdf_path, &text, &len, NULL)) {
		return;
	}
	cursor = text;
	while ((cursor = strchr(cursor, '"')) != NULL) {
		gchar *end;
		gchar *value;
		g_autofree gchar *unescaped = NULL;
		g_autofree gchar *steamapps = NULL;

		cursor++;
		end = strchr(cursor, '"');
		if (end == NULL) {
			break;
		}
		value = g_strndup(cursor, (gsize)(end - cursor));
		cursor = end + 1;
		unescaped = g_strcompress(value);
		g_free(value);
		if (!g_path_is_absolute(unescaped)) {
			continue;
		}
		steamapps = g_build_filename(unescaped, "steamapps", NULL);
		if (g_file_test(steamapps, G_FILE_TEST_IS_DIR)) {
			g_ptr_array_add(libraries, g_steal_pointer(&steamapps));
		}
	}
	g_free(text);
}

static gchar *
manifest_installdir(
	const gchar *steamapps,
	const gchar *app_id
){
	g_autofree gchar *name = NULL;
	g_autofree gchar *path = NULL;
	gchar *text;
	gchar *hit;
	gchar *start;
	gchar *end;

	name = g_strdup_printf("appmanifest_%s.acf", app_id);
	path = g_build_filename(steamapps, name, NULL);
	if (!g_file_get_contents(path, &text, NULL, NULL)) {
		return NULL;
	}
	hit = strstr(text, "\"installdir\"");
	if (hit == NULL) {
		g_free(text);
		return NULL;
	}
	start = strchr(hit + 12, '"');
	if (start == NULL) {
		g_free(text);
		return NULL;
	}
	start++;
	end = strchr(start, '"');
	if (end == NULL) {
		g_free(text);
		return NULL;
	}
	name = g_strndup(start, (gsize)(end - start));
	g_free(text);
	return g_steal_pointer(&name);
}

static void
gather_steam(
	GPtrArray        *out,
	const gchar      *home,
	LfxInstallSource  source,
	const gchar      *steam_root,
	const gchar      *detail
){
	g_autofree gchar *root = NULL;
	g_autofree gchar *default_apps = NULL;
	g_autofree gchar *vdf = NULL;
	g_autoptr(GPtrArray) libraries = NULL;
	guint i;

	root = g_build_filename(home, steam_root, NULL);
	default_apps = g_build_filename(root, "steamapps", NULL);
	vdf = g_build_filename(default_apps, "libraryfolders.vdf", NULL);
	libraries = g_ptr_array_new_with_free_func(g_free);
	steam_libraries_from_vdf(vdf, libraries);
	if (g_file_test(default_apps, G_FILE_TEST_IS_DIR)) {
		g_ptr_array_add(libraries, g_strdup(default_apps));
	}

	for (i = 0; i < libraries->len; i++) {
		const gchar *steamapps;
		g_autofree gchar *installdir = NULL;
		g_autofree gchar *game = NULL;
		g_autofree gchar *fallback = NULL;

		steamapps = g_ptr_array_index(libraries, i);
		installdir = manifest_installdir(steamapps, LFX_INSTALL_STEAM_APP_ID);
		if (installdir != NULL) {
			game = g_build_filename(steamapps, "common", installdir, NULL);
			add_candidate(out, source, game, detail);
		}
		fallback = g_build_filename(steamapps, "common", STEAM_FALLBACK_DIR, NULL);
		add_candidate(out, source, fallback, detail);
	}
}

static void
gather_wine_relative(
	GPtrArray        *out,
	const gchar      *prefix,
	LfxInstallSource  source,
	const gchar      *detail
){
	static const gchar * const relatives[] = {
		"Program Files (x86)/Steam/steamapps/common/" STEAM_FALLBACK_DIR,
		"Program Files/Steam/steamapps/common/" STEAM_FALLBACK_DIR,
		"Program Files (x86)/GOG Galaxy/Games/Red Faction",
		"GOG Games/Red Faction",
		"Red Faction",
		NULL
	};
	guint i;

	for (i = 0; relatives[i] != NULL; i++) {
		g_autofree gchar *path = NULL;

		path = g_build_filename(prefix, "drive_c", relatives[i], NULL);
		add_candidate(out, source, path, detail);
	}
}

static void
gather_prefixes(
	GPtrArray        *out,
	const gchar      *parent,
	LfxInstallSource  source
){
	GDir *dir;
	const gchar *name;

	dir = g_dir_open(parent, 0, NULL);
	if (dir == NULL) {
		return;
	}
	while ((name = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *prefix = NULL;

		prefix = g_build_filename(parent, name, NULL);
		if (g_file_test(prefix, G_FILE_TEST_IS_DIR)) {
			gather_wine_relative(out, prefix, source, name);
		}
	}
	g_dir_close(dir);
}

static void
gather_env(GPtrArray *out)
{
	const gchar *env;
	gchar **parts;
	guint i;

	env = g_getenv(LFX_INSTALL_ENV);
	if (env == NULL || env[0] == '\0') {
		return;
	}
	parts = g_strsplit(env, ":", -1);
	for (i = 0; parts[i] != NULL; i++) {
		add_candidate(out, LFX_INSTALL_SOURCE_ENV, parts[i], LFX_INSTALL_ENV);
	}
	g_strfreev(parts);
}

static GPtrArray *
gather(LfxInstallLocator *self)
{
	GPtrArray *out;
	g_autofree gchar *lutris_flatpak = NULL;
	g_autofree gchar *lutris_native = NULL;
	g_autofree gchar *heroic_flatpak = NULL;
	g_autofree gchar *heroic_native = NULL;
	g_autofree gchar *games = NULL;

	out = g_ptr_array_new_with_free_func(candidate_free);
	gather_env(out);
	if (self->explicit_path != NULL) {
		add_candidate(out, LFX_INSTALL_SOURCE_CLI, self->explicit_path, "--game");
	}
	if (!self->autodetect) {
		return out;
	}

	gather_steam(
		out,
		self->home_dir,
		LFX_INSTALL_SOURCE_STEAM,
		".local/share/Steam",
		"native"
	);
	gather_steam(
		out,
		self->home_dir,
		LFX_INSTALL_SOURCE_STEAM,
		".steam/steam",
		"native-dot-steam"
	);
	gather_steam(
		out,
		self->home_dir,
		LFX_INSTALL_SOURCE_STEAM_FLATPAK,
		".var/app/com.valvesoftware.Steam/.local/share/Steam",
		"flatpak"
	);

	lutris_native = g_build_filename(self->home_dir, ".local/share/lutris/runners/wine", NULL);
	lutris_flatpak = g_build_filename(
		self->home_dir,
		".var/app/net.lutris.Lutris/data/lutris/runners/wine",
		NULL
	);
	gather_prefixes(out, lutris_native, LFX_INSTALL_SOURCE_LUTRIS);
	gather_prefixes(out, lutris_flatpak, LFX_INSTALL_SOURCE_LUTRIS);

	heroic_native = g_build_filename(self->home_dir, "Games/Heroic", NULL);
	heroic_flatpak = g_build_filename(
		self->home_dir,
		".var/app/com.heroicgameslauncher.hgl/data/Games",
		NULL
	);
	{
		g_autofree gchar *native_game = NULL;
		g_autofree gchar *flatpak_game = NULL;

		native_game = g_build_filename(heroic_native, "Red Faction", NULL);
		flatpak_game = g_build_filename(heroic_flatpak, "Red Faction", NULL);
		add_candidate(out, LFX_INSTALL_SOURCE_HEROIC, native_game, "heroic");
		add_candidate(out, LFX_INSTALL_SOURCE_HEROIC, flatpak_game, "heroic-flatpak");
	}

	games = g_build_filename(self->home_dir, "Games", STEAM_FALLBACK_DIR, NULL);
	add_candidate(out, LFX_INSTALL_SOURCE_WELL_KNOWN, games, "Games");
	return out;
}

static LfxInstall *
open_candidate(
	Candidate *candidate,
	GError   **error
){
	return lfx_install_new(
		candidate->path,
		candidate->source,
		candidate->detail,
		error
	);
}

LfxInstall *
lfx_install_locator_resolve(
	LfxInstallLocator *self,
	GError           **error
){
	g_autoptr(GPtrArray) candidates = NULL;
	gboolean saw_explicit;
	guint i;

	g_return_val_if_fail(LFX_IS_INSTALL_LOCATOR(self), NULL);

	candidates = gather(self);
	saw_explicit = FALSE;
	for (i = 0; i < candidates->len; i++) {
		Candidate *candidate;
		g_autoptr(GError) local = NULL;
		LfxInstall *install;

		candidate = g_ptr_array_index(candidates, i);
		if (candidate->source == LFX_INSTALL_SOURCE_ENV ||
		    candidate->source == LFX_INSTALL_SOURCE_CLI) {
			saw_explicit = TRUE;
		}
		install = open_candidate(candidate, &local);
		if (install != NULL) {
			return install;
		}
		if (candidate->source == LFX_INSTALL_SOURCE_ENV ||
		    candidate->source == LFX_INSTALL_SOURCE_CLI) {
			g_propagate_error(error, g_steal_pointer(&local));
			return NULL;
		}
	}

	if (saw_explicit) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INSTALL_NOT_FOUND,
			"the given game directory is not a Red Faction install"
		);
	} else {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INSTALL_NOT_FOUND,
			"no Red Faction install found (Steam native, Steam Flatpak, Lutris, Heroic)"
		);
	}
	return NULL;
}

GPtrArray *
lfx_install_locator_list(LfxInstallLocator *self)
{
	g_autoptr(GPtrArray) candidates = NULL;
	GPtrArray *installs;
	guint i;

	g_return_val_if_fail(LFX_IS_INSTALL_LOCATOR(self), NULL);

	candidates = gather(self);
	installs = g_ptr_array_new_with_free_func(g_object_unref);
	for (i = 0; i < candidates->len; i++) {
		LfxInstall *install;

		install = open_candidate(g_ptr_array_index(candidates, i), NULL);
		if (install != NULL) {
			g_ptr_array_add(installs, install);
		}
	}
	return installs;
}
