/*
 * lfx-enums.h - librefaction enumerations
 *
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#if !defined(LIBREFACTION_INSIDE) && !defined(LIBREFACTION_COMPILATION)
#error "Only <librefaction.h> can be included directly."
#endif

#ifndef LFX_ENUMS_H
#define LFX_ENUMS_H

#include <glib-object.h>

G_BEGIN_DECLS

/**
 * LfxInstallSource:
 * @LFX_INSTALL_SOURCE_ENV: path named by `LIBREFACTION_GAME`
 * @LFX_INSTALL_SOURCE_CLI: path named by `--game`
 * @LFX_INSTALL_SOURCE_STEAM: a native Steam library
 * @LFX_INSTALL_SOURCE_STEAM_FLATPAK: the Flatpak Steam library
 * @LFX_INSTALL_SOURCE_LUTRIS: a Lutris Wine prefix
 * @LFX_INSTALL_SOURCE_HEROIC: a Heroic GOG or Epic install
 * @LFX_INSTALL_SOURCE_WELL_KNOWN: a conventional directory under the
 *   home directory
 *
 * Where an installation candidate came from.  Resolution tries them in
 * this order.
 */
typedef enum {
	LFX_INSTALL_SOURCE_ENV = 0,
	LFX_INSTALL_SOURCE_CLI,
	LFX_INSTALL_SOURCE_STEAM,
	LFX_INSTALL_SOURCE_STEAM_FLATPAK,
	LFX_INSTALL_SOURCE_LUTRIS,
	LFX_INSTALL_SOURCE_HEROIC,
	LFX_INSTALL_SOURCE_WELL_KNOWN
} LfxInstallSource;

/**
 * LfxMove:
 * @LFX_MOVE_NONE: no horizontal input
 * @LFX_MOVE_FORWARD: along the look direction (W)
 * @LFX_MOVE_BACK: opposite the look direction (S)
 * @LFX_MOVE_RIGHT: to the look's right (D)
 * @LFX_MOVE_LEFT: to the look's left (A)
 * @LFX_MOVE_SPRINT: run while held (Shift)
 * @LFX_MOVE_JUMP: a jump impulse (Space)
 * @LFX_MOVE_RELOAD: reload the rifle (R)
 *
 * One horizontal step for #lfx_session_move.  Combinations are a
 * bitwise or.  Sprint and jump are separate flags.  Jump starts an
 * upward velocity.  Gravity brings the capsule back down.
 */
typedef enum {
	LFX_MOVE_NONE = 0,
	LFX_MOVE_FORWARD = 1 << 0,
	LFX_MOVE_BACK = 1 << 1,
	LFX_MOVE_RIGHT = 1 << 2,
	LFX_MOVE_LEFT = 1 << 3,
	LFX_MOVE_SPRINT = 1 << 4,
	LFX_MOVE_JUMP = 1 << 5,
	LFX_MOVE_RELOAD = 1 << 6
} LfxMove;

/**
 * LfxDifficulty:
 * @LFX_DIFFICULTY_EASY: incoming hits at half
 * @LFX_DIFFICULTY_MEDIUM: incoming hits as stored
 * @LFX_DIFFICULTY_HARD: incoming hits at one and a half
 *
 * The page New Game opens before L1S1.  Medium is the default row.
 */
typedef enum {
	LFX_DIFFICULTY_EASY = 0,
	LFX_DIFFICULTY_MEDIUM = 1,
	LFX_DIFFICULTY_HARD = 2
} LfxDifficulty;

GType
lfx_install_source_get_type(void);

#define LFX_TYPE_INSTALL_SOURCE (lfx_install_source_get_type())

G_END_DECLS

#endif /* LFX_ENUMS_H */
