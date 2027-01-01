#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Exercise the real source sync with a disposable checkout and fake container CLI.
set -euo pipefail
unset CDPATH
tmp=$(mktemp -d)
trap 'rm -rf -- "${tmp:?}"' EXIT
mkdir -p "$tmp/tools" "$tmp/deps/libregnum/deps/graylib"
cp Makefile "$tmp/"
cp tools/librefaction-distrobox.sh "$tmp/tools/"
cd "$tmp"
git init -q
echo 'build/' > .gitignore
touch deps/libregnum/deps/graylib/Makefile 'source file'
git add .
export PATH="$tmp:$PATH"
cat > distrobox <<'EOF'
#!/bin/bash
set -eu
case $1 in
	list)
		if [[ -f build/created ]]
		then
			echo 'ID | games | running'
		fi ;;
	create)
		[[ $* == 'create --yes --name games --image registry.fedoraproject.org/fedora:45' ]]
		[[ ! -f build/created ]]
		touch build/created ;;
	enter)
		[[ $2 == games && $4 == env && $5 == -i ]]
		[[ ${*: -5:4} == '--jobs 3 --install --' && ${!#} == 'VALUE=a b' ]]
		[[ ! -f build/fail ]] || exit 7
		mkdir -p build/distrobox/games/build
		touch build/distrobox/games/build/object ;;
	*) exit 1 ;;
esac
EOF
chmod +x distrobox
make distrobox DISTROBOX_ARGS=--dry-run
[[ ! -d build ]]
if make distrobox BOX=../bad >/dev/null 2>&1
then
	exit 1
fi
build () {
	make distrobox JOBS=3 DISTROBOX_ARGS="--install -- 'VALUE=a b'"
}
build
tree=build/distrobox/games
[[ -f "$tree/source file" ]]
mv 'source file' 'new file'
build
[[ ! -e "$tree/source file" && -f "$tree/new file" && -f $tree/build/object ]]
touch build/fail
if build >build/failure.log 2>&1
then
	exit 1
fi
grep -q 'Error 7' build/failure.log
echo 'Distrobox wrapper tests passed'
