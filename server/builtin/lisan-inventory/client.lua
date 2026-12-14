local open, pending = false, nil
local function toggle()
    open = not open
    pending = nil
    SetNuiFocus(open, open)
    SendNUIMessage({action='visibility', open=open})
end
RegisterCommand('inventory', toggle, false)
RegisterKeyMapping('+inventory', 'Inventory', 'keyboard', 'TAB')
RegisterCommand('+inventory', toggle, false)
RegisterCommand('-inventory', function() end, false)
RegisterNUICallback('close', function(_, cb)
    if open then toggle() end
    cb({})
end)
RegisterNUICallback('request', function(data, cb)
    if open then
        pending = data.id
        TriggerServerEvent('lisan-inventory:request', data.id, data.action, data.car or 0, data.item or '')
    end
    cb({})
end)
RegisterNetEvent('lisan-inventory:view', function(id, view, err)
    if open and pending == id then
        pending = nil
        SendNUIMessage({action='view', id=id, view=view, error=err})
    end
end)
RegisterNetEvent('lisan-inventory:notice', function(message)
    SendNUIMessage({action='notice', message=message})
end)
AddEventHandler('onResourceStop', function(res)
    if open and res == GetCurrentResourceName() then SetNuiFocus(false,false) end
end)

for _, name in ipairs({'lock', 'unlock', 'givekeys', 'removekeys'}) do
    RegisterCommand(name, function(_, args)
        local car = math.tointeger(tonumber(args[1]) or 0)
        local target = math.tointeger(tonumber(args[2]) or 0)
        if car and car > 0 then
            TriggerServerEvent('lisan-inventory:keys', name, car, target or 0)
        end
    end, false)
end
