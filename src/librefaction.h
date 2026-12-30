/*
 * librefaction.h - umbrella header for librefaction
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Include only this header from outside the library:
 *   #include <librefaction.h>
 */

#ifndef LIBREFACTION_H
#define LIBREFACTION_H

#define LIBREFACTION_INSIDE

#include "lfx-version.h"
#include "lfx-error.h"
#include "lfx-enums.h"
#include "install/lfx-install.h"
#include "install/lfx-install-locator.h"
#include "formats/lfx-vpp.h"
#include "formats/lfx-image.h"
#include "formats/lfx-level.h"
#include "formats/lfx-campaign.h"
#include "play/lfx-session.h"
#include "play/lfx-net.h"
#include "play/lfx-shell.h"

#undef LIBREFACTION_INSIDE

#endif /* LIBREFACTION_H */
