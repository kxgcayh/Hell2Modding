rom.log.info("H2M-LUA-PLUGIN-OK")
rom.on_import.post(function(filename)
    if filename == "RoomLogic.lua" then
        rom.log.info("H2M-POST-IMPORT-OK")
    end
end)

local drew_window = false
local text = ""
rom.gui.add_imgui(function()
    if rom.ImGui.Begin("H2M Overlay Test") then
        if not drew_window then
            drew_window = true
            rom.log.info("H2M-OVERLAY-DRAW-OK")
        end
        if rom.ImGui.Button("Check click") then
            rom.log.info("H2M-OVERLAY-CLICK-OK")
        end
        local changed
        text, changed = rom.ImGui.InputText("Text", text, 256)
        if changed then
            rom.log.info("H2M-OVERLAY-TEXT: " .. text)
        end
    end
    rom.ImGui.End()
end)

rom.gui.add_to_menu_bar(function()
    if rom.ImGui.MenuItem("H2M Overlay Test") then
        rom.log.info("H2M-OVERLAY-MENU-OK")
    end
end)

local drew_always = false
rom.gui.add_always_draw_imgui(function()
    if not drew_always and not rom.gui.is_open() then
        drew_always = true
        rom.log.info("H2M-OVERLAY-ALWAYS-OK")
    end
end)
