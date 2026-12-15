local S = Social
AddEventHandler('onResourceStart',function(name)
    if name ~= S.RES then return end
    MySQL.rawExecute(table.concat(S.schema,'\n'),{},function(_,err)
        if err then return print('[lisan-social] schema error: '..err) end
        local function loadNext(i)
            if S.loaders[i] then return S.loaders[i](function() loadNext(i+1) end) end
            S.ready = true
            print('[lisan-social] ready')
        end
        loadNext(1)
    end)
end)
CreateThread(function()
    while true do
        Wait(1000)
        RunSocialTick()
    end
end)
