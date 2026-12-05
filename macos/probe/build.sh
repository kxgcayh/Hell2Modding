#!/bin/sh
# Builds probe.dylib (arm64) next to this script.
# MACOSX_DEPLOYMENT_TARGET sets the oldest macOS that can load it (default 13.0).
set -eu
cd "$(dirname "$0")"
MIN="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

clang++ -std=c++17 -O2 -Wall -Wextra -dynamiclib -arch arm64 \
	-mmacosx-version-min="$MIN" -o "$TMP/probe.dylib" probe.cpp
# Ad-hoc signature has no Team ID: it cannot pass library validation that
# requires the game's own team. That case needs re-signing the game (see plan).
codesign --force --sign - "$TMP/probe.dylib"
codesign --verify --strict "$TMP/probe.dylib"

# Publish only after build + sign succeeded.
mv -f "$TMP/probe.dylib" probe.dylib
echo "built $(pwd)/probe.dylib (arm64, macOS >= $MIN)"
