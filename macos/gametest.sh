#!/bin/sh
# Launch Hades II with libhell2modding.dylib injected, keep it running for N seconds, then close it.
#
# Usage: macos/gametest.sh <name> <seconds> [VAR=value ...]
#   e.g. macos/gametest.sh hooks 45 H2M_GAMETEST=1
#   e.g. H2M_FIXTURE="$PWD/macos/mod-fixture" macos/gametest.sh lua1 60
#
# - Kills any running game instance first and waits until it has exited.
# - Steam must be running. A temporary steam_appid.txt in the run dir avoids a Steam relaunch.
# - The mod root goes to the run dir (rom_modding_root_folder), never the game folder.
# - Don't load modded saves (their map content doesn't exist yet; the game crashes).
# Env: DYLIB (default: Debug build), H2M_RUN_ROOT (default: $TMPDIR/h2m-gametest),
#      H2M_FIXTURE (optional directory of plugins to stage under the run root)
#      H2M_MODROOT (optional ReturnOfModding tree with plugins/ and plugins_data/, as r2modman lays out
#                   Thunderstore packages; copied under the run root)

set -u
NAME="${1:?usage: $0 <name> <seconds> [VAR=value ...]}"
SECS="${2:?usage: $0 <name> <seconds> [VAR=value ...]}"
shift 2

HERE="$(cd "$(dirname "$0")/.." && pwd)"
EXE="${HADES2_APP:?Set HADES2_APP to the path of Hades II.app}/Contents/MacOS/Hades II"
DYLIB="${DYLIB:-$HERE/out/build/macos-arm64-Debug/libhell2modding.dylib}"
RUN="${H2M_RUN_ROOT:-${TMPDIR:-/tmp}/h2m-gametest}/$NAME"
PATTERN="Hades II.app/Contents/MacOS/Hades II"

kill_game() {
	pkill -TERM -f "$PATTERN" 2>/dev/null
	n=0
	while pgrep -f "$PATTERN" >/dev/null && [ "$n" -lt 10 ]; do sleep 1; n=$((n + 1)); done
	pkill -KILL -f "$PATTERN" 2>/dev/null
	while pgrep -f "$PATTERN" >/dev/null; do sleep 1; done
}

[ -f "$DYLIB" ] || { echo "missing $DYLIB (build first)" >&2; exit 3; }
FIXTURE=${H2M_FIXTURE:-}
if [ -n "$FIXTURE" ]; then
	FIXTURE="$(cd "$FIXTURE" && pwd)" || exit 3
fi
MODROOT=${H2M_MODROOT:-}
if [ -n "$MODROOT" ]; then
	MODROOT="$(cd "$MODROOT" && pwd)" || exit 3
fi
pgrep -x steam_osx >/dev/null || echo "warning: Steam is not running; the game may relaunch through Steam without the dylib" >&2

kill_game
rm -rf "$RUN"
mkdir -p "$RUN/root"
if [ -n "$FIXTURE" ]; then
	PLUGINS="$RUN/root/ReturnOfModding/plugins"
	mkdir -p "$PLUGINS" && cp -R "$FIXTURE/." "$PLUGINS/" || exit 3
fi
if [ -n "$MODROOT" ]; then
	mkdir -p "$RUN/root/ReturnOfModding" && cp -R "$MODROOT/." "$RUN/root/ReturnOfModding/" || exit 3
fi
cd "$RUN" && echo 1145350 > steam_appid.txt

env "$@" rom_modding_root_folder="$RUN/root" DYLD_INSERT_LIBRARIES="$DYLIB" "$EXE" >"$RUN/stdout.txt" 2>"$RUN/stderr.txt" &
PID=$!
i=0
while [ "$i" -lt "$SECS" ] && kill -0 "$PID" 2>/dev/null; do sleep 1; i=$((i + 1)); done

if kill -0 "$PID" 2>/dev/null; then
	echo "$NAME: ALIVE after ${i}s"
	kill_game
	wait "$PID" 2>/dev/null
	STATUS=0
else
	wait "$PID"
	STATUS=$?
	echo "$NAME: EXITED status=$STATUS after ${i}s (crash reports: ~/Library/Logs/DiagnosticReports/Hades II-*.ips)"
fi

LOG="$RUN/root/ReturnOfModding/LogOutput.log"
echo "run dir: $RUN"
[ -f "$LOG" ] && { echo "--- $LOG"; cat "$LOG"; } || echo "no RoM log"
exit "$STATUS"
