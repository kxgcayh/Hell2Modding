local function check(marker, run)
    local ok, detail = pcall(run)
    if ok then
        rom.log.info(marker)
    else
        rom.log.warning(marker:gsub("-OK$", "") .. " check failed: " .. tostring(detail))
    end
end

local content = rom.paths.Content()
local output = _PLUGIN.plugins_data_mod_folder_path

check("H2M-PATHS-OK", function()
    assert(rom.path.exists(content), content)
    assert(rom.path.exists(rom.paths.Ship()))
    assert(rom.path.exists(rom.paths.GameInstall()))
end)

check("H2M-HASHGUID-OK", function()
    for _, name in ipairs({ "GUI", "Launch", "MainMenu", "null" }) do
        local guid = rom.data.get_hash_guid_from_string(name)
        if guid ~= 0 and rom.data.get_string_from_hash_guid(guid) == name then
            return
        end
    end
    error("No known vanilla name round-tripped")
end)

check("H2M-GPK-OK", function()
    local source = rom.path.combine(content, "GR2", "_Optimized", "Hera.gpk")
    local extract = rom.path.combine(output, "Hera")
    if not rom.path.exists(output) then
        assert(rom.path.create_directory(output))
    end
    -- The content scan only reads plugins_data, so stage the pack beside the fixture script.
    local copy = rom.path.combine(_PLUGIN.plugins_mod_folder_path, "H2M-Fixture-Hera.gpk")
    os.remove(copy)
    assert(rom.path.copy_file(source, copy))
    local ok, error_message = pcall(rom.gpk.decompress_file, copy, extract)
    assert(os.remove(copy))
    assert(ok, error_message)
    assert(rom.path.exists(rom.path.combine(extract, "Hera_Base_Greeting_C_00.gr2")))
end)

local bank = rom.path.combine(content, "Audio", "Desktop", "GUI.bank")
-- gametest keeps plugins_data across both Lua states in one launch.
local early_audio_check = rom.path.combine(output, "early-audio-checked")
if not rom.path.exists(early_audio_check) then
    check("H2M-AUDIO-EARLY-OK", function()
        assert(rom.path.exists(bank), bank)
        assert(rom.audio.load_bank(bank) == false, "Expected audio to be unavailable during the first Main.lua")
        assert(rom.path.exists(output) or rom.path.create_directory(output))
        assert(io.open(early_audio_check, "w")):close()
    end)
else
    local checked = false
    rom.on_import.post(function(filename)
        if filename == "RoomLogic.lua" and not checked then
            checked = true
            check("H2M-AUDIO-OK", function()
                assert(rom.audio.load_bank(bank))
            end)
        end
    end)
end

check("H2M-DATA-OK", function()
    assert(type(rom.data.load_package_overrides_get(0)) == "table")
end)
