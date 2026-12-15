-- lisan-garages: owned garages with bays, a parking lot for unowned cars, the dealership with test drives, the customs
-- shop, impound and insurance (docs/GARAGES.md). Phase 2 of docs/ROADMAP.md.
--
-- The cars themselves are the server's saved vehicles (exports.vimp, docs/VEHICLES.md): their state there (stored, out,
-- impounded) is the truth about where a car physically is. This resource adds what the vehicles system does not know,
-- one row per car in garage_vehicles: which garage and bay it lives in, an impound fee, whether it was destroyed, its
-- insurance, and whether it is a temporary car (a test drive, or a stolen car taken out of a lot).

local RES = GetCurrentResourceName()

-- ---- settings ---------------------------------------------------------------------------------------------------------
local function convarInt(name, def, min)
    local n = math.floor(tonumber(GetConvar(name, tostring(def))) or def)
    if min and n < min then return def end
    return n
end

local function weekSeconds() return convarInt('garage_week_minutes', 336, 1) * 60 end
local function maxVehicles() return convarInt('garage_max_vehicles', 20, 1) end
local function deliveryFee() return convarInt('garage_delivery_fee', 500, 0) end
local function impoundFee() return convarInt('garage_impound_fee', 1500, 0) end
local function towImpoundFee() return convarInt('garage_tow_impound_fee', impoundFee(), 0) end
local function impoundMaxFee() return convarInt('garage_impound_max_fee', 25000, 0) end
local function testSeconds() return convarInt('garage_testdrive_seconds', 120, 10) end
local function testDeposit() return convarInt('garage_testdrive_deposit', 1000, 0) end
local function premiumBp() return convarInt('garage_insurance_bp', 100, 0) end
local function premiumMin() return convarInt('garage_insurance_min', 150, 0) end
local function deductibleBp() return convarInt('garage_insurance_deductible_bp', 1000, 0) end
local function deductibleMin() return convarInt('garage_insurance_deductible_min', 500, 0) end
local function insuranceMaxMissed() return convarInt('garage_insurance_max_missed', 2, 1) end
local function storeRadius() return convarInt('garage_store_radius', 25, 1) end
local function placeRadius() return convarInt('garage_place_radius', 15, 1) end
local function impoundRadius() return convarInt('garage_impound_radius', 10, 1) end
local function destroyedHealth() return tonumber(GetConvar('garage_destroyed_health', '-3500')) or -3500 end
local function defaultValue() return convarInt('garage_default_value', 20000, 0) end

local REFUSE_DEFAULT = { boat = true, helicopter = true, plane = true }
local STORAGE_KINDS = { garage = true, marina = true, hangar = true, helipad = true }
local KIND_ALLOWED = {
    marina = { boat = true },
    hangar = { plane = true, helicopter = true },
    helipad = { helicopter = true },
}

-- ---- state ------------------------------------------------------------------------------------------------------------
local Data = { defaults = {}, garages = {}, lots = {}, lotById = {}, impound = {}, dealership = {}, shops = {}, catalog = {},
    refuse = REFUSE_DEFAULT }
local Cars, CarById, CarByModel = {}, {}, {}   -- dealership.json: list, by id, by model key
local Places = {}                              -- lisan-property definitions (door, spawn, kind) by id
local Meta = {}                                -- vehicle id -> our row (see newMeta)
local Upgrades = {}                            -- property id -> { account, level }
local Lot = {}                                 -- lot car id -> row
local Shown = {}                               -- player -> { garage, cars = { [vid] = true }, out = vid to drive out }
local Tests = {}                               -- player -> { vid, deposit, ends, back, name }
local Ready = false
local nonce = 0

local clockOverride
local function now() return clockOverride or os.time() end

local function started(res) return GetResourceState(res) == 'started' end

local function playerAccount(id)
    id = tonumber(id) or 0
    if not GetPlayerName(id) then return nil end
    local lic = GetPlayerIdentifierByType(id, 'license')
    if lic then return lic:sub(9) end
    return 'name:' .. GetPlayerName(id)
end

local function onlineByAccount(account)
    if not account then return nil end
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        if playerAccount(pid) == account then return pid end
    end
    return nil
end

local function say(src, msg)
    if not src or src == 0 then print(msg) return end
    TriggerClientEvent('chat:addMessage', src, { args = { 'Garage', msg } })
end

local function notify(account, title, body)
    local pid = onlineByAccount(account)
    if not pid then return end
    say(pid, title .. ': ' .. body)
    TriggerClientEvent('lisan-phone:notify', pid, { kind = 'garage', title = title, body = body })
end

local function money(n) return ('$%s'):format(tostring(math.floor(n or 0)):reverse():gsub('(%d%d%d)', '%1,'):reverse():gsub('^,', '')) end

local function moneyErr(e)
    e = tostring(e or 'failed')
    if e:find('insufficient funds', 1, true) then return 'not enough money' end
    if e:find('database disabled', 1, true) then return 'the bank is closed (no database)' end
    return e
end

local function logErr(what)
    return function(_, err)
        if err then print(('%s: %s'):format(what, err)) end
    end
end

local function requestId(tag, who)
    nonce = nonce + 1
    return ('gar:%s:%s:%d:%d'):format(tag, tostring(who), now(), nonce)
end

--- Take `amount` from a player's bank. cb(true) or cb(false, reason).
local function charge(player, amount, tag, cb)
    if amount <= 0 then return cb(true) end
    RemoveMoney(player, 'bank', amount, requestId(tag, playerAccount(player)), function(_, err)
        if err then cb(false, moneyErr(err)) else cb(true) end
    end)
end

local function refund(player, amount, tag, cb)
    cb = cb or function() end
    if amount <= 0 then return cb(true) end
    AddMoney(player, 'bank', amount, requestId(tag, playerAccount(player)), function(_, err)
        if err then print(('refund %s to %s: %s'):format(money(amount), tostring(player), err)) end
        cb(not err)
    end)
end

--- Charge an account that may be offline. Economy natives take online players; an account-keyed debit (the businesses
--- work adds one: RemoveAccountMoney(account, wallet, amount, request, cb)) is used when the server has it.
local function chargeAccount(account, amount, request, cb)
    local pid = onlineByAccount(account)
    if pid then
        return RemoveMoney(pid, 'bank', amount, request, function(_, err) cb(not err, err and moneyErr(err)) end)
    end
    if type(RemoveAccountMoney) == 'function' then
        return RemoveAccountMoney(account, 'bank', amount, request, function(_, err) cb(not err, err and moneyErr(err)) end)
    end
    cb(false, 'offline')
end

-- ---- geometry ---------------------------------------------------------------------------------------------------------
local function point(v)
    if type(v) ~= 'table' then return nil end
    local x, y, z, h = tonumber(v[1] or v.x), tonumber(v[2] or v.y), tonumber(v[3] or v.z), tonumber(v[4] or v.h or v.heading)
    if not (x and y and z) then return nil end
    return { x = x, y = y, z = z, h = math.rad(h or 0.0) } -- JSON degrees to runtime radians
end

local function playerPos(p)
    local c = GetEntityCoords(GetPlayerPed(p))
    if not c then return nil end
    local x, y, z = c.x or c[1], c.y or c[2], c.z or c[3]
    if not x or (x == 0 and y == 0 and z == 0) then return nil end
    return { x = x, y = y, z = z, h = 0.0 }
end

local function dist(a, b)
    if not a or not b then return math.huge end
    return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2 + (a.z - b.z) ^ 2)
end

--- Whether a player is at a place: always while the place is not surveyed (null in the data), as lisan-property does.
local function near(p, at, radius)
    if not at then return true end
    return dist(playerPos(p), at) <= (radius or placeRadius())
end

-- ---- data files -------------------------------------------------------------------------------------------------------
local function modelKey(v)
    if type(v) == 'number' then return math.tointeger(v) end
    if type(v) ~= 'string' or v == '' then return nil end
    local n = tonumber(v)  -- hex keys wrap into signed 64-bit integers, as the vehicles system stores them
    return n and math.tointeger(n) or nil
end

--- Parse dealership.json text: a list of buyable vehicles and a list of problems.
function ParseDealership(text)
    local ok, data = pcall(json.decode, text or '')
    if not ok or type(data) ~= 'table' then return {}, { 'dealership.json: not JSON' } end
    local list, problems, seen = {}, {}, {}
    for i, c in ipairs(type(data.vehicles) == 'table' and data.vehicles or {}) do
        local id = type(c) == 'table' and tostring(c.id or '') or ''
        local why
        if not id:match('^[%w%-_]+$') then why = 'id must be letters, digits, - or _'
        elseif seen[id] then why = 'duplicate id'
        elseif not (tonumber(c.price) and tonumber(c.price) >= 1) then why = 'price must be at least 1'
        elseif type(c.model) == 'string' and not modelKey(c.model) then why = 'model must be a hex key or null'
        end
        if why then
            problems[#problems + 1] = ('dealership.json entry %d (%s): %s'):format(i, id, why)
        else
            seen[id] = true
            local price = math.floor(tonumber(c.price))
            list[#list + 1] = {
                id = id, name = tostring(c.name or id), class = tostring(c.class or 'car'), price = price,
                model = modelKey(c.model), verified = c.verified == true,
                premium = tonumber(c.premium) and math.floor(tonumber(c.premium)) or nil,
                deposit = tonumber(c.deposit) and math.floor(tonumber(c.deposit)) or nil,
            }
        end
    end
    return list, problems
end
exports('ParseDealership', ParseDealership)

--- Parse garages.json text into the places table used here, and a list of problems.
function ParseGarageData(text)
    local ok, data = pcall(json.decode, text or '')
    if not ok or type(data) ~= 'table' then return nil, { 'garages.json: not JSON' } end
    local problems = {}
    local d = type(data.defaults) == 'table' and data.defaults or {}
    local function classSet(list)
        if type(list) ~= 'table' then return nil end
        local set = {}
        for _, c in ipairs(list) do set[tostring(c)] = true end
        return set
    end
    local function garage(g)
        g = type(g) == 'table' and g or {}
        local bays = math.max(1, math.floor(tonumber(g.bays) or tonumber(d.bays) or 2))
        local kind = tostring(g.kind or 'garage')
        if not STORAGE_KINDS[kind] then kind = 'garage' end
        local out = {
            kind = kind,
            place = type(g.place) == 'string' and g.place or nil,
            bays = bays,
            maxBays = math.max(bays, math.floor(tonumber(g.maxBays) or tonumber(d.maxBays) or bays)),
            upgradeBays = math.max(1, math.floor(tonumber(g.upgradeBays) or tonumber(d.upgradeBays) or 1)),
            upgradePrice = math.max(0, math.floor(tonumber(g.upgradePrice) or tonumber(d.upgradePrice) or 20000)),
            spawn = point(g.spawn),
            exit = point(g.exit),
            bayPoints = {},
            allowedClasses = classSet(g.allowedClasses),
        }
        for i, b in ipairs(type(g.bayPoints) == 'table' and g.bayPoints or {}) do out.bayPoints[i] = point(b) end
        return out
    end
    local result = { defaults = garage({}), garages = {}, lots = {}, lotById = {}, shops = {}, refuse = {} }
    for id, g in pairs(type(data.garages) == 'table' and data.garages or {}) do result.garages[tostring(id)] = garage(g) end
    for i, l in ipairs(type(data.lots) == 'table' and data.lots or {}) do
        local id = type(l) == 'table' and tostring(l.id or '') or ''
        if not id:match('^[%w%-_]+$') or result.lotById[id] then
            problems[#problems + 1] = ('garages.json lot %d: bad or duplicate id'):format(i)
        else
            local lotKind = tostring(l.kind or 'lot')
            local lot = {
                id = id, kind = lotKind, place = type(l.place) == 'string' and l.place or nil,
                name = tostring(l.name or id), area = tostring(l.area or ''), entry = point(l.entry),
                spawn = point(l.spawn), exit = point(l.exit), price = math.max(0, math.floor(tonumber(l.price) or 0)),
                bays = math.max(1, math.floor(tonumber(l.bays) or 1)),
                allowedClasses = classSet(l.allowedClasses),
            }
            result.lots[#result.lots + 1] = lot
            result.lotById[id] = lot
        end
    end
    local classes = type(data.lotRefuseClasses) == 'table' and data.lotRefuseClasses or { 'boat', 'helicopter', 'plane' }
    for _, c in ipairs(classes) do result.refuse[tostring(c)] = true end
    local imp = type(data.impound) == 'table' and data.impound or {}
    result.impound = { name = tostring(imp.name or 'Impound lot'), entry = point(imp.entry), exit = point(imp.exit) }
    local dl = type(data.dealership) == 'table' and data.dealership or {}
    result.dealership = { name = tostring(dl.name or 'Dealership'), showroom = point(dl.showroom),
        testDrive = point(dl.testDrive), delivery = point(dl.delivery),
        seaDelivery = point(dl.seaDelivery), airDelivery = point(dl.airDelivery) }
    for _, s in ipairs(type(data.shops) == 'table' and data.shops or {}) do
        if type(s) == 'table' then
            result.shops[#result.shops + 1] = { id = tostring(s.id or ''), name = tostring(s.name or 'Customs'), entry = point(s.entry) }
        end
    end
    local c = type(data.shopCatalog) == 'table' and data.shopCatalog or {}
    result.catalog = {
        paint = math.max(0, math.floor(tonumber(c.paint) or 2500)),
        plate = math.max(0, math.floor(tonumber(c.plate) or 1500)),
        repair = math.max(0, math.floor(tonumber(c.repair) or 750)),
        paints = {}, mods = {},
    }
    for _, p in ipairs(type(c.paints) == 'table' and c.paints or {}) do
        local a, b = modelKey(p.primary), modelKey(p.secondary)
        if type(p) == 'table' and p.name and a then
            result.catalog.paints[#result.catalog.paints + 1] = { name = tostring(p.name), primary = a, secondary = b or a,
                price = math.max(0, math.floor(tonumber(p.price) or result.catalog.paint)) }
        end
    end
    for _, m in ipairs(type(c.mods) == 'table' and c.mods or {}) do
        local slot, item = modelKey(m.slot), modelKey(m.item)
        if type(m) == 'table' and m.name and slot and item then
            result.catalog.mods[#result.catalog.mods + 1] = { name = tostring(m.name), slot = slot, item = item,
                price = math.max(0, math.floor(tonumber(m.price) or 0)) }
        end
    end
    return result, problems
end
exports('ParseGarageData', ParseGarageData)

local function loadData()
    local d, problems = ParseGarageData(LoadResourceFile(RES, GetConvar('garage_file', 'garages.json')))
    for _, p in ipairs(problems) do print(p) end
    if d then Data = d end
    local list, bad = ParseDealership(LoadResourceFile(RES, GetConvar('garage_dealership_file', 'dealership.json')))
    for _, p in ipairs(bad) do print(p) end
    Cars, CarById, CarByModel = list, {}, {}
    for _, c in ipairs(list) do
        CarById[c.id] = c
        if c.model then CarByModel[c.model] = c end
    end
    -- Garage doors come from lisan-property's own data file (its exports give no coordinates).
    Places = {}
    if started('lisan-property') then
        local text = LoadResourceFile('lisan-property', GetConvar('property_file', 'properties.json'))
        local ok, defs = pcall(function() return exports['lisan-property']:ParsePropertyList(text) end)
        for _, p in ipairs(ok and type(defs) == 'table' and defs or {}) do Places[p.id] = p end
    end
end

--- Replace the dealership list from JSON text (tests and admins; the file stays as it is). Returns the problems.
function SetDealershipText(text)
    local list, bad = ParseDealership(text)
    Cars, CarById, CarByModel = list, {}, {}
    for _, c in ipairs(list) do
        CarById[c.id] = c
        if c.model then CarByModel[c.model] = c end
    end
    return bad
end
exports('SetDealershipText', SetDealershipText)

local function garageDef(id)
    return Data.garages[id] or Data.defaults
end

local function catalogFor(model)
    return model and CarByModel[math.tointeger(model) or model] or nil
end

local function classOfModel(model)
    local c = catalogFor(model)
    return c and c.class or nil
end

-- ---- schema and persistence -------------------------------------------------------------------------------------------
local function ensureSchema(done)
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS garage_vehicles (
            vehicle_id INTEGER PRIMARY KEY,
            account TEXT NOT NULL,
            kind TEXT NOT NULL DEFAULT 'owned',
            label TEXT NOT NULL DEFAULT '',
            value INTEGER NOT NULL DEFAULT 0,
            garage_id TEXT NOT NULL DEFAULT '',
            bay INTEGER NOT NULL DEFAULT 0,
            lot_id TEXT NOT NULL DEFAULT '',
            impound_fee INTEGER NOT NULL DEFAULT -1,
            impound_reason TEXT NOT NULL DEFAULT '',
            impound_by TEXT NOT NULL DEFAULT '',
            impound_at INTEGER NOT NULL DEFAULT 0,
            destroyed INTEGER NOT NULL DEFAULT 0,
            destroyed_insured INTEGER NOT NULL DEFAULT 0,
            insured INTEGER NOT NULL DEFAULT 0,
            premium INTEGER NOT NULL DEFAULT 0,
            paid_through INTEGER NOT NULL DEFAULT 0,
            missed INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS garage_vehicles_account ON garage_vehicles(account);
        CREATE TABLE IF NOT EXISTS garage_lot (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            account TEXT NOT NULL,
            lot_id TEXT NOT NULL,
            model INTEGER NOT NULL,
            plate TEXT NOT NULL,
            preset INTEGER NOT NULL DEFAULT 0,
            primary_colour INTEGER NOT NULL DEFAULT 0,
            secondary_colour INTEGER NOT NULL DEFAULT 0,
            parked_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS garage_lot_account ON garage_lot(account);
        CREATE TABLE IF NOT EXISTS garage_upgrades (
            property_id TEXT PRIMARY KEY,
            account TEXT NOT NULL,
            level INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE IF NOT EXISTS garage_claims (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            account TEXT NOT NULL,
            amount INTEGER NOT NULL,
            reason TEXT NOT NULL
        );
    ]], {}, function(_, err)
        if err then print(('schema: %s'):format(err)) end
        if done then done() end
    end)
end

local function saveMeta(vid)
    local m = Meta[vid]
    if not m then
        MySQL.update('DELETE FROM garage_vehicles WHERE vehicle_id = ?', { vid }, logErr('delete meta'))
        return
    end
    local i = m.impound
    MySQL.update([[INSERT INTO garage_vehicles (vehicle_id, account, kind, label, value, garage_id, bay, lot_id,
            impound_fee, impound_reason, impound_by, impound_at, destroyed, destroyed_insured, insured, premium, paid_through, missed)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(vehicle_id) DO UPDATE SET account = excluded.account, kind = excluded.kind, label = excluded.label,
            value = excluded.value, garage_id = excluded.garage_id, bay = excluded.bay, lot_id = excluded.lot_id,
            impound_fee = excluded.impound_fee, impound_reason = excluded.impound_reason, impound_by = excluded.impound_by,
            impound_at = excluded.impound_at, destroyed = excluded.destroyed, destroyed_insured = excluded.destroyed_insured,
            insured = excluded.insured, premium = excluded.premium, paid_through = excluded.paid_through, missed = excluded.missed]],
        -- No nil in parameter lists (a hole ends the list): '' and 0 stand for none, -1 for no impound fee.
        { vid, m.account, m.kind, m.label or '', m.value or 0, m.garage or '', m.bay or 0, m.lot or '',
          i and i.fee or -1, i and i.reason or '', i and i.by or '', i and i.at or 0, m.destroyed and 1 or 0,
          m.destroyedInsured and 1 or 0, m.insured and 1 or 0, m.premium or 0, m.paidThrough or 0, m.missed or 0 },
        logErr('save meta'))
end

local function saveUpgrade(pid)
    local u = Upgrades[pid]
    if not u then
        MySQL.update('DELETE FROM garage_upgrades WHERE property_id = ?', { pid }, logErr('upgrade'))
        return
    end
    MySQL.update([[INSERT INTO garage_upgrades (property_id, account, level) VALUES (?, ?, ?)
        ON CONFLICT(property_id) DO UPDATE SET account = excluded.account, level = excluded.level]],
        { pid, u.account, u.level }, logErr('upgrade'))
end

local function loadState(done)
    local pending = 3
    local function step()
        pending = pending - 1
        if pending == 0 and done then done() end
    end
    MySQL.query('SELECT * FROM garage_vehicles', {}, function(rows, err)
        if err then print('load vehicles: ' .. err) end
        for _, r in ipairs(rows or {}) do
            local vid = math.tointeger(r.vehicle_id)
            local function str(v) return (v ~= nil and v ~= '') and v or nil end
            local fee = tonumber(r.impound_fee) or -1
            Meta[vid] = {
                id = vid, account = r.account, kind = r.kind, label = r.label or '', value = tonumber(r.value) or 0,
                garage = str(r.garage_id), bay = (tonumber(r.bay) or 0) > 0 and tonumber(r.bay) or nil, lot = str(r.lot_id),
                impound = fee >= 0 and { fee = fee, reason = r.impound_reason or '', by = r.impound_by or '',
                    at = tonumber(r.impound_at) or 0 } or nil,
                destroyed = (tonumber(r.destroyed) or 0) ~= 0, destroyedInsured = (tonumber(r.destroyed_insured) or 0) ~= 0,
                insured = (tonumber(r.insured) or 0) ~= 0, premium = tonumber(r.premium) or 0,
                paidThrough = (tonumber(r.paid_through) or 0) > 0 and tonumber(r.paid_through) or nil, missed = tonumber(r.missed) or 0,
            }
        end
        step()
    end)
    MySQL.query('SELECT * FROM garage_upgrades', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Upgrades[r.property_id] = { account = r.account, level = tonumber(r.level) or 0 }
        end
        step()
    end)
    MySQL.query('SELECT * FROM garage_lot', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            local id = math.tointeger(r.id)
            Lot[id] = { id = id, account = r.account, lot = r.lot_id, model = math.tointeger(r.model), plate = r.plate,
                preset = math.tointeger(r.preset) or 0, primary = math.tointeger(r.primary_colour) or 0,
                secondary = math.tointeger(r.secondary_colour) or 0, parkedAt = tonumber(r.parked_at) or 0 }
        end
        step()
    end)
end

--- Read every row again from the database (tests and admins: what a restart would see). cb() when done.
function ReloadState(cb)
    Meta, Upgrades, Lot = {}, {}, {}
    loadState(cb)
end
exports('ReloadState', ReloadState)

local function addClaim(account, amount, reason)
    if amount <= 0 then return end
    MySQL.insert('INSERT INTO garage_claims (account, amount, reason) VALUES (?, ?, ?)', { account, amount, reason },
        logErr('claim'))
end

local function payClaims(player)
    local account = playerAccount(player)
    if not account then return end
    MySQL.query('SELECT id, amount, reason FROM garage_claims WHERE account = ?', { account }, function(rows)
        for _, r in ipairs(rows or {}) do
            AddMoney(player, 'bank', tonumber(r.amount), ('gar:claim:%d'):format(tonumber(r.id)), function(_, e)
                if e then return end
                MySQL.update('DELETE FROM garage_claims WHERE id = ?', { r.id }, logErr('claim'))
                say(player, ('%s refunded: %s.'):format(money(r.amount), r.reason))
            end)
        end
    end)
end

-- ---- vehicles ---------------------------------------------------------------------------------------------------------
local vimp = exports.vimp

local function newMeta(vid, account, kind, label, value)
    local m = { id = vid, account = account, kind = kind or 'owned', label = label or '', value = value or 0,
        insured = false, premium = 0, missed = 0, destroyed = false, destroyedInsured = false }
    Meta[vid] = m
    return m
end

--- Register a non-owned temporary vehicle (e.g. a yacht tender) so it is excluded from owned vehicles and garages.
function RegisterTemporaryVehicle(vid, account, kind, label)
    vid = math.tointeger(tonumber(vid))
    if not vid or not account then return false end
    local m = newMeta(vid, tostring(account), tostring(kind or 'temp'), tostring(label or ''), 0)
    saveMeta(vid)
    return m ~= nil
end
exports('RegisterTemporaryVehicle', RegisterTemporaryVehicle)

--- Remove temporary vehicle metadata when a temporary vehicle is returned/deleted.
function UnregisterTemporaryVehicle(vid)
    vid = math.tointeger(tonumber(vid))
    if not vid then return false end
    Meta[vid] = nil
    saveMeta(vid)
    return true
end
exports('UnregisterTemporaryVehicle', UnregisterTemporaryVehicle)

local function info(vid) return vimp:GetVehicleInfo(vid) end

local function metaOf(vid, row)
    local m = Meta[vid]
    if m then return m end
    row = row or info(vid)
    if not row then return nil end
    local c = catalogFor(row.model)
    m = newMeta(vid, row.owner, 'owned', c and c.name or '', c and c.price or 0)
    saveMeta(vid)
    return m
end

local function labelOf(m, row)
    if m and m.label ~= '' then return m.label end
    local c = row and catalogFor(row.model)
    return c and c.name or ('car %d'):format(m and m.id or 0)
end

--- Where a car is, as players read it: out, garage, storage, impounded, destroyed (and in which garage).
local function stateOf(vid, row)
    row = row or info(vid)
    local m = Meta[vid]
    if not row then return 'gone' end
    if row.state == 'out' then
        if m and m.garage then
            for _, s in pairs(Shown) do
                if s.garage == m.garage and s.cars[vid] then return 'garage', m.garage end
            end
        end
        return 'out'
    end
    if row.state == 'impounded' then
        if m and m.destroyed then return 'destroyed' end
        return 'impounded'
    end
    if m and m.garage then return 'garage', m.garage end
    return 'storage'
end

local function valueOf(m, row)
    if m and m.value and m.value > 0 then return m.value end
    local c = row and catalogFor(row.model)
    return c and c.price or defaultValue()
end

local function premiumOf(m, row)
    local c = row and catalogFor(row.model)
    if c and c.premium then return c.premium end
    return math.max(premiumMin(), math.floor(valueOf(m, row) * premiumBp() / 10000))
end

local function deductibleOf(m, row)
    return math.max(deductibleMin(), math.floor(valueOf(m, row) * deductibleBp() / 10000))
end

--- A player's own car (an owned one, not a test drive or a lot car), or nil and why.
local function ownCar(player, vid)
    vid = math.tointeger(tonumber(vid))
    if not vid then return nil, 'which car?' end
    local row = info(vid)
    local account = playerAccount(player)
    if not row or row.owner ~= account then return nil, 'not your car' end
    local m = metaOf(vid, row)
    if m.kind ~= 'owned' then
        local why = m.kind == 'test' and 'a test drive car'
            or m.kind == 'tender' and 'a yacht tender'
            or 'not your car (a parked lot car)'
        return nil, why
    end
    return row, m
end

local function randomPlate()
    local taken = {}
    for _, r in ipairs(vimp:ListAllVehicles()) do taken[r.plate] = true end
    for _, l in pairs(Lot) do taken[l.plate] = true end
    local chars = 'ABCDEFGHJKLMNPRSTUVWXYZ0123456789'
    for _ = 1, 50 do
        local s = {}
        for i = 1, 7 do
            local k = math.random(1, #chars)
            s[i] = chars:sub(k, k)
        end
        local plate = table.concat(s)
        if not taken[plate] then return plate end
    end
    return nil
end

local function plateTaken(plate, except)
    for _, r in ipairs(vimp:ListAllVehicles()) do
        if r.plate == plate and r.id ~= except then return true end
    end
    for _, l in pairs(Lot) do
        if l.plate == plate then return true end
    end
    return false
end

local function ownedCount(account)
    local n = 0
    for _, m in pairs(Meta) do
        if m.account == account and m.kind == 'owned' then n = n + 1 end
    end
    return n
end

-- ---- garages, marinas, hangars and helipads ---------------------------------------------------------------------------
local function propertyKind(id)
    local p = Places[id]
    if p then return p.kind end
    local ok, g = pcall(function() return exports['lisan-property']:GetProperty(id) end)
    return ok and g and g.kind or nil
end

local function isStorageProperty(id)
    local k = propertyKind(id)
    return k ~= nil and STORAGE_KINDS[k] == true
end

--- Effective storage kind of a lot/garage id: garage, marina, hangar, or helipad.
function GetStorageKind(gid)
    gid = tostring(gid or '')
    local d = Data.garages[gid]
    if d and d.kind and STORAGE_KINDS[d.kind] then return d.kind end
    local lot = Data.lotById[gid]
    if lot and lot.kind then return lot.kind end
    local pk = propertyKind(gid)
    if pk and STORAGE_KINDS[pk] then return pk end
    return 'garage'
end
exports('GetStorageKind', GetStorageKind)

--- Whether a storage lot (`gid`) accepts a vehicle of class `vehicleClass` (e.g. boat, plane, helicopter, sedan).
--- Returns ok, reason-if-refused.
function CanStoreClass(gid, vehicleClass)
    gid = tostring(gid or '')
    local d = Data.garages[gid] or Data.lotById[gid]
    local kind = GetStorageKind(gid)
    if d and d.allowedClasses then
        if vehicleClass and d.allowedClasses[vehicleClass] then return true end
        return false, ('a %s cannot be stored in a %s'):format(vehicleClass or 'vehicle', kind)
    end
    local allow = KIND_ALLOWED[kind]
    if allow then
        if vehicleClass and allow[vehicleClass] then return true end
        return false, ('a %s cannot be stored in a %s'):format(vehicleClass or 'vehicle', kind)
    end
    if vehicleClass and Data.refuse[vehicleClass] then
        return false, ('a %s cannot be stored in a %s'):format(vehicleClass, kind)
    end
    return true
end
exports('CanStoreClass', CanStoreClass)

local function placePoint(spec)
    if type(spec) ~= 'table' or type(spec.pos) ~= 'table' then return nil end
    local x, y, z = tonumber(spec.pos[1]), tonumber(spec.pos[2]), tonumber(spec.pos[3])
    if not (x and y and z) then return nil end
    return { x = x, y = y, z = z, h = tonumber(spec.heading) or 0.0 }
end

local function resolvePlaceRaw(query)
    if type(query) ~= 'string' or query == '' then return nil end
    local ok, pl = pcall(function() return exports.places:Resolve(query) end)
    if ok and type(pl) == 'table' then return pl end
    return nil
end

--- Live coordinates for a garage, marina, hangar, helipad or lot: explicit garages.json/properties.json points
--- first, otherwise resolved from places.json via exports.places:Resolve (null until surveyed with /place).
function ResolveLotCoords(gid)
    gid = tostring(gid or '')
    local d = Data.garages[gid]
    local lot = Data.lotById[gid]
    local p = Places[gid]
    local pl = (d and d.place and resolvePlaceRaw(d.place))
        or (lot and lot.place and resolvePlaceRaw(lot.place))
        or (p and p.place and p.place ~= '' and resolvePlaceRaw(p.place))
        or resolvePlaceRaw(gid)
        or resolvePlaceRaw(gid:gsub('%-', '_'))
    local door = (p and p.door) or (lot and lot.entry) or (pl and placePoint(pl.door))
    local interiorSpawn = (p and p.spawn) or (pl and placePoint(pl.interior_spawn))
    local exitDoor = pl and placePoint(pl.exit_door)
    local spawn = (d and (d.spawn or d.exit))
        or (lot and (lot.spawn or lot.exit))
        or exitDoor
        or interiorSpawn
        or (pl and placePoint(pl.door))
    local exitPt = (d and (d.exit or d.spawn))
        or (lot and (lot.exit or lot.spawn))
        or exitDoor
        or (pl and placePoint(pl.door))
    return {
        door = door,
        interiorSpawn = interiorSpawn,
        spawn = spawn,
        exit = exitPt,
        placeId = pl and pl.id or nil,
    }
end
exports('ResolveLotCoords', ResolveLotCoords)

local function isOwner(player, gid)
    if not started('lisan-property') then return false end
    local ok, yes = pcall(function() return exports['lisan-property']:IsOwner(player, gid) end)
    return ok and yes == true
end

--- Storage properties (garage, marina, hangar, helipad) a player owns, in lisan-property's order.
local function garagesOf(player)
    if not started('lisan-property') then return {} end
    local ok, ids = pcall(function() return exports['lisan-property']:GetPropertiesOf(player) end)
    local out = {}
    for _, id in ipairs(ok and type(ids) == 'table' and ids or {}) do
        if isStorageProperty(id) then out[#out + 1] = id end
    end
    return out
end

local function upgradeLevel(gid, account)
    local u = Upgrades[gid]
    return (u and u.account == account) and u.level or 0
end

--- How many bays a garage has for its owner (base plus upgrades, at most maxBays).
function GetCapacity(gid, account)
    local d = garageDef(gid)
    return math.min(d.maxBays, d.bays + upgradeLevel(gid, account) * d.upgradeBays)
end
exports('GetCapacity', GetCapacity)

local function carsIn(gid)
    local out = {}
    for vid, m in pairs(Meta) do
        if m.garage == gid then out[#out + 1] = vid end
    end
    table.sort(out)
    return out
end

local function freeBay(gid, account)
    local used = {}
    for _, vid in ipairs(carsIn(gid)) do
        if Meta[vid].bay then used[Meta[vid].bay] = true end
    end
    for b = 1, GetCapacity(gid, account) do
        if not used[b] then return b end
    end
    return nil
end

local function noStorageMessage(vehicleClass)
    if vehicleClass == 'boat' then return 'you own no marina with a free bay' end
    if vehicleClass == 'plane' then return 'you own no hangar with a free bay' end
    if vehicleClass == 'helicopter' then return 'you own no helipad or hangar with a free bay' end
    return 'you own no garage with a free bay'
end

local function kindRank(kind, vehicleClass)
    if vehicleClass == 'helicopter' then
        return kind == 'helipad' and 0 or 1
    end
    return 0
end

--- The owned compatible storage lot nearest a player (doors known) with a free bay, or the first one with a free bay.
local function nearestGarage(player, account, vehicleClass)
    local here = playerPos(player)
    local best, bestRank, bestD
    for _, gid in ipairs(garagesOf(player)) do
        if CanStoreClass(gid, vehicleClass) and freeBay(gid, account) then
            local coords = ResolveLotCoords(gid)
            local d = dist(here, coords and coords.door)
            local rank = kindRank(GetStorageKind(gid), vehicleClass)
            if not best or d < bestD or (d == bestD and rank < bestRank) then
                best, bestRank, bestD = gid, rank, d
            end
        end
    end
    return best
end

--- The owned compatible storage lot nearest a player (even if full; used for retrieval).
local function nearestCompatibleLot(player, vehicleClass)
    local here = playerPos(player)
    local best, bestD
    for _, gid in ipairs(garagesOf(player)) do
        if CanStoreClass(gid, vehicleClass) then
            local coords = ResolveLotCoords(gid)
            local d = dist(here, coords and coords.door)
            if not best or d < bestD then best, bestD = gid, d end
        end
    end
    return best
end

local function placeName(gid)
    local p = Places[gid]
    if p then return p.name end
    local ok, g = pcall(function() return exports['lisan-property']:GetProperty(gid) end)
    return ok and g and g.name or gid
end

--- Put a car in a garage's free bay (memory and database). Returns the bay or nil.
local function assign(vid, gid, account)
    local m = Meta[vid]
    local bay = freeBay(gid, account)
    if not m or not bay then return nil end
    m.garage, m.bay = gid, bay
    saveMeta(vid)
    return bay
end

--- Where bay `k` of a garage is: surveyed bay points, else a row beside the garage's spawn, door or the player.
local function bayPoint(gid, k, player)
    local d = garageDef(gid)
    if d.bayPoints[k] then return d.bayPoints[k] end
    local coords = ResolveLotCoords(gid) or {}
    local base = coords.interiorSpawn or coords.door or playerPos(player) or { x = 0, y = 0, z = 0, h = 0 }
    local h = base.h or 0
    local fx, fy = -math.sin(h), math.cos(h)   -- forward
    local rx, ry = math.cos(h), math.sin(h)    -- right
    local across = (k - 1) * 4.0
    return { x = base.x + fx * 6 + rx * across, y = base.y + fy * 6 + ry * across, z = base.z, h = base.h or 0 }
end

local function exitPoint(gid, player)
    local coords = ResolveLotCoords(gid) or {}
    if coords.exit then return coords.exit end
    local door = coords.door
    if door then
        local h = door.h or 0
        return { x = door.x - math.sin(h) * 5, y = door.y + math.cos(h) * 5, z = door.z, h = door.h }
    end
    return playerPos(player)
end

--- Spawn a stored car for its owner at `at` (radians). Retries while a previous storage is finishing.
local function spawnAt(player, vid, at, tries, cb)
    cb = cb or function() end
    if not at then return cb(false) end
    if vimp:SpawnVehicle(player, vid, at.x, at.y, at.z, at.h or 0) then return cb(true) end
    if (tries or 0) <= 0 then return cb(false) end
    SetTimeout(250, function()
        if not GetPlayerName(player) then return cb(false) end
        spawnAt(player, vid, at, tries - 1, cb)
    end)
end

--- The owner walks into their garage: their cars stand in its bays (real saved cars, in the garage's bucket).
local function showGarage(player, gid)
    local account = playerAccount(player)
    if not account or not isOwner(player, gid) then return end
    local s = { garage = gid, cars = {} }
    Shown[player] = s
    for _, vid in ipairs(carsIn(gid)) do
        local m = Meta[vid]
        local row = info(vid)
        if row and row.state == 'stored' and m.account == account and m.kind == 'owned' then
            local at = bayPoint(gid, m.bay or 1, player)
            if vimp:SpawnVehicle(player, vid, at.x, at.y, at.z, at.h or 0) then s.cars[vid] = true end
        end
    end
end

--- The owner leaves the garage. The car they drive (or chose with /garage out) goes out into the world at the exit;
--- the others go back into storage.
local function hideGarage(player, gid)
    local s = Shown[player]
    if not s or s.garage ~= gid then return end
    Shown[player] = nil
    local r = vimp:GetPlayerVehicle(player)
    local out = s.out
    if r and r.driver and r.id and s.cars[r.id] then out = r.id end
    for vid in pairs(s.cars) do vimp:StoreVehicle(player, vid) end
    if not out then return end
    local m = Meta[out]
    local row = info(out)
    if not m or not row or row.owner ~= playerAccount(player) then return end
    m.garage, m.bay = nil, nil
    saveMeta(out)
    spawnAt(player, out, exitPoint(gid, player), 20, function(ok)
        if ok then
            say(player, ('%s is out of %s.'):format(labelOf(m, row), placeName(gid)))
            TriggerEvent('garageVehicleOut', player, out, gid)
        elseif Meta[out] then
            assign(out, gid, m.account)
            say(player, 'The car could not be brought out; it stays in the garage.')
        end
    end)
end

--- Store the vehicle a player drives in one of their garages, marinas, hangars or helipads. cb(ok, err, bay).
function StoreInGarage(player, gid, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    local r = vimp:GetPlayerVehicle(player)
    if not r then return cb(false, 'drive the car in') end
    if not r.driver then return cb(false, 'only the driver can park it') end
    if not r.id then return cb(false, 'this car is not yours: take it to a parking lot (/garage park)') end
    local row, m = ownCar(player, r.id)
    if not row then return cb(false, m) end
    if m.destroyed or m.impound then return cb(false, 'this car cannot be stored') end
    local cls = classOfModel(row.model)
    gid = gid or nearestGarage(player, account, cls)
    if not gid then return cb(false, noStorageMessage(cls)) end
    if not isOwner(player, gid) or not isStorageProperty(gid) then return cb(false, 'not your garage') end
    local okClass, whyClass = CanStoreClass(gid, cls)
    if not okClass then return cb(false, whyClass) end
    local coords = ResolveLotCoords(gid)
    if not near(player, coords and coords.door, storeRadius()) then return cb(false, 'drive up to the garage door first') end
    if not freeBay(gid, account) then return cb(false, ('%s is full'):format(placeName(gid))) end
    if not vimp:StoreVehicle(player, r.id) then return cb(false, 'the car cannot be stored right now') end
    local bay = assign(r.id, gid, account)
    TriggerEvent('garageVehicleStored', player, r.id, gid)
    cb(true, nil, bay)
end
exports('StoreInGarage', StoreInGarage)

--- Retrieve a stored owned vehicle directly at its garage, marina, hangar or helipad spawn point. cb(ok, err, gid).
function RetrieveVehicle(player, vid, gid, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local row, m = ownCar(player, vid)
    if not row then return cb(false, m) end
    vid = row.id
    local account = m.account
    if m.destroyed then return cb(false, 'the car is destroyed') end
    if row.state == 'impounded' then return cb(false, 'the car is impounded') end
    if row.state ~= 'stored' then return cb(false, 'the car is already out') end
    for _, s in pairs(Shown) do
        if s.cars[vid] then return cb(false, 'the car is in the garage you are in') end
    end
    local cls = classOfModel(row.model)
    gid = gid or m.garage or nearestCompatibleLot(player, cls)
    if not gid then return cb(false, noStorageMessage(cls)) end
    if not isOwner(player, gid) or not isStorageProperty(gid) then return cb(false, 'not your garage') end
    local okClass, whyClass = CanStoreClass(gid, cls)
    if not okClass then return cb(false, whyClass) end
    local coords = ResolveLotCoords(gid) or {}
    if not near(player, coords.door, storeRadius()) then return cb(false, ('go to %s first'):format(placeName(gid))) end
    local at = coords.spawn or exitPoint(gid, player)
    if not at then return cb(false, 'no spawn point available') end
    local prevGarage, prevBay = m.garage, m.bay
    m.garage, m.bay = nil, nil
    saveMeta(vid)
    spawnAt(player, vid, at, 0, function(ok)
        if ok then
            TriggerEvent('garageVehicleOut', player, vid, gid)
            cb(true, nil, gid)
        else
            m.garage, m.bay = prevGarage, prevBay
            saveMeta(vid)
            cb(false, 'the vehicle could not be brought out')
        end
    end)
end
exports('RetrieveVehicle', RetrieveVehicle)

--- Choose a car to drive out (used when the owner leaves the garage on foot), or nil to take none.
function ChooseDriveOut(player, vid)
    local s = Shown[tonumber(player) or 0]
    if not s then return false, 'you are not in your garage' end
    vid = math.tointeger(tonumber(vid))
    if vid and not s.cars[vid] then return false, 'that car is not parked here' end
    s.out = vid
    return true
end
exports('ChooseDriveOut', ChooseDriveOut)

--- Buy more bays for a garage, marina, hangar or helipad. cb(ok, err, capacity).
function UpgradeGarage(player, gid, cb)
    cb = cb or function() end
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    if not isOwner(player, gid) or not isStorageProperty(gid) then return cb(false, 'not your garage') end
    local d = garageDef(gid)
    local cap = GetCapacity(gid, account)
    if cap >= d.maxBays then return cb(false, ('already at the most bays (%d)'):format(d.maxBays)) end
    charge(player, d.upgradePrice, 'upgrade:' .. gid, function(ok, err)
        if not ok then return cb(false, err) end
        if not isOwner(player, gid) then
            refund(player, d.upgradePrice, 'upgrade-refund:' .. gid)
            return cb(false, 'not your garage')
        end
        Upgrades[gid] = { account = account, level = upgradeLevel(gid, account) + 1 }
        saveUpgrade(gid)
        cb(true, nil, GetCapacity(gid, account))
    end)
end
exports('UpgradeGarage', UpgradeGarage)

--- Bring a car to a garage (the nearest with a free bay unless `gid`). A car that is out is collected. cb(ok, err, gid).
function Deliver(player, vid, gid, cb)
    cb = cb or function() end
    local row, m = ownCar(player, vid)
    if not row then return cb(false, m) end
    vid = row.id
    local account = m.account
    if m.destroyed then return cb(false, 'the car is destroyed') end
    if row.state == 'impounded' then return cb(false, 'the car is impounded') end
    for _, sid in ipairs(GetPlayers()) do
        local r = vimp:GetPlayerVehicle(tonumber(sid))
        if r and r.id == vid then return cb(false, 'someone is in the car') end
    end
    for _, s in pairs(Shown) do
        if s.cars[vid] then return cb(false, 'the car is in the garage you are in') end
    end
    local cls = classOfModel(row.model)
    gid = gid or nearestGarage(player, account, cls)
    if not gid then return cb(false, noStorageMessage(cls)) end
    if not isOwner(player, gid) or not isStorageProperty(gid) then return cb(false, 'not your garage') end
    local okClass, whyClass = CanStoreClass(gid, cls)
    if not okClass then return cb(false, whyClass) end
    if m.garage == gid then return cb(false, ('already in %s'):format(placeName(gid))) end
    if not freeBay(gid, account) then return cb(false, ('%s is full'):format(placeName(gid))) end
    charge(player, deliveryFee(), 'deliver:' .. vid, function(ok, err)
        if not ok then return cb(false, err) end
        local now_row = info(vid)
        if not now_row or (now_row.state == 'out' and not vimp:StoreVehicle(player, vid)) or now_row.state == 'impounded'
            or not freeBay(gid, account) then
            refund(player, deliveryFee(), 'deliver-refund:' .. vid)
            return cb(false, 'the car could not be collected')
        end
        m.garage, m.bay = nil, nil
        assign(vid, gid, account)
        TriggerEvent('garageVehicleStored', player, vid, gid)
        cb(true, nil, gid)
    end)
end
exports('Deliver', Deliver)

-- ---- dealership -------------------------------------------------------------------------------------------------------
--- The dealership's list as players see it (optional `classFilter`, e.g. 'boat', 'helicopter', 'plane').
function GetDealership(classFilter)
    local filter = type(classFilter) == 'string' and classFilter ~= '' and classFilter:lower() or nil
    local out = {}
    for _, c in ipairs(Cars) do
        if not filter or c.class:lower() == filter then
            out[#out + 1] = { id = c.id, name = c.name, class = c.class, price = c.price, forSale = c.model ~= nil,
                verified = c.verified, deposit = c.deposit or testDeposit() }
        end
    end
    return out
end
exports('GetDealership', GetDealership)

local function findCar(what)
    what = tostring(what or ''):lower()
    if CarById[what] then return CarById[what] end
    for _, c in ipairs(Cars) do
        if c.name:lower() == what then return c end
    end
    return nil
end

--- Look up a dealership vehicle's surveyed 64-bit model key, name and class by id or name.
function GetVehicleModel(what)
    local c = findCar(what)
    if not c then return nil end
    return c.model, c.name, c.class
end
exports('GetVehicleModel', GetVehicleModel)

--- Buy a vehicle: the bank pays, the car is saved to the buyer (keys come with ownership) and parked in their nearest
--- garage with a free bay, or kept in storage. cb(ok, err, vehicleId).
function BuyVehicle(player, what, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    local c = findCar(what)
    if not c then return cb(false, 'no such vehicle') end
    if not c.model then return cb(false, ('%s is not for sale yet (model not surveyed)'):format(c.name)) end
    if not near(player, Data.dealership.showroom) then return cb(false, 'go to the dealership first') end
    if ownedCount(account) >= maxVehicles() then return cb(false, ('you have the most vehicles (%d)'):format(maxVehicles())) end
    charge(player, c.price, 'buy:' .. c.id, function(ok, err)
        if not ok then return cb(false, err) end
        local vid = GetPlayerName(player) and vimp:GiveVehicle(player, c.model)
        if not vid then
            refund(player, c.price, 'buy-refund:' .. c.id)
            return cb(false, 'the vehicle could not be registered')
        end
        local plate = randomPlate()
        if plate then SetVehicleNumberPlateText(vid, plate) end
        local m = newMeta(vid, account, 'owned', c.name, c.price)
        local where = c.class == 'boat' and Data.dealership.seaDelivery
            or (c.class == 'plane' or c.class == 'helicopter') and Data.dealership.airDelivery
            or (not Data.refuse[c.class] and Data.dealership.delivery or nil)
        if where then
            saveMeta(vid)
            spawnAt(player, vid, where, 0)
        else
            local gid = nearestGarage(player, account, c.class)
            if gid then assign(vid, gid, account) else saveMeta(vid) end
        end
        TriggerEvent('garageVehicleBought', player, vid, c.id, c.price)
        cb(true, nil, vid, m.garage)
    end)
end
exports('BuyVehicle', BuyVehicle)

--- A test drive: a deposit, a temporary car for garage_testdrive_seconds, then the car is deleted and the driver is
--- put back. The deposit comes back unless the car was destroyed. cb(ok, err, vehicleId).
function StartTestDrive(player, what, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    if Tests[player] then return cb(false, 'you are already on a test drive') end
    local c = findCar(what)
    if not c then return cb(false, 'no such vehicle') end
    if not c.model then return cb(false, ('%s cannot be driven yet (model not surveyed)'):format(c.name)) end
    if not near(player, Data.dealership.showroom) then return cb(false, 'go to the dealership first') end
    local deposit = c.deposit or testDeposit()
    local back = playerPos(player)
    Tests[player] = { pending = true }
    charge(player, deposit, 'test:' .. c.id, function(ok, err)
        if not ok then Tests[player] = nil return cb(false, err) end
        local vid = GetPlayerName(player) and vimp:GiveVehicle(player, c.model)
        if not vid then
            Tests[player] = nil
            refund(player, deposit, 'test-refund:' .. c.id)
            return cb(false, 'the vehicle could not be brought round')
        end
        SetVehicleNumberPlateText(vid, 'TEST')
        newMeta(vid, account, 'test', c.name, c.price)
        saveMeta(vid)
        local at = Data.dealership.testDrive or (back and { x = back.x + 3, y = back.y, z = back.z, h = 0 }) or { x = 0, y = 0, z = 0, h = 0 }
        Tests[player] = { vid = vid, account = account, deposit = deposit, ends = GetGameTimer() + testSeconds() * 1000,
            back = Data.dealership.showroom or back, name = c.name }
        spawnAt(player, vid, at, 0)
        TriggerEvent('garageTestDriveStarted', player, vid, c.id)
        cb(true, nil, vid)
    end)
end
exports('StartTestDrive', StartTestDrive)

--- End a player's test drive (time up, /dealer end, destroyed, left). Returns whether one was running.
function EndTestDrive(player, reason)
    player = tonumber(player) or 0
    local t = Tests[player]
    if not t or t.pending then return false end
    Tests[player] = nil
    local row = info(t.vid)
    local wrecked = reason == 'destroyed' or (row and (row.health or 1000) <= destroyedHealth())
    if row then
        if row.state == 'out' then vimp:StoreVehicle(player, t.vid) end
        vimp:DeleteVehicle(t.vid)
    end
    Meta[t.vid] = nil
    saveMeta(t.vid)
    if reason == 'left' then
        if not wrecked then addClaim(t.account, t.deposit, 'test drive deposit') end
    else
        if not wrecked then refund(player, t.deposit, 'test-back:' .. t.vid) end
        if t.back then TeleportPlayer(player, t.back.x, t.back.y, t.back.z, t.back.h or 0, Data.dealership.name) end
        say(player, wrecked and ('Test drive over: the %s was wrecked, the deposit is kept.'):format(t.name)
            or ('Test drive over. %s deposit returned.'):format(money(t.deposit)))
    end
    TriggerEvent('garageTestDriveEnded', player, t.vid, reason or 'done', not wrecked)
    return true
end
exports('EndTestDrive', EndTestDrive)

-- ---- parking lot (unowned cars) ---------------------------------------------------------------------------------------
local function lotCount(account, lotId)
    local n = 0
    for _, l in pairs(Lot) do
        if l.account == account and l.lot == lotId then n = n + 1 end
    end
    return n
end

local function nearestLot(player)
    local here = playerPos(player)
    local best, bestD
    for _, l in ipairs(Data.lots) do
        local d = dist(here, l.entry)
        if not best or d < bestD then best, bestD = l, d end
    end
    return best
end

local function insertLot(account, lotId, model, plate, preset, primary, secondary, cb)
    local row = { account = account, lot = lotId, model = model, plate = plate, preset = preset or 0,
        primary = primary or 0, secondary = secondary or 0, parkedAt = now() }
    MySQL.insert([[INSERT INTO garage_lot (account, lot_id, model, plate, preset, primary_colour, secondary_colour, parked_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?)]], { account, lotId, model, plate, row.preset, row.primary, row.secondary, row.parkedAt },
        function(id, err)
            if err or not id then return cb(nil, err or 'database') end
            row.id = math.tointeger(id)
            Lot[row.id] = row
            cb(row)
        end)
end

--- Park the car a player drives in a lot: a car that is not theirs (stolen) is kept as it is (model, paint, a plate)
--- and never becomes one of their vehicles. Boats and aircraft are refused. cb(ok, err, lotCarId).
function ParkUnowned(player, lotId, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    local lot = lotId and Data.lotById[lotId] or nearestLot(player)
    if not lot then return cb(false, 'no such lot') end
    if not near(player, lot.entry) then return cb(false, ('drive to %s first'):format(lot.name)) end
    local r = vimp:GetPlayerVehicle(player)
    if not r then return cb(false, 'drive the car in') end
    if not r.driver then return cb(false, 'only the driver can park it') end
    local m = r.id and Meta[r.id]
    if r.id and not (m and m.kind == 'lot' and m.account == account) then
        if m and m.kind == 'test' then return cb(false, 'a test drive car cannot be parked') end
        if m and m.kind == 'tender' then return cb(false, 'a yacht tender cannot be parked in a lot') end
        return cb(false, 'a saved car goes in a garage (/garage store)')
    end
    local model = r.id and (info(r.id) or {}).model or r.model
    if not model or model == 0 then return cb(false, 'the server does not know this car yet: drive a little first') end
    local c = catalogFor(model)
    if lot.allowedClasses then
        if not (c and lot.allowedClasses[c.class]) then
            return cb(false, ('a %s cannot be parked in %s'):format(c and c.class or 'vehicle', lot.name))
        end
    elseif c and Data.refuse[c.class] then
        return cb(false, ('a %s cannot be parked in a lot'):format(c.class))
    end
    if lotCount(account, lot.id) >= lot.bays then return cb(false, ('your %d spots at %s are taken'):format(lot.bays, lot.name)) end
    charge(player, lot.price, 'lot:' .. lot.id, function(ok, err)
        if not ok then return cb(false, err) end
        local plate, preset, primary, secondary
        if r.id then
            plate = GetVehicleNumberPlateText(r.id)
            preset = GetVehiclePaintPreset(r.id)
            primary, secondary = GetVehicleColours(r.id)
        else
            plate, preset, primary, secondary = randomPlate() or 'LOT', r.preset, r.primary, r.secondary
        end
        insertLot(account, lot.id, model, plate, preset, primary, secondary, function(row, e)
            if not row then
                refund(player, lot.price, 'lot-refund:' .. lot.id)
                return cb(false, 'the lot could not take it: ' .. tostring(e))
            end
            if r.id then
                vimp:StoreVehicle(player, r.id)
                vimp:DeleteVehicle(r.id)
                Meta[r.id] = nil
                saveMeta(r.id)
            else
                TriggerClientEvent('lisan-garages:dropCar', player)
            end
            TriggerEvent('garageLotParked', player, row.id, lot.id)
            cb(true, nil, row.id)
        end)
    end)
end
exports('ParkUnowned', ParkUnowned)

--- A player's cars in lots.
function ListLot(player)
    local account = playerAccount(player)
    local out = {}
    for _, l in pairs(Lot) do
        if l.account == account then
            local c = catalogFor(l.model)
            local lot = Data.lotById[l.lot]
            out[#out + 1] = { id = l.id, lot = l.lot, lotName = lot and lot.name or l.lot, plate = l.plate,
                label = c and c.name or ('model %X'):format(l.model), parkedAt = l.parkedAt }
        end
    end
    table.sort(out, function(a, b) return a.id < b.id end)
    return out
end
exports('ListLot', ListLot)

--- Take a car out of a lot: it comes back as it went in, repaired, as a temporary car (not one of the player's vehicles;
--- parked again it goes back to the lot). cb(ok, err, vehicleId).
function Unpark(player, lotCarId, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    local l = Lot[math.tointeger(tonumber(lotCarId)) or -1]
    if not account or not l or l.account ~= account then return cb(false, 'no such car in your lots') end
    local lot = Data.lotById[l.lot]
    if not near(player, lot and lot.entry) then return cb(false, ('go to %s first'):format(lot and lot.name or l.lot)) end
    local vid = vimp:GiveVehicle(player, l.model)
    if not vid then return cb(false, 'the car could not be brought round') end
    SetVehicleNumberPlateText(vid, l.plate)
    if l.preset ~= 0 then SetVehiclePaintPreset(vid, l.preset) end
    if l.primary ~= 0 or l.secondary ~= 0 then SetVehicleColours(vid, l.primary, l.secondary) end
    SetVehicleEngineHealth(vid, 1000.0)
    local m = newMeta(vid, account, 'lot', '', 0)
    m.lot = l.lot
    saveMeta(vid)
    local here = playerPos(player)
    local at = (lot and lot.exit) or (here and { x = here.x + 3, y = here.y, z = here.z, h = 0 })
    if at and not vimp:SpawnVehicle(player, vid, at.x, at.y, at.z, at.h or 0) then at = nil end
    if not at then
        vimp:DeleteVehicle(vid)
        Meta[vid] = nil
        saveMeta(vid)
        return cb(false, 'the car could not be brought round')
    end
    Lot[l.id] = nil
    MySQL.update('DELETE FROM garage_lot WHERE id = ?', { l.id }, logErr('lot'))
    TriggerEvent('garageLotRetrieved', player, l.id, vid)
    cb(true, nil, vid)
end
exports('Unpark', Unpark)

--- A lot car left in storage (its driver left, the server restarted) goes back to its lot as it is.
local function returnToLot(vid)
    local m = Meta[vid]
    local row = info(vid)
    if not m or not row then return end
    local plate = GetVehicleNumberPlateText(vid)
    local preset = GetVehiclePaintPreset(vid)
    local a, b = GetVehicleColours(vid)
    insertLot(m.account, m.lot or (Data.lots[1] and Data.lots[1].id) or 'lot', row.model, plate, preset, a, b, function(r)
        if not r then return end
        vimp:DeleteVehicle(vid)
        Meta[vid] = nil
        saveMeta(vid)
    end)
end

-- ---- customs shop -----------------------------------------------------------------------------------------------------
local function atShop(player)
    local any = false
    for _, s in ipairs(Data.shops) do
        if s.entry then
            any = true
            if near(player, s.entry) then return true end
        end
    end
    return not any
end

local function parseHex(v)
    if v == nil then return nil end
    if type(v) == 'number' then return math.tointeger(v) end
    v = tostring(v)
    if not v:match('^0[xX]%x+$') and not v:match('^%d+$') then return nil end
    return math.tointeger(tonumber(v))
end

--- Change a car at the customs shop: what = 'paint' {primary, secondary, preset} or {name} from the catalogue,
--- 'plate' {text}, 'mod' {name}, 'repair'. The car is the one the player drives, or `vid`. Paid from the bank, written to
--- the saved vehicle (the owner's game applies it). cb(ok, err, price).
function Customize(player, vid, what, args, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    args = type(args) == 'table' and args or {}
    if not vid then
        local r = vimp:GetPlayerVehicle(player)
        vid = r and r.id
        if not vid then return cb(false, 'drive your car in') end
    end
    local row, m = ownCar(player, vid)
    if not row then return cb(false, m) end
    vid = row.id
    if m.destroyed or row.state == 'impounded' then return cb(false, 'the car is not here') end
    if not atShop(player) then return cb(false, 'go to a customs shop first') end
    local cat = Data.catalog
    local price, apply
    if what == 'paint' then
        local a, b, preset = parseHex(args.primary), parseHex(args.secondary), parseHex(args.preset)
        if args.name then
            for _, p in ipairs(cat.paints) do
                if p.name:lower() == tostring(args.name):lower() then a, b, price = p.primary, p.secondary, p.price end
            end
            if not a then return cb(false, 'no such paint') end
        end
        if not a then return cb(false, 'give a colour item hash (0x...)') end
        price = price or cat.paint
        apply = function()
            local ok = SetVehicleColours(vid, a, b or a)
            if ok and preset then ok = SetVehiclePaintPreset(vid, preset) end
            return ok
        end
    elseif what == 'plate' then
        local text = tostring(args.text or ''):upper()
        if not text:match('^[A-Z0-9 ]+$') or #text > 8 or text:match('^ *$') then
            return cb(false, 'a plate is 1 to 8 letters, digits or spaces')
        end
        if plateTaken(text, vid) then return cb(false, 'that plate is taken') end
        price = cat.plate
        apply = function() return SetVehicleNumberPlateText(vid, text) end
    elseif what == 'mod' then
        local mod
        for _, x in ipairs(cat.mods) do
            if x.name:lower() == tostring(args.name or ''):lower() then mod = x end
        end
        if not mod then return cb(false, #cat.mods == 0 and 'no mods are surveyed yet' or 'no such mod') end
        price = mod.price
        apply = function() return SetVehicleMod(vid, mod.slot, mod.item) end
    elseif what == 'repair' then
        price = cat.repair
        apply = function() return SetVehicleEngineHealth(vid, 1000.0) end
    else
        return cb(false, 'paint, plate, mod or repair')
    end
    charge(player, price, 'custom:' .. what .. ':' .. vid, function(ok, err)
        if not ok then return cb(false, err) end
        if not info(vid) or not apply() then
            refund(player, price, 'custom-refund:' .. vid)
            return cb(false, 'the shop could not do it')
        end
        TriggerEvent('garageVehicleCustomized', player, vid, what)
        cb(true, nil, price)
    end)
end
exports('Customize', Customize)

-- ---- impound and towing -----------------------------------------------------------------------------------------------
local function isPoliceOnDuty(player)
    if not started('lisan-mdt') then return false end
    local ok, allowed = pcall(function() return exports['lisan-mdt']:ValidateMdtAccess(player) end)
    return ok and allowed == true
end

local function isTowOnDuty(player)
    if not started('lisan-jobs') then return false end
    local ok, job = pcall(function() return exports['lisan-jobs']:GetJob(player) end)
    return ok and type(job) == 'table' and job.name == 'tow' and job.onDuty == true
end

local function findByPlate(plate)
    plate = tostring(plate or ''):upper()
    for _, r in ipairs(vimp:ListAllVehicles()) do
        if r.plate:upper() == plate then return r end
    end
    return nil
end

local function nearestCar(player)
    local here = playerPos(player)
    local best, bestD
    for _, r in ipairs(vimp:ListAllVehicles()) do
        if r.state == 'out' and r.position then
            local d = dist(here, { x = r.position[1], y = r.position[2], z = r.position[3] })
            if d <= impoundRadius() and (not best or d < bestD) then best, bestD = r, d end
        end
    end
    return best
end

local function doImpound(actor, target, fee, reason, defaultBy, isTow)
    local row
    if target == nil or target == '' then
        if actor == 0 then return false, 'give a plate' end
        row = nearestCar(actor)
        if not row then return false, ('no saved car within %d m (other cars cannot be impounded)'):format(impoundRadius()) end
    elseif math.tointeger(tonumber(target)) and info(math.tointeger(tonumber(target))) then
        row = info(math.tointeger(tonumber(target)))
    else
        row = findByPlate(target)
        if not row then return false, 'no saved car with that plate' end
    end
    fee = math.tointeger(tonumber(fee)) or (isTow and towImpoundFee() or impoundFee())
    if fee < 0 or fee > impoundMaxFee() then return false, ('the fee is 0 to %s'):format(money(impoundMaxFee())) end
    local m = metaOf(row.id, row)
    if m.destroyed then return false, 'the car is already a wreck' end
    if row.state == 'impounded' and m.impound then return false, 'already impounded' end
    for p, t in pairs(Tests) do
        if t.vid == row.id then EndTestDrive(p, 'destroyed') end
    end
    if m.kind ~= 'owned' then
        vimp:DeleteVehicle(row.id)
        Meta[row.id] = nil
        saveMeta(row.id)
        TriggerEvent('garageVehicleImpounded', row.id, row.owner, 0, actor)
        if isTow then TriggerEvent('garageVehicleTowed', row.id, row.owner, 0, actor) end
        return true, row.id
    end
    if not vimp:ImpoundVehicle(row.id) and row.state ~= 'impounded' then return false, 'the car cannot be impounded' end
    m.garage, m.bay = nil, nil
    m.impound = { fee = fee, reason = tostring(reason or ''):sub(1, 120), by = playerAccount(actor) or defaultBy, at = now() }
    saveMeta(row.id)
    notify(m.account, 'Impounded', ('%s (%s) was impounded: %s fee at %s.'):format(labelOf(m, row), row.plate, money(fee),
        Data.impound.name))
    TriggerEvent('garageVehicleImpounded', row.id, row.owner, fee, actor)
    if isTow then TriggerEvent('garageVehicleTowed', row.id, row.owner, fee, actor) end
    return true, row.id
end

--- Impound a saved car (on-duty police or tow; officer 0 is the console). Owned cars wait at the impound lot for a fee;
--- a test drive, tender or lot car is seized (deleted). `target` is a plate, a vehicle id, or nil for the nearest car.
--- Returns ok, err-or-vehicleId.
function Impound(officer, target, fee, reason)
    officer = tonumber(officer) or 0
    local tow = officer ~= 0 and isTowOnDuty(officer)
    if officer ~= 0 and not isPoliceOnDuty(officer) and not tow then return false, 'on-duty police only' end
    return doImpound(officer, target, fee, reason, 'console', tow)
end
exports('Impound', Impound)

--- Tow an abandoned or illegally parked saved vehicle into the garages impound with a fee (lisan-workjobs hook and
--- on-duty tow workers). `worker` is an on-duty tow worker, on-duty police officer, or 0 (server).
function TowImpound(worker, target, fee, reason)
    worker = tonumber(worker) or 0
    if worker ~= 0 and not isTowOnDuty(worker) and not isPoliceOnDuty(worker) then
        return false, 'on-duty tow or police only'
    end
    local why = (type(reason) == 'string' and reason ~= '') and reason or 'Towed (abandoned)'
    return doImpound(worker, target, fee, why, 'tow', true)
end
exports('TowImpound', TowImpound)

--- The MDT's impound action (lisan-mdt forwards vehicles.* here). cb(data, err).
function PoliceCall(src, method, args, cb)
    cb = cb or function() end
    args = type(args) == 'table' and args or {}
    if not isPoliceOnDuty(src) then return cb(nil, 'on-duty police only') end
    if method == 'vehicles.lookup' then
        local row = findByPlate(args.plate)
        if not row then return cb(nil, 'no saved car with that plate') end
        local m = metaOf(row.id, row)
        local st = stateOf(row.id, row)
        cb({ id = row.id, plate = row.plate, label = labelOf(m, row), state = st, impound = m.impound,
            insured = m.insured, owner = row.owner })
    elseif method == 'vehicles.impound' then
        local ok, res = Impound(src, args.plate, args.fee, args.reason)
        if ok then cb({ id = res }) else cb(nil, res) end
    else
        cb(nil, 'unknown method')
    end
end
exports('PoliceCall', PoliceCall)

--- Pay the impound fee and get the car back: it is collected at the impound lot (or put in storage while the lot is
--- not surveyed, or the owner is elsewhere). cb(ok, err).
function ReleaseImpound(player, vid, cb)
    cb = cb or function() end
    local row, m = ownCar(player, vid)
    if not row then return cb(false, m) end
    vid = row.id
    if m.destroyed then return cb(false, 'the car is destroyed: claim it on your insurance') end
    if row.state ~= 'impounded' then return cb(false, 'the car is not impounded') end
    local fee = m.impound and m.impound.fee or 0
    charge(player, fee, 'release:' .. vid, function(ok, err)
        if not ok then return cb(false, err) end
        if not vimp:ReleaseVehicle(player, vid) then
            refund(player, fee, 'release-refund:' .. vid)
            return cb(false, 'the car could not be released')
        end
        m.impound = nil
        local spot = Data.impound.exit
        local cls = classOfModel(row.model)
        if spot and not Data.refuse[cls] and near(player, Data.impound.entry) then
            saveMeta(vid)
            spawnAt(player, vid, spot, 0)
        else
            local gid = nearestGarage(player, m.account, cls)
            if gid then assign(vid, gid, m.account) else saveMeta(vid) end
        end
        TriggerEvent('garageVehicleReleased', vid, m.account)
        cb(true, nil, m.garage)
    end)
end
exports('ReleaseImpound', ReleaseImpound)

-- ---- insurance and destruction ----------------------------------------------------------------------------------------
--- Insure a car (pays the first week now) or end its insurance. cb(ok, err, premium).
function SetInsured(player, vid, on, cb)
    cb = cb or function() end
    local row, m = ownCar(player, vid)
    if not row then return cb(false, m) end
    vid = row.id
    if not on then
        m.insured, m.missed = false, 0
        saveMeta(vid)
        return cb(true, nil, 0)
    end
    if m.insured then return cb(false, 'already insured') end
    if m.destroyed then return cb(false, 'a wreck cannot be insured') end
    local premium = premiumOf(m, row)
    local t = now()
    chargeAccount(m.account, premium, ('gar:ins:%d:%d'):format(vid, t), function(ok, err)
        if not ok then return cb(false, err) end
        m.insured, m.premium, m.paidThrough, m.missed = true, premium, t + weekSeconds(), 0
        saveMeta(vid)
        cb(true, nil, premium)
    end)
end
exports('SetInsured', SetInsured)

--- Weekly premiums. Online owners (and offline ones, when an account-keyed debit exists) are charged per week, with a
--- request id per car and week so a retry never charges twice; a missed week is counted, and after
--- garage_insurance_max_missed the insurance lapses.
function RunInsuranceBilling(at)
    at = at or now()
    local week = weekSeconds()
    for vid, m in pairs(Meta) do
        if m.insured and m.paidThrough and m.paidThrough <= at then
            local from = m.paidThrough
            chargeAccount(m.account, m.premium, ('gar:ins:%d:%d'):format(vid, from), function(ok)
                if not Meta[vid] or not m.insured or m.paidThrough ~= from then return end
                if ok then
                    m.paidThrough, m.missed = from + week, 0
                else
                    m.missed = (m.missed or 0) + 1
                    m.paidThrough = from + week
                    if m.missed >= insuranceMaxMissed() then
                        m.insured = false
                        notify(m.account, 'Insurance', ('Insurance on %s lapsed (unpaid).'):format(labelOf(m)))
                    end
                end
                saveMeta(vid)
            end)
        end
    end
end
exports('RunInsuranceBilling', RunInsuranceBilling)

function SetGarageClock(t) clockOverride = tonumber(t) end
exports('SetGarageClock', SetGarageClock)

--- A car is a wreck: it leaves the world (held at the impound lot as destroyed). Insured at that moment, its owner can
--- claim it back for the deductible. Test drive and lot cars are simply gone.
function DestroyVehicle(vid)
    vid = math.tointeger(tonumber(vid))
    local row = vid and info(vid)
    if not row then return false, 'no such car' end
    local m = metaOf(vid, row)
    if m.destroyed then return false, 'already destroyed' end
    for p, t in pairs(Tests) do
        if t.vid == vid then
            EndTestDrive(p, 'destroyed')
            return true
        end
    end
    if m.kind ~= 'owned' then
        vimp:DeleteVehicle(vid)
        Meta[vid] = nil
        saveMeta(vid)
        TriggerEvent('garageVehicleDestroyed', vid, m.account, false)
        return true
    end
    if row.state ~= 'impounded' then vimp:ImpoundVehicle(vid) end
    m.destroyed, m.destroyedInsured, m.impound = true, m.insured, nil
    m.garage, m.bay = nil, nil
    saveMeta(vid)
    notify(m.account, 'Destroyed', m.destroyedInsured
        and ('%s was destroyed. Claim it on your insurance for %s.'):format(labelOf(m, row), money(deductibleOf(m, row)))
        or ('%s was destroyed and was not insured.'):format(labelOf(m, row)))
    TriggerEvent('garageVehicleDestroyed', vid, m.account, m.destroyedInsured)
    return true
end
exports('DestroyVehicle', DestroyVehicle)

--- Claim a destroyed car that was insured: pay the deductible, get it back repaired. cb(ok, err, deductible).
function ClaimInsurance(player, vid, cb)
    cb = cb or function() end
    local row, m = ownCar(player, vid)
    if not row then return cb(false, m) end
    vid = row.id
    if not m.destroyed then return cb(false, 'the car is not destroyed') end
    if not m.destroyedInsured then return cb(false, 'the car was not insured when it was destroyed') end
    local d = deductibleOf(m, row)
    charge(player, d, 'claim:' .. vid, function(ok, err)
        if not ok then return cb(false, err) end
        if not vimp:ReleaseVehicle(player, vid) then
            refund(player, d, 'claim-refund:' .. vid)
            return cb(false, 'the claim could not be settled')
        end
        SetVehicleEngineHealth(vid, 1000.0)
        SetVehicleFuelLevel(vid, 100.0)
        m.destroyed, m.destroyedInsured = false, false
        local gid = nearestGarage(player, m.account, classOfModel(row.model))
        if gid then assign(vid, gid, m.account) else saveMeta(vid) end
        TriggerEvent('garageInsuranceClaimed', vid, m.account)
        cb(true, nil, d)
    end)
end
exports('ClaimInsurance', ClaimInsurance)

--- Give up a destroyed (or any) car for good.
function Scrap(player, vid)
    local row, m = ownCar(player, vid)
    if not row then return false, m end
    if row.state == 'out' then return false, 'store it first' end
    vimp:DeleteVehicle(row.id)
    Meta[row.id] = nil
    saveMeta(row.id)
    return true
end
exports('Scrap', Scrap)

-- ---- views ------------------------------------------------------------------------------------------------------------
local function packVehicle(row)
    local m = metaOf(row.id, row)
    local st, gid = stateOf(row.id, row)
    local c = catalogFor(row.model)
    return {
        id = row.id, plate = row.plate, label = labelOf(m, row), class = c and c.class or nil, state = st,
        garage = gid, garageName = gid and placeName(gid) or nil, bay = m.bay,
        fuel = row.fuel, health = row.health,
        impoundFee = m.impound and m.impound.fee or nil, impoundReason = m.impound and m.impound.reason or nil,
        insured = m.insured, premium = m.insured and m.premium or premiumOf(m, row), paidThrough = m.paidThrough,
        missed = m.missed, deductible = deductibleOf(m, row), claimable = m.destroyed and m.destroyedInsured,
        value = valueOf(m, row),
    }
end

--- A player's vehicles as the Garage app shows them (owned ones only: no test drive or lot cars).
function ListPlayerVehicles(player)
    local out = {}
    for _, row in ipairs(vimp:ListVehicles(player) or {}) do
        local m = metaOf(row.id, row)
        if m.kind == 'owned' then out[#out + 1] = packVehicle(row) end
    end
    table.sort(out, function(a, b) return a.id < b.id end)
    return out
end
exports('ListPlayerVehicles', ListPlayerVehicles)

-- A private sale releases the old bay and policy. Test drives and lot cars cannot be sold.
exports('SellStoredVehicle', function(player, vid, buyer)
    local dest, m = playerAccount(buyer), metaOf(vid)
    if not Ready or not dest or not m or m.kind ~= 'owned' or m.destroyed
        or m.account ~= playerAccount(player) or ownedCount(dest) >= maxVehicles() then return false end
    if not vimp:TransferVehicle(player,vid,buyer) then return false end
    newMeta(vid,dest,'owned',m.label,m.value)
    saveMeta(vid)
    return true
end)

local function packGarages(player)
    local account = playerAccount(player)
    local out = {}
    for _, gid in ipairs(garagesOf(player)) do
        local d = garageDef(gid)
        local coords = ResolveLotCoords(gid) or {}
        out[#out + 1] = { id = gid, name = placeName(gid), kind = GetStorageKind(gid),
            used = #carsIn(gid), bays = GetCapacity(gid, account),
            maxBays = d.maxBays, upgradePrice = d.upgradePrice, upgradeBays = d.upgradeBays,
            spawnKnown = coords.spawn ~= nil }
    end
    return out
end

--- Where a car is: state (out, garage, storage, impounded, destroyed) and the garage id.
function GetVehicleState(vid)
    return stateOf(math.tointeger(tonumber(vid)) or -1)
end
exports('GetVehicleState', GetVehicleState)

-- ---- phone ------------------------------------------------------------------------------------------------------------
--- lisan-phone forwards its "garage.*" calls here. cb(data, err).
function PhoneCall(src, method, args, cb)
    cb = cb or function() end
    args = type(args) == 'table' and args or {}
    if not playerAccount(src) then return cb(nil, 'unknown player') end
    local function done(ok, err, extra) if ok then cb({ ok = true, extra = extra }) else cb(nil, err) end end
    if method == 'garage.list' then
        cb({ vehicles = ListPlayerVehicles(src), garages = packGarages(src), lot = ListLot(src),
            impound = Data.impound.name, deliveryFee = deliveryFee() })
    elseif method == 'garage.deliver' then
        Deliver(src, args.id, args.garage, done)
    elseif method == 'garage.store' then
        local vehicle = vimp:GetPlayerVehicle(src)
        if not vehicle or vehicle.id ~= tonumber(args.id) then return cb(nil, 'Drive this car to your garage first') end
        StoreInGarage(src, args.garage, done)
    elseif method == 'garage.retrieve' then
        RetrieveVehicle(src, args.id, args.garage, done)
    elseif method == 'garage.insure' then
        SetInsured(src, args.id, args.on ~= false, done)
    elseif method == 'garage.claim' then
        ClaimInsurance(src, args.id, done)
    elseif method == 'garage.release' then
        ReleaseImpound(src, args.id, done)
    elseif method == 'garage.upgrade' then
        UpgradeGarage(src, tostring(args.garage or ''), done)
    else
        cb(nil, 'unknown method')
    end
end
exports('PhoneCall', PhoneCall)

-- ---- reconciling ------------------------------------------------------------------------------------------------------
--- Bring a player's cars in line with our rows (on join and at start): an abandoned test drive is deleted, a lot car
--- goes back to its lot, a car the restart impounded (it was out) is released to where it lived.
local function reconcile(player)
    local account = playerAccount(player)
    if not account then return end
    local seen = {}
    for _, row in ipairs(vimp:ListVehicles(player) or {}) do
        seen[row.id] = true
        local m = metaOf(row.id, row)
        if Tests[player] and Tests[player].vid == row.id then
            -- still driving it
        elseif m.kind == 'test' or m.kind == 'tender' then
            if row.state ~= 'out' then
                vimp:DeleteVehicle(row.id)
                Meta[row.id] = nil
                saveMeta(row.id)
            end
        elseif m.kind == 'lot' then
            if row.state ~= 'out' then
                if row.state == 'impounded' then vimp:ReleaseVehicle(player, row.id) end
                returnToLot(row.id)
            end
        elseif row.state == 'impounded' and not m.impound and not m.destroyed then
            vimp:ReleaseVehicle(player, row.id)
        end
    end
    for vid, m in pairs(Meta) do
        if m.account == account and not seen[vid] and not info(vid) then
            Meta[vid] = nil
            saveMeta(vid)
        end
    end
end
exports('Reconcile', reconcile)

--- Out cars whose engine is past garage_destroyed_health are wrecks; test drives run out.
local function watch()
    local t = GetGameTimer()
    for p, test in pairs(Tests) do
        if not test.pending and t >= test.ends then EndTestDrive(p, 'time') end
    end
    local limit = destroyedHealth()
    for _, sid in ipairs(GetPlayers()) do
        for _, row in ipairs(vimp:ListVehicles(tonumber(sid)) or {}) do
            if row.state == 'out' and (row.health or 1000) <= limit then DestroyVehicle(row.id) end
        end
    end
end
exports('Watch', watch)

-- ---- commands ---------------------------------------------------------------------------------------------------------
local HELP = '/garage list | store [lot] | retrieve <car> [lot] | out [car] [lot] | deliver <car> [lot] | upgrade <lot> | park [lot] | lot | '
    .. 'unpark <n> | insure <car> [off] | claim <car> | release <car> | scrap <car> | paint <0xprimary> [0xsecondary] | '
    .. 'plate <text> | mod <name> | repair; /dealer [list [class]] | buy <car> | test <car> | end; /impound [plate] [fee] [reason]; /towimpound [plate] [fee] [reason]'

local function reply(src, okText)
    return function(ok, err, extra)
        if ok then say(src, type(okText) == 'function' and okText(extra) or okText)
        else say(src, 'Failed: ' .. tostring(err)) end
    end
end

RegisterCommand('garage', function(src, args)
    if src == 0 then return print('players only') end
    local sub = (args[1] or ''):lower()
    local a2 = args[2]
    if sub == 'list' then
        local list = ListPlayerVehicles(src)
        if #list == 0 then say(src, 'You have no vehicles. /dealer to buy one.') end
        for _, v in ipairs(list) do
            local where = v.state == 'garage' and ('in %s, bay %s'):format(v.garageName, tostring(v.bay))
                or v.state == 'impounded' and ('impounded, fee %s'):format(money(v.impoundFee or 0))
                or v.state == 'destroyed' and (v.claimable and ('destroyed, claim for %s'):format(money(v.deductible)) or 'destroyed, not insured')
                or v.state
            say(src, ('#%d %s [%s]: %s%s'):format(v.id, v.label, v.plate, where, v.insured and ', insured' or ''))
        end
        for _, g in ipairs(packGarages(src)) do
            say(src, ('%s (%s): %d of %d bays used (up to %d, %s for %d more)'):format(g.name, g.kind, g.used, g.bays, g.maxBays,
                money(g.upgradePrice), g.upgradeBays))
        end
    elseif sub == 'store' then
        StoreInGarage(src, a2, reply(src, function(bay) return ('Stored in bay %s.'):format(tostring(bay)) end))
    elseif sub == 'retrieve' and a2 then
        RetrieveVehicle(src, a2, args[3], reply(src, function(gid) return ('Retrieved at %s.'):format(placeName(gid)) end))
    elseif sub == 'out' then
        local s = Shown[src]
        if not s then
            if a2 then
                return RetrieveVehicle(src, a2, args[3], reply(src, function(gid) return ('Retrieved at %s.'):format(placeName(gid)) end))
            end
            return say(src, 'Go into your garage first (/property enter <garage>), or use /garage retrieve <id> [lot].')
        end
        if a2 then
            local ok, err = ChooseDriveOut(src, a2)
            if not ok then return say(src, err) end
        end
        exports['lisan-property']:Exit(src)
    elseif sub == 'deliver' and a2 then
        Deliver(src, a2, args[3], reply(src, function(gid) return ('Delivered to %s.'):format(placeName(gid)) end))
    elseif sub == 'upgrade' and a2 then
        UpgradeGarage(src, a2, reply(src, function(cap) return ('%s now has %d bays.'):format(placeName(a2), cap) end))
    elseif sub == 'park' then
        ParkUnowned(src, a2, reply(src, function(id) return ('Parked (lot car #%d). /garage lot to see it.'):format(id) end))
    elseif sub == 'lot' then
        local list = ListLot(src)
        if #list == 0 then say(src, 'Nothing of yours in the lots.') end
        for _, l in ipairs(list) do say(src, ('#%d %s [%s] at %s'):format(l.id, l.label, l.plate, l.lotName)) end
    elseif sub == 'unpark' and a2 then
        Unpark(src, a2, reply(src, 'Your car is out front.'))
    elseif sub == 'insure' and a2 then
        SetInsured(src, a2, (args[3] or ''):lower() ~= 'off', reply(src, function(p)
            return p > 0 and ('Insured: %s a week.'):format(money(p)) or 'Insurance ended.'
        end))
    elseif sub == 'claim' and a2 then
        ClaimInsurance(src, a2, reply(src, function(d) return ('Claim settled (%s deductible). The car is back.'):format(money(d)) end))
    elseif sub == 'release' and a2 then
        ReleaseImpound(src, a2, reply(src, 'Released.'))
    elseif sub == 'scrap' and a2 then
        local ok, err = Scrap(src, a2)
        say(src, ok and 'Scrapped.' or ('Failed: ' .. tostring(err)))
    elseif sub == 'paint' and a2 then
        local what = { primary = a2, secondary = args[3], preset = args[4] }
        if not parseHex(a2) then what = { name = table.concat(args, ' ', 2) } end
        Customize(src, nil, 'paint', what, reply(src, function(p) return ('Painted (%s).'):format(money(p)) end))
    elseif sub == 'plate' and a2 then
        Customize(src, nil, 'plate', { text = table.concat(args, ' ', 2) }, reply(src, function(p) return ('New plate (%s).'):format(money(p)) end))
    elseif sub == 'mod' and a2 then
        Customize(src, nil, 'mod', { name = table.concat(args, ' ', 2) }, reply(src, function(p) return ('Fitted (%s).'):format(money(p)) end))
    elseif sub == 'repair' then
        Customize(src, nil, 'repair', {}, reply(src, function(p) return ('Repaired (%s).'):format(money(p)) end))
    elseif sub == 'wreck' and a2 and GetConvarInt('dev', 0) == 1 then
        local ok, err = DestroyVehicle(a2)
        say(src, ok and 'Wrecked (dev).' or tostring(err))
    else
        say(src, HELP)
    end
end, false)

RegisterCommand('dealer', function(src, args)
    if src == 0 then return print('players only') end
    local sub = (args[1] or 'list'):lower()
    local what = table.concat(args, ' ', 2)
    if sub == 'list' then
        for _, c in ipairs(GetDealership(args[2])) do
            say(src, ('%s: %s (%s) %s%s'):format(c.id, c.name, c.class, money(c.price), c.forSale and '' or ' - not for sale yet'))
        end
    elseif sub == 'buy' and what ~= '' then
        BuyVehicle(src, what, reply(src, function() return 'Bought. /garage list to see it.' end))
    elseif sub == 'test' and what ~= '' then
        StartTestDrive(src, what, reply(src, function()
            return ('Test drive: %d seconds. /dealer end to bring it back.'):format(testSeconds())
        end))
    elseif sub == 'end' then
        if not EndTestDrive(src, 'done') then say(src, 'You are not on a test drive.') end
    else
        say(src, HELP)
    end
end, false)

RegisterCommand('impound', function(src, args)
    local target = args[1]
    if target == 'near' then target = nil end
    local ok, res = Impound(src, target, args[2], table.concat(args, ' ', 3))
    say(src, ok and ('Impounded car #%d.'):format(res) or ('Failed: ' .. tostring(res)))
end, false)

RegisterCommand('towimpound', function(src, args)
    local target = args[1]
    if target == 'near' then target = nil end
    local ok, res = TowImpound(src, target, args[2], table.concat(args, ' ', 3))
    say(src, ok and ('Towed vehicle #%d to impound.'):format(res) or ('Failed: ' .. tostring(res)))
end, false)

-- ---- prompts (surveyed places only) -----------------------------------------------------------------------------------
local PromptIds = {}
local function addPrompts()
    if not started('prompts') then return end
    for _, id in ipairs(PromptIds) do pcall(function() exports.prompts:Remove(id) end) end
    PromptIds = {}
    local function add(at, label, event)
        if not at then return end
        local ok, id = pcall(function()
            return exports.prompts:AddFor(-1, { coords = { at.x, at.y, at.z }, radius = 3.0, label = label, marker = true,
                event = event })
        end)
        if ok and id then PromptIds[#PromptIds + 1] = id end
    end
    for _, l in ipairs(Data.lots) do add(l.entry, 'Park in ' .. l.name, 'lisan-garages:prompt:park') end
    add(Data.dealership.showroom, Data.dealership.name, 'lisan-garages:prompt:dealer')
    for _, s in ipairs(Data.shops) do add(s.entry, s.name, 'lisan-garages:prompt:shop') end
end

RegisterNetEvent('lisan-garages:prompt:park', function()
    local src = source
    ParkUnowned(src, nil, reply(src, function(id) return ('Parked (lot car #%d).'):format(id) end))
end)
RegisterNetEvent('lisan-garages:prompt:dealer', function() say(source, 'Dealership: /dealer list, /dealer buy <car>, /dealer test <car>') end)
RegisterNetEvent('lisan-garages:prompt:shop', function() say(source, 'Customs: /garage paint, /garage plate, /garage mod, /garage repair') end)

-- ---- lifecycle --------------------------------------------------------------------------------------------------------
AddEventHandler('propertyEntered', function(player, id)
    if isStorageProperty(id) then showGarage(tonumber(player), id) end
end)

AddEventHandler('propertyExited', function(player, id)
    hideGarage(tonumber(player), id)
end)

--- A garage changes hands: its cars move to storage (their owner keeps them) and its upgrades are gone.
local function garageGone(id, account)
    for vid, m in pairs(Meta) do
        if m.garage == id then
            m.garage, m.bay = nil, nil
            saveMeta(vid)
            notify(m.account, 'Garage', ('%s left %s and is in storage now.'):format(labelOf(m), id))
        end
    end
    if Upgrades[id] then
        Upgrades[id] = nil
        saveUpgrade(id)
    end
end
AddEventHandler('propertyReleased', function(id, account) garageGone(id, account) end)
AddEventHandler('propertyTransferred', function(id, from) garageGone(id, from) end)

AddEventHandler('onResourceStart', function(name)
    if name ~= RES then return end
    loadData()
    ensureSchema(function()
        loadState(function()
            Ready = true
            local n = 0
            for _ in pairs(Meta) do n = n + 1 end
            print(('%d vehicles for sale, %d lots, %d cars on file'):format(#Cars, #Data.lots, n))
            for _, sid in ipairs(GetPlayers()) do reconcile(tonumber(sid)) end
            addPrompts()
        end)
    end)
end)

AddEventHandler('onResourceStart', function(name)
    if name == 'lisan-property' and Ready then loadData() end
    if name == 'prompts' and Ready then addPrompts() end
end)

AddEventHandler('place:saved', function()
    if Ready then addPrompts() end
end)

AddEventHandler('place:deleted', function()
    if Ready then addPrompts() end
end)

AddEventHandler('onResourceStop', function(name)
    if name ~= RES then return end
    for p in pairs(Tests) do EndTestDrive(p, 'done') end
end)

AddEventHandler('playerJoining', function()
    local src = source
    SetTimeout(5000, function()
        if not GetPlayerName(src) then return end
        payClaims(src)
        reconcile(src)
    end)
end)

AddEventHandler('playerDropped', function()
    local src = source
    if Tests[src] then EndTestDrive(src, 'left') end
    Shown[src] = nil
end)

CreateThread(function()
    while true do
        Wait(2000)
        if Ready then watch() end
    end
end)

CreateThread(function()
    while true do
        Wait(convarInt('garage_billing_seconds', 60, 5) * 1000)
        if Ready then RunInsuranceBilling() end
    end
end)
