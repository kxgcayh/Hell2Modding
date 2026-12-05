#!/bin/sh
set -eu

usage()
{
	printf 'Usage: %s [--debug] [--set-steam-launch-option]\n' "$0"
}

build=Release
set_steam=false
for arg do
	case $arg in
		--debug) build=Debug ;;
		--set-steam-launch-option) set_steam=true ;;
		--help|-h) usage; exit 0 ;;
		*) usage >&2; exit 64 ;;
	esac
done

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
repo=$(CDPATH='' cd -- "$here/../.." && pwd -P)
install_dir="$HOME/Library/Application Support/Hell2Modding"
preset="macos-arm64-$build"
dylib="$repo/out/build/$preset/libhell2modding.dylib"
if [ ! -r "$dylib" ]; then
	printf 'Missing build: %s\nBuild it from Hell2Modding with:\n  cmake --preset %s\n  cmake --build out/build/%s\n' "$dylib" "$preset" "$preset" >&2
	exit 1
fi
case $(/usr/bin/file -bL -- "$dylib") in
	*'Mach-O 64-bit dynamically linked shared library arm64'*) ;;
	*) printf 'Expected an arm64 loader dylib: %s\n' "$dylib" >&2; exit 1 ;;
esac

/bin/mkdir -p -- "$install_dir/ReturnOfModding"
stage=$(/usr/bin/mktemp -d "$install_dir/.install.XXXXXX")
trap '/bin/rm -f "$stage/libhell2modding.dylib" "$stage/hell2modding-launch.sh"; /bin/rmdir "$stage"' EXIT
trap 'exit 1' HUP INT TERM
/usr/bin/install -m 644 "$dylib" "$stage/libhell2modding.dylib"
/usr/bin/install -m 755 "$here/hell2modding-launch.sh" "$stage/hell2modding-launch.sh"
/bin/mv -f "$stage/libhell2modding.dylib" "$install_dir/libhell2modding.dylib"
/bin/mv -f "$stage/hell2modding-launch.sh" "$install_dir/hell2modding-launch.sh"

quoted=$(printf '%s' "$install_dir/hell2modding-launch.sh" | /usr/bin/sed 's/["\\$`]/\\&/g')
printf 'Installed %s to %s\n' "$build" "$install_dir"
printf 'Paste this into Steam > Hades II > Properties > General > Launch Options\n"%s" %%command%%\n' "$quoted"
if [ "$set_steam" = true ]; then
	python3 "$here/steam_launch_options.py" set "$install_dir"
fi
