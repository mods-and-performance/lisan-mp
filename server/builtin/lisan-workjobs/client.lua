RegisterNetEvent('work:treat', function()
    local ped = PlayerPedId()
    SetEntityHealth(ped, GetEntityMaxHealth(ped, false))
end)

RegisterNetEvent('work:wash', function(net)
    local car = NetToVeh(net)
    if car and car ~= 0 then
        SetVehicleDirtLevel(car, 0.0)
        WashDecalsFromVehicle(car, 1.0)
    end
end)
