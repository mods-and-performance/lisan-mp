local open = false
local pending = {}

local function setOpen(on)
    open = on and true or false
    SetNuiFocus(open, open)
    SendNUIMessage({ action = 'visibility', open = open })
end

local function requestToggle()
    TriggerServerEvent('lisan-mdt:toggle')
end

RegisterCommand('mdt', requestToggle, false)
RegisterKeyMapping('+mdt', 'Open police MDT', 'keyboard', 'F6')
RegisterCommand('+mdt', requestToggle, false)
RegisterCommand('-mdt', function() end, false)

RegisterNetEvent('lisan-mdt:setOpen', function(on)
    setOpen(on)
end)

RegisterNetEvent('lisan-mdt:notify', function(note)
    SendNUIMessage({ action = 'notify', note = note or {} })
end)

RegisterNUICallback('close', function(_, cb)
    setOpen(false)
    cb({ ok = true })
end)

RegisterNUICallback('rpc', function(data, cb)
    local id = data.id
    if type(id) ~= 'string' or id == '' then
        cb({ ok = false, error = 'bad request id' })
        return
    end
    pending[id] = cb
    TriggerServerEvent('lisan-mdt:rpc', id, data.method, data.args or {})
end)

RegisterNetEvent('lisan-mdt:rpc:reply', function(id, payload)
    local cb = pending[id]
    pending[id] = nil
    if cb then
        cb(payload or { ok = false, error = 'empty reply' })
    end
end)

AddEventHandler('onResourceStop', function(res)
    if res ~= GetCurrentResourceName() then return end
    if open then SetNuiFocus(false, false) end
end)