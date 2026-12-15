exports('AddFor', function(target, spec)
    if type(spec) ~= 'table' then return nil end
    return __vimp_prompts_add_for(target, spec)
end)
exports('Remove', function(id)
    return __vimp_prompts_remove(id)
end)