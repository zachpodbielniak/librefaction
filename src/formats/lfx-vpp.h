/*
 * lfx-vpp.h - reader for version-1 VPP packfiles
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * A version-1 pack is an uncompressed archive aligned to 2048-byte
 * sectors.  The 16-byte header sits at offset 0.  The directory starts
 * at sector 1.  Each entry is a 60-byte name and a 32-bit size.  File
 * bytes follow the directory, each file padded up to the next sector.
 *
 * The reader keeps the pack mapped for the life of the object.  A
 * member view is a pointer into that mapping and dies with the pack.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_VPP_H
#define LFX_VPP_H

#include <glib-object.h>

G_BEGIN_DECLS

/**
 * LFX_VPP_SIGNATURE:
 *
 * Little-endian signature of a version-1 pack.
 */
#define LFX_VPP_SIGNATURE ((guint32)0x51890ACE)

/**
 * LFX_VPP_ALIGNMENT:
 *
 * Sector size.  The header, the directory and every member are padded
 * up to a multiple of this.
 */
#define LFX_VPP_ALIGNMENT (2048)

#define LFX_TYPE_VPP (lfx_vpp_get_type())

G_DECLARE_FINAL_TYPE(LfxVpp, lfx_vpp, LFX, VPP, GObject)

/**
 * lfx_vpp_open:
 * @path: path of a `.vpp` file
 * @error: (nullable): return location for a #GError
 *
 * Maps @path and checks the signature and the directory bounds.
 * The first find builds a name index so a later miss does not walk
 * the directory.
 *
 * Returns: (transfer full) (nullable): the pack, or %NULL on error
 */
LfxVpp *
lfx_vpp_open(
	const gchar *path,
	GError     **error
);

/**
 * lfx_vpp_get_n_files:
 * @self: an #LfxVpp
 *
 * Returns: the number of directory entries
 */
gint
lfx_vpp_get_n_files(LfxVpp *self);

/**
 * lfx_vpp_get_name:
 * @self: an #LfxVpp
 * @index: a directory index
 *
 * Returns: (transfer none) (nullable): the entry name, or %NULL when
 *   @index is out of range
 */
const gchar *
lfx_vpp_get_name(
	LfxVpp *self,
	gint    index
);

/**
 * lfx_vpp_find:
 * @self: an #LfxVpp
 * @name: a member name, compared case-insensitively
 *
 * Returns: the directory index, or -1
 */
gint
lfx_vpp_find(
	LfxVpp      *self,
	const gchar *name
);

/**
 * lfx_vpp_get_member:
 * @self: an #LfxVpp
 * @index: a directory index
 * @size: (out) (optional): byte length of the member
 *
 * Returns: (transfer none) (nullable): a pointer into the mapped pack
 */
const guint8 *
lfx_vpp_get_member(
	LfxVpp *self,
	gint    index,
	gsize  *size
);

/**
 * lfx_vpp_preload_dir:
 * @dir: install directory that holds the `.vpp` packs
 *
 * Starts one thread that opens every pack in @dir.  The menu keeps
 * presenting while that read runs.  A second call does nothing.
 */
void
lfx_vpp_preload_dir(const gchar *dir);

/**
 * lfx_vpp_preload_done:
 *
 * Returns: %TRUE when the preload thread has finished, or was never
 *   able to start
 */
gboolean
lfx_vpp_preload_done(void);

G_END_DECLS

#endif /* LFX_VPP_H */
