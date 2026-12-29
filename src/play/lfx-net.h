/*
 * lfx-net.h - librefaction's own listen-server protocol
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Two in-process clients join one host.  A deathmatch kill and a
 * capture-the-flag capture change the score the host keeps.  This is
 * not the Dash Faction wire format.
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_NET_H
#define LFX_NET_H

#include <glib-object.h>
#include "install/lfx-install.h"

G_BEGIN_DECLS

#define LFX_TYPE_SERVER (lfx_server_get_type())
#define LFX_TYPE_CLIENT (lfx_client_get_type())

G_DECLARE_FINAL_TYPE(LfxServer, lfx_server, LFX, SERVER, GObject)
G_DECLARE_FINAL_TYPE(LfxClient, lfx_client, LFX, CLIENT, GObject)

/**
 * lfx_server_new:
 * @install: the install that ships the multiplayer packs
 *
 * Returns: (transfer full): a host that has not opened a map yet
 */
LfxServer *
lfx_server_new(LfxInstall *install);

/**
 * lfx_server_host:
 * @self: an #LfxServer
 * @map_name: a deathmatch or capture-the-flag file from the install
 * @error: (nullable): return location for a #GError
 *
 * Loads @map_name and accepts joins.
 *
 * Returns: %TRUE when the map is hosted
 */
gboolean
lfx_server_host(
	LfxServer   *self,
	const gchar *map_name,
	GError     **error
);

/**
 * lfx_server_get_map:
 * @self: an #LfxServer
 *
 * Returns: (transfer none) (nullable): the hosted file name
 */
const gchar *
lfx_server_get_map(LfxServer *self);

/**
 * lfx_server_get_score:
 * @self: an #LfxServer
 * @slot: client slot, 0 or 1
 *
 * Returns: that client's score
 */
gint
lfx_server_get_score(
	LfxServer *self,
	guint      slot
);

/**
 * lfx_client_join:
 * @server: a hosted #LfxServer
 * @name: display name
 * @error: (nullable): return location for a #GError
 *
 * Returns: (transfer full): a joined client, or %NULL when the host
 *   already has two
 */
LfxClient *
lfx_client_join(
	LfxServer   *server,
	const gchar *name,
	GError     **error
);

/**
 * lfx_client_kill:
 * @self: an #LfxClient
 * @other: the client that was killed
 *
 * Sends a kill packet.  The host applies it when the shot reaches
 * the other client's position.
 *
 * Returns: %TRUE when the score changed
 */
gboolean
lfx_client_kill(
	LfxClient *self,
	LfxClient *other
);

/**
 * lfx_client_capture_flag:
 * @self: an #LfxClient
 *
 * Sends a capture packet.  The host scores it when this client holds
 * the flag and stands at the capture point.  A deathmatch map rejects it.
 *
 * Returns: %TRUE when the score changed
 */
gboolean
lfx_client_capture_flag(LfxClient *self);

/**
 * lfx_client_set_position:
 * @self: an #LfxClient
 * @x: world X
 * @y: world Y
 * @z: world Z
 *
 * Sends a position packet.  The host stores it and uses it for the
 * next shot and flag check.
 */
void
lfx_client_set_position(
	LfxClient *self,
	gfloat     x,
	gfloat     y,
	gfloat     z
);

/**
 * lfx_client_get_position:
 * @self: an #LfxClient
 * @x: (out) (optional): world X
 * @y: (out) (optional): world Y
 * @z: (out) (optional): world Z
 */
void
lfx_client_get_position(
	LfxClient *self,
	gfloat    *x,
	gfloat    *y,
	gfloat    *z
);

/**
 * lfx_server_get_session:
 * @self: an #LfxServer
 *
 * Returns: (transfer none) (nullable): the hosted map session
 */
LfxSession *
lfx_server_get_session(LfxServer *self);

/**
 * lfx_server_get_local:
 * @self: an #LfxServer
 *
 * Returns: (transfer none) (nullable): the first joined client, the
 *   one the menu hosts as the local player
 */
LfxClient *
lfx_server_get_local(LfxServer *self);

G_END_DECLS

#endif /* LFX_NET_H */
