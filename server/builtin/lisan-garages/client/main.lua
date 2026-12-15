-- lisan-garages (client): the server parked the car we drive in a lot (docs/GARAGES.md). It is not a saved car, so
-- only this game holds it: delete it here, or it would stay in the world beside its parked copy.
RegisterNetEvent('lisan-garages:dropCar', function()
    local ped = PlayerPedId()
    local car = GetVehiclePedIsUsing(ped, false)
    if not car or car == 0 then return end
    if not DeleteVehicle(car) then
        print('[lisan-garages] could not delete the parked car (this client has no DeleteVehicle)')
    end
end)
