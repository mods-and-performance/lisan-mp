local api = exports.vimp
local function identity(p)
    return GetPlayerIdentifierByType(p, 'license') or GetPlayerName(p)
end

RegisterNetEvent('lisan-inventory:request', function(id, action, car, item)
    local p = source
    local who = identity(p)
    if not who or type(id) ~= 'string' or #id > 80 then return end
    local function refresh(_, failure)
        if identity(p) ~= who then return end
        api:OpenInventory(p, function(view, err)
            if identity(p) ~= who then return end
            TriggerClientEvent('lisan-inventory:view', p, id, view or {}, failure or err or '')
        end)
    end
    if action == 'open' then
        refresh()
    elseif (action == 'deposit' or action == 'withdraw') and type(car) == 'number'
            and math.tointeger(car) and type(item) == 'string' and #item <= 96 then
        api:TrunkMove(p, math.tointeger(car), action, item, id, refresh)
    end
end)

RegisterNetEvent('lisan-inventory:keys', function(action, car, target)
    local p = source
    if type(car) ~= 'number' or not math.tointeger(car) or car < 1 or car > 0xffffffff then return end
    local function done(ok, err)
        TriggerClientEvent('lisan-inventory:notice', p, err or 'Garage updated')
    end
    if action == 'lock' or action == 'unlock' then
        api:SetVehicleLocked(p, car, action == 'lock', done)
    elseif type(target) == 'number' and math.tointeger(target) then
        if action == 'givekeys' then api:GiveKeys(p, car, math.tointeger(target), done) end
        if action == 'removekeys' then api:RemoveKeys(p, car, math.tointeger(target), done) end
    end
end)
