local open = false
local pending = {}

local function setOpen(on)
    open = on and true or false
    SetNuiFocus(open, open)
    SendNUIMessage({ action = 'visibility', open = open })
end

local function toggle()
    setOpen(not open)
end

RegisterCommand('phone', toggle, false)
RegisterKeyMapping('+phone', 'Open phone', 'keyboard', 'F1')
RegisterCommand('+phone', toggle, false)
RegisterCommand('-phone', function() end, false)

RegisterNUICallback('selftest', function(data, cb)
    print('render ' .. tostring(data.app) .. (data.ok and ' ok' or ' failed'))
    cb({ ok = true })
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
    SetTimeout(15000, function()
        if pending[id] ~= cb then return end
        pending[id] = nil
        cb({ ok = false, error = 'Request timed out. Refresh before retrying.' })
    end)
    if data.method == 'gallery.snap' then
        data.args = data.args or {}
        data.args.heading = math.deg(Citizen.InvokeNative(0x91D0AAF83DCF226A, PlayerPedId(), Citizen.ResultAsFloat())) -- gallery stores degrees
    end
    TriggerServerEvent('lisan-phone:rpc', id, data.method, data.args or {})
end)

RegisterNetEvent('lisan-phone:rpc:reply', function(id, payload)
    local cb = pending[id]
    pending[id] = nil
    if cb then
        cb(payload or { ok = false, error = 'empty reply' })
    end
end)

RegisterNetEvent('lisan-phone:notify', function(note)
    SendNUIMessage({ action = 'notify', note = note or {} })
end)

RegisterNetEvent('lisan-phone:openApp', function(app, opts)
    setOpen(true)
    SendNUIMessage({ action = 'openApp', app = tostring(app or 'home'), opts = type(opts) == 'table' and opts or {} })
end)

AddEventHandler('onResourceStop', function(res)
    if res ~= GetCurrentResourceName() then return end
    if open then SetNuiFocus(false, false) end
end)