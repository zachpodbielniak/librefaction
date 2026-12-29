/*
 * lfx-error.c - librefaction error domain and version query
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#include "librefaction.h"

G_DEFINE_QUARK(lfx-error-quark, lfx_error)

const gchar *
lfx_get_version(void)
{
	return LFX_VERSION_STRING;
}
