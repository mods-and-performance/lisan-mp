-- Shared by both VMs. Handles are garage ids on the server and entity handles on the client.
local host = __host
local function change(car, offset, bytes)
    local old = host.vehicle(car)
    if not old then return false end
    return host.vehicle(car, old:sub(1, offset) .. bytes .. old:sub(offset + #bytes + 1)) ~= nil
end
function GetVehicleNumberPlateText(car)
    return (host.vehicle(car) or ''):sub(1,8):gsub('%z+$','') .. ''
end
function SetVehicleNumberPlateText(car, text)
    if #text > 8 or text:find('[^ -~]') then return false end
    return change(car, 0, string.pack('c8', text))
end
function GetVehicleColours(car)
    local b = host.vehicle(car)
    if not b then return 0,0 end
    local a,c = string.unpack('<I4I4', b, 21)
    return a,c
end
function SetVehicleColours(car, a, b)
    return change(car, 20, string.pack('<I4I4',a & 0xffffffff,b & 0xffffffff))
end
local function part(car, slot)
    local b = host.vehicle(car)
    if not b or slot == 0 then return end
    local free
    for pos=29,85,8 do
        local s,item = string.unpack('<I4I4',b,pos)
        if s == slot then return pos-1,item end
        if s == 0 then free = free or pos-1 end
    end
    return free
end
function GetVehicleMod(car, slot)
    local _,item = part(car,slot & 0xffffffff)
    return item or -1
end
function SetVehicleMod(car, slot, item)
    slot = slot & 0xffffffff
    local offset = part(car,slot)
    return offset ~= nil and change(car,offset,string.pack('<I4I4',slot,item & 0xffffffff))
end
function GetVehicleFuelLevel(car)
    local b = host.vehicle(car)
    return b and string.unpack('<f',b,9) or 0
end
function SetVehicleFuelLevel(car, fuel)
    return fuel >= 0 and fuel <= 100 and change(car,8,string.pack('<f',fuel))
end
if host.give_car then
    function GetVehicleEngineHealth(car)
        local b = host.vehicle(car)
        return b and string.unpack('<f',b,13) or 0
    end
    function SetVehicleEngineHealth(car,h)
        return change(car,12,string.pack('<f',h))
    end
    local function spawn(p,id,x,y,z,h)
        return host.move_car(p,id,'spawn',x and {x,y,z,h or 0} or nil)
    end
    function CreateVehicle(model,x,y,z,h,networked,mission,owner)
        local p = tonumber(owner or source)
        if not p then return 0 end
        local id = host.give_car(p,model)
        return id and spawn(p,id,x,y,z,h) and id or 0
    end
    -- The preset: the game's number for the variant, paint and fitted parts together (docs/VEHICLES.md).
    function GetVehiclePaintPreset(car)
        local b = host.vehicle(car)
        return b and string.unpack('<I4',b,17) or 0
    end
    function SetVehiclePaintPreset(car, preset)
        return change(car,16,string.pack('<I4',preset & 0xffffffff))
    end
    host.garage = {
        GiveVehicle = host.give_car,
        ListVehicles = host.list_cars,
        SpawnVehicle = spawn,
        StoreVehicle = function(p,id) return host.move_car(p,id,'store') end,
        ReleaseVehicle = function(p,id) return host.move_car(p,id,'release') end,
        TransferVehicle = function(p,id,to) return host.transfer_car(p,id,to) end,
        -- Without the owner (lisan-garages): every car, one car, impound, delete, the car a player sits in.
        ListAllVehicles = host.all_cars,
        GetVehicleInfo = host.car_info,
        ImpoundVehicle = function(id) return host.admin_car(id,'impound') end,
        DeleteVehicle = function(id) return host.admin_car(id,'delete') end,
        GetPlayerVehicle = host.riding,
    }
end
