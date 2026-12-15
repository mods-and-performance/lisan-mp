local S = Social
local markers, busy = {}, {}
local function pot(r) return 'social:race:'..r.id end
local function mark(account,point,label)
    if markers[account] then exports.prompts:Remove(markers[account]); markers[account]=nil end
    local p=S.byAccount(account)
    if point and p then
        markers[account]=exports.prompts:AddFor(p,{coords={point.x,point.y,point.z},label=label,
            radius=8,marker=true,blip=true,bucket=0,hold=1,event='social:checkpoint'})
    end
end
local function joined(me)
    for r in S.each('race') do
        if r.state~='finished' and r.players[me] then return true end
    end
end
S.method('races.list',function(p,a,cb)
    local rows,me={},S.account(p)
    for r in S.each('race') do
        rows[#rows+1]={id=r.id,title=r.title,fee=r.fee,pot=r.pot,state=r.state,mine=r.owner==me,
            joined=r.players[me]~=nil,points=#r.points,results=r.results}
        if #rows==30 then break end
    end
    cb({rows=rows})
end)
S.method('races.create',function(p,a,cb)
    local title=S.text(a.text,60)
    local fee=math.tointeger(tonumber(a.fee))
    if not title or not fee or fee<0 or fee>100000 then return cb(nil,'Check title and entry fee') end
    cb({id=S.save({kind='race',owner=S.account(p),title=title,fee=fee,points={},players={},pot=0,
        state='draft',results={},expires=S.now()+1800}).id})
end)
local joining={}
S.method('races.act',function(p,a,cb)
    local r,me=S.find(a.id,'race'),S.account(p)
    if not r or busy[r.id] then return cb(nil,'Race unavailable') end
    if a.op=='join' and r.state=='open' and not joined(me) and not joining[me] then
        busy[r.id],joining[me]=true,true
        local name=S.name(p)
        local function paid(_,err)
            busy[r.id],joining[me]=nil,nil
            if err then return cb(nil,err) end
            r.pot=r.pot+r.fee
            r.serial=(r.serial or 0)+1
            r.players[me]={name=name,next=1,receipt=r.serial}
            S.save(r)
            mark(me,r.points[1],'Starting line')
            cb({})
        end
        if r.fee==0 then return paid() end
        return TransferAccountMoney(me,pot(r),'bank',r.fee,S.req('entry'),paid)
    end
    if me~=r.owner then return cb(nil,'Host only') end
    if r.state=='draft' and a.op=='point' and #r.points<32 and DoesEntityExist(p) and S.bucket(p)==0 then
        local here=S.pos(p)
        if #r.points>0 and S.dist(here,r.points[#r.points])<20 then return cb(nil,'Move at least 20 metres') end
        r.points[#r.points+1]=here
    elseif r.state=='draft' and a.op=='publish' and #r.points>=2 then r.state='open'
    elseif r.state=='open' and a.op=='start' and next(r.players) then
        for acc in pairs(r.players) do
            local id=S.byAccount(acc)
            if not id or not DoesEntityExist(id) or S.bucket(id)~=0 or S.dist(S.pos(id),r.points[1])>8 then
                return cb(nil,'All entrants must be at the start')
            end
        end
        r.state,r.start,r.expires='countdown',S.ms()+5000,S.now()+900
    else return cb(nil,'Check course and entrants') end
    S.save(r)
    cb({})
end)
local function settle(r)
    r.state='finished'
    local payouts={}
    for acc in pairs(r.players) do
        mark(acc)
        if not r.winner then payouts[acc]=r.fee end
    end
    if r.winner then payouts[r.winner]=r.pot end
    r.payouts=payouts
    S.save(r)
end
local function tick(r,now)
    if busy[r.id] then return end
    if r.state=='finished' then
        for acc,n in pairs(r.payouts or {}) do
            if n==0 then r.payouts[acc]=nil
            else
                busy[r.id]=true
                return TransferAccountMoney(pot(r),acc,'bank',n,'race:'..r.id..':'..r.players[acc].receipt,function(_,err)
                    busy[r.id]=nil
                    if not err then r.payouts[acc]=nil; S.save(r) end
                end)
            end
        end
        return
    end
    if now>=r.expires then return settle(r) end
    if r.state=='countdown' then
        local left=math.ceil((r.start-S.ms())/1000)
        for acc in pairs(r.players) do
            local message=left>0 and tostring(left) or 'Go!'
            S.notifyAccount(acc,{kind='social',title=r.title,body=message},message)
        end
        if left>0 then return end
        r.state='running'
    end
    if r.state~='running' then return end
    local pending=false
    for acc,runner in pairs(r.players) do
        local p=S.byAccount(acc)
        if not runner.time and p and DoesEntityExist(p) and S.bucket(p)==0 and S.dist(S.pos(p),r.points[runner.next])<=8 then
            runner.next=runner.next+1
            mark(acc,r.points[runner.next],'Checkpoint '..runner.next)
            if runner.next>#r.points then
                runner.time=S.ms()-r.start
                r.winner=r.winner or acc
                r.results[#r.results+1]={name=runner.name,ms=runner.time}
                S.say(p,'Finished in '..runner.time..' ms')
                S.save(r)
            end
        end
        if not runner.time then pending=true end
    end
    if not pending then settle(r) end
end
-- Sample moving entrants between the one-second countdown and settlement ticks.
CreateThread(function()
    while true do
        Wait(100)
        if S.ready then
            for r in S.each('race') do
                if r.state=='running' then tick(r,S.now()) end
            end
        end
    end
end)
S.tickers[#S.tickers+1]=function(now)
    for r in S.each('race') do tick(r,now) end
end
S.loaders[#S.loaders+1]=function(done)
    for r in S.each('race') do
        if r.state=='countdown' or r.state=='running' then settle(r) end
    end
    done()
end
