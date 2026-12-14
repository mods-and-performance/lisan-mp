local open = false
local function menu(show)
    open = show
    SetNuiFocus(show, show)
    SendNUIMessage({action='emotes', open=show})
end

local function play(name)
    if type(name) ~= 'string' then return false end
    return PlayEmote(name:lower())
end
exports('PlayEmote', play)
RegisterNetEvent('lisan-emotes:play', play)
RegisterCommand('emotes', function() menu(not open) end, false)
RegisterCommand('e', function(_, args)
    if not args[1] or not play(args[1]) then menu(true)
    elseif open then menu(false) end
end, false)
RegisterNUICallback('choose', function(data, cb)
    if open then
        menu(false)
        if data.name then play(data.name) end
    end
    cb({})
end)
