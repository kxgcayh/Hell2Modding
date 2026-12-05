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
HERE="$(cd "$(dirname "$0")" && pwd)"
DIR="${TMPDIR:-/tmp}/h2m_probe_steam"
mkdir -p -m 700 "$DIR"
STAMP="$(date +%Y%m%d-%H%M%S)"
{
	echo "wrapper pid=$$ at $STAMP"
	echo "cwd=$(pwd)"
	printf 'argv:'; for a in "$@"; do printf ' [%s]' "$a"; done; echo
} >"$DIR/wrapper-$STAMP.log"

export DYLD_INSERT_LIBRARIES="$HERE/probe.dylib"
export H2M_PROBE_LOG="$DIR/probe-$STAMP.log"
exec "$@"
