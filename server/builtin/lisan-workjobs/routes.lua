Depots = {
    taxi     = { desk = {-110,200,10}, spawn = {-104,200,10,0} },
    delivery = { desk = {-160,210,10}, spawn = {-154,210,10,0} },
    tow      = { desk = {-220,230,10}, spawn = {-214,230,10,0} },
    mechanic = { desk = {-260,230,10}, spawn = {-254,230,10,0} },
    ems      = { desk = {-320,250,10}, spawn = {-314,250,10,0} },
}
TaxiStops = {{115,240,10}, {380,460,12}, {-310,590,10}}
Freight = {{70,300,10}, {330,580,12}, {-80,650,10}}
Healthy = 150 -- TODO verify against the server's ped model

-- Keep the original fallback until each stop has been measured.
local raw = LoadResourceFile(GetCurrentResourceName(), 'routes.json')
if raw then
    for _, row in ipairs(json.decode(raw).routes) do
        if type(row.coords) == 'table' then
            if row.depot then Depots[row.depot][row.point] = row.coords
            elseif row.point == 'taxi' then TaxiStops[row.index] = row.coords
            else Freight[row.index] = row.coords end
        end
    end
end
