--- Single gate for property furniture (`lisan-property` CanEnter when available; dev stub otherwise).
function CanUsePropertyFurniture(player, owner)
    if type(owner) ~= 'string' or owner == '' then
        return false
    end
    local propertyId = owner:match('^property:(.+)$')
    if not propertyId then
        return true
    end
    if GetResourceState('lisan-property') == 'started' then
        local ok, allowed = pcall(function()
            return select(1, exports['lisan-property']:CanEnter(player, propertyId))
        end)
        if ok then
            return allowed and true or false
        end
    end
    if GetConvarInt('dev', 0) == 1 then
        return FurnitureCanUse(player, owner)
    end
    return false
end

exports('CanUsePropertyFurniture', CanUsePropertyFurniture)