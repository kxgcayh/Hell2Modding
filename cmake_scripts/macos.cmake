# macOS (Apple Silicon) build of Hell2Modding.
# Included from the top-level CMakeLists.txt on APPLE; the Windows target is untouched.
# See docs/macos.md.

# The game's Lua fork uses intptr_t without <stdint.h> (MSVC includes it transitively).
target_compile_options(lua_static PRIVATE -include stdint.h)

# Portable sources shared with Windows. Grows as modules are ported.
set(SRC_MACOS
    "${SRC_DIR}/platform/macos/entry.cpp"
    "${SRC_DIR}/platform/macos/game_bindings.cpp"
    "${SRC_DIR}/platform/macos/game_content.cpp"
    "${SRC_DIR}/platform/macos/game_lua.cpp"
    "${SRC_DIR}/platform/macos/overlay.mm"
    "${SRC_DIR}/platform/macos/overlay_input.cpp"
    "${SRC_DIR}/platform/macos/plugin_file_registry.cpp"
    "${SRC_DIR}/gui/gui.cpp"
    "${SRC_DIR}/lua_extensions/bindings/gui_ext.cpp"
    "${SRC_DIR}/lua_extensions/bindings/hades/audio.cpp"
    "${SRC_DIR}/lua_extensions/bindings/hades/data.cpp"
    "${SRC_DIR}/lua_extensions/bindings/hades/gpk.cpp"
    "${SRC_DIR}/lua_extensions/bindings/paths_ext.cpp"
    "${SRC_DIR}/sjson_overlay.cpp"
    "${SRC_DIR}/lua_extensions/bindings/lpeg.cpp"
    "${SRC_DIR}/lua_extensions/bindings/luasocket/luasocket.cpp"
    "${SRC_DIR}/lua_extensions/bindings/luasocket/luasocket_scripts.cpp"
    "${SRC_DIR}/version.cpp"
)

option(H2M_BUILD_MEMORY_HOOK_SELFTEST "Build the macOS memory and hook host fixture entry point" OFF)
if (H2M_BUILD_MEMORY_HOOK_SELFTEST)
    list(APPEND SRC_MACOS "${SRC_DIR}/platform/macos/memory_hook_selftest.cpp")
endif()

option(H2M_BUILD_LUA_SELFTEST "Build the macOS Lua manager host fixture entry point" OFF)
if (H2M_BUILD_LUA_SELFTEST)
    list(APPEND SRC_MACOS "${SRC_DIR}/platform/macos/lua_selftest.cpp")
endif()

option(H2M_BUILD_GAME_SMOKETEST "Build the in-game memory/hook smoke test (runs with H2M_GAMETEST=1)" OFF)
if (H2M_BUILD_GAME_SMOKETEST)
    list(APPEND SRC_MACOS "${SRC_DIR}/platform/macos/game_smoketest.cpp")
endif()

message(STATUS "Hell2Modding (macOS)")
# SHARED (MH_DYLIB): DYLD_INSERT_LIBRARIES cannot load an MH_BUNDLE.
add_library(Hell2Modding SHARED ${SRC_MACOS})

target_compile_features(Hell2Modding PRIVATE cxx_std_23)
target_compile_options(Hell2Modding PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
target_compile_definitions(Hell2Modding PUBLIC $<$<BOOL:${FINAL}>:FINAL>)
target_include_directories(Hell2Modding PRIVATE ${SRC_DIR})
target_link_libraries(Hell2Modding
    PRIVATE
        ReturnOfModdingBase
        lpeg_static
        luasocket_static
        EASTL
        ${LOVELY_LIB}
        "-framework AppKit"
)
target_compile_definitions(Hell2Modding PRIVATE $<$<BOOL:${H2M_BUILD_GAME_SMOKETEST}>:H2M_GAME_SMOKETEST>)
set_target_properties(Hell2Modding
    PROPERTIES
        COMPILE_WARNING_AS_ERROR ON
        OBJCXX_STANDARD 23
        OUTPUT_NAME "hell2modding"
        PREFIX "lib"
        SUFFIX ".dylib"
)
