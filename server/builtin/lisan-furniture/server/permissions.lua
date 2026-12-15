--- Single gate for property furniture; swap the body when `lisan-property` lands.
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
            return exports['lisan-property']:CanEnter(player, propertyId)
        end)
        if ok and allowed ~= nil then
            return allowed and true or false
        end
    end
    return FurnitureCanUse(player, owner)
end

exports('CanUsePropertyFurniture', CanUsePropertyFurniture)