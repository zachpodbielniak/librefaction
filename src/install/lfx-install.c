/*
 * lfx-install.c - one located copy of the original game
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

struct _LfxInstall {
	GObject           parent_instance;
	gchar            *path;
	LfxInstallSource  source;
	gchar            *detail;
};

G_DEFINE_FINAL_TYPE(LfxInstall, lfx_install, G_TYPE_OBJECT)

static void
lfx_install_finalize(GObject *object)
{
	LfxInstall *self;

	self = LFX_INSTALL(object);
	g_free(self->path);
	g_free(self->detail);
	G_OBJECT_CLASS(lfx_install_parent_class)->finalize(object);
}

static void
lfx_install_class_init(LfxInstallClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = lfx_install_finalize;
}

static void
lfx_install_init(LfxInstall *self)
{
	self->path = NULL;
	self->detail = NULL;
	self->source = LFX_INSTALL_SOURCE_WELL_KNOWN;
}

LfxInstall *
lfx_install_new(
	const gchar      *path,
	LfxInstallSource  source,
	const gchar      *detail,
	GError          **error
){
	g_autoptr(LfxInstall) self = NULL;
	g_autofree gchar *exe = NULL;
	g_autofree gchar *levels = NULL;

	g_return_val_if_fail(path != NULL, NULL);

	exe = g_build_filename(path, "RF.exe", NULL);
	levels = g_build_filename(path, "levels1.vpp", NULL);
	if (!g_file_test(exe, G_FILE_TEST_IS_REGULAR) ||
	    !g_file_test(levels, G_FILE_TEST_IS_REGULAR)) {
		g_set_error(
			error,
			LFX_ERROR,
			LFX_ERROR_INSTALL_INCOMPLETE,
			"not a Red Faction install (need RF.exe and levels1.vpp): %s",
			path
		);
		return NULL;
	}

	self = g_object_new(LFX_TYPE_INSTALL, NULL);
	self->path = g_strdup(path);
	self->source = source;
	self->detail = g_strdup(detail);
	return g_steal_pointer(&self);
}

const gchar *
lfx_install_get_path(LfxInstall *self)
{
	g_return_val_if_fail(LFX_IS_INSTALL(self), NULL);
	return self->path;
}

LfxInstallSource
lfx_install_get_source(LfxInstall *self)
{
	g_return_val_if_fail(LFX_IS_INSTALL(self), LFX_INSTALL_SOURCE_WELL_KNOWN);
	return self->source;
}

const gchar *
lfx_install_get_detail(LfxInstall *self)
{
	g_return_val_if_fail(LFX_IS_INSTALL(self), NULL);
	return self->detail;
}

gchar *
lfx_install_pack_path(
	LfxInstall  *self,
	const gchar *name
){
	g_return_val_if_fail(LFX_IS_INSTALL(self), NULL);
	g_return_val_if_fail(name != NULL, NULL);
	return g_build_filename(self->path, name, NULL);
}

gchar *
lfx_install_describe(LfxInstall *self)
{
	g_autofree gchar *nick = NULL;

	g_return_val_if_fail(LFX_IS_INSTALL(self), NULL);
	nick = g_enum_to_string(LFX_TYPE_INSTALL_SOURCE, self->source);
	if (self->detail != NULL && self->detail[0] != '\0') {
		return g_strdup_printf("%s (%s): %s", nick, self->detail, self->path);
	}
	return g_strdup_printf("%s: %s", nick, self->path);
}
