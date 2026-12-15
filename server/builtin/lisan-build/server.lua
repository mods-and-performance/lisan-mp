local objects = exports.objects
local sessions, busy, places, items = {}, {}, {}, {}
local cap = math.max(1, math.min(48, GetConvarInt('build_limit', 40)))
local proxy = GetConvarInt('dev', 0) == 1 and GetConvarInt('build_proxy', 0) == 1
local function catalogue()
    if next(items) then return end
    local file = assert(LoadResourceFile(GetCurrentResourceName(), 'data/furniture.json'))
    for _, item in ipairs(json.decode(file)) do
        assert(not items[item.id] and math.tointeger(item.price) and item.price > 0)
        items[item.id] = item
    end
end

local function model(item)
    if item.verified and #item.model == 16 and item.model:match('^%x+$') then
        local key = tonumber(item.model, 16)
        if key ~= 0 then return key end
    end
    if proxy then return 0x69A90EE1885248A2 end
end

local function propertyApi()
    if GetResourceState('lisan-property') == 'started' then return exports['lisan-property'] end
end

local function permitted(src, owner)
    if type(owner) ~= 'string' or not owner:match('^property:[%w_-]+$') or #owner > 64 then return false end
    if GetConvarInt('dev', 0) == 1 or IsPlayerAceAllowed(src, 'lisan.build') then return true end
    local api = propertyApi()
    if not api then return false end
    local id = owner:match('^property:(.+)$')
    return api:CanBuild(src, id)
end

local function inside(place, x, y, z)
    return type(x)=='number' and type(y)=='number' and type(z)=='number'
        and (x-place.x)^2 + (y-place.y)^2 + (z-place.z)^2 <= place.radius^2
end

local function allowed(src, place)
    if not permitted(src, place.owner) or GetPlayerRoutingBucket(src) ~= place.bucket
        or not DoesEntityExist(GetPlayerPed(src)) then return false end
    local p = GetEntityCoords(GetPlayerPed(src))
    return inside(place, p.x, p.y, p.z)
end

local function token()
    return ('%08x%08x%08x'):format(math.random(0,0x7fffffff), math.random(0,0x7fffffff), math.random(0,0x7fffffff))
end

local function furniture(place)
    local rows = {}
    for _, p in ipairs(objects:GetByOwner(place.owner)) do
        if p.bucket == place.bucket and p.persistent and items[p.state.furniture]
            and math.type(p.state.paid) == 'integer' and p.state.paid > 0 then
            rows[#rows+1] = {p.id,p.state.furniture,p.coords[1],p.coords[2],p.coords[3],
                p.rot[3],p.state.paid,('%016X'):format(p.model)}
        end
    end
    return rows
end

local function close(src, reason)
    sessions[src] = nil
    TriggerClientEvent('build:close', src, reason)
end

local function view(src, s, balance, message)
    if sessions[src] ~= s then return end
    if not balance or not allowed(src, s.place) then return close(src, message or 'Outside build area') end
    s.token = token()
    s.rows = furniture(s.place)
    TriggerClientEvent('build:view', src, s.token, balance, cap, s.rows, proxy, message or '')
end

local function enter(src, owner, center, radius, bucket)
    src = tonumber(src)
    if not src or not permitted(src, owner) or not center or type(radius) ~= 'number'
        or not (radius > 0 and radius <= 50) then return false end
    local place = {owner=owner,x=center.x,y=center.y,z=center.z,radius=radius,bucket=bucket}
    if not allowed(src, place) then return false end
    catalogue()
    local s = {place=place, account=GetPlayerIdentifierByType(src,'license') or GetPlayerName(src)}
    sessions[src] = s
    GetMoney(src, 'cash', function(balance, err) view(src, s, balance, err) end)
    return true
end
exports('Enter', enter)

--- Open build mode for the property the player is inside (`lisan-property` exports the zone).
function EnterProperty(src)
    src = tonumber(src)
    local api = propertyApi()
    if not src or not api then return false end
    local id = api:GetInside(src)
    if not id then return false end
    if not api:CanBuild(src, id) then return false end
    local zone = api:GetBuildZone(id)
    if not zone then return false end
    return enter(src, zone.owner, zone, zone.radius, zone.bucket)
end
exports('EnterProperty', EnterProperty)

RegisterCommand('build', function(src, args)
    src = tonumber(src)
    if src == 0 or not src then return end
    local api = propertyApi()
    if api and api:GetInside(src) and EnterProperty(src) then return end
    local owner = 'property:' .. (args[1] or 'sandbox')
    if not permitted(src, owner) or not DoesEntityExist(GetPlayerPed(src)) then
        return close(src, 'Build permission or position unavailable')
    end
    places[owner] = places[owner] or {center=GetEntityCoords(GetPlayerPed(src)), bucket=GetPlayerRoutingBucket(src)}
    local p = places[owner]
    if not enter(src, owner, p.center, 12, p.bucket) then close(src, 'Outside build area') end
end, false)

RegisterNetEvent('build:edit', function(request, action, key, x,y,z,yaw)
    local src = tonumber(source)
    local s = sessions[src]
    if not s or not s.token or request ~= s.token then return end
    s.token = nil
    local p = s.place
    local owner = p.owner
    if action == 'exit' or not allowed(src,p) then return close(src) end
    local function refresh(msg)
        GetMoney(src, 'cash', function(b,err) view(src,s,b,err or msg) end)
    end
    if busy[owner] then return refresh('Property busy') end
    local rows = furniture(p)
    if #rows ~= #s.rows then return refresh('Furniture changed, review again') end
    for i,row in ipairs(rows) do
        if row[1] ~= s.rows[i][1] or row[7] ~= s.rows[i][7] then
            return refresh('Furniture changed, review again')
        end
    end
    local selected, total = nil, 0
    for _,row in ipairs(rows) do
        if row[1] == key then selected = row end
        total = total + row[7]
    end
    local function finish(balance, err)
        busy[owner] = nil
        if err then return refresh(err) end
        view(src,s,balance,'Saved')
    end
    local ledger = 'build:' .. request
    if action == 'delete' or action == 'clear' then
        if (not selected and action == 'delete') or total == 0 then return refresh('Nothing to remove') end
        local remove = action == 'clear' and rows or {selected}
        busy[owner] = true
        AddMoney(src,'cash',action == 'clear' and total or selected[7],ledger,function(b,err,duplicate)
            if err or duplicate then return finish(nil,err or 'Duplicate refund') end
            for _,row in ipairs(remove) do objects:Remove(row[1]) end
            finish(b)
        end)
        return
    end
    if not inside(p,x,y,z) or type(yaw) ~= 'number' or not (yaw >= -2*math.pi and yaw <= 2*math.pi) then
        return refresh('Outside build area')
    end
    if action == 'move' and selected then
        return refresh(objects:Move(key,{x,y,z},{0,0,yaw},p.bucket) and 'Moved' or 'Move failed')
    end
    local item = items[key]
    if action ~= 'buy' or not item or not model(item) then return refresh('Unavailable item') end
    if #objects:GetByOwner(owner) >= cap then return refresh('Property full') end
    busy[owner] = true
    RemoveMoney(src,'cash',item.price,ledger,function(b,err,duplicate)
        if err or duplicate then return finish(nil,err or 'Duplicate purchase') end
        if #objects:GetByOwner(owner) < cap and objects:Create(model(item),{x,y,z},{0,0,yaw},{
            owner=owner,bucket=p.bucket,persistent=true,state={furniture=key,paid=item.price,use=item.use}
        }) then return finish(b) end
        if not GetPlayerName(src) or (GetPlayerIdentifierByType(src,'license') or GetPlayerName(src)) ~= s.account then
            print('Build refund required', ledger, item.price)
            return finish(nil,'Disconnected')
        end
        AddMoney(src,'cash',item.price,ledger..':undo',function(_,failure)
            if failure then print('Build refund required',ledger,item.price,failure) end
            finish(nil,failure or 'Placement failed, refunded')
        end)
    end)
end)
AddEventHandler('playerDropped', function() sessions[tonumber(source)] = nil end)