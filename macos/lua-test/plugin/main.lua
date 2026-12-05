local config = rom.path.combine(rom.paths.config(), _PLUGIN.guid, "selftest.cfg")
assert(rom.path.filename(config) == "selftest.cfg")
local cfg = rom.config.config_file.new(config, true)
local runs = cfg:bind("Fixture", "runs", 0, "Number of plugin loads")
local previous = runs:get()
runs:set(previous + 1)
cfg:save()
assert(rom.path.exists(config))

for _, name in ipairs({
    "dynamic_hook", "dynamic_hook_mid", "dynamic_hook_enable", "dynamic_hook_disable", "dynamic_call",
}) do
    local ok, err = pcall(rom.memory[name])
    assert(not ok and err:find("not supported on macOS yet", 1, true), tostring(err))
    if name == "dynamic_hook" then
        rom.log.info("Lua self-test caught " .. name .. ": " .. err)
    end
end

local hotkey_ok, hotkey_error = pcall(rom.ImGui.Hotkey)
assert(not hotkey_ok and hotkey_error:find("not supported on macOS yet", 1, true), tostring(hotkey_error))

local watched = _PLUGIN.plugins_data_mod_folder_path
rom.path.create_directory(rom.path.combine(watched, "nested"))
rom.path.add_file_watcher(watched, function(name, timestamp)
    assert(type(timestamp) == "number" and timestamp > 0)
    lua_selftest_watch = name
    rom.log.info("Lua self-test file callback: " .. name)
end)
rom.gui.add_imgui(function()
    error("The standalone Lua host must never draw ImGui callbacks")
end)

local phase_file = rom.path.combine(_PLUGIN.plugins_mod_folder_path, "scripts", "phase.lua")
local phase = assert(loadfile(phase_file))()
rom.log.info("Lua self-test TOML runs: " .. previous .. " -> " .. runs:get())
print("Lua self-test plugin phase " .. phase)
lua_selftest_phase = phase
lua_selftest_runs = runs:get()
