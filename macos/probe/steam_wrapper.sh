#!/bin/sh
# Steam launch option (Properties > General > Launch Options):
#   "/full/path/to/macos/probe/steam_wrapper.sh" %command%
# Sets the probe variables right before exec'ing exactly what Steam passed,
# keeping its arguments and working directory. Do NOT keep steam_appid.txt
# next to the game for this test.
#
# Check afterwards: wrapper log proves Steam ran this script; probe log with
# the same pid proves the probe loaded into the game Steam started.
set -eu
[ "$#" -ge 1 ] || { echo "usage: $0 %command%" >&2; exit 64; }
HERE="$(cd "$(dirname "$0")" && pwd)"
DIR="${TMPDIR:-/tmp}/h2m_probe_steam"
mkdir -p -m 700 "$DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"
{
	echo "wrapper pid=$$ at $STAMP"
	echo "cwd=$(pwd)"
	printf 'argv:'; for a in "$@"; do printf ' [%s]' "$a"; done; echo
} >"$DIR/wrapper-$STAMP.log"
WLOG="$DIR/wrapper-$STAMP.log"

# Steam on macOS passes the .app bundle, not its executable: resolve it so
# dyld sees DYLD_INSERT_LIBRARIES on the real game binary.
TARGET="$1"
shift
if [ -d "$TARGET" ] && [ -f "$TARGET/Contents/Info.plist" ]; then
	if ! NAME="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$TARGET/Contents/Info.plist")" || [ -z "$NAME" ]; then
		echo "error: cannot read CFBundleExecutable from $TARGET" >>"$WLOG"; exit 1
	fi
	TARGET="$TARGET/Contents/MacOS/$NAME"
fi
if [ ! -f "$TARGET" ] || [ ! -x "$TARGET" ]; then
	echo "error: not an executable: $TARGET" >>"$WLOG"; exit 1
fi
echo "exec=$TARGET" >>"$WLOG"

export DYLD_INSERT_LIBRARIES="$HERE/probe.dylib"
export H2M_PROBE_LOG="$DIR/probe-$STAMP.log"
exec "$TARGET" "$@"
