local runs, calls, points, quotes = {}, {}, {}, {}
local limits, cooldown, treated = {}, {}, {}
local serial, boot = 0, math.random(1, 2147483646)
local function nextId()
    serial = serial + 1
    return serial
end

local function tell(p, msg)
    TriggerClientEvent('chat:addMessage', p, {args={'Dispatch', msg}})
end

local function account(p)
    return GetPlayerIdentifierByType(p, 'license') or 'name:' .. (GetPlayerName(p) or '')
end

local function role(p)
    local j = exports['lisan-jobs']:GetJob(p)
    if j and j.onDuty then return j.name end
end

local function pos(p)
    if DoesEntityExist(p) and GetPlayerRoutingBucket(p) == 0 then
        local v = GetEntityCoords(p)
        return {v.x,v.y,v.z}
    end
end

local function distance(a,b)
    if not a or not b then return math.huge end
    return math.sqrt((a[1]-b[1])^2 + (a[2]-b[2])^2 + (a[3]-b[3])^2)
end

local function mark(p, at, label, event)
    if points[p] then exports.prompts:Remove(points[p]) end
    points[p] = nil
    if at then
        points[p] = exports.prompts:AddFor(p, {
            coords=at, label=label, radius=5, marker=true, blip=true,
            hold=1, bucket=0, event=event or 'work:use'
        })
    end
end

local function car(owner, id, at)
    if not pos(owner) then return end
    for _,v in ipairs(exports.vimp:ListVehicles(owner)) do
        if (not id or v.id == id) and v.state == 'out' and (v.net or 0) > 0
            and GetEntityRoutingBucket(v.net) == 0 and (not at or distance(v.position,at) <= 6) then return v end
    end
end

-- Reserve before queueing asynchronous writes. A failed attempt also consumes its slot.
local function reserve(p, amount)
    local now, key = GetGameTimer(), account(p)
    local rows = limits[key] or {}
    limits[key] = rows
    while rows[1] and now - rows[1].time >= 600000 do table.remove(rows,1) end
    local total = amount
    for _,r in ipairs(rows) do total = total + r.amount end
    if #rows >= 6 or total > 1800 then
        tell(p,'Work limit reached. Try again later.')
        return
    end
    rows[#rows+1] = {time=now, amount=amount}
    return ('work:%d:%d:%d'):format(boot,now,nextId())
end

local function pay(p, amount, payer)
    local id = reserve(p,amount)
    if not id then return end
    local key = account(p)
    local function done(_,err)
        if account(p) == key then tell(p,err and 'Bank payment failed' or ('Earned $'..amount)) end
    end
    if payer then TransferMoney(payer,p,'bank',amount,id,done)
    else AddMoney(p,'bank',amount,id,done) end
end

local function fare(meters)
    return math.min(450, 25 + math.floor(meters * 0.4))
end

local function offered(p,except)
    for _,other in pairs(calls) do
        if other ~= except and other.driver == p then return true end
    end
    return false
end

local function eligible(p,c)
    return p ~= c.from and pos(p) and role(p) == c.job and not runs[p]
        and not quotes[p] and not offered(p,c) and (not c.driver or c.driver == p)
end

local function publish(job,from,at,label,extra)
    local c = extra or {}
    c.id, c.job, c.from, c.at = nextId(), job, from, at
    c.label, c.expires = label, GetGameTimer()+600000
    local best = math.huge
    local responders = exports['lisan-jobs']:GetPlayersWithJob(job,true)
    for _,p in ipairs(responders) do
        if eligible(p,c) then
            local d = distance(pos(p),at)
            if job == 'taxi' and d < best then best,c.nearest = d,p end
        end
    end
    if job == 'taxi' then
        if not c.nearest then return 'No available drivers' end
        c.driver = c.nearest
    end
    calls[c.id] = c
    local where = ('%.0f, %.0f, %.0f'):format(at[1],at[2],at[3])
    local msg = ('#%d %s at %s'):format(c.id,label,where)
    for _,p in ipairs(responders) do
        if pos(p) and (not c.driver or c.driver == p) then tell(p,msg..' /take '..c.id) end
    end
    if GetResourceState('lisan-mdt') == 'started' then
        exports['lisan-mdt']:PostDispatch(job:upper(),msg,where)
    end
    return 'Dispatched '..msg
end

local function leg(p,r,at,label)
    r.at,r.start,r.last = at,GetGameTimer(),pos(p)
    r.created = r.created or r.start
    r.sample,r.meters,r.direct = r.start,0,distance(r.last,at)
    runs[p] = r
    mark(p,at,label)
    tell(p,label)
end

local function clear(p)
    local r = runs[p]
    if r and r.call then calls[r.call.id] = nil end
    runs[p],quotes[p] = nil,nil
    mark(p)
end

local function take(p,id)
    local c = calls[id]
    if not c or c.taken or not eligible(p,c) then return 'Call unavailable' end
    c.taken = p
    local r = {job=c.job,call=c}
    if c.from then tell(c.from,('Responder #%d assigned to %s'):format(p,c.label)) end
    if c.job == 'delivery' then
        leg(p,r,Depots.delivery.desk,'Collect stock')
    else leg(p,r,c.at,c.label) end
    return 'Assigned #'..id
end

exports('Services',function(p,action,id)
    p = tonumber(p)
    local at = pos(p)
    if not at then return {message='Services unavailable here'} end
    local msg
    if action == 'take' then msg = take(p,tonumber(id))
    elseif action == 'cancel' then
        for n,c in pairs(calls) do
            if c.from == p and not c.impound then
                if c.taken and runs[c.taken] and (runs[c.taken].boarded or runs[c.taken].loaded) then
                    return {message='Already underway. Use /endfare for a taxi.'}
                end
                if c.taken then clear(c.taken) end
                calls[n] = nil
            end
        end
        msg = 'Requests cancelled'
    elseif action ~= 'list' then
        local labels = {taxi='Taxi pickup',ems='911 injury',police='911 police',tow='Roadside tow'}
        if not labels[action] then return {message='Unknown service'} end
        local key,now = account(p),GetGameTimer()
        if (cooldown[key] or 0) > now then return {message='Wait before calling again'} end
        for _,c in pairs(calls) do
            if c.from == p and not c.impound then return {message='You already have an open call'} end
        end
        local v = action == 'tow' and car(p,nil,at)
        if action == 'tow' and not v then return {message='Stand by your car'} end
        if v then
            for _,c in pairs(calls) do
                if c.car == v.id then return {message='Tow already requested'} end
            end
        end
        cooldown[key] = now+30000
        msg = publish(action,p,at,labels[action]..' #'..p,v and {owner=p,car=v.id})
    end
    local rows = {}
    for _,c in pairs(calls) do
        if not c.taken and eligible(p,c) then
            rows[#rows+1] = {id=c.id,label=('%s (%dm)'):format(c.label,distance(at,c.at)//1)}
        end
    end
    return {message=msg,rows=rows}
end)

RegisterCommand('take',function(p,a) take(p,tonumber(a[1])) end,false)
RegisterCommand('stopwork',function(p) clear(p) end,false)
RegisterCommand('workcar',function(p,a)
    local depot = Depots[role(p)]
    local id = math.tointeger(tonumber(a[1]))
    if depot and id and distance(pos(p),depot.desk) <= 6 then
        local ok = exports.vimp:SpawnVehicle(p,id,table.unpack(depot.spawn))
        tell(p,ok and 'Vehicle reserved' or 'Choose a stored vehicle you own')
    end
end,false)

local function towRequest(owner,id,reason,abandoned,fee)
    if not id or not reason then return false end
    local v = car(owner,id,nil)
    if not v then return false end
    for _,c in pairs(calls) do if c.car == id then return false end end
    publish('tow',owner,v.position,reason..' #'..id,{owner=owner,car=id,impound=true,abandoned=abandoned,fee=fee})
    return true
end
exports('RequestTow',towRequest)
RegisterCommand('toworder',function(p,a)
    local owner,id = tonumber(a[1]),tonumber(a[2])
    if role(p) == 'police' and pos(p) and owner and owner > 0 and owner <= 65535 and id and car(owner,id,pos(p)) then
        towRequest(owner,id,a[3] == 'illegal' and 'Illegal parking' or 'Police impound')
    end
end,false)

local function restock(order)
    local at = order.counter
    if not at or not order.id or not order.cost or order.cost < 1 then return end
    for _,c in pairs(calls) do if c.order == order.id then return end end
    publish('delivery',nil,{at.x,at.y,at.z},'Restock '..order.name,
        {order=order.id,fee=math.min(200,math.ceil(order.cost/4))})
end
AddEventHandler('businessRestockRequested',restock)
AddEventHandler('businessRestockDelivered',function(order)
    for id,c in pairs(calls) do
        if c.order == order.id then
            if c.taken then clear(c.taken) end
            calls[id] = nil
        end
    end
end)

local function arrived(r)
    return GetGameTimer()-r.start >= math.max(10000,r.direct*20)
        and r.meters >= math.max(30,r.direct*0.75)
end

local function finishFare(p,r)
    if role(p) ~= 'taxi' or not r.boarded or r.meters < 50 or GetGameTimer()-r.start < 15000 then return end
    clear(p)
    pay(p,fare(r.meters),r.call.from)
end

RegisterCommand('endfare',function(p)
    for driver,r in pairs(runs) do
        if r.meter and (driver == p or r.call.from == p) then finishFare(driver,r) end
    end
end,false)

local function advance(p,r)
    local c = r.call
    if r.job == 'ems' then
        local patient = r.patient or c.from
        local _,_,hp = GetPlayerStatus(patient)
        local key,now = account(patient),GetGameTimer()
        if not hp or hp <= 0 or hp >= Healthy or distance(pos(p),pos(patient)) > 4
            or now-r.start < 5000 or (treated[key] or 0) > now then
            return tell(p,'Stay by an injured patient for five seconds. Repeat visits require five minutes.')
        end
        treated[key] = now+300000
        clear(p)
        TriggerClientEvent('work:treat',patient)
        pay(p,120)
    elseif r.job == 'police' then
        clear(p)
    elseif r.job == 'taxi' and c then
        if distance(pos(p),pos(c.from)) > 5 then return end
        mark(p)
        r.meter,r.start,r.meters,r.last = true,GetGameTimer(),0,nil
        tell(p,'Board together. /endfare after 50m and 15s')
        tell(c.from,'Meter starts in the same car. /endfare to pay')
    elseif r.job == 'tow' and not r.loaded then
        local v = car(c.owner,c.car,pos(p))
        if not v or distance(v.position,c.at) > 6 then return tell(p,'Car has moved') end
        if c.abandoned and distance(pos(c.owner),v.position) < 100 then
            clear(p)
            return tell(p,'Owner returned')
        end
        for _,id in ipairs(GetPlayers()) do
            if GetPlayerStatus(tonumber(id)) == v.net then return tell(p,'Vehicle occupied') end
        end
        local ok
        if c.impound then
            if GetResourceState('lisan-garages') == 'started' then
                local found,result = pcall(function()
                    if exports['lisan-garages'].TowImpound then
                        return exports['lisan-garages']:TowImpound(p,c.car,c.fee,c.label)
                    end
                    return exports['lisan-garages']:Impound(p,c.car,c.fee,c.label)
                end)
                ok = found and result
            end
        else ok = exports.vimp:StoreVehicle(c.owner,c.car) end
        if not ok then return tell(p,'No storage or impound available') end
        r.loaded = true
        leg(p,r,Depots.tow.desk,'Return to tow yard')
    elseif c and c.order and not r.loaded then
        r.loaded = true
        leg(p,r,c.at,c.label)
    elseif not arrived(r) then
        tell(p,'Drive the route before checking in')
    elseif r.job == 'taxi' and not r.loaded then
        r.loaded = true
        leg(p,r,r.destination,'Drop off passenger')
    elseif r.job == 'delivery' and not c and Freight[r.index+1] then
        r.index = r.index+1
        leg(p,r,Freight[r.index],'Deliver parcel '..r.index)
    else
        clear(p)
        if c and c.order then
            if GetResourceState('lisan-business') ~= 'started' then return end
            local id = reserve(p,c.fee)
            if id and exports['lisan-business']:CompleteRestock(c.order,p) then
                AddMoney(p,'bank',c.fee,'work:restock:'..c.order,function(_,err)
                    if err then print('Restock payment failed '..id..' '..err) end
                end)
            end
        else pay(p,r.job == 'taxi' and fare(r.meters) or r.job == 'tow' and 150 or 300) end
    end
end

RegisterCommand('treat',function(p,a)
    local target = tonumber(a[1])
    if role(p) == 'ems' and not runs[p] and not quotes[p] and target and target ~= p and GetPlayerName(target)
        and distance(pos(p),pos(target)) <= 4 then
        leg(p,{job='ems',patient=target},pos(target),'Treat patient')
    end
end,false)

RegisterCommand('quote',function(p,a)
    local owner,kind,price = tonumber(a[1]),a[2],math.tointeger(tonumber(a[3]))
    local cost = ({repair=40,clean=10})[kind]
    if role(p) ~= 'mechanic' or not owner or owner == p or not cost or not price
        or price <= cost or price > 450 or runs[owner] or quotes[owner]
        or distance(pos(p),pos(owner)) > 5 then return end
    local v = car(owner,nil,pos(p))
    if not v or distance(pos(owner),v.position) > 5 or (kind == 'repair' and v.health >= 1000) then return end
    quotes[owner] = {worker=p,car=v.id,price=price,cost=cost,kind=kind,start=GetGameTimer()}
    mark(owner,v.position,'Accept '..kind..' $'..price,'work:accept')
    tell(owner,'Hold at car to accept '..kind..' $'..price..' within 30 seconds')
end,false)

local function accept(owner,q)
    local p = q.worker
    local v = car(owner,q.car,pos(owner))
    local age = GetGameTimer()-q.start
    if age < 3000 then return tell(owner,'Review the quote for three seconds first') end
    if age > 30000 or not v or role(p) ~= 'mechanic'
        or distance(pos(p),v.position) > 5 or distance(pos(owner),v.position) > 5 then return end
    clear(owner)
    local id = reserve(p,q.price)
    if not id then return end
    local workerKey,ownerKey = account(p),account(owner)
    RemoveMoney(p,'bank',q.cost,id..':parts',function(_,err,dup)
        if err or dup then return tell(p,'Parts payment failed') end
        local function refund()
            if account(p) == workerKey then
                AddMoney(p,'bank',q.cost,id..':refund',function(_,e) if e then print(e) end end)
            end
        end
        if account(p) ~= workerKey or account(owner) ~= ownerKey or role(p) ~= 'mechanic'
            or not pos(p) or distance(pos(owner),pos(p)) > 6 or not car(owner,q.car,pos(p)) then return refund() end
        TransferMoney(owner,p,'bank',q.price,id..':bill',function(_,e,replay)
            if e then return refund() end
            if replay then return end
            if q.kind == 'repair' then SetVehicleEngineHealth(q.car,1000)
            elseif account(owner) == ownerKey then TriggerClientEvent('work:wash',owner,v.net) end
        end)
    end)
end

RegisterNetEvent('work:accept',function()
    local p = tonumber(source)
    if quotes[p] and pos(p) then accept(p,quotes[p]) end
end)

RegisterNetEvent('work:use',function()
    local p = tonumber(source)
    if not pos(p) then return end
    if quotes[p] then return end
    local job,r = role(p),runs[p]
    if r then
        if job == r.job and not r.meter and distance(pos(p),r.at) <= 5 then advance(p,r) end
        return
    end
    if offered(p) then return tell(p,'Take the pending taxi call first') end
    if not Depots[job] or distance(pos(p),Depots[job].desk) > 5 then return end
    if job == 'delivery' then leg(p,{job=job,index=1},Freight[1],'Deliver parcel 1')
    elseif job == 'taxi' then
        local i = math.random(#TaxiStops)
        leg(p,{job=job,destination=TaxiStops[i%#TaxiStops+1]},TaxiStops[i],'Collect passenger')
    else tell(p,'Use phone Services for calls, /quote for car services or /treat for EMS') end
end)

local function sample(p,r,now)
    local at = pos(p)
    if not at or role(p) ~= r.job or now-r.created > 900000 then return clear(p) end
    local net,seat = GetPlayerStatus(p)
    local driving = net ~= 0 and seat == -1
    if r.meter then
        local rider = r.call.from
        local passenger,seatIndex = GetPlayerStatus(rider)
        local riding = driving and passenger == net and seatIndex >= 0 and distance(at,pos(rider)) < 10
        if riding then
            if not r.boarded then r.start = now end
            r.boarded = now
        elseif not r.boarded and now-r.start > 90000 then
            return clear(p)
        elseif r.boarded and now-r.boarded > 5000 then
            finishFare(p,r)
            if runs[p] then clear(p) end
            return
        end
        driving = riding
    end
    local dt = now-r.sample
    local d = distance(at,r.last)
    if driving and net == r.net and dt > 0 and dt <= 3000 and d <= 3+dt*0.06 then
        r.meters = r.meters+d
    end
    r.last,r.sample,r.net = at,now,driving and net or nil
    if r.meter and driving and now >= (r.update or 0) then
        r.update = now+10000
        local msg = ('Meter %dm $%d'):format(math.floor(r.meters),fare(r.meters))
        tell(p,msg)
        tell(r.call.from,msg)
    end
    if r.job == 'ems' then
        local target = pos(r.patient or r.call.from)
        if not target then return clear(p) end
        if distance(at,target) > 4 then r.start = now end
        if distance(target,r.at) > 2 then
            r.at,r.start = target,now
            mark(p,target,'Treat patient')
        end
    end
end

local function reset(p)
    p = tonumber(p)
    if not p then return end
    clear(p)
    for owner,q in pairs(quotes) do if q.worker == p then clear(owner) end end
end
AddEventHandler('jobChanged',reset)
AddEventHandler('dutyChanged',reset)
AddEventHandler('playerDropped',function()
    local p = tonumber(source)
    reset(p)
    for id,c in pairs(calls) do
        if c.from == p or c.driver == p then
            if c.taken then clear(c.taken) end
            calls[id] = nil
        end
    end
    for worker,r in pairs(runs) do if r.patient == p then clear(worker) end end
end)

-- Only flag empty, stationary owned cars away from their online owners.
local parked = {}
local function scanParked(now)
    local occupied, seen = {}, {}
    for _,id in ipairs(GetPlayers()) do occupied[GetPlayerStatus(tonumber(id))] = true end
    for _,id in ipairs(GetPlayers()) do
        local owner = tonumber(id)
        local at = pos(owner)
        if at then
            for _,v in ipairs(exports.vimp:ListVehicles(owner)) do
                if v.state == 'out' and (v.net or 0) > 0 and not occupied[v.net]
                    and distance(at,v.position) >= 100 then
                    local old = parked[v.id]
                    if not old or distance(old.at,v.position) > 3 then
                        old = {at=v.position,since=now}
                    elseif now-old.since >= 600000 then
                        towRequest(owner,v.id,'Abandoned vehicle',true)
                    end
                    seen[v.id] = old
                end
            end
        end
    end
    parked = seen
end

CreateThread(function()
    local sync, scan = 0,0
    while true do
        Wait(1000)
        local now = GetGameTimer()
        for id,c in pairs(calls) do
            if not c.taken and (now >= c.expires or (c.driver and role(c.driver) ~= c.job)) then
                calls[id] = nil
            end
        end
        for p,q in pairs(quotes) do if now-q.start > 30000 then clear(p) end end
        for p,r in pairs(runs) do sample(p,r,now) end
        for _,id in ipairs(GetPlayers()) do
            local p = tonumber(id)
            if not points[p] and not runs[p] and not quotes[p] then
                local job = role(p)
                if Depots[job] then mark(p,Depots[job].desk,'Start '..job..' work') end
            end
        end
        if now >= scan and GetResourceState('lisan-garages') == 'started' then
            scan = now+30000
            scanParked(now)
        end
        if now >= sync and GetResourceState('lisan-business') == 'started' then
            sync = now+60000
            for _,order in ipairs(exports['lisan-business']:GetRestockOrders()) do restock(order) end
        end
    end
end)
