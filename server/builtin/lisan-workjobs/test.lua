now, bank, events, api = 0, {}, {}, {}
function GetGameTimer() return now end
function GetPlayerName(p) return 'player'..p end
function GetPlayerIdentifierByType(p) return 'license:'..p end
function GetPlayerRoutingBucket(p) return p == 4 and 1 or 0 end
function DoesEntityExist(p) return p <= 6 end
x = {0,100,25,1,3,4}
function GetEntityCoords(p) return {x=x[p],y=0,z=0} end
function GetResourceState() return 'missing' end
function TriggerClientEvent() end
function RegisterNetEvent(k,fn) events[k]=fn end
function AddEventHandler(k,fn) events[k]=fn end
function RegisterCommand(k,fn) events[k]=fn end
function CreateThread(fn) events.tick=coroutine.create(fn) end
function Wait() coroutine.yield() end
function GetPlayers() return {} end
function GetPlayerStatus(p) return 7, p == 3 and -1 or 0, 90 end
function AddMoney(p,w,n,k,cb)
    assert(w=='bank' and not bank[k])
    bank[k]=n
    cb(n)
end
function TransferMoney(p,to,w,n,k,cb)
    assert(p==1 and to==3)
    AddMoney(to,w,n,k,cb)
end
exports = setmetatable({
    prompts={AddFor=function() return 1 end,Remove=function() end},
    ['lisan-jobs']={
        GetPlayersWithJob=function() return {1,2,3,4,5,6} end,
        GetJob=function(_,p) return {name=p==6 and 'ems' or 'taxi',onDuty=p~=5} end
    }
},{__call=function(_,k,fn) api[k]=fn end})
