local content = rom.paths.Content()
local output = _PLUGIN.plugins_data_mod_folder_path
local overlay = rom.path.combine(_PLUGIN.sjson_data_path, "Text", "en")
local name = "H2M-ModContent.en.sjson"
local file = rom.path.combine(overlay, name)
local first_state = not rom.path.exists(file)
local check_reload = os.getenv("H2M_FIXTURE_RELOAD") == "1"

if first_state then
    assert(rom.path.create_directory(overlay) or rom.path.exists(overlay))
    assert(rom.path.copy_file(rom.path.combine(_PLUGIN.plugins_mod_folder_path, name), file))
    assert(rom.data.register_sjson_file(file))
end
assert(not rom.data.register_sjson_file(file), "Duplicate SJSON registration accepted")
assert(rom.data.register_content_directory(_PLUGIN.sjson_data_path) == nil)
assert(not rom.data.register_plugin_file("H2M-fixture.unsupported", file))

local callback_runs = 0
rom.data.on_sjson_read_as_string(function(path, text)
    local modified, count = text:gsub("Narcissus offers some of his tributes%.", "Narcissus offers some of his tributes. [H2M]", 1)
    if count ~= 0 then
        callback_runs = callback_runs + 1
        if callback_runs == 1 then
            rom.log.info("H2M-SJSON-CALLBACK-OK")
        end
        return modified
    end
end, "/Game/Text/en/MiscText.en.sjson")

if not first_state then
    local checked = false
    rom.on_import.post(function(filename)
        if filename ~= "RoomLogic.lua" or checked then
            return
        end
        checked = true

        local display_name = rom.game.GetDisplayName
        local startup_text = display_name({ Text = "Narcissus_OfferText01" })
        if type(startup_text) == "string" and startup_text:find("[H2M]", 1, true) then
            rom.log.info("H2M-SJSON-CALLBACK-APPLIED-OK")
        else
            rom.log.warning("H2M startup MiscText did not contain the callback change")
        end
        if display_name({ Text = "H2M_ModContentProbe" }) == "H2M overlay loaded" then
            rom.log.info("H2M-SJSON-OVERLAY-OK")
        else
            rom.log.warning("H2M SJSON overlay text was not loaded during startup")
        end

        if check_reload then
            local before_reload = callback_runs
            rom.data.reload_game_data()
            if callback_runs > before_reload then
                rom.log.info("H2M-SJSON-RELOAD-OK")
            else
                rom.log.warning("H2M SJSON callback did not run during reload")
            end
        end

        local source = rom.path.combine(content, "Audio", "Desktop", "GUI.bank")
        local bank = rom.path.combine(output, "H2MModContentGUI.bank")
        if not rom.path.exists(bank) then
            assert(rom.path.copy_file(source, bank))
        end
        if rom.audio.load_bank(bank) then
            rom.log.info("H2M-CONTENT-REDIRECT-OK")
        end
    end)
end
