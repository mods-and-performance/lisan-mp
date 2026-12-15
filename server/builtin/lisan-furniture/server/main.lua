local objects = exports.objects
local inv = exports.vimp

local function propertyId(owner)
    return owner and owner:match('^property:(.+)$')
end

local function stashName(owner)
    local pid = propertyId(owner)
    return pid and ('stash:property:' .. pid) or nil
end

local function safeCashKey(propertyId)
    return 'safe:' .. propertyId .. ':cash'
end

local function safeDirtyKey(propertyId)
    return 'safe:' .. propertyId .. ':dirty'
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
        local stash = stashName(prop.owner)
        if not stash then return end
        TriggerClientEvent('lisan-furniture:storage', player, stash)
    elseif use == 'safe' then
        local pid = propertyId(prop.owner)
        if not pid then return end
        TriggerClientEvent('lisan-furniture:safe', player, pid, objectId)
    elseif use == 'tv' or use == 'radio' then
        local on = not (prop.state and (prop.state.on == true or prop.state.on == 1))
        objects:SetState(objectId, 'on', on)
        local ch = (prop.state and tonumber(prop.state.ch)) or 1
        if on and type(mode) == 'number' and math.tointeger(mode) then
            ch = math.tointeger(mode)
            objects:SetState(objectId, 'ch', ch)
        elseif on and not prop.state.ch then
            objects:SetState(objectId, 'ch', ch)
        end
        objects:SetState(objectId, 'use', use)
        TriggerClientEvent('lisan-furniture:media', -1, objectId, use, on, ch, prop.coords, prop.bucket)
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
        TriggerClientEvent('lisan-furniture:light', -1, objectId, lit)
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

RegisterNetEvent('lisan-furniture:stash', function(stash, action, item, requestId)
    local player = source
    if type(stash) ~= 'string' or not stash:match('^stash:property:') then return end
    if action ~= 'deposit' and action ~= 'withdraw' then return end
    if type(item) ~= 'string' or item == '' or #item > 96 then return end
    if type(requestId) ~= 'string' or requestId == '' or #requestId > 96 then return end
    local owner = 'property:' .. stash:match('^stash:property:(.+)$')
    if not CanUsePropertyFurniture(player, owner) then return end
    local from, to = player, stash
    if action == 'withdraw' then from, to = stash, player end
    inv:MoveItem(from, to, item, 1, requestId, function(ok, err)
        TriggerClientEvent('lisan-furniture:panel', player, 'storage', ok and 'ok' or (err or 'failed'))
    end)
end)

RegisterNetEvent('lisan-furniture:safeTransfer', function(propertyId, wallet, amount, direction, requestId)
    local player = source
    if type(propertyId) ~= 'string' or propertyId == '' then return end
    if wallet ~= 'cash' and wallet ~= 'dirty' then return end
    if direction ~= 'deposit' and direction ~= 'withdraw' then return end
    amount = math.tointeger(tonumber(amount))
    if not amount or amount < 1 then return end
    if type(requestId) ~= 'string' or requestId == '' or #requestId > 160 then return end
    if not CanUsePropertyFurniture(player, 'property:' .. propertyId) then return end
    local safeKey = wallet == 'cash' and safeCashKey(propertyId) or safeDirtyKey(propertyId)
    local function finish(balance, err)
        TriggerClientEvent('lisan-furniture:panel', player, 'safe', (balance and not err) and 'ok' or (err or 'failed'))
    end
    if direction == 'deposit' then
        RemoveMoney(player, wallet, amount, requestId, function(balance, err)
            if err or not balance then return finish(nil, err) end
            local credit = requestId .. ':safe'
            AddAccountMoney(safeKey, wallet, amount, credit, finish)
        end)
    else
        RemoveAccountMoney(safeKey, wallet, amount, requestId, function(balance, err)
            if err or not balance then return finish(nil, err) end
            local pay = requestId .. ':player'
            AddMoney(player, wallet, amount, pay, finish)
        end)
    end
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