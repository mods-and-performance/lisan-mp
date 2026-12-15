local groups, names, byId = {}, {}, {}
for _, item in ipairs(json.decode(assert(LoadResourceFile(GetCurrentResourceName(),'data/furniture.json')))) do
    if not groups[item.category] then
        groups[item.category] = {}
        names[#names+1] = item.category
    end
    table.insert(groups[item.category],item)
    byId[item.id] = item
end
names[#names+1] = 'placed'
local cat, index, last, previous = 1, 1, 0, 0
local steps, snap, fine = {0,15,45,90}, 1, false
local token, cash, limit, proxy, message, ghost, confirm, waiting
local ready = false
RegisterNUICallback('editorMounted',function(_,cb)
    ready = true
    cb({})
end)
local function clearGhost()
    ghost = nil
    BuildFrame('',0,0,0,0,false)
end
local function close(reason)
    clearGhost()
    token, confirm, waiting = nil,nil,nil
    SendNUIMessage({open=false,notice=reason or ''})
end
RegisterNetEvent('build:close',close)
RegisterNetEvent('build:view',function(id,balance,cap,rows,test,msg)
    clearGhost()
    token,cash,limit,proxy,message = id,balance,cap,test,msg
    groups.placed = rows
    index = math.max(1, math.min(index,#groups[names[cat]]))
    confirm,waiting,last = nil,nil,nil
end)
AddEventHandler('onResourceStop',function(res)
    if res == GetCurrentResourceName() then close() end
end)

local function submit(action,key)
    local g = ghost or {}
    TriggerServerEvent('build:edit',token,action,key,g.x,g.y,g.z,g.yaw)
    clearGhost()
    waiting,confirm,message = true,nil,'Saving...'
end

local function show()
    local name = names[cat]
    local list = groups[name]
    local rows = {}
    local start = math.max(1,math.min(index-3,#list-6))
    for i=start,math.min(#list,start+6) do
        local r = list[i]
        local placed = name == 'placed'
        local item = placed and byId[r[2]] or r
        local label = placed and (item.label .. ' #' .. r[1]) or item.label
        rows[#rows+1] = {label=label,price=placed and r[7] or item.price,active=i==index,
            locked=not placed and not item.verified and not proxy}
    end
    local note = message
    if ghost then
        note = ('%s  /  %s  /  %.0f deg  /  Z %.2f'):format(fine and 'Fine' or 'Coarse',
            steps[snap]==0 and 'Free' or ('Snap '..steps[snap]), math.deg(ghost.yaw), ghost.z)
        if ghost.status ~= 1 then note = ghost.status == -1 and 'Preview failed' or 'Loading preview...' end
    end
    if confirm then note = ('Refund $%d for %s?'):format(confirm.price,confirm.text) end
    SendNUIMessage({open=true,category=name,rows=rows,balance=cash,count=#groups.placed,
        limit=limit,proxy=proxy,note=note,editing=ghost~=nil,confirm=confirm~=nil,waiting=waiting or false})
end

local function begin(row,placed,yaw)
    if placed then
        ghost = {id=row[1],model=row[8],x=row[3],y=row[4],z=row[5],yaw=row[6]}
    elseif row.verified or proxy then
        local p = GetEntityCoords(PlayerPedId(),false)
        ghost = {item=row.id,model=row.verified and row.model or '69A90EE1885248A2',
            x=p.x-2*math.sin(yaw),y=p.y+2*math.cos(yaw),z=p.z,yaw=0}
    else message = 'Model unverified' end
end

local function frame()
    local now = GetGameTimer()
    local dt = math.min(.05,math.max(0,(now-previous)/1000))
    previous = now
    local g = ghost or {}
    local b,dx,dy,dz,yaw,_,status = BuildFrame(g.model or '',g.x or 0,g.y or 0,g.z or 0,g.yaw or 0,false)
    local pressed = last and (b & ~last) or 0
    last = b
    local function hit(mask) return pressed & mask ~= 0 end
    local accept,back = hit(4096),hit(8192)
    local placed = names[cat]=='placed'
    local list = groups[names[cat]]
    local row = list[index]
    if waiting then
        if back then close() end
        return
    end
    if back then
        if confirm then confirm=nil
        elseif ghost then clearGhost()
        else submit('exit') close() end
    elseif confirm then
        if accept then submit(confirm.action,confirm.id) end
    elseif ghost then
        g.status = status
        if hit(16384) then fine = not fine end
        if hit(32768) then snap = snap%#steps+1 end
        local step = dt*(fine and .22 or 1.8)
        g.x = g.x + (dx*math.cos(yaw)-dy*math.sin(yaw))*step
        g.y = g.y + (dx*math.sin(yaw)+dy*math.cos(yaw))*step
        g.z = g.z + dz*step
        if hit(64) then
            local _,_,_,_,_,snapped = BuildFrame(g.model,g.x,g.y,g.z,g.yaw,true)
            g.z = snapped
        end
        local deg = steps[snap]
        local turn = deg==0 and b or pressed
        local direction = ((turn & 256 ~= 0) and 1 or 0)-((turn & 512 ~= 0) and 1 or 0)
        if deg>0 then
            local unit = math.rad(deg)
            g.yaw = (math.floor(g.yaw/unit+.5)+direction)*unit
        else g.yaw = g.yaw+direction*step end
        g.yaw = g.yaw % (2*math.pi)
        if accept and status == 1 then submit(g.id and 'move' or 'buy',g.id or g.item) end
    elseif hit(4) or hit(8) then
        cat,index,message = (cat-1+(hit(4) and -1 or 1))%#names+1,1,''
    elseif #list>0 then
        if hit(1) or hit(2) then index = (index-1+(hit(1) and -1 or 1))%#list+1
        elseif accept then begin(row,placed,yaw)
        elseif placed and hit(128) then confirm={action='delete',id=row[1],price=row[7],text='this piece'}
        elseif placed and hit(32) then
            local sum = 0
            for _,r in ipairs(list) do sum = sum+r[7] end
            confirm={action='clear',price=sum,text='all furniture'}
        end
    end
end

CreateThread(function()
    local nextDraw = 0
    while true do
        if token and ready then
            frame()
            if token and GetGameTimer() >= nextDraw then
                show()
                nextDraw = GetGameTimer()+80
            end
        end
        Wait(token and ready and 0 or 500)
    end
end)
