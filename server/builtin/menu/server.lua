-- Registers player-facing commands into exports.menu for the Leonida Deck Actions tab (KIND_MENU 28).
exports('Add', function(spec) return __vimp_menu_add(spec) end)
exports('Clear', function() return __vimp_menu_clear() end)
exports('SetPlayer', function(player, rows) return __vimp_menu_set_player(player, rows) end)
exports('ClearPlayer', function(player) return __vimp_menu_clear_player(player) end)
exports('Invalidate', function(target) return __vimp_menu_invalidate(target) end)
exports('InvalidateAll', function() return __vimp_menu_invalidate_all() end)

local function add(row) __vimp_menu_add(row) end
local function started(name)
    return GetResourceState(name) == 'started'
end

local function devRow(id, cat, label, command, hint)
    add({ id = id, category = cat, label = label, command = command, hint = hint or '', dev = true })
end

local function localDev(id, cat, label, command, hint)
    add({ id = id, category = cat, label = label, command = command, hint = hint or '', dev = true, ['local'] = true })
end

-- Static rows (always registered; server sync filters Dev by dev=1 / ACE).
local function registerStatic()
    __vimp_menu_clear()
  -- Home / property
    add({ id = 'home.exit', category = 'Home', label = 'Leave property', command = '/property exit',
        hint = 'Step outside your current home, garage, or business interior.' })
    add({ id = 'home.props', category = 'Home', label = 'My properties', command = '',
        hint = 'Pick a property for enter, lock, or keys.' })
    add({ id = 'home.build', category = 'Home', label = 'Build mode', command = '/build',
        hint = 'Furniture/build mode in your property or sandbox.' })
    add({ id = 'home.confirm', category = 'Home', label = 'Confirm pending purchase', command = '/property confirm',
        hint = 'Finish a property buy you started at the door.' })

  -- Vehicles
    add({ id = 'veh.menu', category = 'Vehicles', label = 'Garage & cars', parent = 'veh.root', command = '',
        hint = 'Your vehicles and dealership actions.' })
    add({ id = 'veh.root', category = 'Vehicles', label = 'Vehicle menu', command = '' })
    add({ id = 'veh.glist', category = 'Vehicles', label = 'List my vehicles', command = '/garage list', parent = 'veh.root' })
    add({ id = 'veh.store', category = 'Vehicles', label = 'Store nearest car', command = '/garage store', parent = 'veh.root' })
    add({ id = 'veh.dealer', category = 'Vehicles', label = 'Dealership catalogue', parent = 'veh.dealer_menu', command = '' })
    add({ id = 'veh.dealer_menu', category = 'Vehicles', label = 'Dealership', parent = 'veh.root', command = '' })
    add({ id = 'veh.dealer_list', category = 'Vehicles', label = 'Show cars for sale', command = '/dealer list', parent = 'veh.dealer_menu' })
    add({ id = 'veh.test_end', category = 'Vehicles', label = 'End test drive', command = '/dealer end', parent = 'veh.dealer_menu' })

  -- Business
    add({ id = 'biz.menu', category = 'Business', label = 'My businesses', parent = 'biz.root', command = '' })
    add({ id = 'biz.root', category = 'Business', label = 'Business', command = '' })
    add({ id = 'biz.list', category = 'Business', label = 'List businesses', command = '/business list', parent = 'biz.root' })
    add({ id = 'biz.collect', category = 'Business', label = 'Collect till (nearest)', command = '/business collect near', parent = 'biz.root' })

  -- Jobs
    add({ id = 'jobs.duty', category = 'Jobs', label = 'Toggle job duty', command = '/duty' })
    add({ id = 'jobs.take', category = 'Jobs', label = 'Take work call', parent = 'jobs.work', command = '' })
    add({ id = 'jobs.work', category = 'Jobs', label = 'Work jobs', parent = 'jobs.root', command = '' })
    add({ id = 'jobs.root', category = 'Jobs', label = 'Jobs', command = '' })
    add({ id = 'jobs.endfare', category = 'Jobs', label = 'End taxi fare', command = '/endfare', parent = 'jobs.work' })
    add({ id = 'jobs.quote', category = 'Jobs', label = 'Mechanic quote', command = '/quote', parent = 'jobs.work' })
    add({ id = 'jobs.stopwork', category = 'Jobs', label = 'Stop work', command = '/stopwork', parent = 'jobs.work' })

  -- Crime
    add({ id = 'crime.menu', category = 'Crime', label = 'Crime actions', parent = 'crime.root', command = '' })
    add({ id = 'crime.root', category = 'Crime', label = 'Crime', command = '' })
    add({ id = 'crime.lab_status', category = 'Crime', label = 'Lab status (inside)', command = '/crime lab', parent = 'crime.root' })
    add({ id = 'crime.lab_collect', category = 'Crime', label = 'Collect lab', command = '/crime lab collect', parent = 'crime.root' })
    add({ id = 'crime.turf', category = 'Crime', label = 'Turf list', command = '/crime turf', parent = 'crime.root' })
    add({ id = 'crime.market', category = 'Crime', label = 'Black market', command = '/crime market', parent = 'crime.root' })

  -- Social
    add({ id = 'soc.phone', category = 'Social', label = 'Open phone', command = '/phone' })
    add({ id = 'soc.emotes', category = 'Social', label = 'Emote menu', command = '/emotes' })
    add({ id = 'soc.race_menu', category = 'Social', label = 'Street races', parent = 'soc.race', command = '' })
    add({ id = 'soc.race', category = 'Social', label = 'Races', parent = 'soc.root', command = '' })
    add({ id = 'soc.root', category = 'Social', label = 'Social', command = '' })
    add({ id = 'soc.race_create', category = 'Social', label = 'Create race ($500)', event = 'lisan-menu:raceCreate', parent = 'soc.race' })
    add({ id = 'soc.race_join', category = 'Social', label = 'Join open race', event = 'lisan-menu:raceJoin', parent = 'soc.race' })
    add({ id = 'soc.call', category = 'Social', label = 'Call player', parent = 'soc.call_menu', command = '' })
    add({ id = 'soc.call_menu', category = 'Social', label = 'Phone calls', parent = 'soc.root', command = '' })
    add({ id = 'soc.hangup', category = 'Social', label = 'Hang up', command = '/hangup', parent = 'soc.call_menu' })

  -- Heist / streets (chat handled by server core)
    add({ id = 'streets.cop', category = 'Jobs', label = 'Police duty', command = '/cop', hint = 'Also on Session tab.' })
    add({ id = 'streets.cash', category = 'Crime', label = 'Robbery cash balance', command = '/cash' })

  -- Dev (client-local probes use local=true)
    localDev('dev.survey_next', 'Dev', 'Survey: next point', '/survey next', 'Exterior/interior survey tool.')
    localDev('dev.survey_skip', 'Dev', 'Survey: skip', '/survey skip')
    localDev('dev.survey_status', 'Dev', 'Survey: status', '/survey status')
    localDev('dev.props', 'Dev', 'Props probe', '/props next', 'Model/prop capture.')
    devRow('dev.place', 'Dev', 'Place editor help', '/place', 'Data-defined interiors editor.')
    localDev('dev.gphone', 'Dev', 'Gphone research', '/gphone status')
    localDev('dev.interior', 'Dev', 'Interior tools', '/interior help')
    localDev('dev.radar', 'Dev', 'Radar guard', '/radar status')
    localDev('dev.prompttest', 'Dev', 'Prompt overlay test', '/prompttest')
    localDev('dev.testprop', 'Dev', 'Test prop spawn', '/testprop')
end

local function dynRow(id, cat, label, command, parent, hint)
    return { id = id, category = cat, label = label, command = command, parent = parent or '', hint = hint or '' }
end

local function refreshPlayer(src)
    src = tonumber(src)
    if not src or src == 0 then return end
    local rows = {}
    local pid = tostring(src)

    if started('lisan-property') then
        local api = exports['lisan-property']
        local inside = api:GetInside(src)
        if inside then
            rows[#rows + 1] = dynRow('dyn.entered', 'Home', 'Inside: ' .. tostring(inside), '/property info ' .. inside, '',
                'Details for where you are now.')
            rows[#rows + 1] = dynRow('dyn.lock', 'Home', 'Toggle lock', '/property lock ' .. inside, '')
            rows[#rows + 1] = dynRow('dyn.safe', 'Home', 'Use safe', '/property safe', '')
        end
        for _, p in ipairs(api:ListProperties(src) or {}) do
            local prefix = 'dyn.prop.' .. p.id
            local tag = p.status == 'available' and 'Buy' or (p.status == 'mine' and 'Yours' or 'Key')
            rows[#rows + 1] = dynRow(prefix, 'Home', p.name .. ' (' .. tag .. ')', '', 'home.props')
            if p.status == 'available' then
                rows[#rows + 1] = dynRow(prefix .. '.buy', 'Home', 'Buy ' .. p.name, '/property buy ' .. p.id, prefix)
            end
            rows[#rows + 1] = dynRow(prefix .. '.enter', 'Home', 'Enter ' .. p.name, '/property enter ' .. p.id, prefix)
        end
    end

    if started('lisan-garages') then
        local g = exports['lisan-garages']
        for _, v in ipairs(g:ListPlayerVehicles(src) or {}) do
            local root = 'dyn.veh.' .. v.id
            rows[#rows + 1] = dynRow(root, 'Vehicles', ('#%d %s'):format(v.id, v.label), '', 'veh.root')
            rows[#rows + 1] = dynRow(root .. '.out', 'Vehicles', 'Retrieve #' .. v.id, '/garage retrieve ' .. v.id, root)
            rows[#rows + 1] = dynRow(root .. '.deliver', 'Vehicles', 'Deliver #' .. v.id, '/garage deliver ' .. v.id, root)
        end
        for _, c in ipairs(g:GetDealership() or {}) do
            if c.forSale ~= false then
                local id = 'dyn.dealer.' .. c.id
                rows[#rows + 1] = dynRow(id, 'Vehicles', 'Buy ' .. c.name, '/dealer buy ' .. c.id, 'veh.dealer_menu')
                rows[#rows + 1] = dynRow(id .. '.test', 'Vehicles', 'Test drive ' .. c.name, '/dealer test ' .. c.id, 'veh.dealer_menu')
            end
        end
    end

    if started('lisan-business') then
        for _, b in ipairs(exports['lisan-business']:ListBusinesses(src) or {}) do
            local root = 'dyn.biz.' .. b.id
            rows[#rows + 1] = dynRow(root, 'Business', b.name or b.id, '', 'biz.root')
            rows[#rows + 1] = dynRow(root .. '.info', 'Business', 'Info', '/business info ' .. b.id, root)
            rows[#rows + 1] = dynRow(root .. '.collect', 'Business', 'Collect', '/business collect ' .. b.id, root)
        end
    end

    if started('lisan-workjobs') then
        for i = 1, 3 do
            rows[#rows + 1] = dynRow('dyn.take.' .. i, 'Jobs', 'Take call slot ' .. i, '/take ' .. i, 'jobs.work')
        end
    end

    if started('lisan-crime') then
        rows[#rows + 1] = dynRow('dyn.sell.weed', 'Crime', 'Sell weed (x5)', '/crime sell weed_bag 5', 'crime.root')
    end

    if GetConvarInt('dev', 0) == 1 then
        rows[#rows + 1] = dynRow('dev.bank1m', 'Dev', 'Set my bank to $1,000,000', '/setbalance ' .. pid .. ' bank 1000000')
        rows[#rows + 1] = dynRow('dev.cash200', 'Dev', 'Set my cash to $200,000', '/setbalance ' .. pid .. ' cash 200000')
        rows[#rows + 1] = dynRow('dev.balance', 'Dev', 'Check my wallets', '/balance ' .. pid, '',
            'Routing bucket: ' .. tostring(GetPlayerRoutingBucket(src)))
    end

    __vimp_menu_set_player(src, rows)
    TriggerEvent('menu:playerRefreshed', src)
end

RegisterNetEvent('lisan-menu:raceCreate', function()
    local src = source
    if started('lisan-social') then
        TriggerEvent('lisan-menu:internalRaceCreate', src)
    end
end)

AddEventHandler('lisan-menu:internalRaceCreate', function(src)
    local fn = exports['lisan-social'].RequestRaceCreate
    if fn then fn(src) end
end)

-- Fallback: phone races RPC if export missing.
RegisterNetEvent('lisan-menu:raceJoin', function()
    local src = source
    TriggerClientEvent('chat:addMessage', src, { args = { 'Menu', 'Open your phone app to join an active race.' } })
end)

CreateThread(function()
    registerStatic()
    while true do
        Wait(1000)
        for _, id in ipairs(GetPlayers()) do
            refreshPlayer(id)
        end
        __vimp_menu_invalidate_all()
    end
end)

AddEventHandler('playerJoining', function()
    refreshPlayer(source)
end)