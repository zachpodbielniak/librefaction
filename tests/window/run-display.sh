#!/usr/bin/env bash
#
# run-display.sh - run one windowed check on a display that presents frames
#
# Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
#
# A window only advances when a compositor presents its frames.  This
# wrapper keeps that compositor private so a smoke never attaches to the
# session's WAYLAND_DISPLAY or DISPLAY.
#
#   tests/window/run-display.sh MODE COMMAND [ARGS...]
#
# MODE:
#   host      the session display (only when you want to watch it)
#   headless  private mutter --headless on a private D-Bus session bus
#   xvfb      xvfb-run (X11, software GL)
#   auto      headless when mutter and dbus-run-session exist; else xvfb;
#             else host, with a warning
#
# The command's status is the script's status.  Mutter's log is
# ./mutter.log.  The command's output is this script's stdout and stderr.
#
# Fedora packages for headless: mutter dbus-daemon

set -euo pipefail

# the virtual monitor (and Xvfb screen) size
WINDOW_SIZE="${WINDOW_SIZE:-1280x800}"

SELF="$(readlink -f "${BASH_SOURCE[0]}")"

usage () {
	echo 'run-display.sh - run one windowed check on a display that presents frames'
	echo ''
	echo 'run-display.sh MODE COMMAND [ARGS...]'
	echo 'run-display.sh --pick'
	echo '  MODE: auto, host, headless (private mutter), xvfb (xvfb-run)'
	echo '  --pick: print the mode auto picks (headless, host or xvfb) and exit'
	echo ''
	echo 'Environment: WINDOW_SIZE (default 1280x800)'
	echo ''
	echo 'Examples:'
	echo '  tests/window/run-display.sh headless build/release/librefaction --frames 1'
	echo '  tests/window/run-display.sh auto timeout 60 build/release/librefaction --frames 3'
	echo '  WINDOW_SIZE=1920x1080 tests/window/run-display.sh xvfb build/release/librefaction'
	echo '  tests/window/run-display.sh --pick'
	echo ''
	echo 'Options: -h/--help this text, --license the license'
}

license () {
	echo 'run-display.sh is part of librefaction.'
	echo 'Copyright (C) 2026 Zach Podbielniak'
	echo 'License: GNU AGPL version 3 or later <https://www.gnu.org/licenses/agpl-3.0.html>'
	echo 'This is free software: you are free to change and redistribute it.'
	echo 'There is NO WARRANTY, to the extent permitted by law.'
}

# the mode auto stands for, on stdout; the reason on stderr
pick_mode () {
	if command -v mutter > /dev/null 2>&1 && command -v dbus-run-session > /dev/null 2>&1
	then
		echo 'headless'
		return 0
	fi
	echo 'run-display: mutter or dbus-run-session is not installed; no private compositor' >&2
	if command -v xvfb-run > /dev/null 2>&1
	then
		echo 'xvfb'
		return 0
	fi
	echo 'run-display: xvfb-run is not installed either; trying the session display' >&2
	echo 'host'
}

# inside the headless compositor: bind the command to its socket only
run_child () {
	if [[ $# -lt 4 ]]
	then
		echo 'run_child() requires 4 or more positional arguments'
		echo 'run_child <status-file> <output-fifo> <socket> <command> [args...]'
		exit 2
	fi

	local status_file="${1}"
	local output="${2}"
	local socket="${3}"
	local status
	shift 3

	exec > "${output}" 2>&1
	# the session display must not leak into the child
	unset DISPLAY
	unset WAYLAND_DISPLAY
	export WAYLAND_DISPLAY="${socket}"
	export XDG_SESSION_TYPE='wayland'

	"$@"
	status=$?
	echo "${status}" > "${status_file}"
	exit "${status}"
}

# a private headless mutter on a private session bus runs the command
run_headless () {
	local work
	local status
	local relay
	local socket_name

	work="$(mktemp -d)" || return 1
	mkfifo "${work}/output" || {
		rm -rf "${work}"
		return 1
	}
	socket_name="librefaction-window-$$"
	echo "run-display: wayland ${socket_name}" >&2

	# the command's output is relayed live; mutter's goes to a log
	cat "${work}/output" &
	relay=$!
	dbus-run-session -- mutter --headless --wayland --no-x11 \
		--virtual-monitor "${WINDOW_SIZE}" \
		--wayland-display "${socket_name}" \
		-- "${SELF}" --child "${work}/status" "${work}/output" "${socket_name}" "$@" \
		> mutter.log 2>&1 || true
	# a compositor that died before the child leaves the relay waiting
	if [[ ! -s "${work}/status" ]]
	then
		timeout 2 tee "${work}/output" < /dev/null > /dev/null || true
	fi
	wait "${relay}" || true

	if [[ -s "${work}/status" ]]
	then
		status="$(< "${work}/status")"
	else
		echo 'run-display: the headless compositor did not run the command; mutter.log:' >&2
		tail -n 20 mutter.log >&2 || true
		status=1
	fi
	rm -rf "${work}"
	return "${status}"
}

main () {
	if [[ $# -ge 1 && ( "${1}" == '-h' || "${1}" == '--help' ) ]]
	then
		usage
		exit 0
	fi
	if [[ $# -ge 1 && "${1}" == '--license' ]]
	then
		license
		exit 0
	fi
	if [[ $# -ge 1 && "${1}" == '--pick' ]]
	then
		pick_mode 2> /dev/null
		exit 0
	fi
	if [[ $# -ge 1 && "${1}" == '--child' ]]
	then
		shift
		run_child "$@"
	fi
	if [[ $# -lt 2 ]]
	then
		usage >&2
		exit 2
	fi

	local mode="${1}"
	shift

	if [[ "${mode}" == 'auto' ]]
	then
		mode="$(pick_mode)"
	fi
	echo "run-display: ${mode} display" >&2
	case "${mode}" in
	host)
		"$@"
		;;
	headless)
		run_headless "$@"
		;;
	xvfb)
		env -u WAYLAND_DISPLAY -u DISPLAY XDG_SESSION_TYPE=x11 \
			xvfb-run -a -s "-screen 0 ${WINDOW_SIZE}x24" "$@"
		;;
	*)
		echo "run-display: unknown mode '${mode}' (auto, host, headless, xvfb)" >&2
		exit 2
		;;
	esac
}

main "$@"
