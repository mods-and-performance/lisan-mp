local S = Social
local busy = {}
local function escrow(r) return 'social:market:'..r.id end
local function finish(r,cb)
    busy[r.id] = true
    local sold = r.delivered
    TransferAccountMoney(escrow(r),sold and r.owner or r.buyer,'bank',
        sold and r.price-r.fee or r.price,'market:finish:'..r.id,function(_,err)
            busy[r.id] = nil
            if not err then r.deleted=true; S.save(r) end
            cb({},err)
        end)
end
S.method('market.create',function(p,a,cb)
    local price = math.tointeger(tonumber(a.price))
    local item = S.text(a.text,50)
    if not price or price<2 or price>100000000 or not item then return cb(nil,'Check item and price') end
    local r = {kind='listing',owner=S.account(p),name=S.name(p),price=price,fee=math.max(1,price//20),item=item}
    local function list() cb({id=S.save(r).id}) end
    if a.vehicle then
        for _,v in ipairs(exports.vimp:ListVehicles(p)) do
            if v.id==tonumber(item) and v.state=='stored' then
                r.vehicle=v.id
                r.item='Car #'..v.id..' '..v.plate
                return list()
            end
        end
        return cb(nil,'Choose a stored car ID')
    end
    exports.vimp:GetItemCount(p,item,function(n)
        if not n or n<1 then return cb(nil,'Item unavailable') end
        list()
    end)
end)
S.method('market.list',function(p,a,cb)
    local rows,me = {},S.account(p)
    for r in S.each('listing') do
        if not r.buyer or r.owner==me or r.buyer==me then
            rows[#rows+1]={id=r.id,item=r.item,price=r.price,fee=r.fee,seller=r.name,buyer=r.buyerName,
                mine=r.owner==me,confirmed=(r.owner==me and r.sellerOK) or (r.buyer==me and r.buyerOK)}
        end
    end
    cb({rows=rows})
end)
S.method('market.act',function(p,a,cb)
    local r,me = S.find(a.id,'listing'),S.account(p)
    if not r or busy[r.id] then return cb(nil,'Listing unavailable') end
    if r.demo then
        if a.op~='reserve' then return cb(nil,'Choose the free postcard') end
        busy[r.id]=true
        return exports.vimp:AddItem(p,r.item,1,'demo:postcard:'..me,function(ok,err)
            busy[r.id]=nil
            if not ok then return cb(nil,err or 'Inventory full') end
            r.deleted=true
            cb({})
        end)
    end
    if a.op=='reserve' and not r.buyer and me~=r.owner then
        busy[r.id]=true
        local name=S.name(p)
        return TransferAccountMoney(me,escrow(r),'bank',r.price,S.req('reserve'),function(_,err)
            busy[r.id]=nil
            if err then return cb(nil,err) end
            r.buyer,r.buyerName,r.untilAt=me,name,S.now()+900
            S.save(r)
            S.notifyAccount(r.owner,{kind='social',title='Reserved',body=name..' wants '..r.item})
            cb({})
        end)
    end
    if me~=r.owner and me~=r.buyer then return cb(nil,'Not your listing') end
    if r.delivered or (r.untilAt and S.now()>=r.untilAt) then return finish(r,cb) end
    if a.op=='cancel' then
        if r.buyer then return finish(r,cb) end
        r.deleted=true
        S.save(r)
        return cb({})
    end
    local seller,buyer=S.byAccount(r.owner),S.byAccount(r.buyer)
    if a.op~='confirm' or not seller or not buyer or not S.near(seller,buyer,5) then
        return cb(nil,'Meet within five metres')
    end
    if not r.confirmUntil or S.now()>r.confirmUntil then
        r.sellerOK,r.buyerOK,r.confirmUntil=false,false,S.now()+30
    end
    if me==r.owner then r.sellerOK=true else r.buyerOK=true end
    if not (r.sellerOK and r.buyerOK) then return cb({}) end
    busy[r.id]=true
    local function delivered(ok)
        r.delivered=ok or false
        S.save(r)
        finish(r,function(data,err) cb(data,err or (not ok and 'Handover failed, refunded' or nil)) end)
    end
    if r.vehicle then
        if S.started('lisan-garages') then return delivered(exports['lisan-garages']:SellStoredVehicle(seller,r.vehicle,buyer)) end
        return delivered(exports.vimp:TransferVehicle(seller,r.vehicle,buyer))
    end
    exports.vimp:MoveItem(seller,buyer,r.item,1,'market:item:'..r.id,delivered)
end)
S.tickers[#S.tickers+1]=function(now)
    for r in S.each('listing') do
        if r.confirmUntil and now>r.confirmUntil then r.sellerOK,r.buyerOK=nil,nil end
        if r.buyer and not busy[r.id] and (r.delivered or now>=r.untilAt) then finish(r,function() end) end
    end
end
