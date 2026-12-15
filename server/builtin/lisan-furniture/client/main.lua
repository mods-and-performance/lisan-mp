local prompts = exports.prompts
local seated, panel = nil, nil
local tracked = {}

local function entityCoords(entity)
    if not entity or entity == 0 then return nil end
    return GetEntityCoords(entity)
end

local function addPrompt(objectId, entity, owner, state, model)
    local use = Config.ResolveUse(model, state)
    local label = use and Config.UseLabel(use)
    if not label then return end
    local pos = entityCoords(entity)
    if not pos then return end
    local id = prompts:Add({
        coords = { x = pos.x or pos[1], y = pos.y or pos[2], z = pos.z or pos[3] },
        radius = 1.8,
        bucket = GetPlayerRoutingBucket(PlayerId()),
        label = label,
        hold = 0.55,
        marker = true,
        clientEvent = 'lisan-furniture:prompt',
    })
    tracked[objectId] = { prompt = id, entity = entity, owner = owner, state = state, model = model, use = use }
end

local function dropPrompt(objectId)
    local row = tracked[objectId]
    if row and row.prompt then prompts:Remove(row.prompt) end
    tracked[objectId] = nil
end

AddEventHandler('objects:streamIn', function(id, entity, owner, state)
    addPrompt(id, entity, owner, state, GetEntityModel(entity))
end)

AddEventHandler('objects:changed', function(id, entity, owner, state)
    dropPrompt(id)
    addPrompt(id, entity, owner, state, GetEntityModel(entity))
    local row = tracked[id]
    if row and row.use == 'light' and state then
        TriggerEvent('lisan-furniture:light', id, state.lit == true or state.lit == 1)
    end
    if row and (row.use == 'tv' or row.use == 'radio') and state then
        local on = state.on == true or state.on == 1
        TriggerEvent('lisan-furniture:media', id, row.use, on, tonumber(state.ch) or 1, entityCoords(entity), GetPlayerRoutingBucket(PlayerId()))
    end
end)

AddEventHandler('objects:streamOut', function(id)
    dropPrompt(id)
end)

RegisterNetEvent('lisan-furniture:prompt', function(promptId)
    for objectId, row in pairs(tracked) do
        if row.prompt == promptId then
            TriggerServerEvent('lisan-furniture:use', objectId)
            return
        end
    end
end)

local function clearTasks()
    local ped = PlayerPedId()
    Citizen.InvokeNative(0x834CDF67555CB075, ped, false, false)
    exports['lisan-emotes']:PlayEmote('c')
    seated = nil
    FreezeEntityPosition(ped, false)
end

CreateThread(function()
    while true do
        Wait(0)
        if seated then
            if IsControlPressed(0, 30) or IsControlPressed(0, 31) or IsControlPressed(0, 32) or IsControlPressed(0, 33)
                    or IsControlPressed(0, 34) or IsControlPressed(0, 35) then
                clearTasks()
            end
        else
            Wait(200)
        end
    end
end)

RegisterNetEvent('lisan-furniture:sit', function(objectId, model, coords, rot)
    local ped = PlayerPedId()
    local off = Config.SeatOffsets[model] or Config.DefaultSeat
    local heading = (rot and rot[3] or rot.z or 0) + (off.heading or 0)
    SetEntityCoords(ped, coords[1] + off.forward, coords[2] + off.right, coords[3] + off.up, false, false, false, false)
    SetEntityHeading(ped, heading)
    FreezeEntityPosition(ped, true)
    exports['lisan-emotes']:PlayEmote('sit')
    seated = objectId
end)

local function pause(ms)
    Wait(ms)
end

RegisterNetEvent('lisan-furniture:sleep', function(objectId, coords, rot)
    local ped = PlayerPedId()
    SetEntityCoords(ped, coords[1], coords[2], coords[3] + 0.55, false, false, false, false)
    SetEntityHeading(ped, rot and rot[3] or 0)
    FreezeEntityPosition(ped, true)
    exports['lisan-emotes']:PlayEmote('sit')
    pause(1200)
    local max = GetEntityMaxHealth(ped)
    SetEntityHealth(ped, max)
    pause(800)
    FreezeEntityPosition(ped, false)
    exports['lisan-emotes']:PlayEmote('c')
    TriggerServerEvent('lisan-furniture:sleepDone', objectId)
end)

RegisterNetEvent('lisan-furniture:eat', function()
    local ped = PlayerPedId()
    exports['lisan-emotes']:PlayEmote('sit')
    local start = GetEntityHealth(ped)
    local target = GetEntityMaxHealth(ped)
    for _ = 1, 20 do
        Wait(250)
        local hp = math.min(target, start + math.floor((target - start) * 0.15))
        SetEntityHealth(ped, hp)
        start = hp
    end
    exports['lisan-emotes']:PlayEmote('c')
end)

RegisterNetEvent('lisan-furniture:shower', function()
    local ped = PlayerPedId()
    pause(500)
    Citizen.InvokeNative(0x5A5BA7E8701DD98A, ped)
    Citizen.InvokeNative(0x597BAD5A9A7A26AA, ped)
    Citizen.InvokeNative(0x255BC181638DF889, ped)
    pause(500)
end)

RegisterNetEvent('lisan-furniture:wardrobe', function()
    ExecuteCommand('emotes')
end)

RegisterNetEvent('lisan-furniture:respawn', function(x, y, z, heading)
    local ped = PlayerPedId()
    SetEntityCoords(ped, x, y, z, false, false, false, false)
    SetEntityHeading(ped, heading or 0.0)
end)

RegisterNetEvent('lisan-furniture:gym', function(gain)
    local ped = PlayerPedId()
    exports['lisan-emotes']:PlayEmote('lean')
    Wait(4500)
    exports['lisan-emotes']:PlayEmote('c')
    if type(gain) == 'number' and gain > 0 then
        local max = Citizen.InvokeNative(0x49EC11AA34BD501D, ped) or 100.0
        local cur = Citizen.InvokeNative(0x76C5574A88A5E358, ped) or 0.0
        Citizen.InvokeNative(0x76405DE098A97F2F, ped, math.min(max, cur + max * gain))
    end
end)

RegisterNetEvent('lisan-furniture:light', function(objectId, lit)
    local row = tracked[objectId]
    local ent = row and row.entity
    -- Local visual only until a corroborated light native is wired for props.
    if ent and ent ~= 0 and lit then
        Citizen.InvokeNative(0xBBFB173656E19306, ent)
    end
end)

RegisterNetEvent('lisan-furniture:media', function(objectId, kind, on, channel, coords, bucket)
    if bucket ~= GetPlayerRoutingBucket(PlayerId()) then return end
    -- Audio relay for property radios mirrors car music later; state is synced for visitors.
end)

local function openPanel(kind, payload)
    panel = { kind = kind, data = payload }
    SetNuiFocus(true, true)
    SendNUIMessage({ action = 'open', kind = kind, stash = payload })
end

RegisterNetEvent('lisan-furniture:storage', function(stash)
    openPanel('storage', stash)
end)

RegisterNetEvent('lisan-furniture:safe', function(propertyId)
    openPanel('safe', propertyId)
end)

RegisterNetEvent('lisan-furniture:panel', function(kind, status)
    SendNUIMessage({ action = 'status', kind = kind, status = status })
end)

RegisterNetEvent('lisan-furniture:notice', function(message)
    SendNUIMessage({ action = 'notice', message = message })
end)

RegisterNUICallback('close', function(_, cb)
    panel = nil
    SetNuiFocus(false, false)
    cb({})
end)

RegisterNUICallback('act', function(data, cb)
    if not panel then cb({}) return end
    local requestId = ('fur:%d:%d'):format(GetGameTimer(), math.random(1, 1_000_000))
    if panel.kind == 'storage' then
        TriggerServerEvent('lisan-furniture:stash', panel.data, data.action, data.item, requestId)
    elseif panel.kind == 'safe' then
        TriggerServerEvent('lisan-furniture:safeTransfer', panel.data, data.wallet, tonumber(data.amount), data.action, requestId)
    end
    cb({})
end)