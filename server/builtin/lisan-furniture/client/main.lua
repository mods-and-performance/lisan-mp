local prompts = exports.prompts
local seated, panel = nil, nil
local tracked = {}
local insideProperty = nil
local mediaActive = {}

local function propertyOwnerAllowed(owner)
    local pid = owner and owner:match('^property:(.+)$')
    if not pid then return true end
    return insideProperty == pid
end

local function entityCoords(entity)
    if not entity or entity == 0 then return nil end
    return GetEntityCoords(entity)
end

local function readOutfit(ped)
    local slots = {}
    for i = 0, 31 do
        local item = GetPedDrawableVariation(ped, i)
        if item and item >= 0 then
            slots[#slots + 1] = { pos = i, item = item, variant = GetPedTextureVariation(ped, i) }
        end
    end
    return slots
end

local function addPrompt(objectId, entity, owner, state, model)
    if not propertyOwnerAllowed(owner) then return end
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
    mediaActive[objectId] = nil
end

local function openPanel(kind, payload)
    panel = { kind = kind, data = payload, objectId = payload and payload.objectId }
    SetNuiFocus(true, true)
    SendNUIMessage({
        action = 'open',
        kind = kind,
        stash = kind == 'storage' and payload or nil,
        propertyId = kind == 'safe' and payload and payload.propertyId or nil,
        safe = kind == 'safe' and payload and payload.balances or nil,
        wardrobe = kind == 'wardrobe' and payload or nil,
        media = kind == 'media' and payload or nil,
        channels = Config.MediaChannels,
    })
end

local function refreshPrompts()
    local copy = {}
    for objectId, row in pairs(tracked) do copy[objectId] = row end
    for objectId in pairs(copy) do dropPrompt(objectId) end
    for objectId, row in pairs(copy) do
        if row.entity and DoesEntityExist(row.entity) then
            addPrompt(objectId, row.entity, row.owner, row.state, row.model)
        end
    end
end

RegisterNetEvent('lisan-house:inside', function(id)
    insideProperty = id
    refreshPrompts()
end)

AddEventHandler('objects:streamIn', function(id, entity, owner, state)
    addPrompt(id, entity, owner, state, GetEntityModel(entity))
end)

AddEventHandler('objects:changed', function(id, entity, owner, state)
    dropPrompt(id)
    addPrompt(id, entity, owner, state, GetEntityModel(entity))
    local row = tracked[id]
    if row and row.use == 'light' and state then
        TriggerEvent('lisan-furniture:light', id, state.lit == true or state.lit == 1, state.lp or 'warm')
    end
    if row and row.use == 'art' and state and state.img then
        TriggerEvent('lisan-furniture:art', id, row.entity, tostring(state.img))
    end
    if row and (row.use == 'tv' or row.use == 'radio') and state then
        local on = state.on == true or state.on == 1
        TriggerEvent('lisan-furniture:media', id, row.use, on, tonumber(state.ch) or 1, tonumber(state.vol) or 0.85,
            entityCoords(entity), GetPlayerRoutingBucket(PlayerId()))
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
        Wait(seated and 0 or 500)
        if seated then
            if IsControlPressed(0, 30) or IsControlPressed(0, 31) or IsControlPressed(0, 32) or IsControlPressed(0, 33)
                    or IsControlPressed(0, 34) or IsControlPressed(0, 35) then
                clearTasks()
            end
        end
    end
end)

RegisterNetEvent('lisan-furniture:sit', function(objectId, model, coords, rot)
    local ped = PlayerPedId()
    local off = Config.SeatOffsets[model] or Config.DefaultSeat
    local heading = (rot and (rot[3] or rot.z) or 0) + math.rad(off.heading or 0)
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
    local ped = PlayerPedId()
    openPanel('wardrobe', { slots = readOutfit(ped), channels = nil })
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

local LIGHT_RGB = {
    warm = { 255, 210, 160 },
    cool = { 200, 220, 255 },
    daylight = { 255, 255, 245 },
    candle = { 255, 170, 90 },
    party = { 255, 80, 200 },
}

RegisterNetEvent('lisan-furniture:light', function(objectId, lit, preset)
    local row = tracked[objectId]
    local ent = row and row.entity
    if ent and ent ~= 0 and lit then
        Citizen.InvokeNative(0xBBFB173656E19306, ent)
        local rgb = LIGHT_RGB[preset or 'warm'] or LIGHT_RGB.warm
        -- DrawLightWithRange — guarded; behaviour unverified on VI.
        local c = entityCoords(ent)
        if c then
            pcall(function()
                DrawLightWithRange(c.x, c.y, c.z + 0.6, rgb[1] / 255, rgb[2] / 255, rgb[3] / 255, 4.0, 0.35)
            end)
        end
    end
end)

RegisterNetEvent('lisan-furniture:art', function(objectId, entity, imageId)
    if not entity or entity == 0 then return end
    -- Placeholder until lisan/p5-social gallery URLs land: show image id near the frame.
    CreateThread(function()
        local untilMs = GetGameTimer() + 8000
        while GetGameTimer() < untilMs do
            local c = entityCoords(entity)
            if c then
                SetTextFont(0)
                SetTextScale(0.32, 0.32)
                SetTextCentre(true)
                BeginTextCommandDisplayText('STRING')
                AddTextComponentSubstringPlayerName(('Photo #%s'):format(imageId or '?'))
                EndTextCommandDisplayText(0.5, 0.5)
            end
            Wait(c and 0 or 500)
        end
    end)
end)

local function distSq(ax, ay, az, bx, by, bz)
    local dx, dy, dz = ax - bx, ay - by, az - bz
    return dx * dx + dy * dy + dz * dz
end

RegisterNetEvent('lisan-furniture:media', function(objectId, kind, on, channel, vol, coords, bucket)
    if bucket ~= GetPlayerRoutingBucket(PlayerId()) or not coords then
        mediaActive[objectId] = nil
        return
    end
    if not on then
        mediaActive[objectId] = nil
        return
    end
    mediaActive[objectId] = {
        kind = kind, ch = channel or 1, vol = vol or 0.85,
        x = coords[1] or coords.x, y = coords[2] or coords.y, z = coords[3] or coords.z,
    }
end)

CreateThread(function()
    local tuned = nil
    while true do
        Wait(tuned and 250 or 750)
        local ped = PlayerPedId()
        local pos = GetEntityCoords(ped)
        local best, bestD = nil, 20 * 20
        for _, m in pairs(mediaActive) do
            local d = distSq(pos.x or pos[1], pos.y or pos[2], pos.z or pos[3], m.x, m.y, m.z)
            if d < bestD then best, bestD = m, d end
        end
        if not best then
            tuned = nil
        else
            local station = math.max(0, math.min(255, (best.ch or 1) - 1))
            local key = ('%d:%.2f'):format(station, best.vol)
            if tuned ~= key then
                tuned = key
                Citizen.InvokeNative(0xB5DEB19A5EAE58C6, station)
            end
            if SetFrontendRadioVolume then
                SetFrontendRadioVolume(best.vol)
            end
        end
    end
end)

RegisterNetEvent('lisan-furniture:storage', function(propertyId)
    openPanel('storage', propertyId)
end)

RegisterNetEvent('lisan-furniture:safe', function(propertyId, objectId, safe)
    openPanel('safe', { propertyId = propertyId, objectId = objectId, balances = safe })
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
    local requestId = ('fur:%d:%d'):format(GetGameTimer(), math.random(1, 1000000))
    if panel.kind == 'storage' then
        TriggerServerEvent('lisan-furniture:stash', panel.data, data.action, data.item, requestId)
    elseif panel.kind == 'safe' then
        TriggerServerEvent('lisan-furniture:safeTransfer', panel.data.propertyId, data.wallet, tonumber(data.amount), data.action, requestId)
    elseif panel.kind == 'wardrobe' then
        local ped = PlayerPedId()
        local pos = math.tointeger(tonumber(data.pos))
        local item = math.tointeger(tonumber(data.item))
        local variant = math.tointeger(tonumber(data.variant)) or 0
        if pos and item then
            SetPedComponentVariation(ped, pos, item, variant, 0)
        end
    elseif panel.kind == 'media' and panel.objectId then
        TriggerServerEvent('lisan-furniture:mediaAdjust', panel.objectId, tonumber(data.channel), tonumber(data.volume))
    end
    cb({})
end)

RegisterNUICallback('openMedia', function(data, cb)
    if type(data.objectId) == 'number' then
        panel = { kind = 'media', objectId = data.objectId, data = data }
        SendNUIMessage({ action = 'open', kind = 'media', media = data, channels = Config.MediaChannels })
        SetNuiFocus(true, true)
    end
    cb({})
end)