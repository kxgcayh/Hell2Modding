rom.log.info("H2M-LUA-PLUGIN-OK")
rom.on_import.post(function(filename)
    if filename == "RoomLogic.lua" then
        rom.log.info("H2M-POST-IMPORT-OK")
    end
end)
