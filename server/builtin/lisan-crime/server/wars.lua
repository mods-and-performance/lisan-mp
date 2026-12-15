-- One challenge or war at a time. Journal each transfer intent before moving
-- money. Retrying the same war id and leg is safe across resource restarts.
local war, offer, ready, busy
local function tell(player, text)
    TriggerClientEvent('chat:addMessage', player, {args={'Crew war', text}})
    TriggerClientEvent('lisan-phone:notify', player, {
        kind='message', from='Crew war', fromAccount='crew:war', preview=text,
    })
end

local function broadcast(w, text)
    for _, id in ipairs({w.a,w.b}) do
        for _, member in ipairs(exports.vimp:GetCrewMembers(id) or {}) do
            if member.source then tell(member.source, text) end
        end
    end
end

local function summary(w)
    return ('Crew %d vs %d | %d-%d | $%d each | %s'):format(
        w.a,w.b,w.sa,w.sb,w.stake,w.result or w.stage)
end

local function persist(w, done)
    MySQL.update('UPDATE crime_wars SET data=?, finished=? WHERE id=?',
        {json.encode(w), w.stage=='done' and 1 or 0, w.id}, function(n, err)
            if err or n~=1 then
                print('[crew war] save failed: '..tostring(err))
                if done then busy=false end
                return
            end
            if done then done() end
        end)
end

local function advance()
    local w=war
    if not w or busy then return end
    if w.stage=='active' then
        if os.time()<w.expires then return end
        if w.sa==w.sb then
            w.result='draw'
            w.stage='refundBoth'
        else
            local first=w.sa>w.sb
            w.result='winner '..(first and w.a or w.b)
            w.winner=first and w.left or w.right
            w.stage='payout'
        end
    end
    busy=true
    persist(w,function()
        if w.stage=='done' then
            war,busy=nil,false
            broadcast(w,summary(w))
            return
        end
        local pot='crew-war:'..w.id
        local legs={
            first={w.left,pot,'second'}, second={w.right,pot,'active'},
            refundBoth={pot,w.right,'refund'}, refund={pot,w.left,'done'},
            payout={pot,w.winner,'done'},
        }
        local leg=legs[w.stage]
        TransferAccountMoney(leg[1],leg[2],'bank',w.stage=='payout' and 2*w.stake or w.stake,
            pot..':'..w.stage,function(_,err)
                if err then
                    if w.stage~='first' and w.stage~='second' then
                        busy=false -- retry outstanding credits on the next tick
                        print('[crew war] settlement pending: '..tostring(err))
                        return
                    end
                    w.result='funding failed'
                    w.stage=w.stage=='first' and 'done' or 'refund'
                else
                    w.stage=leg[3]
                end
                if w.stage=='active' then
                    w.expires=os.time()+900
                    persist(w,function()
                        busy=false
                        broadcast(w,summary(w)..' | 15 minutes')
                    end)
                else
                    busy=false
                    advance()
                end
            end)
    end)
end

local function score(id, opponent, points)
    local w=war
    if not w or w.stage~='active' or os.time()>=w.expires then return end
    if id==w.a and (not opponent or opponent==w.b) then w.sa=w.sa+points
    elseif id==w.b and (not opponent or opponent==w.a) then w.sb=w.sb+points
    else return end
    persist(w)
end

AddEventHandler('crime:creditedKill',function(killer,victim)
    local a,b=exports.vimp:GetCrew(killer),exports.vimp:GetCrew(victim)
    if a and b then score(a.id,b.id,1) end
end)
AddEventHandler('crime:turfCaptured',function(_,id) score(id,nil,3) end)

RegisterCommand('war',function(src,args)
    if src<=0 then return end
    if not ready then return tell(src,'War database unavailable') end
    if offer and offer.untilTime<=os.time() then offer=nil end
    local cmd=args[1] or 'status'
    if cmd=='id' then
        local mine=exports.vimp:GetCrew(src)
        return tell(src,mine and ('Your crew ID is '..mine.id) or 'Join a crew first')
    end
    if cmd=='history' then
        return MySQL.query('SELECT data FROM crime_wars WHERE finished=1 ORDER BY id DESC LIMIT 10',{},function(rows)
            if not rows or #rows==0 then return tell(src,'No completed wars') end
            for _,row in ipairs(rows) do tell(src,summary(json.decode(row.data))) end
        end)
    end
    if cmd=='status' then
        local w=war or offer
        if not w then return tell(src,'No war. /war declare <crew id> <stake>') end
        return tell(src,summary(w)..(' | %ds left'):format(math.max(0,(w.expires or w.untilTime or os.time())-os.time())))
    end
    local crew=exports.vimp:GetCrew(src)
    local account=GetPlayerAccount(src)
    if not crew or crew.rank~='leader' or not account then return tell(src,'Crew leader required') end
    if war or busy then return tell(src,'War already underway') end
    if cmd=='declare' then
        local id,stake=math.tointeger(args[2]),math.tointeger(args[3])
        if offer or not id or id<=0 or id>4294967295 or id==crew.id or not stake or stake<1 or stake>100000
            or not exports.vimp:GetCrewMembers(id) then
            return tell(src,'Need a free slot, another crew and a $1-$100000 stake')
        end
        offer={a=crew.id,b=id,left=account,stake=stake,sa=0,sb=0,stage='challenge',untilTime=os.time()+120,leader=src}
        return broadcast(offer,summary(offer)..' | /war accept within 120s')
    end
    if not offer or crew.id~=offer.b then return tell(src,'No incoming challenge') end
    if cmd=='decline' then
        local old=offer
        offer=nil
        return broadcast(old,'Challenge declined')
    end
    if cmd~='accept' then return tell(src,'/war accept or /war decline') end
    local other=exports.vimp:GetCrew(offer.leader)
    if not other or other.id~=offer.a or other.rank~='leader' or GetPlayerAccount(offer.leader)~=offer.left
        or account==offer.left then
        offer=nil
        return tell(src,'Challenge no longer valid')
    end
    local w=offer
    offer,busy=nil,true
    w.right,w.stage=account,'first'
    MySQL.insert('INSERT INTO crime_wars(data,finished) VALUES (?,0)',{json.encode(w)},function(id,err)
        busy=false
        if err or not id then return broadcast(w,'Could not start war') end
        w.id,war=id,w
        advance()
    end)
end,false)

MySQL.rawExecute([[CREATE TABLE IF NOT EXISTS crime_wars (
    id INTEGER PRIMARY KEY AUTOINCREMENT, data TEXT NOT NULL, finished INTEGER NOT NULL
)]],{},function(_,err)
    if err then return end
    MySQL.query('SELECT id,data FROM crime_wars WHERE finished=0 ORDER BY id LIMIT 1',{},function(rows,e)
        if e or not rows then return end
        if rows[1] then
            war=json.decode(rows[1].data)
            war.id=rows[1].id
        end
        ready=true
        advance()
    end)
end)
CreateThread(function()
    while true do Wait(1000) advance() end
end)
