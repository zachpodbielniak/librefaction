/*
 * lfx-net.c - librefaction's own listen-server protocol
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

#include <string.h>

#define LFX_NET_SLOTS (2)
#define LFX_NET_HIT (2.0f)

/*
 * One packet the host applies.  A client never writes the score
 * array.  Position, kill, and capture all go through this queue.
 */
typedef enum {
	LFX_PKT_POS = 1,
	LFX_PKT_KILL = 2,
	LFX_PKT_FLAG = 3
} LfxPacketKind;

typedef struct {
	LfxPacketKind kind;
	guint         slot;
	guint         other;
	gfloat        x;
	gfloat        y;
	gfloat        z;
} LfxPacket;

struct _LfxServer {
	GObject     parent_instance;
	LfxInstall *install;
	LfxLevel   *level;
	LfxSession *session;
	gchar      *map;
	gboolean    ctf;
	gint        score[LFX_NET_SLOTS];
	guint       n_clients;
	LfxClient  *local;
	GArray     *queue;
	gfloat      flag[3];
	gfloat      base[3];
	gboolean    flag_held[LFX_NET_SLOTS];
	gfloat      pos[LFX_NET_SLOTS][3];
	gboolean    pos_set[LFX_NET_SLOTS];
};

struct _LfxClient {
	GObject    parent_instance;
	LfxServer *server;
	gchar     *name;
	guint      slot;
	gfloat     x;
	gfloat     y;
	gfloat     z;
};

G_DEFINE_FINAL_TYPE(LfxServer, lfx_server, G_TYPE_OBJECT)
G_DEFINE_FINAL_TYPE(LfxClient, lfx_client, G_TYPE_OBJECT)

static void
lfx_server_dispose(GObject *object)
{
	LfxServer *self;

	self = LFX_SERVER(object);
	g_clear_object(&self->local);
	g_clear_object(&self->session);
	g_clear_object(&self->level);
	g_clear_object(&self->install);
	G_OBJECT_CLASS(lfx_server_parent_class)->dispose(object);
}

static void
lfx_server_finalize(GObject *object)
{
	LfxServer *self;

	self = LFX_SERVER(object);
	g_free(self->map);
	if (self->queue != NULL) {
		g_array_unref(self->queue);
	}
	G_OBJECT_CLASS(lfx_server_parent_class)->finalize(object);
}

static void
lfx_server_class_init(LfxServerClass *klass)
{
	G_OBJECT_CLASS(klass)->dispose = lfx_server_dispose;
	G_OBJECT_CLASS(klass)->finalize = lfx_server_finalize;
}

static void
lfx_server_init(LfxServer *self)
{
	self->install = NULL;
	self->level = NULL;
	self->session = NULL;
	self->map = NULL;
	self->ctf = FALSE;
	self->score[0] = 0;
	self->score[1] = 0;
	self->n_clients = 0;
	self->local = NULL;
	self->queue = g_array_new(FALSE, FALSE, sizeof(LfxPacket));
	self->flag[0] = 0.0f;
	self->flag[1] = 0.0f;
	self->flag[2] = 0.0f;
	self->base[0] = 0.0f;
	self->base[1] = 0.0f;
	self->base[2] = 0.0f;
	self->flag_held[0] = FALSE;
	self->flag_held[1] = FALSE;
	self->pos_set[0] = FALSE;
	self->pos_set[1] = FALSE;
}

static void
lfx_client_dispose(GObject *object)
{
	LfxClient *self;

	self = LFX_CLIENT(object);
	g_clear_object(&self->server);
	G_OBJECT_CLASS(lfx_client_parent_class)->dispose(object);
}

static void
lfx_client_finalize(GObject *object)
{
	LfxClient *self;

	self = LFX_CLIENT(object);
	g_free(self->name);
	G_OBJECT_CLASS(lfx_client_parent_class)->finalize(object);
}

static void
lfx_client_class_init(LfxClientClass *klass)
{
	G_OBJECT_CLASS(klass)->dispose = lfx_client_dispose;
	G_OBJECT_CLASS(klass)->finalize = lfx_client_finalize;
}

static void
lfx_client_init(LfxClient *self)
{
	self->server = NULL;
	self->name = NULL;
	self->slot = 0;
	self->x = 0.0f;
	self->y = 0.0f;
	self->z = 0.0f;
}

LfxServer *
lfx_server_new(LfxInstall *install)
{
	LfxServer *self;

	g_return_val_if_fail(LFX_IS_INSTALL(install), NULL);
	self = g_object_new(LFX_TYPE_SERVER, NULL);
	self->install = g_object_ref(install);
	return self;
}

static gboolean
near_point(
	gfloat x,
	gfloat y,
	gfloat z,
	const gfloat point[3],
	gfloat reach
){
	gfloat dx;
	gfloat dy;
	gfloat dz;

	dx = x - point[0];
	dy = y - point[1];
	dz = z - point[2];
	return dx * dx + dy * dy + dz * dz <= reach * reach;
}

static void
enqueue(
	LfxServer    *server,
	LfxPacketKind kind,
	guint         slot,
	guint         other,
	gfloat        x,
	gfloat        y,
	gfloat        z
){
	LfxPacket packet;

	memset(&packet, 0, sizeof(packet));
	packet.kind = kind;
	packet.slot = slot;
	packet.other = other;
	packet.x = x;
	packet.y = y;
	packet.z = z;
	g_array_append_val(server->queue, packet);
}

/*
 * Apply one queued packet against the hosted map.  A kill scores only
 * when the shot position is within reach of the other client.  A
 * capture scores only when this client already holds the flag and
 * stands at the base.
 */
static gboolean
apply_packet(
	LfxServer *server,
	LfxPacket *packet
){
	if (packet->slot >= LFX_NET_SLOTS) {
		return FALSE;
	}
	if (packet->kind == LFX_PKT_POS) {
		if (packet->slot >= LFX_NET_SLOTS) {
			return FALSE;
		}
		server->pos[packet->slot][0] = packet->x;
		server->pos[packet->slot][1] = packet->y;
		server->pos[packet->slot][2] = packet->z;
		server->pos_set[packet->slot] = TRUE;
		return TRUE;
	}
	if (packet->kind == LFX_PKT_KILL) {
		gfloat dx;
		gfloat dy;
		gfloat dz;

		/*
		 * The host scores from the positions it stored.  A packet
		 * that names a slot outside hit range does not change the
		 * score, even if the client already checked.
		 */
		if (packet->other >= LFX_NET_SLOTS || packet->other == packet->slot) {
			return FALSE;
		}
		if (!server->pos_set[packet->slot] || !server->pos_set[packet->other]) {
			return FALSE;
		}
		dx = server->pos[packet->slot][0] - server->pos[packet->other][0];
		dy = server->pos[packet->slot][1] - server->pos[packet->other][1];
		dz = server->pos[packet->slot][2] - server->pos[packet->other][2];
		if (dx * dx + dy * dy + dz * dz > LFX_NET_HIT * LFX_NET_HIT) {
			return FALSE;
		}
		server->score[packet->slot]++;
		return TRUE;
	}
	if (packet->kind == LFX_PKT_FLAG) {
		if (!server->ctf) {
			return FALSE;
		}
		if (!server->flag_held[packet->slot]) {
			if (near_point(packet->x, packet->y, packet->z, server->flag, 3.0f)) {
				server->flag_held[packet->slot] = TRUE;
			}
			return FALSE;
		}
		if (!near_point(packet->x, packet->y, packet->z, server->base, 3.0f)) {
			return FALSE;
		}
		server->flag_held[packet->slot] = FALSE;
		server->score[packet->slot]++;
		return TRUE;
	}
	return FALSE;
}

static gboolean
flush_queue(LfxServer *server)
{
	guint i;
	gboolean scored;

	scored = FALSE;
	for (i = 0; i < server->queue->len; i++) {
		if (apply_packet(server, &g_array_index(server->queue, LfxPacket, i))) {
			scored = TRUE;
		}
	}
	g_array_set_size(server->queue, 0);
	return scored;
}

gboolean
lfx_server_host(
	LfxServer   *self,
	const gchar *map_name,
	GError     **error
){
	g_autoptr(LfxLevel) level = NULL;
	g_autoptr(LfxSession) session = NULL;

	g_return_val_if_fail(LFX_IS_SERVER(self), FALSE);
	g_return_val_if_fail(map_name != NULL, FALSE);
	level = lfx_level_load_named(self->install, map_name, error);
	if (level == NULL) {
		return FALSE;
	}
	if (lfx_level_get_n_triangles(level) == 0) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_INVALID_DATA, "hosted map has no geometry");
		return FALSE;
	}
	session = lfx_session_new(level);
	if (!lfx_session_prepare(session, error)) {
		return FALSE;
	}
	g_set_object(&self->level, level);
	g_set_object(&self->session, session);
	g_free(self->map);
	self->map = g_strdup(lfx_level_get_file_name(level));
	self->ctf = g_str_has_prefix(self->map, "ctf");
	self->score[0] = 0;
	self->score[1] = 0;
	self->flag_held[0] = FALSE;
	self->flag_held[1] = FALSE;
	lfx_session_get_feet(session, &self->base[0], &self->base[1], &self->base[2]);
	self->flag[0] = self->base[0];
	self->flag[1] = self->base[1];
	self->flag[2] = self->base[2] + 8.0f;
	g_array_set_size(self->queue, 0);
	return TRUE;
}

const gchar *
lfx_server_get_map(LfxServer *self)
{
	g_return_val_if_fail(LFX_IS_SERVER(self), NULL);
	return self->map;
}

gint
lfx_server_get_score(
	LfxServer *self,
	guint      slot
){
	g_return_val_if_fail(LFX_IS_SERVER(self), 0);
	g_return_val_if_fail(slot < LFX_NET_SLOTS, 0);
	return self->score[slot];
}

LfxClient *
lfx_client_join(
	LfxServer   *server,
	const gchar *name,
	GError     **error
){
	LfxClient *client;

	g_return_val_if_fail(LFX_IS_SERVER(server), NULL);
	g_return_val_if_fail(name != NULL, NULL);
	if (server->map == NULL) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_FAILED, "server is not hosting a map");
		return NULL;
	}
	if (server->n_clients >= LFX_NET_SLOTS) {
		g_set_error(error, LFX_ERROR, LFX_ERROR_FAILED, "server is full");
		return NULL;
	}
	client = g_object_new(LFX_TYPE_CLIENT, NULL);
	client->server = g_object_ref(server);
	client->name = g_strdup(name);
	client->slot = server->n_clients;
	lfx_session_get_feet(server->session, &client->x, &client->y, &client->z);
	/*
	 * Spawn slots far enough apart that a shot from the join
	 * position misses.  A kill has to move into LFX_NET_HIT first.
	 */
	client->z += (gfloat)client->slot * 6.0f;
	enqueue(server, LFX_PKT_POS, client->slot, 0, client->x, client->y, client->z);
	flush_queue(server);
	if (server->n_clients == 0) {
		g_set_object(&server->local, client);
	}
	server->n_clients++;
	return client;
}

LfxClient *
lfx_server_get_local(LfxServer *self)
{
	g_return_val_if_fail(LFX_IS_SERVER(self), NULL);
	return self->local;
}

void
lfx_client_set_position(
	LfxClient *self,
	gfloat     x,
	gfloat     y,
	gfloat     z
){
	g_return_if_fail(LFX_IS_CLIENT(self));
	self->x = x;
	self->y = y;
	self->z = z;
	enqueue(self->server, LFX_PKT_POS, self->slot, 0, x, y, z);
	flush_queue(self->server);
}

void
lfx_client_get_position(
	LfxClient *self,
	gfloat    *x,
	gfloat    *y,
	gfloat    *z
){
	g_return_if_fail(LFX_IS_CLIENT(self));
	if (x != NULL) {
		*x = self->x;
	}
	if (y != NULL) {
		*y = self->y;
	}
	if (z != NULL) {
		*z = self->z;
	}
}

LfxSession *
lfx_server_get_session(LfxServer *self)
{
	g_return_val_if_fail(LFX_IS_SERVER(self), NULL);
	return self->session;
}

gboolean
lfx_client_kill(
	LfxClient *self,
	LfxClient *other
){
	gfloat dx;
	gfloat dy;
	gfloat dz;
	gint before;

	g_return_val_if_fail(LFX_IS_CLIENT(self), FALSE);
	g_return_val_if_fail(LFX_IS_CLIENT(other), FALSE);
	if (self->server != other->server || self->slot == other->slot) {
		return FALSE;
	}
	dx = self->x - other->x;
	dy = self->y - other->y;
	dz = self->z - other->z;
	if (dx * dx + dy * dy + dz * dz > LFX_NET_HIT * LFX_NET_HIT) {
		return FALSE;
	}
	before = self->server->score[self->slot];
	enqueue(self->server, LFX_PKT_KILL, self->slot, other->slot, other->x, other->y, other->z);
	flush_queue(self->server);
	return self->server->score[self->slot] > before;
}

gboolean
lfx_client_capture_flag(LfxClient *self)
{
	gint before;

	g_return_val_if_fail(LFX_IS_CLIENT(self), FALSE);
	if (!self->server->ctf) {
		return FALSE;
	}
	before = self->server->score[self->slot];
	enqueue(self->server, LFX_PKT_FLAG, self->slot, 0, self->x, self->y, self->z);
	flush_queue(self->server);
	return self->server->score[self->slot] > before;
}
