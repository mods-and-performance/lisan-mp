-- Changes a replicated convar a few seconds after a player joins: their client listener must hear it.
local n = 0
AddEventHandler('playerJoining', function()
    CreateThread(function()
        Wait(3000)
        n = n + 1
        SetConvarReplicated('checks_live', 'yes ' .. n)
    end)
end)
