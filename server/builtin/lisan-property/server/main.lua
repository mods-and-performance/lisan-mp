-- lisan-property: homes, garages and businesses to buy, rent or mortgage (docs/PROPERTY.md).
-- Server-authoritative: who owns what, who may enter, money and the routing bucket of each property live here.
-- Memory is the truth while the server runs (it decides at once, so a property is never sold twice); every change is
-- written to SQLite (oxmysql) and read back at start.

local RES = GetCurrentResourceName()

-- ---- settings ---------------------------------------------------------------------------------------------------------
local function convarInt(name, def, min)
    local n = math.floor(tonumber(GetConvar(name, tostring(def))) or def)
    if min and n < min then return def end
    return n
end

local function weekSeconds() return convarInt('property_week_minutes', 336, 1) * 60 end -- 7 game days of 48 min
local function maxMissed() return convarInt('property_max_missed', 3, 1) end
local function sellbackBp() return math.min(10000, convarInt('property_sellback_bp', 6000, 0)) end
local function downBp() return math.min(10000, convarInt('property_mortgage_down_bp', 2000, 0)) end
local function mortgageWeeks() return convarInt('property_mortgage_weeks', 10, 1) end
local function interestBp() return convarInt('property_mortgage_interest_bp', 1000, 0) end
local function maxPerPlayer() return convarInt('property_max_per_player', 5, 1) end
local function doorRadius()
    local r = tonumber(GetConvar('property_door_radius', '4.0'))
    if not r or r <= 0 then return 4.0 end
    return r
end
local function tenderRadius()
    local r = tonumber(GetConvar('property_tender_radius', '35.0'))
    if not r or r <= 0 then return 35.0 end
    return r
end

local MAX_GUESTS = 20
local RING_COOLDOWN_MS = 5000
local ADMIT_MS = 60000
local DOOR_OFFER_MS = 30000

-- ---- state ------------------------------------------------------------------------------------------------------------
local Props = {}       -- id -> definition (properties.json)
local Order = {}       -- ids in file order
local Owners = {}      -- id -> { owner, ownerName, mode, price, acquiredAt, paidThrough, missed, remaining, instalment }
local Settings = {}    -- id -> { generation, locked, openHouse, crewId, keysBuild }
local Keys = {}        -- id -> { [account] = name }
local Guests = {}      -- id -> { [account] = name }
local Safe = {}        -- id -> { clean, dirty }
local Inside = {}      -- player -> { id, prev, usedPlace, placeId }
local Busy = {}        -- id -> true while a money operation on it is in flight
local Rang = {}        -- id -> { [player] = ms }
local Admit = {}       -- id -> { [player] = until ms }
local Buckets = {}     -- id -> routing bucket
local ExitPrompts = {} -- id -> promptId inside the property's routing bucket
local DoorPrompts = {} -- player -> { promptId, kind, propId, expiresAt }
local PendingBuys = {} -- player -> { propId, expiresAt }
local Tenders = {}     -- yacht property id -> { vid, player, account, model, name }
local nonce = 0
local Ready = false -- true once the owners are read back from the database

--- Whether the owners are loaded (other resources wait for it before reconciling with GetOwnerAccount).
function IsReady() return Ready end
exports('IsReady', IsReady)

local clockOverride
local function now() return clockOverride or os.time() end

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

local function settingsOf(id)
    local s = Settings[id]
    if not s then
        s = { generation = 0, locked = true, openHouse = false, crewId = nil, keysBuild = false }
        Settings[id] = s
    end
    return s
end

local function nextRequest(tag, account)
    nonce = nonce + 1
    return ('prop:%s:%s:%d:%d'):format(tag, tostring(account), now(), nonce)
end

local function say(src, msg)
    if not src or src == 0 then print(msg) return end
    TriggerClientEvent('chat:addMessage', src, { args = { 'Property', msg } })
end

--- Money errors as a player should read them.
local function moneyErr(e)
    e = tostring(e or 'failed')
    if e:find('insufficient funds', 1, true) then return 'not enough money' end
    if e:find('database disabled', 1, true) then return 'the bank is closed (no database)' end
    return e
end

local function started(res) return GetResourceState(res) == 'started' end
local function money(n) return ('$%s'):format(tostring(math.floor(n or 0)):reverse():gsub('(%d%d%d)', '%1,'):reverse():gsub('^,', '')) end

-- ---- places & prompt helpers ------------------------------------------------------------------------------------------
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

--- Effective coordinates for a property: prefers explicit properties.json door/spawn when set,
--- otherwise resolves from the server places store (`exports.places:Resolve`) by place/property/interior id.
function ResolveCoords(id)
    local d = Props[tostring(id or '')]
    if not d then return nil end
    local byPlace = (d.place ~= '' and resolvePlaceRaw(d.place))
        or resolvePlaceRaw(d.id)
        or resolvePlaceRaw(d.id:gsub('%-', '_'))
    local byInterior = (d.interior ~= '' and resolvePlaceRaw(d.interior)) or nil
    local door = d.door or (byPlace and placePoint(byPlace.door)) or (byInterior and placePoint(byInterior.door))
    local spawn = d.spawn or (byPlace and placePoint(byPlace.interior_spawn)) or (byInterior and placePoint(byInterior.interior_spawn))
    local exitDoor = (byPlace and placePoint(byPlace.exit_door)) or (byInterior and placePoint(byInterior.exit_door))
    local enterPlaceId = nil
    if byPlace and placePoint(byPlace.interior_spawn) then
        enterPlaceId = byPlace.id
    elseif byInterior and placePoint(byInterior.interior_spawn) then
        enterPlaceId = byInterior.id
    elseif byPlace then
        enterPlaceId = byPlace.id
    elseif byInterior then
        enterPlaceId = byInterior.id
    end
    return {
        door = door,
        spawn = spawn,
        exitDoor = exitDoor,
        placeId = enterPlaceId,
    }
end
exports('ResolveCoords', ResolveCoords)

local function findPropertyByPlace(placeId)
    if type(placeId) ~= 'string' or placeId == '' then return nil end
    if Props[placeId] then return placeId end
    local hyphen = placeId:gsub('_', '-')
    if Props[hyphen] then return hyphen end
    local low = placeId:lower()
    local lowNorm = low:gsub('%-', '_')
    local byInterior
    for _, id in ipairs(Order) do
        local d = Props[id]
        if d.place ~= '' and (d.place:lower() == low or d.place:lower():gsub('%-', '_') == lowNorm) then
            return id
        end
        if id:lower():gsub('%-', '_') == lowNorm then
            return id
        end
        if not byInterior and d.interior ~= '' and (d.interior:lower() == low or d.interior:lower():gsub('%-', '_') == lowNorm) then
            byInterior = id
        end
    end
    return byInterior
end

local function isNearDoor(player, id)
    local coords = ResolveCoords(id)
    local door = coords and coords.door
    if not door then return true end
    local ped = GetPlayerPed(player)
    if not DoesEntityExist(ped) then return false, 'too far from the door' end
    local p = GetEntityCoords(ped)
    local dx, dy, dz = p.x - door.x, p.y - door.y, p.z - door.z
    local r = doorRadius()
    if dx * dx + dy * dy + dz * dz > r * r then
        return false, 'too far from the door'
    end
    return true
end

local function addPromptFor(target, spec)
    if started('prompts') then
        local ok, id = pcall(function() return exports.prompts:AddFor(target, spec) end)
        if ok and id and id > 0 then return id end
    end
    if type(__vimp_prompts_add_for) == 'function' then
        local ok, id = pcall(__vimp_prompts_add_for, target, spec)
        if ok and id and id > 0 then return id end
    end
    return nil
end

local function removePrompt(pid)
    if not pid or pid == 0 then return end
    if started('prompts') then
        pcall(function() exports.prompts:Remove(pid) end)
    elseif type(__vimp_prompts_remove) == 'function' then
        pcall(__vimp_prompts_remove, pid)
    end
end

local function clearExitPrompt(id)
    local pid = ExitPrompts[id]
    if pid then
        ExitPrompts[id] = nil
        removePrompt(pid)
    end
end

local function ensureExitPrompt(id)
    clearExitPrompt(id)
    local b = Buckets[id]
    local d = Props[id]
    if not b or not d then return end
    local coords = ResolveCoords(id)
    local ex = coords and coords.exitDoor
    if not ex then return end
    local pid = addPromptFor(-1, {
        coords = { ex.x, ex.y, ex.z },
        radius = 2.0,
        bucket = b,
        label = 'Exit ' .. d.name,
        hold = 0.6,
        marker = true,
        blip = false,
        event = 'lisan-property:exitPrompt',
    })
    if pid then ExitPrompts[id] = pid end
end

local function clearDoorPrompt(player)
    local cur = DoorPrompts[player]
    if cur then
        DoorPrompts[player] = nil
        removePrompt(cur.promptId)
    end
end

local function offerDoorPrompt(player, kind, propId, label, eventName, door, ttlMs)
    clearDoorPrompt(player)
    if not door then return end
    local ttl = ttlMs or DOOR_OFFER_MS
    local pid = addPromptFor(player, {
        coords = { door.x, door.y, door.z },
        radius = 2.5,
        bucket = GetPlayerRoutingBucket(player),
        label = label,
        hold = 0.6,
        marker = false,
        blip = false,
        event = eventName,
    })
    if not pid then return end
    local expires = GetGameTimer() + ttl
    DoorPrompts[player] = { promptId = pid, kind = kind, propId = propId, expiresAt = expires }
    SetTimeout(ttl, function()
        local cur = DoorPrompts[player]
        if cur and cur.promptId == pid then
            clearDoorPrompt(player)
        end
    end)
end

-- ---- data file --------------------------------------------------------------------------------------------------------
local KINDS = {
    home = true, garage = true, business = true,
    yacht = true, marina = true, hangar = true, helipad = true,
}

local function modelKey(v)
    if type(v) == 'number' then return math.tointeger(v) end
    if type(v) ~= 'string' or v == '' then return nil end
    local n = tonumber(v)
    return n and math.tointeger(n) or nil
end

local function point(v)
    if type(v) ~= 'table' then return nil end
    local x, y, z, h = tonumber(v[1] or v.x), tonumber(v[2] or v.y), tonumber(v[3] or v.z), tonumber(v[4] or v.h or v.heading)
    if not (x and y and z) then return nil end
    return { x = x, y = y, z = z, h = math.rad(h or 0.0) } -- JSON degrees to runtime radians
end

--- Parse properties.json text. Returns a list of definitions and a list of problems (bad entries are skipped).
function ParsePropertyList(text)
    local ok, data = pcall(json.decode, text or '')
    if not ok or type(data) ~= 'table' then return {}, { 'properties.json: not JSON' } end
    local list, problems, seen = {}, {}, {}
    for i, p in ipairs(type(data.properties) == 'table' and data.properties or {}) do
        local id = type(p) == 'table' and tostring(p.id or '') or ''
        local why
        if not id:match('^[%w%-_]+$') then why = 'id must be letters, digits, - or _'
        elseif seen[id] then why = 'duplicate id'
        elseif not KINDS[p.kind] then why = 'kind must be home, garage, business, yacht, marina, hangar or helipad'
        elseif not (tonumber(p.price) and tonumber(p.price) >= 1) then why = 'price must be at least 1'
        end
        if why then
            problems[#problems + 1] = ('properties.json entry %d (%s): %s'):format(i, id, why)
        else
            seen[id] = true
            local tenderId = type(p.tender) == 'string' and p.tender or (p.kind == 'yacht' and 'dinghy' or nil)
            list[#list + 1] = {
                id = id,
                name = tostring(p.name or id),
                kind = p.kind,
                area = tostring(p.area or ''),
                place = tostring(p.place or ''),
                interior = tostring(p.interior or ''),
                door = point(p.door),
                spawn = point(p.spawn),
                price = math.floor(tonumber(p.price)),
                rent = math.max(0, math.floor(tonumber(p.rent) or 0)),
                maxKeys = math.max(0, math.floor(tonumber(p.maxKeys) or 2)),
                storageSlots = math.max(0, math.floor(tonumber(p.storageSlots) or 10)),
                tender = tenderId,
                tenderModel = modelKey(p.tenderModel),
                tenderSpawn = point(p.tenderSpawn),
            }
        end
    end
    return list, problems
end
exports('ParsePropertyList', ParsePropertyList)

local function loadDefinitions()
    local text = LoadResourceFile(RES, GetConvar('property_file', 'properties.json'))
    local list, problems = ParsePropertyList(text)
    for _, p in ipairs(problems) do print(p) end
    Props, Order = {}, {}
    for _, d in ipairs(list) do
        Props[d.id] = d
        Order[#Order + 1] = d.id
    end
end

-- ---- buckets ----------------------------------------------------------------------------------------------------------
local function bucketFor(id)
    local b = Buckets[id]
    if b then return b end
    b = AllocateRoutingBucket('property:' .. id)
    Buckets[id] = b
    SetRoutingBucketPopulationEnabled(b, false)
    SetRoutingBucketEntityLockdownMode(b, 'relaxed')
    return b
end

local function freeBucket(id)
    clearExitPrompt(id)
    local b = Buckets[id]
    if not b then return end
    Buckets[id] = nil
    ReleaseRoutingBucket(b)
end

--- The routing bucket of an owned property (allocated by the server, the same for the whole session), or nil.
function GetBucket(id)
    if not Owners[id] then return nil end
    return bucketFor(id)
end
exports('GetBucket', GetBucket)

-- ---- schema and persistence -------------------------------------------------------------------------------------------
local function ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS property_owners (
            property_id TEXT PRIMARY KEY,
            owner TEXT NOT NULL,
            owner_name TEXT NOT NULL,
            mode TEXT NOT NULL,
            price INTEGER NOT NULL,
            acquired_at INTEGER NOT NULL,
            paid_through INTEGER,
            missed INTEGER NOT NULL DEFAULT 0,
            remaining INTEGER NOT NULL DEFAULT 0,
            instalment INTEGER NOT NULL DEFAULT 0
        );
        CREATE INDEX IF NOT EXISTS property_owners_owner ON property_owners(owner);
        CREATE TABLE IF NOT EXISTS property_settings (
            property_id TEXT PRIMARY KEY,
            generation INTEGER NOT NULL DEFAULT 0,
            locked INTEGER NOT NULL DEFAULT 1,
            open_house INTEGER NOT NULL DEFAULT 0,
            crew_id INTEGER,
            keys_build INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE IF NOT EXISTS property_keys (
            property_id TEXT NOT NULL,
            holder TEXT NOT NULL,
            holder_name TEXT NOT NULL,
            PRIMARY KEY(property_id, holder)
        );
        CREATE TABLE IF NOT EXISTS property_guests (
            property_id TEXT NOT NULL,
            guest TEXT NOT NULL,
            guest_name TEXT NOT NULL,
            PRIMARY KEY(property_id, guest)
        );
        CREATE TABLE IF NOT EXISTS property_safe (
            property_id TEXT PRIMARY KEY,
            clean INTEGER NOT NULL DEFAULT 0 CHECK(clean >= 0),
            dirty INTEGER NOT NULL DEFAULT 0 CHECK(dirty >= 0)
        );
        CREATE TABLE IF NOT EXISTS property_safe_log (
            request_id TEXT PRIMARY KEY,
            property_id TEXT NOT NULL,
            account TEXT NOT NULL,
            wallet TEXT NOT NULL,
            amount INTEGER NOT NULL,
            created_at TEXT NOT NULL DEFAULT (datetime('now'))
        );
        CREATE TABLE IF NOT EXISTS property_claims (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            account TEXT NOT NULL,
            wallet TEXT NOT NULL,
            amount INTEGER NOT NULL,
            reason TEXT NOT NULL
        );
        CREATE INDEX IF NOT EXISTS property_claims_account ON property_claims(account);
    ]], {}, function(_, err)
        if err then print(('schema: %s'):format(err)) end
        MySQL.query('PRAGMA table_info(property_settings)', {}, function(rows)
            local has = false
            for _, row in ipairs(rows or {}) do
                if row.name == 'keys_build' then has = true break end
            end
            if not has then
                MySQL.rawExecute('ALTER TABLE property_settings ADD COLUMN keys_build INTEGER NOT NULL DEFAULT 0', {}, logErr('migrate keys_build'))
            end
        end)
    end)
end

local function logErr(what)
    return function(_, err)
        if err then print(('%s: %s'):format(what, err)) end
    end
end

local function saveOwner(id)
    local o = Owners[id]
    if not o then
        MySQL.update('DELETE FROM property_owners WHERE property_id = ?', { id }, logErr('release'))
        return
    end
    MySQL.update([[INSERT INTO property_owners
        (property_id, owner, owner_name, mode, price, acquired_at, paid_through, missed, remaining, instalment)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(property_id) DO UPDATE SET owner = excluded.owner, owner_name = excluded.owner_name,
            mode = excluded.mode, price = excluded.price, acquired_at = excluded.acquired_at,
            paid_through = excluded.paid_through, missed = excluded.missed, remaining = excluded.remaining,
            instalment = excluded.instalment]],
        -- No nil in parameter lists (a hole ends the list): 0 stands for none.
        { id, o.owner, o.ownerName, o.mode, o.price, o.acquiredAt, o.paidThrough or 0, o.missed, o.remaining, o.instalment },
        logErr('save owner'))
end

local function saveSettings(id)
    local s = settingsOf(id)
    MySQL.update([[INSERT INTO property_settings (property_id, generation, locked, open_house, crew_id, keys_build) VALUES (?, ?, ?, ?, ?, ?)
        ON CONFLICT(property_id) DO UPDATE SET generation = excluded.generation, locked = excluded.locked,
            open_house = excluded.open_house, crew_id = excluded.crew_id, keys_build = excluded.keys_build]],
        { id, s.generation, s.locked and 1 or 0, s.openHouse and 1 or 0, s.crewId or 0, s.keysBuild and 1 or 0 },
        logErr('save settings'))
end

local function loadState(done)
    local pending = 6
    local function step()
        pending = pending - 1
        if pending == 0 and done then done() end
    end
    MySQL.query('SELECT * FROM property_owners', {}, function(rows, err)
        if err then print('load owners: ' .. err) end
        for _, r in ipairs(rows or {}) do
            if Props[r.property_id] then
                Owners[r.property_id] = {
                    owner = r.owner, ownerName = r.owner_name, mode = r.mode, price = tonumber(r.price) or 0,
                    acquiredAt = tonumber(r.acquired_at) or now(), paidThrough = (tonumber(r.paid_through) or 0) > 0 and tonumber(r.paid_through) or nil,
                    missed = tonumber(r.missed) or 0, remaining = tonumber(r.remaining) or 0,
                    instalment = tonumber(r.instalment) or 0,
                }
                bucketFor(r.property_id)
            else
                print(('owner row for unknown property %s kept in the database'):format(r.property_id))
            end
        end
        step()
    end)
    MySQL.query('SELECT * FROM property_settings', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Settings[r.property_id] = {
                generation = tonumber(r.generation) or 0, locked = (tonumber(r.locked) or 1) ~= 0,
                openHouse = (tonumber(r.open_house) or 0) ~= 0, crewId = (tonumber(r.crew_id) or 0) > 0 and tonumber(r.crew_id) or nil,
                keysBuild = (tonumber(r.keys_build) or 0) ~= 0,
            }
        end
        step()
    end)
    MySQL.query('SELECT * FROM property_keys', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Keys[r.property_id] = Keys[r.property_id] or {}
            Keys[r.property_id][r.holder] = r.holder_name
        end
        step()
    end)
    MySQL.query('SELECT * FROM property_guests', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Guests[r.property_id] = Guests[r.property_id] or {}
            Guests[r.property_id][r.guest] = r.guest_name
        end
        step()
    end)
    MySQL.query('SELECT * FROM property_safe', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Safe[r.property_id] = { clean = tonumber(r.clean) or 0, dirty = tonumber(r.dirty) or 0 }
        end
        step()
    end)
    if HouseCustom and HouseCustom.load then
        HouseCustom.load(step)
    else
        step()
    end
end

-- ---- queries ----------------------------------------------------------------------------------------------------------
local function count(t)
    local n = 0
    for _ in pairs(t or {}) do n = n + 1 end
    return n
end

local function ownedBy(account)
    local out = {}
    for _, id in ipairs(Order) do
        local o = Owners[id]
        if o and o.owner == account then out[#out + 1] = id end
    end
    return out
end

local function packProperty(id, viewerAccount)
    local d = Props[id]
    if not d then return nil end
    local o = Owners[id]
    local s = settingsOf(id)
    local status = 'available'
    if o then
        status = 'owned'
        if viewerAccount and o.owner == viewerAccount then status = 'mine'
        elseif viewerAccount and Keys[id] and Keys[id][viewerAccount] then status = 'key' end
    end
    local coords = ResolveCoords(id) or {}
    local p = {
        id = id, name = d.name, kind = d.kind, area = d.area, interior = d.interior,
        price = d.price, rent = d.rent, maxKeys = d.maxKeys, storageSlots = d.storageSlots,
        doorKnown = coords.door ~= nil, placeId = coords.placeId,
        status = status, openHouse = o ~= nil and s.openHouse or false,
        mortgageDown = math.floor(d.price * downBp() / 10000),
        tender = d.kind == 'yacht' and d.tender or nil,
        tenderOut = d.kind == 'yacht' and (Tenders[id] ~= nil) or nil,
    }
    if o then
        p.owner = o.ownerName
        p.locked = s.locked
    end
    if o and viewerAccount and (o.owner == viewerAccount or (Keys[id] and Keys[id][viewerAccount])) then
        p.mode = o.mode
        p.paidThrough = o.paidThrough
        p.missed = o.missed
        p.remaining = o.remaining
        p.instalment = o.instalment
        p.crewAccess = s.crewId ~= nil
        p.bucket = Buckets[id]
        if o.owner == viewerAccount then
            p.keys, p.guests = {}, {}
            for a, n in pairs(Keys[id] or {}) do p.keys[#p.keys + 1] = { account = a, name = n } end
            for a, n in pairs(Guests[id] or {}) do p.guests[#p.guests + 1] = { account = a, name = n } end
            local safe = Safe[id] or { clean = 0, dirty = 0 }
            p.safe = { clean = safe.clean, dirty = safe.dirty }
            p.sellback = math.max(0, math.floor(o.price * sellbackBp() / 10000) - (o.remaining or 0))
        end
    end
    if HouseCustom and HouseCustom.pack then
        p = HouseCustom.pack(id, viewerAccount, p)
    end
    return p
end

function GetProperty(id)
    return packProperty(tostring(id or ''), nil)
end
exports('GetProperty', GetProperty)

function ListProperties(player)
    local viewer = player and playerAccount(player) or nil
    local out = {}
    for _, id in ipairs(Order) do out[#out + 1] = packProperty(id, viewer) end
    return out
end
exports('ListProperties', ListProperties)

--- Properties a player owns (player id or account key), as ids.
function GetPropertiesOf(who)
    local account = type(who) == 'string' and not tonumber(who) and who or playerAccount(who)
    if not account then return {} end
    return ownedBy(account)
end
exports('GetPropertiesOf', GetPropertiesOf)

function IsOwner(player, id)
    local o = Owners[tostring(id or '')]
    local account = playerAccount(player)
    return o ~= nil and account ~= nil and o.owner == account
end
exports('IsOwner', IsOwner)

function HasKey(player, id)
    id = tostring(id or '')
    local account = playerAccount(player)
    if not account or not Owners[id] then return false end
    return Owners[id].owner == account or (Keys[id] ~= nil and Keys[id][account] ~= nil)
end
exports('HasKey', HasKey)

--- Where a player is: the property id they are inside, or nil.
function GetInside(player)
    local i = Inside[tonumber(player) or 0]
    return i and i.id or nil
end
exports('GetInside', GetInside)

function GetPlayersInside(id)
    local out = {}
    for pid, i in pairs(Inside) do
        if i.id == id then out[#out + 1] = pid end
    end
    table.sort(out)
    return out
end
exports('GetPlayersInside', GetPlayersInside)

--- The inventory reference of the property's storage (lisan-inventory stash); a new owner gets a fresh one.
function GetStashId(id)
    if not Props[id] then return nil end
    return ('stash:property:%s:%d'):format(id, settingsOf(id).generation)
end
exports('GetStashId', GetStashId)

-- ---- access -----------------------------------------------------------------------------------------------------------
--- Whether a player may walk in, and why: owner, key, crew, guest, admitted, open, unlocked; or false and a reason.
--- Police entry by warrant is not decided here (it needs the MDT, asynchronously): Enter does it.
function CanEnter(player, id)
    player = tonumber(player) or 0
    id = tostring(id or '')
    if not Props[id] then return false, 'unknown property' end
    local o = Owners[id]
    if not o then return false, 'nobody owns it' end
    local account = playerAccount(player)
    if not account then return false, 'unknown player' end
    if o.owner == account then return true, 'owner' end
    if Keys[id] and Keys[id][account] then return true, 'key' end
    local s = settingsOf(id)
    if s.crewId and exports.vimp:IsInCrew(player, s.crewId) then return true, 'crew' end
    if Guests[id] and Guests[id][account] then return true, 'guest' end
    local a = Admit[id] and Admit[id][player]
    if a and a > GetGameTimer() then return true, 'admitted' end
    if s.openHouse then return true, 'open' end
    if not s.locked then return true, 'unlocked' end
    return false, 'locked'
end
exports('CanEnter', CanEnter)

local function isPoliceOnDuty(player)
    if not started('lisan-mdt') then return false end
    local ok, allowed = pcall(function() return exports['lisan-mdt']:ValidateMdtAccess(player) end)
    return ok and allowed == true
end

local function residents(id)
    local out = {}
    local o = Owners[id]
    if not o then return out end
    local function add(account)
        local pid = onlineByAccount(account)
        if pid then out[#out + 1] = pid end
    end
    add(o.owner)
    for a in pairs(Keys[id] or {}) do add(a) end
    return out
end

local function notifyResidents(id, note, line)
    for _, pid in ipairs(residents(id)) do
        if line then say(pid, line) end
        TriggerClientEvent('lisan-phone:notify', pid, note)
    end
end

local function placeAt(player, p, label)
    if p then TeleportPlayer(player, p.x, p.y, p.z, p.h, label) end
end

-- Unsurveyed homes leave players in place. Keep a stable test area until restart.
local devAnchors = {}
local function doEnter(player, id, how)
    local d = Props[id]
    local coords = ResolveCoords(id) or {}
    if not coords.spawn and not coords.door and not devAnchors[id] and GetConvarInt('dev', 0) == 1
        and IsOwner(player, id) and DoesEntityExist(GetPlayerPed(player)) then
        devAnchors[id] = GetEntityCoords(GetPlayerPed(player))
    end
    local previous = Inside[player]
    local prev = previous and previous.prev or GetPlayerRoutingBucket(player)
    if previous then
        -- Clear the streamed interior before switching buckets, even if the next home has no spawn.
        if previous.usedPlace then exports.places:Exit(player, previous.placeId) end
        Inside[player] = nil
        TriggerEvent('propertyExited', player, previous.id)
    end
    local b = bucketFor(id)
    ensureExitPrompt(id)
    clearDoorPrompt(player)
    PendingBuys[player] = nil
    SetPlayerRoutingBucket(player, b)
    local usedPlace = false
    if coords.placeId and coords.spawn then
        local ok, entered = pcall(function() return exports.places:Enter(player, coords.placeId) end)
        usedPlace = ok and entered == true
    end
    if not usedPlace then
        placeAt(player, coords.spawn or coords.door, d.name)
    end
    Inside[player] = { id = id, prev = prev, usedPlace = usedPlace, placeId = coords.placeId }
    TriggerEvent('propertyEntered', player, id, how)
    TriggerClientEvent('lisan-house:inside', player, id)
    if HouseCustom then HouseCustom.onEnter(player, id, how) end
    return true, how
end

--- Put a player inside (into the property's routing bucket, at its interior spawn). cb(ok, how-or-reason) is called
--- always, also when the answer is immediate; the immediate answer is returned too (nil while a warrant is checked).
function Enter(player, id, cb)
    player = tonumber(player) or 0
    id = tostring(id or '')
    cb = cb or function() end
    local cur = Inside[player]
    if cur and cur.id == id then cb(false, 'already inside') return false, 'already inside' end
    if Props[id] then
        local near, why = isNearDoor(player, id)
        if not near then cb(false, why) return false, why end
    end
    local ok, how = CanEnter(player, id)
    if ok then
        doEnter(player, id, how)
        cb(true, how)
        return true, how
    end
    if how ~= 'locked' or not isPoliceOnDuty(player) then
        cb(false, how)
        return false, how
    end
    local owner = Owners[id].owner
    exports['lisan-mdt']:HasActiveWarrant(owner, function(active, err)
        if err or not active then
            cb(false, err or 'locked (no active warrant on the owner)')
            return
        end
        if not GetPlayerName(player) or not Owners[id] or Owners[id].owner ~= owner then
            cb(false, 'gone')
            return
        end
        local near, why = isNearDoor(player, id)
        if not near then
            cb(false, why)
            return
        end
        doEnter(player, id, 'warrant')
        notifyResidents(id, { kind = 'property', title = 'Police entry', body = Props[id].name },
            ('Police entered %s on a warrant.'):format(Props[id].name))
        cb(true, 'warrant')
    end)
    return nil, 'checking warrant'
end
exports('Enter', Enter)

--- Take a player out: back to the bucket they came from (0 if none) and to the door.
function Exit(player)
    player = tonumber(player) or 0
    local i = Inside[player]
    if not i then return false, 'not inside' end
    Inside[player] = nil
    local d = Props[i.id]
    local coords = d and ResolveCoords(i.id) or {}
    SetPlayerRoutingBucket(player, i.prev or 0)
    if i.usedPlace then
        local ok = pcall(function() return exports.places:Exit(player, i.placeId) end)
        if not ok and d then placeAt(player, coords.door, d.name) end
    elseif d then
        placeAt(player, coords.door, d.name)
    end
    TriggerEvent('propertyExited', player, i.id)
    TriggerClientEvent('lisan-house:inside', player, nil)
    return true
end
exports('Exit', Exit)

local function buildRadius()
    return math.min(50, math.max(4, convarInt('property_build_radius', 24, 4)))
end

--- Whether a player may open build mode inside this property (owner, or key holder when the owner allows it).
function CanBuild(player, id)
    id = tostring(id or '')
    if not Owners[id] or GetInside(player) ~= id then return false end
    if IsOwner(player, id) then return true end
    if not HasKey(player, id) then return false end
    return settingsOf(id).keysBuild
end
exports('CanBuild', CanBuild)

function IsKeysBuild(id)
    return settingsOf(tostring(id or '')).keysBuild
end
exports('IsKeysBuild', IsKeysBuild)

function SetKeysBuild(player, id, on)
    local pid = ownerCheck(player, id)
    if not pid then return false, 'not yours' end
    settingsOf(pid).keysBuild = on and true or false
    saveSettings(pid)
    return true
end
exports('SetKeysBuild', SetKeysBuild)

--- Build-mode bounds for a property: centre, radius, routing bucket, and owner string (`property:<id>`).
function GetBuildZone(id)
    id = tostring(id or '')
    if not Owners[id] then return nil end
    local d = Props[id]
    local c = ResolveCoords(id) or {}
    local anchor = c.spawn or c.door or d.spawn or d.door or devAnchors[id] or { x = 0, y = 0, z = 0, h = 0 }
    return {
        owner = 'property:' .. id,
        x = anchor.x, y = anchor.y, z = anchor.z,
        radius = buildRadius(),
        bucket = bucketFor(id),
    }
end
exports('GetBuildZone', GetBuildZone)

-- ---- yacht tender -----------------------------------------------------------------------------------------------------
local function clearTender(id)
    local t = Tenders[id]
    if not t then return false end
    Tenders[id] = nil
    pcall(function() exports.vimp:DeleteVehicle(t.vid) end)
    if started('lisan-garages') then
        pcall(function() exports['lisan-garages']:UnregisterTemporaryVehicle(t.vid) end)
    end
    return true, t
end

local function activeTender(id)
    local t = Tenders[id]
    if not t then return nil end
    local ok, row = pcall(function() return exports.vimp:GetVehicleInfo(t.vid) end)
    if not ok or not row or row.state ~= 'out' then
        clearTender(id)
        return nil
    end
    return t
end

local function resolveTenderModel(d)
    if d.tenderModel then return d.tenderModel, d.tender or 'tender' end
    if d.tender and started('lisan-garages') then
        local ok, model, name = pcall(function() return exports['lisan-garages']:GetVehicleModel(d.tender) end)
        if ok and model then return model, name or d.tender end
    end
    return nil, d.tender or 'tender'
end

local function resolveTenderSpawn(player, d, coords)
    if d.tenderSpawn then
        return d.tenderSpawn.x, d.tenderSpawn.y, d.tenderSpawn.z, d.tenderSpawn.h or 0.0
    end
    if coords and coords.door then
        local hRad = coords.door.h or 0.0
        return coords.door.x - math.sin(hRad) * 6.0, coords.door.y + math.cos(hRad) * 6.0, coords.door.z, hRad
    end
    local ped = GetPlayerPed(player)
    if DoesEntityExist(ped) then
        local p = GetEntityCoords(ped)
        if p and not (p.x == 0 and p.y == 0 and p.z == 0) then
            return p.x + 4.0, p.y, p.z, 0.0
        end
    end
    return 0.0, 0.0, 0.0, 0.0
end

local function defaultYachtFor(player, id)
    id = tostring(id or '')
    if id ~= '' then return id end
    local inside = GetInside(player)
    if inside and Props[inside] and Props[inside].kind == 'yacht' then return inside end
    local account = playerAccount(player)
    if not account then return '' end
    for _, pid in ipairs(Order) do
        local d = Props[pid]
        if d.kind == 'yacht' and Owners[pid] and (Owners[pid].owner == account or (Keys[pid] and Keys[pid][account])) then
            return pid
        end
    end
    return ''
end

--- Active tender boat info for a yacht, or nil.
function GetTender(id)
    local t = activeTender(tostring(id or ''))
    if not t then return nil end
    return { id = t.vid, player = t.player, account = t.account, model = t.model, name = t.name }
end
exports('GetTender', GetTender)

--- Launch a yacht's own tender boat (owner or key holder, inside the yacht or near its dock/door).
--- Exits the yacht interior into bucket 0 first if called from inside. Returns ok, err-or-vehicleId.
function RetrieveTender(player, id, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then cb(false, 'unknown player') return false, 'unknown player' end
    id = defaultYachtFor(player, id)
    local d = Props[id]
    if not d then cb(false, 'unknown property') return false, 'unknown property' end
    if d.kind ~= 'yacht' then cb(false, 'only yachts have a tender boat') return false, 'only yachts have a tender boat' end
    if not Owners[id] then cb(false, 'nobody owns this yacht') return false, 'nobody owns this yacht' end
    if not HasKey(player, id) then cb(false, 'only the owner and key holders') return false, 'only the owner and key holders' end
    local coords = ResolveCoords(id) or {}
    local insideThis = GetInside(player) == id
    if not insideThis then
        local anchor = d.tenderSpawn or coords.door
        if anchor then
            local ped = GetPlayerPed(player)
            if not DoesEntityExist(ped) then cb(false, 'too far from the yacht') return false, 'too far from the yacht' end
            local p = GetEntityCoords(ped)
            local dx, dy, dz = p.x - anchor.x, p.y - anchor.y, p.z - anchor.z
            local r = tenderRadius()
            if dx * dx + dy * dy + dz * dz > r * r then
                cb(false, 'go to the yacht first')
                return false, 'go to the yacht first'
            end
        end
    end
    if activeTender(id) then
        cb(false, 'tender is already out (return it first)')
        return false, 'tender is already out (return it first)'
    end
    local model, tenderName = resolveTenderModel(d)
    if not model then
        local msg = ('%s tender boat is not available yet (model not surveyed)'):format(d.name)
        cb(false, msg)
        return false, msg
    end
    if insideThis then Exit(player) end
    local okGive, vid = pcall(function() return exports.vimp:GiveVehicle(player, model) end)
    if not okGive or not vid then
        cb(false, 'the tender could not be launched')
        return false, 'the tender could not be launched'
    end
    SetVehicleNumberPlateText(vid, 'TENDER')
    local label = ('%s Tender (%s)'):format(d.name, tenderName)
    if started('lisan-garages') then
        pcall(function() exports['lisan-garages']:RegisterTemporaryVehicle(vid, account, 'tender', label) end)
    end
    local sx, sy, sz, sh = resolveTenderSpawn(player, d, coords)
    local okSpawn, spawned = pcall(function() return exports.vimp:SpawnVehicle(player, vid, sx, sy, sz, sh) end)
    if not okSpawn or not spawned then
        pcall(function() exports.vimp:DeleteVehicle(vid) end)
        if started('lisan-garages') then
            pcall(function() exports['lisan-garages']:UnregisterTemporaryVehicle(vid) end)
        end
        cb(false, 'the tender could not be launched')
        return false, 'the tender could not be launched'
    end
    Tenders[id] = { vid = vid, player = player, account = account, model = model, name = label }
    TriggerEvent('propertyTenderRetrieved', player, id, vid)
    cb(true, nil, vid)
    return true, vid
end
exports('RetrieveTender', RetrieveTender)

--- Return/dock a yacht's active tender boat. Returns ok, err-or-vehicleId.
function ReturnTender(player, id)
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return false, 'unknown player' end
    id = defaultYachtFor(player, id)
    local d = Props[id]
    if not d then return false, 'unknown property' end
    if d.kind ~= 'yacht' then return false, 'only yachts have a tender boat' end
    if not Owners[id] then return false, 'nobody owns this yacht' end
    if not HasKey(player, id) then return false, 'only the owner and key holders' end
    local t = activeTender(id)
    if not t then return false, 'no tender is out' end
    clearTender(id)
    TriggerEvent('propertyTenderReturned', player, id, t.vid)
    return true, t.vid
end
exports('ReturnTender', ReturnTender)

-- ---- ownership --------------------------------------------------------------------------------------------------------
--- Money owed to an account: written down first, then paid by account (online or not). A claim whose payment fails
--- stays in the table and is paid when the owner next joins.
local function addClaim(account, wallet, amount, reason)
    if amount <= 0 then return end
    MySQL.insert('INSERT INTO property_claims (account, wallet, amount, reason) VALUES (?, ?, ?, ?)',
        { account, wallet, amount, reason }, function(rowId, err)
            if err then return print('claim: ' .. err) end
            AddAccountMoney(account, wallet, amount, ('prop:claim:%s'):format(rowId), function(_, e)
                if not e then MySQL.update('DELETE FROM property_claims WHERE id = ?', { rowId }, logErr('write')) end
            end)
        end)
end

local function payClaims(player)
    local account = playerAccount(player)
    if not account then return end
    MySQL.query('SELECT id, wallet, amount, reason FROM property_claims WHERE account = ?', { account }, function(rows)
        for _, r in ipairs(rows or {}) do
            AddMoney(player, r.wallet, tonumber(r.amount), ('prop:claim:%s'):format(r.id), function(_, e)
                if e then return end
                MySQL.update('DELETE FROM property_claims WHERE id = ?', { r.id }, logErr('write'))
                say(player, ('$%d (%s) from %s was paid to your %s.'):format(r.amount, r.wallet, r.reason, r.wallet))
            end)
        end
    end)
end

--- Give the property back to the market: everyone inside is put out, keys, guests and settings are cleared, the safe's
--- money goes to the owner (now, or when they next join), the stash of this owner is left behind (a new one next time).
local function release(id, reason)
    local o = Owners[id]
    if not o then return end
    clearTender(id)
    for _, pid in ipairs(GetPlayersInside(id)) do
        Exit(pid)
        say(pid, ('%s is no longer available (%s).'):format(Props[id] and Props[id].name or id, reason))
    end
    local safe = Safe[id]
    if safe then
        addClaim(o.owner, 'cash', safe.clean, 'the safe of ' .. id)
        addClaim(o.owner, 'dirty', safe.dirty, 'the safe of ' .. id)
        Safe[id] = nil
        MySQL.update('DELETE FROM property_safe WHERE property_id = ?', { id }, logErr('write'))
    end
    Owners[id] = nil
    Keys[id], Guests[id], Admit[id], Rang[id] = nil, nil, nil, nil
    local s = settingsOf(id)
    s.locked, s.openHouse, s.crewId = true, false, nil
    MySQL.update('DELETE FROM property_keys WHERE property_id = ?', { id }, logErr('write'))
    MySQL.update('DELETE FROM property_guests WHERE property_id = ?', { id }, logErr('write'))
    saveOwner(id)
    saveSettings(id)
    freeBucket(id)
    if HouseCustom then HouseCustom.onRelease(id) end
    TriggerEvent('propertyReleased', id, o.owner, reason)
end

--- The ledger request id of one acquisition: stable for one property sale to one account, so a retry after an
--- uncertain answer cannot charge twice (exported for tests).
function BuildAcquireRequestId(mode, id, generation, account)
    return ('prop:%s:%s:%d:%s'):format(mode, id, generation, account)
end
exports('BuildAcquireRequestId', BuildAcquireRequestId)

--- What acquiring costs now and what follows: { now, instalment, remaining, weeks }.
function Quote(id, mode)
    local d = Props[tostring(id or '')]
    if not d then return nil, 'unknown property' end
    if mode == 'buy' then return { now = d.price, instalment = 0, remaining = 0 } end
    if mode == 'rent' then
        if d.rent < 1 then return nil, 'not for rent' end
        return { now = d.rent, instalment = d.rent, remaining = 0 }
    end
    if mode == 'mortgage' then
        local down = math.floor(d.price * downBp() / 10000)
        local total = math.floor((d.price - down) * (10000 + interestBp()) / 10000)
        local weeks = mortgageWeeks()
        return { now = down, instalment = math.ceil(total / weeks), remaining = total, weeks = weeks }
    end
    return nil, 'mode must be buy, rent or mortgage'
end
exports('Quote', Quote)

local function acquire(player, id, mode, cb)
    player = tonumber(player) or 0
    id = tostring(id or '')
    cb = cb or function() end
    local d = Props[id]
    if not d then return cb(false, 'unknown property') end
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    if Owners[id] then return cb(false, Owners[id].owner == account and 'you already have it' or 'already taken') end
    if Busy[id] then return cb(false, 'someone is buying it right now') end
    if #ownedBy(account) >= maxPerPlayer() then return cb(false, ('you hold the most allowed (%d)'):format(maxPerPlayer())) end
    local q, err = Quote(id, mode)
    if not q then return cb(false, err) end
    local s = settingsOf(id)
    local gen = s.generation + 1
    local req = BuildAcquireRequestId(mode, id, gen, account)
    Busy[id] = true
    RemoveMoney(player, 'bank', q.now, req, function(_, e)
        Busy[id] = nil
        if e then return cb(false, moneyErr(e)) end
        if Owners[id] then
            -- Cannot happen while Busy guards the property; refund to be safe.
            AddMoney(player, 'bank', q.now, req .. ':refund', function() end)
            return cb(false, 'already taken')
        end
        local t = now()
        s.generation = gen
        Owners[id] = {
            owner = account, ownerName = GetPlayerName(player) or account, mode = mode == 'buy' and 'owned' or mode,
            price = d.price, acquiredAt = t, missed = 0, remaining = q.remaining, instalment = q.instalment,
            paidThrough = mode ~= 'buy' and t + weekSeconds() or nil,
        }
        saveSettings(id)
        saveOwner(id)
        bucketFor(id)
        TriggerEvent('propertyBought', player, id, mode)
        cb(true, nil, packProperty(id, account))
    end)
end

function Buy(player, id, cb) acquire(player, id, 'buy', cb) end
function Rent(player, id, cb) acquire(player, id, 'rent', cb) end
function Mortgage(player, id, cb) acquire(player, id, 'mortgage', cb) end
exports('Buy', Buy)
exports('Rent', Rent)
exports('Mortgage', Mortgage)

--- Sell back to the market for property_sellback_bp of the price, less what is still owed on a mortgage.
function SellBack(player, id, cb)
    player = tonumber(player) or 0
    id = tostring(id or '')
    cb = cb or function() end
    local o = Owners[id]
    local account = playerAccount(player)
    if not o or o.owner ~= account then return cb(false, 'not yours') end
    if o.mode == 'rent' then return cb(false, 'rented: use /property endrent') end
    if Busy[id] then return cb(false, 'busy') end
    local payout = math.floor(o.price * sellbackBp() / 10000) - (o.remaining or 0)
    if payout < 0 then return cb(false, 'the mortgage owed is more than the sale brings') end
    local function done()
        release(id, "sold")
        cb(true, nil, payout)
    end
    if payout == 0 then return done() end
    Busy[id] = true
    AddMoney(player, 'bank', payout, BuildAcquireRequestId('sell', id, settingsOf(id).generation, account), function(_, e)
        Busy[id] = nil
        if e then return cb(false, moneyErr(e)) end
        done()
    end)
end
exports('SellBack', SellBack)

--- A tenant gives notice: the rent stops and the place goes back on the market (no refund for the week paid).
function EndRent(player, id, cb)
    cb = cb or function() end
    id = tostring(id or '')
    local o = Owners[id]
    if not o or o.owner ~= playerAccount(player) then return cb(false, 'not yours') end
    if o.mode ~= 'rent' then return cb(false, 'not rented') end
    release(id, 'tenancy ended')
    cb(true)
end
exports('EndRent', EndRent)

--- Give an owned (fully paid) property to another online player.
function Transfer(player, id, target, cb)
    cb = cb or function() end
    id = tostring(id or '')
    target = tonumber(target) or 0
    local o = Owners[id]
    local account = playerAccount(player)
    if not o or o.owner ~= account then return cb(false, 'not yours') end
    if o.mode ~= 'owned' then return cb(false, 'only fully paid properties can be transferred') end
    local to = playerAccount(target)
    if not to then return cb(false, 'recipient not online') end
    if to == account then return cb(false, 'that is you') end
    if #ownedBy(to) >= maxPerPlayer() then return cb(false, 'they hold the most allowed') end
    if Busy[id] then return cb(false, 'busy') end
    local safe = Safe[id]
    if safe and (safe.clean > 0 or safe.dirty > 0) then return cb(false, 'empty the safe first') end
    clearTender(id)
    local s = settingsOf(id)
    s.generation = s.generation + 1
    s.locked, s.openHouse, s.crewId = true, false, nil
    Keys[id], Guests[id] = nil, nil
    MySQL.update('DELETE FROM property_keys WHERE property_id = ?', { id }, logErr('write'))
    MySQL.update('DELETE FROM property_guests WHERE property_id = ?', { id }, logErr('write'))
    o.owner, o.ownerName, o.acquiredAt = to, GetPlayerName(target) or to, now()
    saveOwner(id)
    saveSettings(id)
    TriggerEvent('propertyTransferred', id, account, to)
    cb(true)
end
exports('Transfer', Transfer)

-- ---- billing ----------------------------------------------------------------------------------------------------------
--- Charge the oldest unpaid week by account, so an owner who is away pays too; `pid` (online or nil) is told.
local function chargePeriod(id, o, pid, at, week)
    local amount = o.mode == 'rent' and o.instalment or math.min(o.instalment, o.remaining)
    local period = math.floor((o.paidThrough - o.acquiredAt) / week)
    local req = ('prop:%s:%s:%d:%s:%d'):format(o.mode, id, settingsOf(id).generation, o.owner, period)
    local owner, paidThrough = o.owner, o.paidThrough
    Busy[id] = true
    RemoveAccountMoney(o.owner, 'bank', amount, req, function(_, e)
        Busy[id] = nil
        pid = onlineByAccount(owner)
        local cur = Owners[id]
        if not cur or cur.owner ~= owner or cur.paidThrough ~= paidThrough then return end
        if e then
            cur.missed = math.floor((at - cur.paidThrough) / week) + 1
            saveOwner(id)
            if not pid then
                if cur.missed >= maxMissed() then release(id, cur.mode == 'rent' and 'evicted' or 'repossessed') end
                return
            end
            if cur.missed >= maxMissed() then
                say(pid, ('%s: %d payments missed, it was taken back.'):format(Props[id].name, cur.missed))
                release(id, cur.mode == 'rent' and 'evicted' or 'repossessed')
            else
                say(pid, ('%s: the %s of $%d could not be paid (%s). %d of %d missed.'):format(
                    Props[id].name, cur.mode == 'rent' and 'rent' or 'instalment', amount, moneyErr(e), cur.missed, maxMissed()))
            end
            return
        end
        cur.paidThrough = cur.paidThrough + week
        cur.missed = 0
        if cur.mode == 'mortgage' then
            cur.remaining = math.max(0, cur.remaining - amount)
            if cur.remaining == 0 then
                cur.mode, cur.paidThrough, cur.instalment = 'owned', nil, 0
                if pid then say(pid, ('%s is paid off. It is yours.'):format(Props[id].name)) end
            end
        end
        saveOwner(id)
    end)
end

--- One pass of rent and mortgage collection at time `at` (seconds; default now). Every owner, online or not, is
--- charged by account for the oldest unpaid week; whoever has `property_max_missed` weeks unpaid that the bank cannot
--- cover loses the property. Exported so tests (and admins) can run it at a chosen time.
function RunBilling(at)
    at = tonumber(at) or now()
    local week = weekSeconds()
    for _, id in ipairs(Order) do
        local o = Owners[id]
        if o and (o.mode == 'rent' or o.mode == 'mortgage') and o.paidThrough and at >= o.paidThrough and not Busy[id] then
            chargePeriod(id, o, onlineByAccount(o.owner), at, week)
        end
    end
end
exports('RunBilling', RunBilling)

--- Tests only: pin the clock (seconds) or give nil to follow os.time again.
function SetPropertyClock(t) clockOverride = tonumber(t) end
exports('SetPropertyClock', SetPropertyClock)

-- ---- keys, guests, lock -----------------------------------------------------------------------------------------------
local function ownerCheck(player, id)
    id = tostring(id or '')
    if not Props[id] then return nil, 'unknown property' end
    local o = Owners[id]
    local account = playerAccount(player)
    if not o or not account or o.owner ~= account then return nil, 'not yours' end
    return id, account
end

function GiveKey(player, id, target)
    local pid, account = ownerCheck(player, id)
    if not pid then return false, account end
    local to = playerAccount(target)
    if not to then return false, 'player not online' end
    if to == account then return false, 'you are the owner' end
    Keys[pid] = Keys[pid] or {}
    if Keys[pid][to] then return false, 'already has a key' end
    if count(Keys[pid]) >= Props[pid].maxKeys then return false, ('all %d keys are out'):format(Props[pid].maxKeys) end
    local name = GetPlayerName(tonumber(target)) or to
    Keys[pid][to] = name
    MySQL.insert('INSERT INTO property_keys (property_id, holder, holder_name) VALUES (?, ?, ?) ON CONFLICT DO NOTHING',
        { pid, to, name }, logErr('key'))
    say(tonumber(target), ('You got a key to %s.'):format(Props[pid].name))
    return true
end
exports('GiveKey', GiveKey)

--- Take a key back: by online player id or by account key.
function RemoveKey(player, id, who)
    local pid, account = ownerCheck(player, id)
    if not pid then return false, account end
    local holder = (type(who) == 'string' and Keys[pid] and Keys[pid][who]) and who or playerAccount(who)
    if not holder or not (Keys[pid] and Keys[pid][holder]) then return false, 'no such key holder' end
    Keys[pid][holder] = nil
    MySQL.update('DELETE FROM property_keys WHERE property_id = ? AND holder = ?', { pid, holder }, logErr('unkey'))
    return true
end
exports('RemoveKey', RemoveKey)

function AddGuest(player, id, target)
    local pid = ownerCheck(player, id)
    if not pid then return false, 'not yours' end
    local to = playerAccount(target)
    if not to then return false, 'player not online' end
    Guests[pid] = Guests[pid] or {}
    if count(Guests[pid]) >= MAX_GUESTS then return false, ('the guest list is full (%d)'):format(MAX_GUESTS) end
    local name = GetPlayerName(tonumber(target)) or to
    Guests[pid][to] = name
    MySQL.insert('INSERT INTO property_guests (property_id, guest, guest_name) VALUES (?, ?, ?) ON CONFLICT DO NOTHING',
        { pid, to, name }, logErr('guest'))
    return true
end
exports('AddGuest', AddGuest)

function RemoveGuest(player, id, who)
    local pid = ownerCheck(player, id)
    if not pid then return false, 'not yours' end
    local guest = (type(who) == 'string' and Guests[pid] and Guests[pid][who]) and who or playerAccount(who)
    if not guest or not (Guests[pid] and Guests[pid][guest]) then return false, 'not on the list' end
    Guests[pid][guest] = nil
    MySQL.update('DELETE FROM property_guests WHERE property_id = ? AND guest = ?', { pid, guest }, logErr('unguest'))
    return true
end
exports('RemoveGuest', RemoveGuest)

--- Lock or unlock: the owner or a key holder.
function SetLocked(player, id, locked)
    id = tostring(id or '')
    if not HasKey(player, id) then return false, 'you have no key' end
    local s = settingsOf(id)
    s.locked = locked and true or false
    saveSettings(id)
    return true
end
exports('SetLocked', SetLocked)

--- Open to the public (a business's open sign, lisan-business): anyone may walk in, as during an open house.
--- For trusted resources: no owner check.
function SetOpenToPublic(id, on)
    id = tostring(id or '')
    if not Owners[id] then return false, 'nobody owns it' end
    settingsOf(id).openHouse = on and true or false
    saveSettings(id)
    return true
end
exports('SetOpenToPublic', SetOpenToPublic)

--- The account key of the owner, or nil (for resources that bill or pay owners by account).
function GetOwnerAccount(id)
    local o = Owners[tostring(id or '')]
    return o and o.owner or nil
end
exports('GetOwnerAccount', GetOwnerAccount)

function IsLocked(id)
    return settingsOf(tostring(id or '')).locked
end
exports('IsLocked', IsLocked)

--- Open house: anyone may walk in, and the phone lists it as a party.
function SetOpenHouse(player, id, on)
    local pid = ownerCheck(player, id)
    if not pid then return false, 'not yours' end
    settingsOf(pid).openHouse = on and true or false
    saveSettings(pid)
    return true
end
exports('SetOpenHouse', SetOpenHouse)

--- Let the owner's crew in (the crew the owner is in now), or stop it.
function SetCrewAccess(player, id, on)
    local pid = ownerCheck(player, id)
    if not pid then return false, 'not yours' end
    local s = settingsOf(pid)
    if on then
        local crew = exports.vimp:GetCrew(tonumber(player))
        if not crew then return false, 'you are not in a crew' end
        s.crewId = crew.id
    else
        s.crewId = nil
    end
    saveSettings(pid)
    return true
end
exports('SetCrewAccess', SetCrewAccess)

--- Ring the doorbell: the owner and key holders who are online hear it, and may /property letin.
function Ring(player, id)
    player = tonumber(player) or 0
    id = tostring(id or '')
    if not Props[id] then return false, 'unknown property' end
    if not Owners[id] then return false, 'nobody lives there' end
    local near, why = isNearDoor(player, id)
    if not near then return false, why end
    Rang[id] = Rang[id] or {}
    local t = GetGameTimer()
    if Rang[id][player] and t - Rang[id][player] < RING_COOLDOWN_MS then return false, 'wait a moment' end
    Rang[id][player] = t
    local who = GetPlayerName(player) or ('#' .. player)
    if HouseCustom and HouseCustom.onRing then
        HouseCustom.onRing(id, player, who)
    else
        notifyResidents(id, { kind = 'doorbell', property = id, title = Props[id].name, from = who, fromId = player },
            ('%s (#%d) rings at %s. /property letin %s %d'):format(who, player, Props[id].name, id, player))
    end
    TriggerEvent('propertyDoorbell', id, player)
    return true
end
exports('Ring', Ring)

--- A resident lets someone in: if they rang in the last minute they are taken in now; else they may enter for a minute.
function LetIn(player, id, target)
    id = tostring(id or '')
    target = tonumber(target) or 0
    if not HasKey(player, id) then return false, 'you have no key' end
    if not GetPlayerName(target) then return false, 'player not online' end
    Admit[id] = Admit[id] or {}
    Admit[id][target] = GetGameTimer() + ADMIT_MS
    local rang = Rang[id] and Rang[id][target]
    if rang and GetGameTimer() - rang < ADMIT_MS then
        return Enter(target, id)
    end
    say(target, ('You may enter %s for a minute: /property enter %s'):format(Props[id].name, id))
    return true, 'admitted'
end
exports('LetIn', LetIn)

-- ---- storage and safe -------------------------------------------------------------------------------------------------
local function storageCheck(player, id, ownerOnly)
    id = tostring(id or '')
    if not Props[id] or not Owners[id] then return nil, 'unknown property' end
    if GetInside(player) ~= id then return nil, 'go inside first' end
    if ownerOnly then
        if not IsOwner(player, id) then return nil, 'only the owner' end
    elseif not HasKey(player, id) then
        return nil, 'only the owner and key holders'
    end
    return id
end

--- Move items between a player and the property's stash. direction 'deposit' or 'withdraw'. cb(ok, err).
function StashMove(player, id, direction, item, amount, cb)
    cb = cb or function() end
    local pid, err = storageCheck(player, id, false)
    if not pid then return cb(false, err) end
    amount = math.floor(tonumber(amount) or 0)
    if amount < 1 then return cb(false, 'amount must be at least 1') end
    item = tostring(item or '')
    if item == '' then return cb(false, 'which item?') end
    local stash = GetStashId(pid)
    local from, to = tonumber(player), stash
    if direction == 'withdraw' then from, to = stash, tonumber(player)
    elseif direction ~= 'deposit' then return cb(false, 'deposit or withdraw') end
    exports.vimp:MoveItem(from, to, item, amount, nextRequest('stash', playerAccount(player)), function(ok, e)
        cb(ok and true or false, e)
    end)
end
exports('StashMove', StashMove)

local WALLETS = { clean = 'cash', dirty = 'dirty' }

--- The safe: clean cash and dirty money. Owner and key holders may deposit; only the owner may withdraw.
--- kind 'clean' or 'dirty'. cb(ok, err, safe).
function SafeMove(player, id, direction, kind, amount, cb)
    cb = cb or function() end
    local pid, err = storageCheck(player, id, direction == 'withdraw')
    if not pid then return cb(false, err) end
    local wallet = WALLETS[kind]
    if not wallet then return cb(false, 'clean or dirty') end
    amount = math.floor(tonumber(amount) or 0)
    if amount < 1 then return cb(false, 'amount must be at least 1') end
    if Busy[pid] then return cb(false, 'busy') end
    local account = playerAccount(player)
    local req = nextRequest('safe', account)
    local safe = Safe[pid] or { clean = 0, dirty = 0 }
    local sign = direction == 'deposit' and 1 or -1
    local function bookSafe(done)
        MySQL.transaction({
            { query = 'INSERT INTO property_safe_log (request_id, property_id, account, wallet, amount) VALUES (?, ?, ?, ?, ?)',
              values = { req, pid, account, kind, sign * amount } },
            { query = ('INSERT INTO property_safe (property_id, %s) VALUES (?, ?) ON CONFLICT(property_id) DO UPDATE SET %s = %s + ?'):format(kind, kind, kind),
              values = { pid, math.max(0, sign * amount), sign * amount } },
        }, function(ok, e)
            done(ok and not e, e)
        end)
    end
    local function credit()
        Safe[pid] = Safe[pid] or { clean = 0, dirty = 0 }
        Safe[pid][kind] = Safe[pid][kind] + sign * amount
        cb(true, nil, { clean = Safe[pid].clean, dirty = Safe[pid].dirty })
    end
    if direction == 'deposit' then
        Busy[pid] = true
        RemoveMoney(player, wallet, amount, req, function(_, e)
            if e then Busy[pid] = nil return cb(false, moneyErr(e)) end
            bookSafe(function(ok, e2)
                Busy[pid] = nil
                if not ok then
                    AddMoney(player, wallet, amount, req .. ':refund', function() end)
                    return cb(false, e2 or 'safe failed')
                end
                credit()
            end)
        end)
    elseif direction == 'withdraw' then
        if safe[kind] < amount then return cb(false, ('the safe holds $%d %s'):format(safe[kind], kind)) end
        Busy[pid] = true
        bookSafe(function(ok, e)
            if not ok then Busy[pid] = nil return cb(false, e or 'safe failed') end
            AddMoney(player, wallet, amount, req, function(_, e2)
                Busy[pid] = nil
                if e2 then
                    -- Put it back: the safe keeps the money the player did not get.
                    MySQL.update(('UPDATE property_safe SET %s = %s + ? WHERE property_id = ?'):format(kind, kind),
                        { amount, pid }, logErr('safe restore'))
                    return cb(false, moneyErr(e2))
                end
                credit()
            end)
        end)
    else
        cb(false, 'deposit or withdraw')
    end
end
exports('SafeMove', SafeMove)

function GetSafe(player, id)
    id = tostring(id or '')
    if not HasKey(player, id) then return nil, 'you have no key' end
    local s = Safe[id] or { clean = 0, dirty = 0 }
    return { clean = s.clean, dirty = s.dirty }
end
exports('GetSafe', GetSafe)

-- ---- phone ------------------------------------------------------------------------------------------------------------
--- lisan-phone forwards its "homes.*" calls here. cb(data, err).
function PhoneCall(src, method, args, cb)
    cb = cb or function() end
    args = type(args) == 'table' and args or {}
    local account = playerAccount(src)
    if not account then return cb(nil, 'unknown player') end
    local id = tostring(args.id or '')
    local function result(ok, err) if ok then cb({ ok = true }) else cb(nil, err) end end
    if method == 'homes.list' then
        cb({ properties = ListProperties(src), week = weekSeconds(), now = now() })
    elseif method == 'homes.mine' then
        local out = {}
        for _, pid in ipairs(Order) do
            local o = Owners[pid]
            if o and (o.owner == account or (Keys[pid] and Keys[pid][account])) then out[#out + 1] = packProperty(pid, account) end
        end
        cb({ properties = out, inside = GetInside(src), now = now() })
    elseif method == 'homes.buy' or method == 'homes.rent' or method == 'homes.mortgage' then
        acquire(src, id, method:sub(7), function(ok, err, info) if ok then cb({ property = info }) else cb(nil, err) end end)
    elseif method == 'homes.sell' then
        SellBack(src, id, function(ok, err, payout) if ok then cb({ payout = payout }) else cb(nil, err) end end)
    elseif method == 'homes.endrent' then
        EndRent(src, id, result)
    elseif method == 'homes.lock' then
        result(SetLocked(src, id, args.locked ~= false))
    elseif method == 'homes.openhouse' then
        result(SetOpenHouse(src, id, args.on and true or false))
    elseif method == 'homes.crew' then
        result(SetCrewAccess(src, id, args.on and true or false))
    elseif method == 'homes.key.give' then
        result(GiveKey(src, id, tonumber(args.to)))
    elseif method == 'homes.key.remove' then
        result(RemoveKey(src, id, args.account))
    elseif method == 'homes.ring' then
        result(Ring(src, id))
    elseif method == 'homes.tender' then
        RetrieveTender(src, id, function(ok, err, vid) if ok then cb({ ok = true, vehicleId = vid }) else cb(nil, err) end end)
    elseif method == 'homes.tender.return' then
        result(ReturnTender(src, id))
    elseif HouseCustom and HouseCustom.phone(src, method, args, cb) then
        -- handled by house customization
    else
        cb(nil, 'unknown method')
    end
end
exports('PhoneCall', PhoneCall)

-- ---- places door hooks ------------------------------------------------------------------------------------------------
local function confirmPendingBuy(player)
    local offer = PendingBuys[player]
    if not offer or offer.expiresAt < GetGameTimer() then
        PendingBuys[player] = nil
        clearDoorPrompt(player)
        say(player, 'No pending property purchase to confirm.')
        return false, 'no pending buy'
    end
    local id = offer.propId
    local near, why = isNearDoor(player, id)
    if not near then
        say(player, 'Cannot buy: ' .. tostring(why))
        return false, why
    end
    PendingBuys[player] = nil
    clearDoorPrompt(player)
    Buy(player, id, function(ok, err)
        if ok then
            say(player, ('%s is yours.'):format(Props[id] and Props[id].name or id))
        else
            say(player, 'Failed: ' .. tostring(err))
        end
    end)
    return true
end

AddEventHandler('place:enterRequested', function(placeId, playerId, placeName)
    playerId = tonumber(playerId) or 0
    placeId = tostring(placeId or '')
    if playerId == 0 or not GetPlayerName(playerId) then return end
    local propId = findPropertyByPlace(placeId)
    if not propId then
        local pl = resolvePlaceRaw(placeId)
        if pl and pl.kind == 'public' then
            pcall(function() exports.places:Enter(playerId, pl.id) end)
        else
            say(playerId, ('%s is private.'):format(tostring(placeName or placeId)))
        end
        return
    end
    local d = Props[propId]
    local coords = ResolveCoords(propId) or {}
    if not Owners[propId] then
        local promptLabel = ('View / Buy %s %s'):format(d.name, money(d.price))
        PendingBuys[playerId] = { propId = propId, expiresAt = GetGameTimer() + DOOR_OFFER_MS }
        say(playerId, ('%s — open Homes on your phone or confirm with /property confirm (or hold the door prompt again).'):format(promptLabel))
        TriggerClientEvent('lisan-phone:notify', playerId, { kind = 'property', title = promptLabel, body = 'Open Homes or /property confirm to buy' })
        if started('lisan-phone') then
            TriggerClientEvent('lisan-phone:openApp', playerId, 'homes', { propertyId = propId })
        end
        offerDoorPrompt(playerId, 'buy', propId, promptLabel, 'lisan-property:buyPrompt', coords.door, DOOR_OFFER_MS)
        return
    end
    Enter(playerId, propId, function(ok, how)
        if ok then
            say(playerId, ('Inside %s (%s).'):format(d.name, how))
            return
        end
        if how == 'already inside' or how == 'too far from the door' then
            say(playerId, 'Cannot enter: ' .. tostring(how))
            return
        end
        say(playerId, ('Locked: %s. Hold to Ring doorbell or use /property ring %s.'):format(d.name, propId))
        TriggerClientEvent('lisan-phone:notify', playerId, { kind = 'property', title = 'Locked', body = d.name .. ' — Ring doorbell' })
        offerDoorPrompt(playerId, 'ring', propId, 'Ring doorbell — ' .. d.name, 'lisan-property:ringPrompt', coords.door, 15000)
    end)
end)

AddEventHandler('place:exitRequested', function(placeId, playerId, _placeName)
    playerId = tonumber(playerId) or 0
    if playerId == 0 or not GetPlayerName(playerId) then return end
    if GetInside(playerId) then
        Exit(playerId)
    else
        pcall(function() exports.places:Exit(playerId, placeId) end)
    end
end)

AddEventHandler('place:saved', function(_placeId)
    for id in pairs(Owners) do
        ensureExitPrompt(id)
    end
end)

AddEventHandler('place:deleted', function(_placeId)
    for id in pairs(Owners) do
        ensureExitPrompt(id)
    end
end)

RegisterNetEvent('lisan-property:exitPrompt', function()
    local src = source
    if GetInside(src) then
        Exit(src)
    end
end)

RegisterNetEvent('lisan-property:ringPrompt', function()
    local src = source
    local dp = DoorPrompts[src]
    if not dp or dp.kind ~= 'ring' then return end
    clearDoorPrompt(src)
    local ok, err = Ring(src, dp.propId)
    say(src, ok and 'Ding dong.' or ('Failed: ' .. tostring(err)))
end)

RegisterNetEvent('lisan-property:buyPrompt', function()
    local src = source
    local dp = DoorPrompts[src]
    if not dp or dp.kind ~= 'buy' then return end
    PendingBuys[src] = { propId = dp.propId, expiresAt = GetGameTimer() + DOOR_OFFER_MS }
    confirmPendingBuy(src)
end)

-- ---- commands ---------------------------------------------------------------------------------------------------------
local HELP = '/property list | info <id> | buy|rent|mortgage <id> | confirm | sell|endrent <id> | transfer <id> <player> | '
    .. 'enter <id> | exit | lock|unlock <id> | key|unkey <id> <player> | guest|unguest <id> <player> | ring <id> | '
    .. 'letin <id> <player> | openhouse|crew|keysbuild <id> on|off | store|take <item> <n> | safe | deposit|withdraw clean|dirty <n> | '
    .. 'tender [return] [yacht]'

local function reportCb(src, okText)
    return function(ok, err, extra)
        if ok then say(src, type(okText) == 'function' and okText(extra) or okText)
        else say(src, 'Failed: ' .. tostring(err)) end
    end
end

local function line(src, ok, err, text)
    say(src, ok and text or ('Failed: ' .. tostring(err)))
end

RegisterCommand('property', function(src, args)
    local sub = (args[1] or ''):lower()
    local id = args[2]
    if sub == 'list' then
        local account = playerAccount(src)
        for _, p in ipairs(ListProperties(src)) do
            local tag = p.status == 'available' and ('for sale ' .. money(p.price) .. ', rent ' .. money(p.rent) .. '/wk')
                or p.status == 'mine' and 'yours' or p.status == 'key' and 'you have a key'
                or ('owned by ' .. tostring(p.owner) .. (p.openHouse and ', open house' or ''))
            say(src, ('%s: %s (%s, %s), %s'):format(p.id, p.name, p.kind, p.area, tag))
        end
        if account == nil and src ~= 0 then say(src, 'unknown player') end
    elseif sub == 'info' and id then
        local p = packProperty(id, playerAccount(src))
        if not p then return say(src, 'Unknown property.') end
        say(src, ('%s, %s (%s). Price %s, rent %s/wk, %d keys, %d storage slots. Interior %s, door %s.'):format(
            p.name, p.area, p.kind, money(p.price), money(p.rent), p.maxKeys, p.storageSlots, p.interior,
            p.doorKnown and 'known' or 'TODO'))
        if p.mode then
            say(src, ('Held by %s (%s). Locked: %s. Missed: %d. Owed: %s.'):format(
                tostring(p.owner), p.mode, tostring(p.locked), p.missed or 0, money(p.remaining)))
        end
    elseif sub == 'confirm' then
        if src == 0 then return print('players only') end
        confirmPendingBuy(src)
    elseif (sub == 'buy' or sub == 'rent' or sub == 'mortgage') and id then
        acquire(src, id, sub, reportCb(src, function()
            local o = Owners[id]
            if sub == 'buy' then return ('%s is yours.'):format(Props[id].name) end
            return ('%s: done. Next payment of %s is due each week.'):format(Props[id].name, money(o and o.instalment))
        end))
    elseif sub == 'sell' and id then
        SellBack(src, id, reportCb(src, function(p) return ('Sold. %s to your bank.'):format(money(p)) end))
    elseif sub == 'endrent' and id then
        EndRent(src, id, reportCb(src, 'Tenancy ended.'))
    elseif sub == 'transfer' and id and args[3] then
        Transfer(src, id, tonumber(args[3]), reportCb(src, 'Transferred.'))
    elseif sub == 'enter' and id then
        if src == 0 then return print('players only') end
        Enter(src, id, function(ok, how)
            if ok then say(src, ('Inside %s (%s).'):format(Props[id].name, how))
            else say(src, 'Cannot enter: ' .. tostring(how)) end
        end)
    elseif sub == 'exit' then
        local ok, err = Exit(src)
        if not ok then say(src, err) end
    elseif (sub == 'lock' or sub == 'unlock') and id then
        local ok, err = SetLocked(src, id, sub == 'lock')
        line(src, ok, err, sub == 'lock' and 'Locked.' or 'Unlocked.')
    elseif (sub == 'key' or sub == 'unkey' or sub == 'guest' or sub == 'unguest') and id and args[3] then
        local target = tonumber(args[3]) or args[3]
        local f = ({ key = GiveKey, unkey = RemoveKey, guest = AddGuest, unguest = RemoveGuest })[sub]
        local ok, err = f(src, id, target)
        line(src, ok, err, 'Done.')
    elseif sub == 'ring' and id then
        local ok, err = Ring(src, id)
        line(src, ok, err, 'Ding dong.')
    elseif sub == 'letin' and id and args[3] then
        local ok, err = LetIn(src, id, tonumber(args[3]))
        line(src, ok ~= false, err, 'Let in.')
    elseif (sub == 'openhouse' or sub == 'crew' or sub == 'keysbuild') and id and args[3] then
        local on = args[3] == 'on'
        local fn = sub == 'openhouse' and SetOpenHouse or sub == 'crew' and SetCrewAccess or SetKeysBuild
        local ok, err = fn(src, id, on)
        local label = sub == 'openhouse' and 'Open house' or sub == 'crew' and 'Crew access' or 'Keys build'
        line(src, ok, err, ('%s %s.'):format(label, on and 'on' or 'off'))
    elseif (sub == 'store' or sub == 'take') and args[2] and args[3] then
        local here = GetInside(src)
        if not here then return say(src, 'Go inside first.') end
        StashMove(src, here, sub == 'store' and 'deposit' or 'withdraw', args[2], args[3], reportCb(src, 'Moved.'))
    elseif sub == 'safe' then
        local here = GetInside(src)
        local s, err = here and GetSafe(src, here)
        if not s then return say(src, err or 'Go inside first.') end
        say(src, ('Safe: %s clean, %s dirty.'):format(money(s.clean), money(s.dirty)))
    elseif (sub == 'deposit' or sub == 'withdraw') and args[2] and args[3] then
        local here = GetInside(src)
        if not here then return say(src, 'Go inside first.') end
        SafeMove(src, here, sub, args[2], args[3], reportCb(src, function(s)
            return ('Safe: %s clean, %s dirty.'):format(money(s.clean), money(s.dirty))
        end))
    elseif sub == 'tender' then
        if src == 0 then return print('players only') end
        if (args[2] or ''):lower() == 'return' then
            local ok, err = ReturnTender(src, args[3])
            line(src, ok, err, 'Tender boat returned to the yacht.')
        else
            local ok, res = RetrieveTender(src, args[2])
            line(src, ok, res, 'Tender boat launched beside the yacht.')
        end
    elseif sub == 'returntender' then
        if src == 0 then return print('players only') end
        local ok, err = ReturnTender(src, args[2])
        line(src, ok, err, 'Tender boat returned to the yacht.')
    else
        say(src, HELP)
    end
end, false)

-- ---- house customization context --------------------------------------------------------------------------------------
if HouseCustom and HouseCustom.bind then
    HouseCustom.bind({
        Props = Props,
        Owners = Owners,
        Buckets = Buckets,
        settingsOf = settingsOf,
        saveSettings = saveSettings,
        playerAccount = playerAccount,
        GetPlayersInside = GetPlayersInside,
        IsOwner = IsOwner,
        HasKey = HasKey,
        GetInside = GetInside,
        LetIn = LetIn,
        notifyResidents = notifyResidents,
        moneyErr = moneyErr,
        nextRequest = nextRequest,
        RemoveMoney = RemoveMoney,
        onlineByAccount = onlineByAccount,
        now = now,
        packProperty = packProperty,
    })
end

-- ---- lifecycle --------------------------------------------------------------------------------------------------------
AddEventHandler('onResourceStart', function(name)
    if name ~= RES then return end
    loadDefinitions()
    if HouseCustom and HouseCustom.ensureSchema then HouseCustom.ensureSchema() end
    ensureSchema()
    loadState(function()
        Ready = true
        print(('%d places, %d held'):format(#Order, count(Owners)))
        TriggerEvent('propertyReady')
    end)
end)

AddEventHandler('onResourceStop', function(name)
    if name ~= RES then return end
    for id in pairs(Tenders) do clearTender(id) end
    for pid in pairs(Inside) do Exit(pid) end
    for id in pairs(ExitPrompts) do clearExitPrompt(id) end
    for pid in pairs(DoorPrompts) do clearDoorPrompt(pid) end
    PendingBuys = {}
end)

AddEventHandler('playerJoining', function()
    local src = source
    SetTimeout(5000, function() if GetPlayerName(src) then payClaims(src) end end)
end)

AddEventHandler('playerDropped', function()
    local src = source
    Inside[src] = nil
    PendingBuys[src] = nil
    clearDoorPrompt(src)
    for id, t in pairs(Tenders) do
        if t.player == src then clearTender(id) end
    end
    for _, r in pairs(Rang) do r[src] = nil end
    for _, a in pairs(Admit) do a[src] = nil end
end)

CreateThread(function()
    while true do
        Wait(convarInt('property_billing_seconds', 60, 5) * 1000)
        RunBilling()
    end
end)
