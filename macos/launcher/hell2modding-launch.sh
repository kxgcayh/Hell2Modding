#!/bin/sh
# Steam Launch Options: "<game folder>/hell2modding-launch.sh" %command%
# Install: put this script and libhell2modding.dylib next to Hades II.app.
# Mods default to ReturnOfModding/ next to this script, as on Windows.
# Without the dylib the game starts vanilla.

install_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
dylib="$install_dir/libhell2modding.dylib"

log_launch()
{
	if [ -n "$install_dir" ]; then
		log="$install_dir/launcher.log"
		if [ -f "$log" ]; then
			size=$(/usr/bin/wc -c 2>/dev/null < "$log") || size=0
			if [ "$size" -ge 65536 ] && ! /bin/mv -f "$log" "$log.1" 2>/dev/null; then
				printf '[Hell2Modding launcher] %s\n' "$1" >&2
				return
			fi
		fi
		if printf '%s %s %.512s\n' "$(/bin/date '+%Y-%m-%d %H:%M:%S %z')" "$$" "$1" 2>/dev/null >> "$log"; then
			return
		fi
	fi
	printf '[Hell2Modding launcher] %s\n' "$1" >&2
}

# SIP can remove DYLD_* before /bin/sh starts. Preserve Steam's non-DYLD handoff
# as well as any DYLD list that reaches this shell.
libraries=
append_libraries()
{
	remaining=$1
	while [ -n "$remaining" ]; do
		item=${remaining%%:*}
		case $remaining in
			*:*) remaining=${remaining#*:} ;;
			*) remaining= ;;
		esac
		[ -n "$item" ] && [ "$item" != "$dylib" ] || continue
		case ":$libraries:" in
			*":$item:"*) ;;
			*) libraries="${libraries:+$libraries:}$item" ;;
		esac
	done
}

append_libraries "${DYLD_INSERT_LIBRARIES:-}"
append_libraries "${STEAM_DYLD_INSERT_LIBRARIES:-}"

set_libraries()
{
	if [ -n "$libraries" ]; then
		export DYLD_INSERT_LIBRARIES="$libraries"
	else
		unset DYLD_INSERT_LIBRARIES
	fi
}

if [ "$#" -eq 0 ]; then
	log_launch "No Steam command received. Use the launcher with %command%."
	exit 64
fi

target=$1
shift
case $target in
	/*) ;;
	*/*|*.app) target="$PWD/$target" ;;
	*) if [ -f "./$target" ]; then target="$PWD/$target"; fi ;;
esac

run_vanilla()
{
	log_launch "Vanilla: $1"
	shift
	set_libraries
	exec "$target" "$@"
}

bundle_id=
case $target in
	*.app|*.app/)
		app=${target%/}
		info="$app/Contents/Info.plist"
		name=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$info" 2>/dev/null) || name=
		case $name in
			''|.|..|*/*)
				target="$app/Contents/MacOS/Hades II"
				if [ -f "$target" ] && [ -x "$target" ]; then
					run_vanilla "Unable to read the bundle executable from $info" "$@"
				fi
				log_launch "Vanilla via Launch Services: unable to resolve $app"
				unset DYLD_INSERT_LIBRARIES
				exec /usr/bin/open -a "$app" --args "$@"
				;;
		esac
		target="$app/Contents/MacOS/$name"
		bundle_id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$info" 2>/dev/null) || bundle_id=unknown
		if [ ! -f "$target" ] || [ ! -x "$target" ]; then
			log_launch "Vanilla via Launch Services: bundle executable is unavailable at $target"
			unset DYLD_INSERT_LIBRARIES
			exec /usr/bin/open -a "$app" --args "$@"
		fi
		;;
esac

if [ "${H2M_DISABLE:-}" = 1 ]; then
	run_vanilla "H2M_DISABLE=1" "$@"
fi

case "$bundle_id:${target##*/}" in
	':Hades II'|'com.supergiantgames.macos.hades2:Hades II') ;;
	*) run_vanilla "Unexpected game executable: $target" "$@" ;;
esac
case $(/usr/bin/file -bL -- "$target" 2>/dev/null) in
	*'Mach-O 64-bit executable arm64'*) ;;
	*) run_vanilla "Expected an arm64 game executable: $target" "$@" ;;
esac
if [ -z "$install_dir" ] || [ ! -r "$dylib" ]; then
	run_vanilla "Loader missing or unreadable: $dylib" "$@"
fi
case $(/usr/bin/file -bL -- "$dylib" 2>/dev/null) in
	*'Mach-O 64-bit dynamically linked shared library arm64'*) ;;
	*) run_vanilla "Expected an arm64 loader dylib: $dylib" "$@" ;;
esac
case $dylib in
	*:*) run_vanilla "The loader path contains a colon" "$@" ;;
esac

profile=
profile_argument=false
next_is_profile=false
for arg do
	if [ "$next_is_profile" = true ]; then
		profile=$arg
		next_is_profile=false
	fi
	# Match RoM's paths.cpp, which accepts any argument containing the name
	# (for example --rom_modding_root_folder).
	case $arg in
		*rom_modding_root_folder*)
			profile_argument=true
			next_is_profile=true
			;;
	esac
done
if [ "$profile_argument" = true ]; then
	if [ "$next_is_profile" = true ] || [ -z "$profile" ]; then
		run_vanilla "Missing path after rom_modding_root_folder" "$@"
	fi
	# RoM checks the environment first. Let the explicit Steam/profile argument win.
	unset rom_modding_root_folder
else
	profile=${rom_modding_root_folder:-$install_dir}
	export rom_modding_root_folder="$profile"
fi

# RoM can otherwise fall back to a directory next to the game on an unusable profile.
if ! /bin/mkdir -p -- "$profile/ReturnOfModding" 2>/dev/null || [ ! -w "$profile/ReturnOfModding" ]; then
	run_vanilla "Cannot write the mod root: $profile/ReturnOfModding" "$@"
fi

log_launch "Modded: $target"
libraries="${libraries:+$libraries:}$dylib"
set_libraries
# A SIP-protected intermediary would strip the injection environment.
exec "$target" "$@"
