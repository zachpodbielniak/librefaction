/*
 * lfx-error.h - librefaction error domain
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_ERROR_H
#define LFX_ERROR_H

#include <glib-object.h>

G_BEGIN_DECLS

/**
 * LFX_ERROR:
 *
 * Error domain for librefaction.  Errors in this domain carry an
 * #LfxError code.
 */
#define LFX_ERROR (lfx_error_quark())

/**
 * LfxError:
 * @LFX_ERROR_FAILED: generic failure
 * @LFX_ERROR_NOT_FOUND: a file, record or level does not exist
 * @LFX_ERROR_INVALID_DATA: input data is malformed or truncated
 * @LFX_ERROR_IO: reading a file failed
 * @LFX_ERROR_INSTALL_NOT_FOUND: no game installation was found
 * @LFX_ERROR_INSTALL_INCOMPLETE: an installation lacks the packs the
 *   reader needs
 * @LFX_ERROR_UNSUPPORTED: the file variant is not one this build reads
 *
 * Error codes for the %LFX_ERROR domain.
 */
typedef enum {
	LFX_ERROR_FAILED,
	LFX_ERROR_NOT_FOUND,
	LFX_ERROR_INVALID_DATA,
	LFX_ERROR_IO,
	LFX_ERROR_INSTALL_NOT_FOUND,
	LFX_ERROR_INSTALL_INCOMPLETE,
	LFX_ERROR_UNSUPPORTED
} LfxError;

GQuark
lfx_error_quark(void);

G_END_DECLS

#endif /* LFX_ERROR_H */
