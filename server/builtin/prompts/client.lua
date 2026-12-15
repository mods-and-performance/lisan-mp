local function add(spec)
    if type(spec) ~= 'table' then return nil end
    return __vimp_prompt_add(spec)
end

local function remove(id)
    if id == nil then return false end
    return __vimp_prompt_remove(id)
end

exports('Add', add)
exports('Remove', remove)

RegisterNetEvent('prompts:devTest', function(id)
    print(('[prompts] dev test completed (id %s)'):format(tostring(id)))
end)