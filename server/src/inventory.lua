local call = __host.inventory_call
local function invoke(op,a,b,item,n,id,cb)
    call(op,tostring(a),tostring(b),item,n,id,cb or function() end)
end
local api = {}
__host.inventory = api
function api.RegisterItem(name,label,weight,stackable,cb)
    invoke('register',label,stackable,name,weight,'',cb)
end
function api.AddItem(inv,item,n,id,cb) invoke('add','',inv,item,n,id,cb) end
function api.RemoveItem(inv,item,n,id,cb) invoke('remove',inv,'',item,n,id,cb) end
function api.MoveItem(from,to,item,n,id,cb) invoke('move',from,to,item,n,id,cb) end
function api.GetItemCount(inv,item,cb) invoke('count',inv,'',item,0,'',cb) end
function api.CanCarry(inv,item,n,cb) invoke('carry','',inv,item,n,'',cb) end
function api.GiveKeys(owner,car,target,cb) invoke('give',owner,target,'',car,'',cb) end
function api.RemoveKeys(owner,car,target,cb) invoke('revoke',owner,target,'',car,'',cb) end
function api.HasKeys(player,car,cb) invoke('keys',player,'','',car,'',cb) end
function api.SetVehicleLocked(player,car,locked,cb) invoke('lock',player,locked,'',car,'',cb) end
function api.OpenInventory(player,cb) invoke('open',player,'','',0,'',cb) end
function api.TrunkMove(player,car,direction,item,id,cb)
    local op = (direction == 'deposit' or direction == 'withdraw') and direction or 'invalid'
    invoke(op,player,car,item,1,id,cb)
end
