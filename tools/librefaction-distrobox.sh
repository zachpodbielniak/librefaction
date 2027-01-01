#!/bin/bash
# Adapted from librecraft-distrobox.sh, Copyright (C) 2026 Zach Podbielniak
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail
unset CDPATH

box=games
image=registry.fedoraproject.org/fedora:45
jobs=
inside=0
dry_run=0
force_packages=0
install=0

usage () {
	cat <<'EOF'
Usage: tools/librefaction-distrobox.sh [OPTIONS] [-- MAKE_ARGS...]
Build librefaction in an isolated source copy under build/distrobox/BOX.
  --box NAME        Reuse or create this box (default: games)
  --image IMAGE     New boxes only (default: registry.fedoraproject.org/fedora:45)
  --jobs N          Parallel make jobs (default: nproc inside the box)
  --force-packages  Repeat dependency installation inside the box
  --install         Also install into the box's /usr
  --dry-run         Print the plan without creating or updating anything
  -h, --help        Show this help
  --license         Show the license
Prints build progress and a launch command. Failures exit nonzero.

Examples:
  make distrobox
  make distrobox BOX=dev JOBS=4 DISTROBOX_ARGS="--install -- AI=1"
  tools/librefaction-distrobox.sh --box games --dry-run -- DEBUG=1
EOF
}

die () {
	echo "librefaction-distrobox: $*" >&2
	exit 1
}

# Keep gitlinks out of rsync's file list: each initialized repository has
# its own ignore rules. A git failure must abort before pruning old files.
list_repo () {
	local dir=$1 prefix=$2 entry path

	git -C "$dir" ls-files -sz | while IFS= read -r -d '' entry
	do
		path=${entry#*$'\t'}
		if [[ $entry == '160000 '* ]]
		then
			if [[ -e $dir/$path/.git ]]
			then
				list_repo "$dir/$path" "$prefix$path/"
			fi
		elif [[ -f $dir/$path || -L $dir/$path ]]
		then
			printf '%s\0' "$prefix$path"
		fi
	done
	git -C "$dir" ls-files -z --others --exclude-standard | while IFS= read -r -d '' path
	do
		if [[ -f $dir/$path || -L $dir/$path ]]
		then
			printf '%s\0' "$prefix$path"
		fi
	done
}

# Only remove previous inputs. Generated objects belong to the box's make.
sync_sources () {
	local old=$tree.sources new=$tree.sources.new path

	list_repo "$root" '' | LC_ALL=C sort -zu > "$new"
	rsync -lp --checksum --from0 --files-from="$new" "$root/" "$tree/"
	if [[ -f $old ]]
	then
		LC_ALL=C comm -z -23 "$old" "$new" | while IFS= read -r -d '' path
		do
			[[ $path != /* && /$path/ != */../* ]] || die "invalid source path: $path"
			rm -f -- "$tree/$path"
		done
	fi
	mv -f -- "$new" "$old"
}

run_host () {
	local listing tool create=0
	local -a args=(--inside --box "$box")

	listing=$(distrobox list --no-color) || die "cannot list distroboxes"
	if awk -F'|' -v name="$box" '{gsub(/^[ \t]+|[ \t]+$/, "", $2); if ($2 == name) found=1} END {exit !found}' <<< "$listing"
	then
		echo "box:   $box (reuse)"
	else
		echo "box:   $box (create from $image)"
		create=1
	fi
	echo "tree:  $tree"
	echo "make:  -j${jobs:-auto} all PREFIX=/usr $*"
	[[ $install == 0 ]] || echo "install: $box:/usr"
	[[ $force_packages == 0 ]] || echo "packages: force installation"
	[[ $dry_run == 0 ]] || return 0
	for tool in git rsync flock
	do
		command -v "$tool" >/dev/null || die "$tool is required"
	done
	[[ -f $root/deps/libregnum/deps/graylib/Makefile ]] ||
		die "missing submodules: git submodule update --init --recursive"
	mkdir -p -- "$tree"
	# Close fd 9 for container processes so a running box never retains it.
	exec 9>"$tree.lock"
	flock -n 9 || die "another build in $box is running"
	if [[ $create == 1 ]]
	then
		distrobox create --yes --name "$box" --image "$image" 9>&-
	fi
	sync_sources
	[[ -z $jobs ]] || args+=(--jobs "$jobs")
	[[ $install == 0 ]] || args+=(--install)
	[[ $force_packages == 0 ]] || args+=(--force-packages)
	distrobox enter "$box" 9>&- -- env -i HOME="$HOME" USER="${USER:-$(id -un)}" \
		LOGNAME="${LOGNAME:-$(id -un)}" TERM="${TERM:-xterm}" LANG=C.UTF-8 \
		PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
		bash "$tree/tools/librefaction-distrobox.sh" "${args[@]}" -- "$@"
	if [[ $install == 1 ]]
	then
		echo "distrobox enter $box -- librefaction"
	else
		printf 'distrobox enter %s -- %q\n' "$box" "$tree/$(<"$tree/build/.player")"
	fi
}

# Store the stamp inside the container: a replacement box with the same
# name needs packages even when its shared source tree is still present.
install_packages () {
	local mark=/var/lib/librefaction-distrobox-packages want
	want=$(sha256sum < "${BASH_SOURCE[0]}")
	if [[ $force_packages == 0 && -f $mark && $(<"$mark") == "$want" ]]
	then
		return
	fi
	if command -v dnf >/dev/null
	then
		sudo dnf install -y gcc make pkgconf-pkg-config git tar findutils glib2-devel json-glib-devel \
			libdex-devel libyaml-devel libarchive-devel zlib-ng-compat-devel openssl-devel \
			libpq-devel sqlite-devel readline-devel libsoup3-devel fribidi-devel luajit-devel \
			libffi-devel gobject-introspection-devel mesa-libGL-devel mesa-libEGL-devel \
			libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel \
			wayland-devel wayland-protocols-devel harfbuzz-devel libxkbcommon-devel \
			alsa-lib-devel pulseaudio-libs openxr-devel glib-networking libxml2-devel \
			gstreamer1-devel gstreamer1-plugins-base-devel cairo-devel google-noto-sans-vf-fonts \
			libavformat-free-devel libavcodec-free-devel libavutil-free-devel libswscale-free-devel libswresample-free-devel
	elif command -v apt-get >/dev/null
	then
		sudo apt-get update
		sudo apt-get install -y build-essential pkg-config git libglib2.0-dev libdex-dev \
			libjson-glib-dev libyaml-dev libarchive-dev zlib1g-dev libssl-dev libpq-dev \
			libsqlite3-dev libreadline-dev libsoup-3.0-dev libfribidi-dev libluajit-5.1-dev \
			libffi-dev gobject-introspection libgirepository-2.0-dev libgl-dev libegl-dev \
			libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libwayland-dev \
			wayland-protocols libharfbuzz-dev libxkbcommon-dev libasound2-dev libpulse0 \
			glib-networking libxml2-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
			libcairo2-dev fonts-dejavu-core libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev
	elif command -v pacman >/dev/null
	then
		sudo pacman -Syu --needed --noconfirm base-devel pkgconf git glib2 libdex json-glib \
			libyaml libarchive zlib openssl postgresql-libs sqlite readline libsoup3 fribidi \
			luajit libffi gobject-introspection mesa libx11 libxrandr libxinerama libxcursor \
			libxi wayland wayland-protocols harfbuzz libxkbcommon alsa-lib libpulse \
			glib-networking libxml2 gstreamer gst-plugins-base-libs cairo ttf-dejavu ffmpeg
	else
		die "expected a Fedora, Debian or Arch box"
	fi
	echo "$want" | sudo tee "$mark" >/dev/null
}

run_inside () {
	[[ -f /run/.containerenv || -f /.dockerenv ]] || die "--inside requires a container"
	cd -- "$root"
	install_packages
	export LFX_IN_DISTROBOX=1
	make -j"${jobs:-$(nproc)}" distrobox-build PREFIX=/usr "$@"
	if [[ $install == 1 ]]
	then
		# Stage as the user. Include the engine runtime so the installed
		# player still starts after the host cleans its build directory.
		stage=$(mktemp -d "$root/build/stage.XXXXXXXX")
		trap 'rm -rf -- "${stage:?}"' EXIT
		make "$@" PREFIX=/usr DESTDIR="$stage" distrobox-install
		tar -C "$stage" -cf - usr | sudo tar -C / -xf - --keep-directory-symlink --no-same-owner --no-overwrite-dir
		sudo ldconfig
	fi
}

while (($#))
do
	case $1 in
		-h|--help) usage; exit 0 ;;
		--license) echo 'AGPL-3.0-or-later; see LICENSE. No warranty.'; exit 0 ;;
		--box) box=${2:?--box needs a name}; shift ;;
		--image) image=${2:?--image needs an image}; shift ;;
		--jobs) jobs=${2:?--jobs needs a number}; shift ;;
		--install) install=1 ;;
		--force-packages) force_packages=1 ;;
		--dry-run) dry_run=1 ;;
		--inside) inside=1 ;;
		--) shift; break ;;
		*) die "unknown option: $1" ;;
	esac
	shift
done
[[ $box =~ ^[A-Za-z0-9][A-Za-z0-9_.-]*$ ]] || die "invalid box name: $box"
[[ -z $jobs || $jobs =~ ^[1-9][0-9]*$ ]] || die "--jobs requires a positive integer"
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
tree=$root/build/distrobox/$box
if [[ $inside == 1 ]]
then
	run_inside "$@"
else
	run_host "$@"
fi
