#!/bin/sh
set -eu

fixture_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH='' cd -- "$fixture_dir/../.." && pwd)
dylib=${1:-"$repo_dir/out/build/macos-arm64-Debug/libhell2modding.dylib"}
work_dir=$(mktemp -d "${TMPDIR:-/tmp}/h2m-memory-hook-test.XXXXXX")
host="$work_dir/h2m-memory-hook-host"

xcrun clang++ -std=c++20 -arch arm64 -O0 -Wall -Wextra -Werror -Wl,-export_dynamic "$fixture_dir/host.cpp" -o "$host"
codesign --force --sign - -o runtime --entitlements "$fixture_dir/entitlements.plist" "$host"
codesign --verify --strict --verbose=2 "$host"

local_line=$(nm "$host" | awk '$3 == "__ZL13local_fixturei" { print }')
export_line=$(nm "$host" | awk '$3 == "_h2m_test_exported" { print }')
printf '%s\n%s\n' "$local_line" "$export_line"
local_address=${local_line%% *}
export_address=${export_line%% *}
test -n "$local_address" && test -n "$export_address"

printf 'Test files and RoM log will be under %s\n' "$work_dir"
cd "$work_dir"
result=0
H2M_FORCE_INIT=1 H2M_SELFTEST=1 rom_modding_root_folder="$work_dir/rom" DYLD_INSERT_LIBRARIES="$dylib" \
    "$host" "$local_address" "$export_address" || result=$?

log="$work_dir/rom/ReturnOfModding/LogOutput.log"
if [ -f "$log" ]; then
    cat "$log"
fi
exit "$result"
