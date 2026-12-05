#!/bin/sh
# Direct-launch DIAGNOSTIC for Phase 0. Not a substitute for the Steam test
# (use steam_wrapper.sh as the Steam launch option for that).
#
# Usage: ./run.sh "/path/to/Hades II.app"
# Env:   H2M_WAIT     seconds to wait before judging (default 15)
#        H2M_APPID    write steam_appid.txt into the run dir (default 1145350, empty to skip)
#
# Exit codes: 0 injected and still running, 1 not injected, 2 game exited early,
#             3 setup error.
set -eu

APP="${1:-}"
[ -d "$APP" ] || { echo "usage: $0 /path/to/Game.app" >&2; exit 3; }
APP="$(cd "$APP" && pwd)"
HERE="$(cd "$(dirname "$0")" && pwd)"
WAIT="${H2M_WAIT:-15}"
APPID="${H2M_APPID-1145350}"

# Rebuild when missing or stale.
if [ ! -f "$HERE/probe.dylib" ] || [ "$HERE/probe.cpp" -nt "$HERE/probe.dylib" ] || [ "$HERE/build.sh" -nt "$HERE/probe.dylib" ]; then
	"$HERE/build.sh"
fi

PLIST="$APP/Contents/Info.plist"
[ -f "$PLIST" ] || { echo "missing $PLIST" >&2; exit 3; }
if ! EXE_NAME="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$PLIST")" || [ -z "$EXE_NAME" ]; then
	echo "cannot read CFBundleExecutable from $PLIST" >&2; exit 3
fi
EXE="$APP/Contents/MacOS/$EXE_NAME"
[ -f "$EXE" ] && [ -x "$EXE" ] || { echo "not an executable file: $EXE" >&2; exit 3; }
ARCHS="$(lipo -archs "$EXE" 2>/dev/null || true)"
case " $ARCHS " in
	*" arm64 "*) ;;
	*) echo "executable has no arm64 slice (archs: ${ARCHS:-unknown}): $EXE" >&2; exit 3 ;;
esac

RUN="$(mktemp -d -t h2m_probe)"
LOG="$RUN/probe.log"
echo "run dir: $RUN"

echo "--- signature verification ($EXE) ---"
if codesign --verify --strict --verbose=2 "$EXE" >"$RUN/verify.txt" 2>&1; then echo "valid"; else echo "INVALID (exit $?)"; fi
cat "$RUN/verify.txt"

echo "--- signature details ---"
codesign -d --verbose=4 "$EXE" >"$RUN/sig.txt" 2>&1 || echo "codesign -d failed (exit $?)"
grep -E '^(Identifier|Format|CodeDirectory|Signature|Authority|TeamIdentifier|Runtime Version)' "$RUN/sig.txt" || cat "$RUN/sig.txt"
case "$(grep -E '^CodeDirectory' "$RUN/sig.txt" || true)" in
	*runtime*) echo "hardened runtime: ON" ;;
	*) echo "hardened runtime: off" ;;
esac

echo "--- entitlements (with values) ---"
codesign -d --entitlements :- "$EXE" >"$RUN/entitlements.plist" 2>"$RUN/entitlements.err" || echo "entitlements read failed (exit $?)"
if [ -s "$RUN/entitlements.plist" ]; then
	plutil -p "$RUN/entitlements.plist" || cat "$RUN/entitlements.plist"
else
	echo "(none)"
fi
echo "full output saved in $RUN"

echo "--- launching ---"
cd "$RUN"
if [ -n "$APPID" ]; then echo "$APPID" > steam_appid.txt; fi
DYLD_INSERT_LIBRARIES="$HERE/probe.dylib" H2M_PROBE_LOG="$LOG" \
	"$EXE" >"$RUN/stdout.txt" 2>"$RUN/stderr.txt" &
PID=$!
echo "game pid: $PID (stdout/stderr in $RUN)"

i=0
while [ "$i" -lt "$WAIT" ] && kill -0 "$PID" 2>/dev/null; do sleep 1; i=$((i + 1)); done

ALIVE=0
if kill -0 "$PID" 2>/dev/null; then
	ALIVE=1
else
	STATUS=0; wait "$PID" || STATUS=$?
fi

COMPLETE=0
if [ -f "$LOG" ] && grep -q "^=== h2m probe loaded .* pid=$PID ===\$" "$LOG" && grep -q "^=== end pid=$PID ===\$" "$LOG"; then
	COMPLETE=1
fi

echo "--- result ---"
[ -s "$RUN/stderr.txt" ] && { echo "stderr (tail):"; tail -20 "$RUN/stderr.txt"; }
[ -f "$LOG" ] && cat "$LOG"

if [ "$ALIVE" -eq 0 ]; then
	echo "GAME EXITED EARLY (status $STATUS) after ${i}s."
	[ "$COMPLETE" -eq 1 ] && echo "Probe did load, but the process quit: likely a Steam relaunch without the probe."
	exit 2
fi
if [ "$COMPLETE" -eq 1 ]; then
	echo "INJECTED: complete probe record from running game pid $PID."
	echo "Game left running; quit it normally."
	exit 0
fi
echo "NOT INJECTED: no complete record for pid $PID. Likely hardened runtime or library validation; see docs/macos.md Phase 0."
exit 1
