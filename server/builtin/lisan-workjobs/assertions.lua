local function tick()
    local ok,err=coroutine.resume(events.tick)
    assert(ok,err)
end
tick()
api.Services(1,'taxi')
assert(#api.Services(2,'list').rows==0)
assert(not api.Services(4,'list').rows)
assert(#api.Services(5,'list').rows==0)
local call=api.Services(3,'list').rows[1]
assert(call and api.Services(2,'take',call.id).message=='Call unavailable')
api.Services(3,'take',call.id)
x[3],source=0,3
events['work:use']()
events.endfare(3)
assert(next(bank)==nil)
for i=1,17 do
    now=now+1000
    x[3]=i*10
    x[1]=x[3]
    tick()
end
events.endfare(3)
local _,amount=next(bank)
assert(amount==89,tostring(amount))
events.endfare(3)
local function treatment()
    x[6]=x[1]
    events.treat(6,{'1'})
    source=6
    now=now+6000
    events['work:use']()
end
treatment()
treatment()
local total=0
for _,n in pairs(bank) do total=total+n end
assert(total==209)
for i=1,7 do
    now=now+31000
    api.Services(1,'taxi')
    local row=api.Services(3,'list').rows[1]
    api.Services(3,'take',row.id)
    source=3
    events['work:use']()
    for j=1,17 do
        now=now+1000
        x[3]=x[3]+10
        x[1]=x[3]
        tick()
    end
    events.endfare(3)
end
total=0
for _,n in pairs(bank) do total=total+n end
assert(total==6*89+120,tostring(total))

-- A jump to the parcel marker cannot pay. Driving each leg and checking
-- in twice at the final marker pays only once.
local position,job = Depots.delivery.desk,'delivery'
function GetEntityCoords() return {x=position[1],y=position[2],z=position[3]} end
function GetPlayerStatus(p) return p==2 and 9 or 0,-1,150 end
exports['lisan-jobs'].GetJob=function(_,p) return {name=job,onDuty=p==2} end
source=2
events['work:use']()
local before=total
local function balance()
    local sum=0
    for _,n in pairs(bank) do sum=sum+n end
    return sum
end
position=Freight[1]
now=now+12000
tick()
events['work:use']()
assert(balance()==before)
events.stopwork(2)
position=Depots.delivery.desk
events['work:use']()
local function drive(to)
    local from=position
    for i=0,20 do
        position={}
        for j=1,3 do position[j]=from[j]+(to[j]-from[j])*i/20 end
        now=now+1000
        tick()
    end
    events['work:use']()
end
for _,stop in ipairs(Freight) do drive(stop) end
events['work:use']()
assert(balance()==before+300)

local order={id=22,counter={x=120,y=210,z=10},name='Shop',cost=400}
function GetResourceState(name) return name=='lisan-business' and 'started' or 'missing' end
exports['lisan-business']={
    GetRestockOrders=function() return {order} end,
    CompleteRestock=function(_,id,p) return id==22 and p==2 end
}
events.businessRestockRequested(order)
events.businessRestockRequested(order)
local rows=api.Services(2,'list').rows
assert(#rows==1)
api.Services(2,'take',rows[1].id)
position=Depots.delivery.desk
events['work:use']()
drive({120,210,10})
assert(bank['work:restock:22']==100)

job='mechanic'
local fixed,parts,bill
exports.vimp={ListVehicles=function() return {{id=55,net=8,state='out',position=position,health=500}} end}
function RemoveMoney(p,w,n,k,cb) assert(p==2) parts=n cb(0) end
function TransferMoney(p,to,w,n,k,cb) assert(p==1 and to==2) bill=n cb(0) end
function SetVehicleEngineHealth(id,h) assert(id==55 and h==1000) fixed=true end
events.quote(2,{'1','repair','90'})
assert(not parts)
source=1
now=now+4000
events['work:use']()
assert(not parts)
events['work:accept']()
assert(parts==40 and bill==90 and fixed)

job='tow'
function GetResourceState(name) return name=='lisan-garages' and 'started' or 'missing' end
local impounded
exports['lisan-garages']={Impound=function(_,officer,id) impounded=id return true end}
assert(api.RequestTow(1,55,'Illegal parking'))
local tow=api.Services(2,'list').rows[1]
api.Services(2,'take',tow.id)
source=2
events['work:use']()
assert(impounded==55)
local initial=balance()
drive(Depots.tow.desk)
assert(balance()==initial+150)
