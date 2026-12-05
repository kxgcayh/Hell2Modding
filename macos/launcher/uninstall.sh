#!/bin/sh
set -eu

delete_mods=false
case "${1:-}:$#" in
	:0) ;;
	--delete-mods:1) delete_mods=true ;;
	--help:1|-h:1) printf 'Usage: %s [--delete-mods]\n' "$0"; exit 0 ;;
	*) printf 'Usage: %s [--delete-mods]\n' "$0" >&2; exit 64 ;;
esac

here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
install_dir="$HOME/Library/Application Support/Hell2Modding"
if [ -d "$install_dir/steam-launch-backups" ]; then
	python3 "$here/steam_launch_options.py" restore "$install_dir"
fi

/bin/rm -f "$install_dir/libhell2modding.dylib" "$install_dir/hell2modding-launch.sh" \
	"$install_dir/launcher.log" "$install_dir/launcher.log.1"
if [ "$delete_mods" = true ] && [ -d "$install_dir/ReturnOfModding" ]; then
	printf 'Delete your mods and settings in %s/ReturnOfModding? [y/N] ' "$install_dir"
	IFS= read -r answer || answer=
	case $answer in
		y|Y|yes|YES) /bin/rm -rf -- "$install_dir/ReturnOfModding" ;;
	esac
fi
if [ -d "$install_dir/ReturnOfModding" ]; then
	printf 'Kept your mods and settings at %s/ReturnOfModding\n' "$install_dir"
fi
/bin/rmdir "$install_dir" 2>/dev/null || :
printf 'If you pasted the launch option by hand, remove it in Steam > Hades II > Properties > General > Launch Options.\n'
