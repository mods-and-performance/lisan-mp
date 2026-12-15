local S = Social
local records, byKind, last = {}, {}, 0
local function index(row)
    records[row.id] = row
    local rows = byKind[row.kind] or {}
    byKind[row.kind] = rows
    rows[#rows+1] = row
end
S.schema[#S.schema+1] = 'CREATE TABLE IF NOT EXISTS social_records(id INTEGER PRIMARY KEY, body TEXT NOT NULL);'
function S.save(row)
    if not row.id then
        last = last + 1
        row.id = last
        index(row)
    end
    if row.demo then return row end
    S.exec('INSERT OR REPLACE INTO social_records VALUES (?,?)',{row.id,json.encode(row)})
    return row
end
function S.find(id,kind)
    local row = records[tonumber(id)]
    if row and row.kind == kind and not row.deleted then return row end
end
function S.each(kind)
    local rows = byKind[kind] or {}
    local i = #rows+1
    return function()
        while i > 1 do
            i = i-1
            local row = rows[i]
            if not row.deleted then return row end
        end
    end
end
S.loaders[#S.loaders+1] = function(done)
    S.query('SELECT * FROM social_records ORDER BY id',{},function(rows)
        for _,r in ipairs(rows) do
            index(json.decode(r.body))
            last = math.max(last,r.id)
        end
        -- Session-only records never overwrite persistent IDs or survive disabling demo mode.
        if GetConvar('phone_demo','0') == '1' then
            index({id=-1,demo=true,kind='post',owner='demo:rosa',name='Rosa',at=S.now(),
                body='Welcome to Bayline! Introduce yourself or share a map photo.',likes={},reports={}})
            index({id=-2,demo=true,kind='event',title='Welcome meetup at the pier',at=S.now()+3600,guests={}})
            exports.vimp:RegisterItem('postcard','Welcome postcard',1,true,function(ok)
                if ok then
                    index({id=-3,demo=true,kind='listing',item='postcard',owner='demo:leo',name='Leo',price=0,fee=0})
                end
                done()
            end)
            return
        end
        done()
    end)
end

local function photo(id)
    local r = S.find(id,'photo')
    if r then return {id=r.id,x=r.x,y=r.y,z=r.z,heading=r.heading,at=r.at} end
end
exports('GetPhoto',photo)
S.method('gallery.get',function(p,a,cb) cb(photo(a.id) or {}) end)
S.method('gallery.snap',function(p,a,cb)
    if not DoesEntityExist(p) then return cb(nil,'Position unavailable') end
    local r = S.pos(p)
    r.kind,r.owner,r.at,r.heading = 'photo',S.account(p),S.now(),(tonumber(a.heading) or 0)%360
    cb(photo(S.save(r).id))
end)
S.method('gallery.list',function(p,a,cb)
    local rows = {}
    for r in S.each('photo') do
        if r.owner == S.account(p) then rows[#rows+1] = photo(r.id) end
        if #rows == 30 then break end
    end
    cb({rows=rows})
end)

local function profile(owner)
    for r in S.each('profile') do if r.owner == owner then return r end end
    return {kind='profile',owner=owner}
end
S.method('feed.profile',function(p,a,cb)
    local r = profile(S.account(p))
    local bio,err = S.text(a.text,100)
    if not bio then return cb(nil,err) end
    r.bio = bio
    S.save(r)
    cb({})
end)
S.method('feed.post',function(p,a,cb)
    local body,err = S.text(a.text,280)
    if not body then return cb(nil,err) end
    local image = S.find(a.photo,'photo')
    if a.photo and (not image or image.owner ~= S.account(p)) then return cb(nil,'Choose your own photo') end
    local parent = S.find(a.parent,'post')
    if a.parent and (not parent or parent.parent) then return cb(nil,'Post unavailable') end
    local r = S.save({kind='post',owner=S.account(p),name=S.name(p),body=body,at=S.now(),
        demo=parent and parent.demo,parent=parent and parent.id,photo=image and image.id,likes={},reports={}})
    cb({id=r.id})
end)
for _,op in ipairs({'like','report','delete'}) do
    S.method('feed.'..op,function(p,a,cb)
        local r,me = S.find(a.id,'post'),S.account(p)
        if not r then return cb(nil,'Post unavailable') end
        if op == 'delete' then
            if r.owner ~= me and not S.isModerator(p) then return cb(nil,'Permission denied') end
            r.deleted = true
        elseif op == 'report' then r.reports[me] = true
        else r.likes[me] = not r.likes[me] or nil end
        S.save(r)
        cb({})
    end)
end
local function count(t)
    local n = 0
    for _ in pairs(t) do n = n+1 end
    return n
end
S.method('feed.list',function(p,a,cb)
    local rows,mod = {},S.isModerator(p)
    local author = S.find(a.author,'post')
    for r in S.each('post') do
        if (not author or r.owner == author.owner) and (not r.parent or S.find(r.parent,'post')) then
            rows[#rows+1] = {id=r.id,name=r.name,bio=profile(r.owner).bio,at=r.at,body=r.body,parent=r.parent,
                photo=photo(r.photo),likes=count(r.likes),reports=mod and count(r.reports) or nil,
                canDelete=mod or r.owner==S.account(p)}
        end
        if #rows == 30 then break end
    end
    cb({rows=rows})
end)

local function event(title,at,owner)
    return S.save({kind='event',title=title,at=at,guests=owner and {[owner]=true} or {}})
end
S.method('events.party',function(p,a,cb)
    if not S.started('lisan-property') then return cb(nil,'Homes unavailable') end
    local homes=exports['lisan-property']
    local id=homes:GetInside(p)
    if not id or homes:GetOwnerAccount(id)~=S.account(p) then return cb(nil,'Enter your own home first') end
    TriggerEvent('housePartyStarted',id,p)
    cb({})
end)
AddEventHandler('housePartyStarted',function(id)
    if S.ready then event('House party - '..tostring(id),S.now()) end
end)
S.method('events.create',function(p,a,cb)
    local title,err = S.text(a.text,80)
    local minutes = math.tointeger(tonumber(a.minutes))
    if not title or not minutes or minutes<1 or minutes>43200 then return cb(nil,err or 'Use 1-43200 minutes') end
    cb({id=event(title,S.now()+minutes*60,S.account(p)).id})
end)
S.method('events.rsvp',function(p,a,cb)
    local r,me = S.find(a.id,'event'),S.account(p)
    if not r or r.at <= S.now() then return cb(nil,'Event has started') end
    r.guests[me] = not r.guests[me] or nil
    S.save(r)
    cb({})
end)
S.method('events.list',function(p,a,cb)
    local rows = {}
    for r in S.each('event') do
        if r.at > S.now()-3600 then
            rows[#rows+1]={title=r.title,id=r.id,at=r.at,going=r.guests[S.account(p)],guests=count(r.guests)}
        end
    end
    table.sort(rows,function(a,b) return a.at<b.at end)
    if S.started('lisan-property') then
        for _,home in ipairs(exports['lisan-property']:ListProperties(p)) do
            if home.openHouse then rows[#rows+1]={title='Open house - '..home.name} end
        end
    end
    cb({rows=rows})
end)
S.tickers[#S.tickers+1] = function(now)
    for r in S.each('event') do
        if not r.reminded and now >= r.at-60 and now <= r.at then
            for acc in pairs(r.guests) do S.notifyAccount(acc,{kind='social',title='Starting soon',body=r.title},r.title..' starts soon') end
            r.reminded=true
            S.save(r)
        end
    end
end
