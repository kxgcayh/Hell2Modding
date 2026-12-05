# Hell2Modding on macOS

Native macOS port for the Steam version of Hades II on Apple Silicon. The Windows build is unchanged: macOS code lives in `src/platform/macos/` and behind `#ifdef` blocks.

## Install

See "Manual Installation (macOS)" in the [README](../README.md).

## Build

Requirements: Xcode command line tools, CMake 3.24 or newer, Ninja, and Rust from [rustup](https://rustup.rs).

```sh
cmake --preset macos-arm64-Release -DRust_COMPILER="$(rustup which rustc)" -DRust_CARGO="$(rustup which cargo)"
cmake --build out/build/macos-arm64-Release
# output: out/build/macos-arm64-Release/libhell2modding.dylib
```

Use rustup's compiler. Homebrew's Rust standard library targets the macOS version it was built on, not the 13.3 deployment target.

The presets download ReturnOfModdingBase and lovely-lib at the commits pinned in `cmake_scripts/rom.cmake` and `cmake_scripts/lovely.cmake`. To build against local checkouts instead, put the overrides in a `CMakeUserPresets.json` (not committed):

```json
{
    "version": 3,
    "configurePresets": [
        {
            "name": "local-Debug",
            "inherits": "macos-arm64-Debug",
            "cacheVariables": {
                "FETCHCONTENT_SOURCE_DIR_ROM": "${sourceDir}/../ReturnOfModdingBase",
                "FETCHCONTENT_SOURCE_DIR_LOVELY_LIB": "${sourceDir}/../lovely-lib"
            }
        }
    ]
}
```

Opt-in test builds: `-DH2M_BUILD_MEMORY_HOOK_SELFTEST=ON` (`macos/memory-hook-test/run.sh`), `-DH2M_BUILD_LUA_SELFTEST=ON` (`macos/lua-test/run.sh`), `-DH2M_BUILD_GAME_SMOKETEST=ON` (in-game, `H2M_GAMETEST=1`).

## Testing in-game

`macos/gametest.sh <name> <seconds> [VAR=value ...]` closes any running game, injects the Debug build, uses a temporary mod root (never the game folder), closes the game afterwards and prints the log. Set `HADES2_APP` to the path of `Hades II.app`:

```sh
HADES2_APP="/path/to/Hades II.app" macos/gametest.sh run1 120
```

`H2M_MODROOT=<dir>` stages an r2modman-style `plugins/` and `plugins_data/` tree, and `H2M_FIXTURE=$PWD/macos/mod-fixture` adds the test plugins.

## How it works

- Steam starts the game through `macos/launcher/hell2modding-launch.sh`, which adds the dylib to `DYLD_INSERT_LIBRARIES`. The Steam build allows this, so nothing is re-signed.
- Game functions are found by symbol name; the Mac binary is not stripped. Hooks are enabled only for verified game builds (checked by the executable's UUID). An unknown build logs its UUID and runs vanilla.
- The game's Lua state is used through the game's own Lua fork. Lua that the game runs on its load threads is serialized with mod Lua.
- The ImGui menu draws with Metal just before the game presents each frame. Keyboard and mouse go to ImGui through `NSApplication` and the game's SDL input, and are held back from the game while the menu uses them.

## Limitations

- Apple Silicon and the Steam build only.
- Not supported yet: `rom.memory.dynamic_hook`, `dynamic_hook_mid`, `dynamic_hook_enable`, `dynamic_hook_disable`, `dynamic_call` (x86 JIT) and `rom.ImGui.Hotkey`.
- Mods that run Windows programs (`.exe`) or Windows shell commands through `os.execute` don't work on macOS.
- The default menu key is F8 (Fn+F8 on most Mac keyboards). It can be changed in the menu.
