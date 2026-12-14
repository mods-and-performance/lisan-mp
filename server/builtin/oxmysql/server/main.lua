local methods = {
    'query', 'single', 'scalar', 'insert', 'update', 'prepare', 'transaction', 'rawExecute',
}

local function run(method, query, parameters, cb, invoker, _)
    __vimp_db_call(method, query, parameters or nil, cb, invoker)
end

for _, name in ipairs(methods) do
    exports(name, function(a, b, c, d, e, f)
        local query, parameters, cb, invoker = a, b, c, d
        if a == nil then
            query, parameters, cb, invoker = b, c, d, e
        end
        if type(parameters) == 'function' or (type(parameters) == 'table' and parameters.__cfx_functionReference) then
            cb = parameters
            parameters = nil
        end
        if type(cb) ~= 'function' and not (type(cb) == 'table' and cb.__cfx_functionReference) then
            error(('Third argument expected function, received %s'):format(type(cb)))
        end
        run(name, query, parameters, cb, invoker or GetInvokingResource(), f)
    end)
end

exports('awaitConnection', function(cb)
    if cb then cb() end
    return true
end)