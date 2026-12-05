#!/bin/sh
set -eu

fixture_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH='' cd -- "$fixture_dir/../.." && pwd)
dylib=${1:-"$repo_dir/out/build/macos-arm64-Debug/libhell2modding.dylib"}
work_dir=$(mktemp -d "${TMPDIR:-/tmp}/h2m-lua-test.XXXXXX")
host="$work_dir/h2m-lua-host"
root="$work_dir/rom"
plugin="$root/ReturnOfModding/plugins/Hell2Modding-LuaSelfTest"

mkdir -p "$plugin"
cp -R "$fixture_dir/plugin/." "$plugin/"
xcrun clang++ -std=c++20 -arch arm64 -Wall -Wextra -Werror "$fixture_dir/host.cpp" -o "$host"
codesign --force --sign - -o runtime --entitlements "$repo_dir/macos/memory-hook-test/entitlements.plist" "$host"
codesign --verify --strict --verbose=2 "$host"

printf 'Test files and RoM log will be under %s\n' "$work_dir"
cd "$work_dir"
result=0
H2M_FORCE_INIT=1 H2M_LUA_SELFTEST=1 rom_modding_root_folder="$root" DYLD_INSERT_LIBRARIES="$dylib" \
    "$host" || result=$?

log="$root/ReturnOfModding/LogOutput.log"
if [ -f "$log" ]; then
    cat "$log"
fi
exit "$result"
