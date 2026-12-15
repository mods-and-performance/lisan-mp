local blips = {}
local colours = {
    'BLIP_MODIFIER_MP_COLOR_1', 'BLIP_MODIFIER_MP_COLOR_2',
    'BLIP_MODIFIER_MP_COLOR_3', 'BLIP_MODIFIER_MP_COLOR_4',
    'BLIP_MODIFIER_MP_COLOR_5', 'BLIP_MODIFIER_MP_COLOR_6',
}

local function sync(zones)
    local keep = {}
    for _, zone in ipairs(zones) do
        local c = zone.center
        if not zone.coordsTodo and type(c) == 'table' and c.x and c.y and c.z then
            local crew = tonumber(zone.ownerCrewId)
            local colour = crew and colours[(crew - 1) % #colours + 1] or 'BLIP_MODIFIER_MP_COLOR_0'
            local old = blips[zone.id]
            -- Capture progress also triggers sync. Leave unchanged areas alone.
            if old and old.x == c.x and old.y == c.y and old.z == c.z
                and old.radius == zone.radius and old.colour == colour then
                keep[zone.id] = old
            else
                local handle = BlipAddForRadius('BLIP_STYLE_RADIUS', c.x, c.y, c.z, zone.radius, false)
                if handle and handle ~= 0 then
                    BlipAddModifier(handle, colour)
                    keep[zone.id] = { handle = handle, x = c.x, y = c.y, z = c.z,
                        radius = zone.radius, colour = colour }
                end
            end
        end
    end
    for id, old in pairs(blips) do
        if keep[id] ~= old then RemoveBlip(old.handle) end
    end
    blips = keep
end

RegisterNetEvent('lisan-crime:turfSync', sync)
AddEventHandler('onClientResourceStop', function(name)
    if name == GetCurrentResourceName() then sync({}) end
end)
