local objects = exports.objects

local function propertyApi()
    if GetResourceState('lisan-property') ~= 'started' then return nil end
    return exports['lisan-property']
end

local function propertyId(owner)
    return owner and owner:match('^property:(.+)$')
end

local function nearObject(player, prop, extra)
    local pos = GetEntityCoords(player)
    if not pos then return false end
    local c = prop.coords
    local dx, dy, dz = pos[1] - c[1], pos[2] - c[2], pos[3] - c[3]
    local r = 2.2 + (extra or 0)
    return dx * dx + dy * dy + dz * dz <= r * r
        and GetPlayerRoutingBucket(player) == prop.bucket
end

local function gameDay()
    return math.floor(os.time() / 86400)
end

local function notice(player, message)
    TriggerClientEvent('lisan-furniture:notice', player, message or '')
end

AddEventHandler('propertyEntered', function(player, id)
    if GetResourceState('objects') == 'started' then
        pcall(function() exports.objects:RefreshPlayer(player) end)
    end
end)

AddEventHandler('propertyExited', function(player, id)
    if GetResourceState('objects') == 'started' then
        pcall(function() exports.objects:RefreshPlayer(player) end)
    end
end)

AddEventHandler('onResourceStart', function(res)
    if res ~= GetCurrentResourceName() then return end
    local api = propertyApi()
    if not api then return end
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        local inside = api:GetInside(pid)
        if inside then TriggerClientEvent('lisan-house:inside', pid, inside) end
    end
end)

RegisterNetEvent('lisan-furniture:use', function(objectId, mode)
    local player = source
    if type(objectId) ~= 'number' or not math.tointeger(objectId) then return end
    objectId = math.tointeger(objectId)
    local prop = objects:Get(objectId)
    if not prop or not nearObject(player, prop) then return end
    if not CanUsePropertyFurniture(player, prop.owner) then
        notice(player, 'No access')
        return
    end
    local use = Config.ResolveUse(prop.model, prop.state)
    if not use or use == 'none' then return end
    if type(mode) == 'string' and mode ~= '' and mode ~= use then return end

    if use == 'sit' then
        TriggerClientEvent('lisan-furniture:sit', player, objectId, prop.model, prop.coords, prop.rot)
    elseif use == 'sleep' then
        TriggerClientEvent('lisan-furniture:sleep', player, objectId, prop.coords, prop.rot)
    elseif use == 'eat' then
        TriggerClientEvent('lisan-furniture:eat', player)
    elseif use == 'shower' then
        TriggerClientEvent('lisan-furniture:shower', player)
    elseif use == 'wardrobe' then
        TriggerClientEvent('lisan-furniture:wardrobe', player)
    elseif use == 'storage' then
        local pid = propertyId(prop.owner)
        local api = propertyApi()
        if not pid or not api or api:GetInside(player) ~= pid then return end
        TriggerClientEvent('lisan-furniture:storage', player, pid)
    elseif use == 'safe' then
        local pid = propertyId(prop.owner)
        local api = propertyApi()
        if not pid or not api or api:GetInside(player) ~= pid then return end
        local safe = api:GetSafe(player, pid)
        TriggerClientEvent('lisan-furniture:safe', player, pid, objectId, safe)
    elseif use == 'tv' or use == 'radio' then
        local on = not (prop.state and (prop.state.on == true or prop.state.on == 1))
        if type(mode) == 'number' and math.tointeger(mode) then
            on = true
        end
        objects:SetState(objectId, 'on', on)
        local ch = (prop.state and tonumber(prop.state.ch)) or 1
        if on and type(mode) == 'number' and math.tointeger(mode) then
            ch = math.tointeger(mode)
            objects:SetState(objectId, 'ch', ch)
        elseif on and not prop.state.ch then
            objects:SetState(objectId, 'ch', ch)
        end
        local vol = (prop.state and tonumber(prop.state.vol)) or 0.85
        if not prop.state or prop.state.vol == nil then
            objects:SetState(objectId, 'vol', vol)
        end
        objects:SetState(objectId, 'use', use)
        TriggerClientEvent('lisan-furniture:media', -1, objectId, use, on, ch, vol, prop.coords, prop.bucket)
    elseif use == 'gym' then
        local pid = propertyId(prop.owner) or '0'
        local ok, gain = pcall(FurnitureGym, player, pid, gameDay())
        if not ok then
            notice(player, tostring(gain))
            return
        end
        TriggerClientEvent('lisan-furniture:gym', player, gain)
    elseif use == 'light' then
        local lit = not (prop.state and (prop.state.lit == true or prop.state.lit == 1))
        objects:SetState(objectId, 'lit', lit)
        local preset = prop.state and prop.state.lp or 'warm'
        TriggerClientEvent('lisan-furniture:light', -1, objectId, lit, preset)
    elseif use == 'art' then
        notice(player, prop.state and prop.state.img and ('Photo: ' .. tostring(prop.state.img)) or 'Empty frame (set a photo from Homes)')
    end
end)

RegisterNetEvent('lisan-furniture:mediaAdjust', function(objectId, channel, volume)
    local player = source
    if type(objectId) ~= 'number' or not math.tointeger(objectId) then return end
    objectId = math.tointeger(objectId)
    local prop = objects:Get(objectId)
    if not prop or not nearObject(player, prop) then return end
    if not CanUsePropertyFurniture(player, prop.owner) then return end
    local use = Config.ResolveUse(prop.model, prop.state)
    if use ~= 'tv' and use ~= 'radio' then return end
    local ch = (prop.state and tonumber(prop.state.ch)) or 1
    local vol = (prop.state and tonumber(prop.state.vol)) or 0.85
    if type(channel) == 'number' and math.tointeger(channel) then
        ch = math.max(1, math.min(#Config.MediaChannels, math.tointeger(channel)))
        objects:SetState(objectId, 'ch', ch)
    end
    if type(volume) == 'number' then
        vol = math.max(0.05, math.min(1.0, volume))
        objects:SetState(objectId, 'vol', vol)
    end
    local on = prop.state and (prop.state.on == true or prop.state.on == 1)
    if on then
        TriggerClientEvent('lisan-furniture:media', -1, objectId, use, true, ch, vol, prop.coords, prop.bucket)
    end
end)

RegisterNetEvent('lisan-furniture:sleepDone', function(objectId)
    local player = source
    if type(objectId) ~= 'number' or not math.tointeger(objectId) then return end
    objectId = math.tointeger(objectId)
    local prop = objects:Get(objectId)
    if not prop or Config.ResolveUse(prop.model, prop.state) ~= 'sleep' then
        return
    end
    if not CanUsePropertyFurniture(player, prop.owner) then return end
    local pid = propertyId(prop.owner)
    if not pid then return end
    FurnitureSetBed(player, objectId, pid, prop.bucket, prop.coords[1], prop.coords[2], prop.coords[3], prop.rot[3] or 0)
    RevivePlayer(player)
    notice(player, 'Respawn point set')
end)

RegisterNetEvent('lisan-furniture:stash', function(pid, action, item, requestId)
    local player = source
    if type(pid) ~= 'string' or pid == '' then return end
    if action ~= 'deposit' and action ~= 'withdraw' then return end
    if type(item) ~= 'string' or item == '' or #item > 96 then return end
    if type(requestId) ~= 'string' or requestId == '' or #requestId > 96 then return end
    local api = propertyApi()
    if not api or not CanUsePropertyFurniture(player, 'property:' .. pid) then return end
    api:StashMove(player, pid, action, item, 1, function(ok, err)
        TriggerClientEvent('lisan-furniture:panel', player, 'storage', ok and 'ok' or (err or 'failed'))
    end)
end)

RegisterNetEvent('lisan-furniture:safeTransfer', function(propertyId, wallet, amount, direction, requestId)
    local player = source
    if type(propertyId) ~= 'string' or propertyId == '' then return end
    local kind = wallet == 'cash' and 'clean' or wallet == 'dirty' and 'dirty'
    if not kind or (direction ~= 'deposit' and direction ~= 'withdraw') then return end
    amount = math.tointeger(tonumber(amount))
    if not amount or amount < 1 then return end
    if type(requestId) ~= 'string' or requestId == '' or #requestId > 160 then return end
    local api = propertyApi()
    if not api or not CanUsePropertyFurniture(player, 'property:' .. propertyId) then return end
    api:SafeMove(player, propertyId, direction, kind, amount, function(ok, err)
        TriggerClientEvent('lisan-furniture:panel', player, 'safe', ok and 'ok' or (err or 'failed'))
        if ok then
            local safe = api:GetSafe(player, propertyId)
            TriggerClientEvent('lisan-furniture:safe', player, propertyId, nil, safe)
        end
    end)
end)

AddEventHandler('playerRevived', function(id)
    local bed = FurnitureGetBed(id)
    if not bed then return end
    if not CanUsePropertyFurniture(id, 'property:' .. bed.property) then
        FurnitureClearBed(id)
        return
    end
    SetPlayerRoutingBucket(id, bed.bucket)
    TriggerClientEvent('lisan-furniture:respawn', id, bed.x, bed.y, bed.z, bed.heading)
end)