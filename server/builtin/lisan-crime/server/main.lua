-- lisan-crime: Phase 4 crime core (docs/CRIME.md).
-- Server-authoritative: property drug labs, gang turf, daily-rotating black market,
-- street deals with turf cut & police alert risk, MDT evidence records, fines, and server-enforced jail.

local RES = GetCurrentResourceName()

-- ---- settings & clock -------------------------------------------------------------------------------------------------
local function convarInt(name, def, min)
    local n = math.floor(tonumber(GetConvar(name, tostring(def))) or def)
    if min and n < min then return def end
    return n
end

local function maxFine() return convarInt('crime_max_fine', 50000, 1) end
local function maxJailMinutes() return convarInt('crime_max_jail_minutes', 60, 1) end
local function turfCaptureOverride() return tonumber(GetConvar('crime_turf_capture_seconds', '0')) or 0 end
local function bmRadius()
    local r = tonumber(GetConvar('crime_bm_radius', '5.0'))
    return (r and r > 0) and r or 5.0
end
local function dealRadius()
    local r = tonumber(GetConvar('crime_deal_radius', '5.0'))
    return (r and r > 0) and r or 5.0
end

local clockOverride
local function now() return clockOverride or os.time() end

local alertRollOverride
local function rollBasisPoints()
    if alertRollOverride ~= nil then return alertRollOverride end
    return math.random(1, 10000)
end

-- ---- state ------------------------------------------------------------------------------------------------------------
local LabDefs = {}      -- kind -> def (crime.json)
local ProductToLab = {} -- outputItem -> lab kind
local DealSpots = {}    -- id -> spot
local DealOrder = {}    -- ordered spot ids
local JailCfg = {}      -- { placeId, name, cell, release, bucket, radius }

local TurfDefs = {}     -- id -> zone def (turf.json)
local TurfOrder = {}    -- ordered zone ids
local TurfState = {}    -- id -> { ownerCrewId, ownerCrewName, bank, capturedAt, challengerId, challengerName, progress, contested }
local lastTurfTick = nil

local BmLocations = {}  -- array of { id, name, area, coords, heading, coordsTodo }
local BmItems = {}      -- id -> item def
local BmItemOrder = {}  -- ordered item ids
local activeBmDay = nil
local activeBmPromptId = nil

local Labs = {}         -- propertyId -> { propertyId, ownerAccount, kind, supplies, ready, lastTick, objectId, promptId }
local Jailed = {}       -- account -> { account, name, officerAccount, reason, releaseAt, usedPlace, placeId }
local TurfPrompts = {}  -- zoneId -> promptId
local DealPrompts = {}  -- spotId -> promptId
local Busy = {}         -- key -> true for in-flight economy/inventory writes
local nonce = 0

-- ---- helpers ----------------------------------------------------------------------------------------------------------
local function started(res) return GetResourceState(res) == 'started' end

local function playerAccount(id)
    id = tonumber(id) or 0
    if not GetPlayerName(id) then return nil end
    local lic = GetPlayerIdentifierByType(id, 'license')
    if lic then return lic:sub(9) end
    return 'name:' .. GetPlayerName(id)
end

local function onlineByAccount(account)
    if not account or account == '' then return nil end
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        if playerAccount(pid) == account then return pid end
    end
    return nil
end

local function nextRequest(tag, account)
    nonce = nonce + 1
    local acc = tostring(account or 'srv'):sub(1, 24)
    return ('cr:%s:%s:%d:%d'):format(tag, acc, now(), nonce)
end

local function say(src, msg)
    if not src or src == 0 then print('[lisan-crime] ' .. msg) return end
    TriggerClientEvent('chat:addMessage', src, { args = { 'Crime', msg } })
end

local function money(n)
    return ('$%s'):format(tostring(math.floor(n or 0)):reverse():gsub('(%d%d%d)', '%1,'):reverse():gsub('^,', ''))
end

local function moneyErr(e)
    e = tostring(e or 'failed')
    if e:find('insufficient funds', 1, true) then return 'not enough money' end
    if e:find('database disabled', 1, true) then return 'economy disabled (no database)' end
    return e
end

local function logErr(what)
    return function(_, err)
        if err then print(('[lisan-crime] %s: %s'):format(what, err)) end
    end
end

local function isPoliceOnDuty(src)
    src = tonumber(src) or 0
    if src == 0 then return false, 'players only' end
    if not started('lisan-mdt') then return false, 'lisan-mdt not started' end
    local ok, allowed, why = pcall(function() return exports['lisan-mdt']:ValidateMdtAccess(src) end)
    if not ok then return false, 'mdt check failed' end
    return allowed == true, why
end

local function playerPos(pid)
    local ped = GetPlayerPed(pid)
    if not DoesEntityExist(ped) then return nil end
    local c = GetEntityCoords(ped)
    return { x = c.x, y = c.y, z = c.z }
end

local function dist3(a, b)
    local dx = (a.x or a[1]) - (b.x or b[1])
    local dy = (a.y or a[2]) - (b.y or b[2])
    local dz = (a.z or a[3]) - (b.z or b[3])
    return math.sqrt(dx * dx + dy * dy + dz * dz)
end

local function parsePoint(v)
    if type(v) ~= 'table' then return nil end
    local x = tonumber(v[1] or v.x)
    local y = tonumber(v[2] or v.y)
    local z = tonumber(v[3] or v.z)
    if not (x and y and z) then return nil end
    return { x = x, y = y, z = z, h = tonumber(v[4] or v.h or v.heading) or 0.0 }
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

-- ---- data loading -----------------------------------------------------------------------------------------------------
local function loadJsonFile(rel)
    local text = LoadResourceFile(RES, rel)
    if not text or text == '' then return nil, 'missing ' .. rel end
    local ok, data = pcall(json.decode, text)
    if not ok or type(data) ~= 'table' then return nil, 'invalid JSON in ' .. rel end
    return data
end

local function loadData()
    -- 1. crime.json
    local crime, err = loadJsonFile('data/crime.json')
    if not crime then
        print('[lisan-crime] ' .. tostring(err))
    else
        LabDefs, ProductToLab = {}, {}
        for kind, def in pairs(type(crime.labs) == 'table' and crime.labs or {}) do
            if type(def) == 'table' and def.outputItem then
                local entry = {
                    kind = kind,
                    label = tostring(def.label or kind),
                    installCost = math.max(1, math.floor(tonumber(def.installCost) or 10000)),
                    supplyItem = tostring(def.supplyItem or 'lab_supplies'),
                    supplyPerBatch = math.max(1, math.floor(tonumber(def.supplyPerBatch) or 2)),
                    outputItem = tostring(def.outputItem),
                    outputLabel = tostring(def.outputLabel or def.outputItem),
                    outputGrams = math.max(1, math.floor(tonumber(def.outputGrams) or 250)),
                    outputCount = math.max(1, math.floor(tonumber(def.outputCount) or 2)),
                    batchSeconds = math.max(1, math.floor(tonumber(def.batchSeconds) or 180)),
                    streetPrice = math.max(1, math.floor(tonumber(def.streetPrice) or 300)),
                    alertChanceBp = math.max(0, math.min(10000, math.floor(tonumber(def.alertChanceBp) or 1500))),
                    propModel = tonumber(def.propModel) or 0x69A90EE1885248A2,
                }
                LabDefs[kind] = entry
                ProductToLab[entry.outputItem] = kind
            end
        end
        DealSpots, DealOrder = {}, {}
        for _, sp in ipairs(type(crime.deals) == 'table' and crime.deals or {}) do
            if type(sp) == 'table' and sp.id then
                local id = tostring(sp.id)
                DealSpots[id] = {
                    id = id,
                    name = tostring(sp.name or id),
                    area = tostring(sp.area or ''),
                    turfId = sp.turfId and tostring(sp.turfId) or nil,
                    coords = parsePoint(sp.coords),
                    radius = tonumber(sp.radius) or 2.5,
                    coordsTodo = sp.coordsTodo and true or false,
                }
                DealOrder[#DealOrder + 1] = id
            end
        end
        local j = type(crime.jail) == 'table' and crime.jail or {}
        JailCfg = {
            placeId = tostring(j.placeId or 'leonida_jail'),
            name = tostring(j.name or 'Leonida Jail'),
            cell = parsePoint(j.cellCoords) or { x = 1680.0, y = 2513.0, z = 45.5, h = 0.0 },
            release = parsePoint(j.releaseCoords) or { x = 1846.0, y = 2585.0, z = 45.7, h = 1.57 },
            bucket = math.max(0, math.floor(tonumber(j.bucket) or 0)),
            radius = tonumber(j.radius) or 30.0,
        }
    end

    -- 2. turf.json
    local turf, terr = loadJsonFile('data/turf.json')
    if not turf then
        print('[lisan-crime] ' .. tostring(terr))
    else
        TurfDefs, TurfOrder = {}, {}
        for _, z in ipairs(type(turf.zones) == 'table' and turf.zones or {}) do
            if type(z) == 'table' and z.id then
                local id = tostring(z.id)
                local pts = {}
                if type(z.points) == 'table' then
                    for _, pt in ipairs(z.points) do
                        if type(pt) == 'table' and tonumber(pt[1]) and tonumber(pt[2]) then
                            pts[#pts + 1] = { tonumber(pt[1]), tonumber(pt[2]) }
                        end
                    end
                end
                local def = {
                    id = id,
                    name = tostring(z.name or id),
                    area = tostring(z.area or ''),
                    shape = tostring(z.shape or 'circle'),
                    center = parsePoint(z.center),
                    radius = tonumber(z.radius) or 75.0,
                    points = pts,
                    cutBp = math.max(0, math.min(5000, math.floor(tonumber(z.cutBp) or 1500))),
                    captureSeconds = math.max(10, math.floor(tonumber(z.captureSeconds) or 300)),
                    coordsTodo = z.coordsTodo and true or false,
                }
                TurfDefs[id] = def
                TurfOrder[#TurfOrder + 1] = id
                TurfState[id] = TurfState[id] or {
                    ownerCrewId = nil,
                    ownerCrewName = nil,
                    bank = 0,
                    capturedAt = 0,
                    challengerId = nil,
                    challengerName = nil,
                    progress = 0,
                    contested = false,
                }
            end
        end
    end

    -- 3. blackmarket.json
    local bm, berr = loadJsonFile('data/blackmarket.json')
    if not bm then
        print('[lisan-crime] ' .. tostring(berr))
    else
        BmLocations = {}
        for _, loc in ipairs(type(bm.locations) == 'table' and bm.locations or {}) do
            if type(loc) == 'table' and loc.id then
                BmLocations[#BmLocations + 1] = {
                    id = tostring(loc.id),
                    name = tostring(loc.name or loc.id),
                    area = tostring(loc.area or ''),
                    coords = parsePoint(loc.coords),
                    heading = tonumber(loc.heading) or 0.0,
                    coordsTodo = loc.coordsTodo and true or false,
                }
            end
        end
        BmItems, BmItemOrder = {}, {}
        for _, it in ipairs(type(bm.items) == 'table' and bm.items or {}) do
            if type(it) == 'table' and it.id then
                local id = tostring(it.id)
                BmItems[id] = {
                    id = id,
                    label = tostring(it.label or id),
                    grams = math.max(1, math.floor(tonumber(it.grams) or 250)),
                    stackable = it.stackable ~= false,
                    priceDirty = math.max(1, math.floor(tonumber(it.priceDirty) or 500)),
                    priceClean = math.max(1, math.floor(tonumber(it.priceClean) or 750)),
                    category = tostring(it.category or 'tool'),
                }
                BmItemOrder[#BmItemOrder + 1] = id
            end
        end
    end
end

local function registerCrimeItems(done)
    local inv = exports.vimp
    if not inv then
        if done then done() end
        return
    end
    local queue = {}
    for _, id in ipairs(BmItemOrder) do
        local it = BmItems[id]
        queue[#queue + 1] = { id = it.id, label = it.label, grams = it.grams, stackable = it.stackable }
    end
    for _, def in pairs(LabDefs) do
        queue[#queue + 1] = { id = def.outputItem, label = def.outputLabel, grams = def.outputGrams, stackable = true }
    end
    local function step(i, tries)
        local row = queue[i]
        if not row then
            if done then done() end
            return
        end
        local ok, err = pcall(function()
            inv:RegisterItem(row.id, row.label, row.grams, row.stackable, function(regOk, regErr)
                if not regOk and tostring(regErr or ''):find('busy', 1, true) and (tries or 0) < 5 then
                    SetTimeout(50, function() step(i, (tries or 0) + 1) end)
                    return
                end
                if not regOk and regErr then
                    print(('[lisan-crime] register item %s: %s'):format(row.id, tostring(regErr)))
                end
                step(i + 1, 0)
            end)
        end)
        if not ok then
            print(('[lisan-crime] register item %s: %s'):format(row.id, tostring(err)))
            step(i + 1, 0)
        end
    end
    step(1, 0)
end

-- ---- schema & persistence ---------------------------------------------------------------------------------------------
local function ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS crime_labs (
            property_id TEXT PRIMARY KEY,
            owner_account TEXT NOT NULL,
            kind TEXT NOT NULL,
            supplies INTEGER NOT NULL DEFAULT 0,
            ready INTEGER NOT NULL DEFAULT 0,
            last_tick INTEGER NOT NULL DEFAULT 0,
            object_id INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE IF NOT EXISTS crime_turf (
            zone_id TEXT PRIMARY KEY,
            crew_id INTEGER NOT NULL DEFAULT 0,
            crew_name TEXT NOT NULL DEFAULT '',
            bank INTEGER NOT NULL DEFAULT 0,
            captured_at INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE IF NOT EXISTS crime_evidence (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            kind TEXT NOT NULL,
            suspect_account TEXT NOT NULL DEFAULT '',
            suspect_name TEXT NOT NULL DEFAULT '',
            summary TEXT NOT NULL,
            location TEXT NOT NULL DEFAULT '',
            created_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS crime_evidence_recent ON crime_evidence(id DESC);
        CREATE TABLE IF NOT EXISTS crime_fines (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            suspect_account TEXT NOT NULL,
            officer_account TEXT NOT NULL,
            amount INTEGER NOT NULL,
            reason TEXT NOT NULL,
            paid INTEGER NOT NULL DEFAULT 0,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS crime_jail (
            account TEXT PRIMARY KEY,
            name TEXT NOT NULL,
            officer_account TEXT NOT NULL,
            reason TEXT NOT NULL,
            release_at INTEGER NOT NULL,
            used_place INTEGER NOT NULL DEFAULT 0,
            place_id TEXT NOT NULL DEFAULT ''
        );
    ]], {}, logErr('schema'))
end

local function saveLab(lab)
    MySQL.update([[INSERT INTO crime_labs (property_id, owner_account, kind, supplies, ready, last_tick, object_id)
        VALUES (?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(property_id) DO UPDATE SET owner_account = excluded.owner_account, kind = excluded.kind,
            supplies = excluded.supplies, ready = excluded.ready, last_tick = excluded.last_tick, object_id = excluded.object_id]],
        { lab.propertyId, lab.ownerAccount, lab.kind, lab.supplies, lab.ready, lab.lastTick, lab.objectId or 0 },
        logErr('save lab'))
end

local function deleteLabRow(propertyId)
    MySQL.update('DELETE FROM crime_labs WHERE property_id = ?', { propertyId }, logErr('delete lab'))
end

local function saveTurf(zoneId)
    local st = TurfState[zoneId]
    if not st then return end
    MySQL.update([[INSERT INTO crime_turf (zone_id, crew_id, crew_name, bank, captured_at) VALUES (?, ?, ?, ?, ?)
        ON CONFLICT(zone_id) DO UPDATE SET crew_id = excluded.crew_id, crew_name = excluded.crew_name,
            bank = excluded.bank, captured_at = excluded.captured_at]],
        { zoneId, st.ownerCrewId or 0, st.ownerCrewName or '', st.bank or 0, st.capturedAt or 0 },
        logErr('save turf'))
end

local function saveJail(entry)
    MySQL.update([[INSERT INTO crime_jail (account, name, officer_account, reason, release_at, used_place, place_id)
        VALUES (?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(account) DO UPDATE SET name = excluded.name, officer_account = excluded.officer_account,
            reason = excluded.reason, release_at = excluded.release_at, used_place = excluded.used_place, place_id = excluded.place_id]],
        { entry.account, entry.name, entry.officerAccount, entry.reason, entry.releaseAt, entry.usedPlace and 1 or 0, entry.placeId or '' },
        logErr('save jail'))
end

local function deleteJailRow(account)
    MySQL.update('DELETE FROM crime_jail WHERE account = ?', { account }, logErr('delete jail'))
end

-- ---- 5. Police side: evidence (MDT records), fines, jail --------------------------------------------------------------
--- Record crime evidence in SQLite and mirror into lisan-mdt (dispatch call + subject MDT note).
function RecordEvidence(kind, suspectAccount, suspectName, summary, location, dispatchCode)
    kind = tostring(kind or 'crime')
    suspectAccount = tostring(suspectAccount or '')
    suspectName = tostring(suspectName or '')
    summary = tostring(summary or ''):sub(1, 512)
    location = tostring(location or ''):sub(1, 128)
    if summary == '' then return false, 'empty summary' end
    MySQL.insert(
        'INSERT INTO crime_evidence (kind, suspect_account, suspect_name, summary, location, created_at) VALUES (?, ?, ?, ?, ?, ?)',
        { kind, suspectAccount, suspectName, summary, location, now() },
        logErr('evidence')
    )
    if started('lisan-mdt') then
        if dispatchCode ~= false then
            pcall(function()
                exports['lisan-mdt']:PostDispatch(tostring(dispatchCode or '10-31'), summary, location ~= '' and location or nil)
            end)
        end
        if suspectAccount ~= '' then
            local note = ('[Evidence:%s] %s'):format(kind, summary):sub(1, 512)
            MySQL.insert(
                'INSERT INTO mdt_notes (subject_account, author_account, body) VALUES (?, ?, ?)',
                { suspectAccount, 'evidence:' .. kind, note },
                logErr('mdt evidence note')
            )
        end
    end
    TriggerEvent('crime:evidenceRecorded', kind, suspectAccount, summary, location)
    return true
end
exports('RecordEvidence', RecordEvidence)

function GetRecentEvidence(limit, cb)
    cb = cb or function() end
    limit = math.max(1, math.min(50, math.floor(tonumber(limit) or 20)))
    MySQL.query(
        'SELECT id, kind, suspect_account, suspect_name, summary, location, created_at FROM crime_evidence ORDER BY id DESC LIMIT ?',
        { limit },
        function(rows, err)
            if err then return cb(nil, err) end
            cb(rows or {}, nil)
        end
    )
end
exports('GetRecentEvidence', GetRecentEvidence)

--- Issue a fine (on-duty police only). Deducts from target's bank (falling back to cash), logs to DB and MDT.
function IssueFine(officer, targetId, amount, reason, cb)
    cb = cb or function() end
    local allowed, why = isPoliceOnDuty(officer)
    if not allowed then return cb(false, why or 'not police on duty') end
    targetId = tonumber(targetId) or 0
    local suspect = playerAccount(targetId)
    if not suspect then return cb(false, 'target not online') end
    amount = math.floor(tonumber(amount) or 0)
    if amount < 1 or amount > maxFine() then
        return cb(false, ('fine must be between $1 and %s'):format(money(maxFine())))
    end
    reason = tostring(reason or ''):gsub('^%s+', ''):gsub('%s+$', ''):sub(1, 200)
    if reason == '' then return cb(false, 'reason required') end
    local offAcc = playerAccount(officer) or ('officer:' .. tostring(officer))
    local targetName = GetPlayerName(targetId) or suspect
    local req = nextRequest('fine', suspect)

    local function record(paid, wallet)
        MySQL.insert(
            'INSERT INTO crime_fines (suspect_account, officer_account, amount, reason, paid, created_at) VALUES (?, ?, ?, ?, ?, ?)',
            { suspect, offAcc, amount, reason, paid and 1 or 0, now() },
            logErr('fine')
        )
        local summary = ('Fine %s (%s): %s — %s'):format(money(amount), paid and ('paid from ' .. wallet) or 'unpaid', targetName, reason)
        RecordEvidence('fine', suspect, targetName, summary, '', false)
        say(targetId, ('You were fined %s by police (%s): %s.'):format(money(amount), paid and ('deducted from ' .. wallet) or 'unpaid', reason))
        cb(true, nil, { amount = amount, paid = paid, wallet = wallet })
    end

    RemoveMoney(targetId, 'bank', amount, req .. ':b', function(_, errBank)
        if not errBank then return record(true, 'bank') end
        RemoveMoney(targetId, 'cash', amount, req .. ':c', function(_, errCash)
            if not errCash then return record(true, 'cash') end
            record(false, 'none')
        end)
    end)
end
exports('IssueFine', IssueFine)

local function resolveJailCoords()
    local cell = JailCfg.cell
    local release = JailCfg.release
    local placeId = nil
    if JailCfg.placeId and JailCfg.placeId ~= '' then
        local ok, pl = pcall(function() return exports.places:Resolve(JailCfg.placeId) end)
        if ok and type(pl) == 'table' then
            if type(pl.interior_spawn) == 'table' and type(pl.interior_spawn.pos) == 'table' then
                cell = {
                    x = tonumber(pl.interior_spawn.pos[1]) or cell.x,
                    y = tonumber(pl.interior_spawn.pos[2]) or cell.y,
                    z = tonumber(pl.interior_spawn.pos[3]) or cell.z,
                    h = tonumber(pl.interior_spawn.heading) or 0.0,
                }
                placeId = pl.id
            end
            if type(pl.door) == 'table' and type(pl.door.pos) == 'table' then
                release = {
                    x = tonumber(pl.door.pos[1]) or release.x,
                    y = tonumber(pl.door.pos[2]) or release.y,
                    z = tonumber(pl.door.pos[3]) or release.z,
                    h = tonumber(pl.door.heading) or 0.0,
                }
            end
        end
    end
    return cell, release, placeId
end

local function sendToCell(pid, entry)
    local cell, _, placeId = resolveJailCoords()
    SetPlayerRoutingBucket(pid, JailCfg.bucket or 0)
    local usedPlace = false
    if placeId then
        local ok, entered = pcall(function() return exports.places:Enter(pid, placeId) end)
        usedPlace = ok and entered == true
    end
    if not usedPlace then
        TeleportPlayer(pid, cell.x, cell.y, cell.z, cell.h, JailCfg.name)
    end
    if entry then
        entry.usedPlace = usedPlace
        entry.placeId = placeId
    end
end

local function teleportRelease(pid, entry)
    local _, release = resolveJailCoords()
    SetPlayerRoutingBucket(pid, 0)
    if entry and entry.usedPlace then
        local ok = pcall(function() return exports.places:Exit(pid, entry.placeId) end)
        if ok then return end
    end
    TeleportPlayer(pid, release.x, release.y, release.z, release.h, 'Released')
end

--- Send a player to jail for N minutes (on-duty police only, server-enforced).
function JailPlayer(officer, targetId, minutes, reason, cb)
    cb = cb or function() end
    local allowed, why = isPoliceOnDuty(officer)
    if not allowed then return cb(false, why or 'not police on duty') end
    targetId = tonumber(targetId) or 0
    local suspect = playerAccount(targetId)
    if not suspect then return cb(false, 'target not online') end
    minutes = math.floor(tonumber(minutes) or 0)
    if minutes < 1 or minutes > maxJailMinutes() then
        return cb(false, ('sentence must be 1 to %d minutes'):format(maxJailMinutes()))
    end
    reason = tostring(reason or ''):gsub('^%s+', ''):gsub('%s+$', ''):sub(1, 200)
    if reason == '' then return cb(false, 'reason required') end

    -- If the suspect is inside a property, pull them out first.
    if started('lisan-property') then
        pcall(function() exports['lisan-property']:Exit(targetId) end)
    end

    local offAcc = playerAccount(officer) or ('officer:' .. tostring(officer))
    local targetName = GetPlayerName(targetId) or suspect
    local entry = {
        account = suspect,
        name = targetName,
        officerAccount = offAcc,
        reason = reason,
        releaseAt = now() + minutes * 60,
        usedPlace = false,
        placeId = nil,
    }
    sendToCell(targetId, entry)
    Jailed[suspect] = entry
    saveJail(entry)

    local summary = ('Jailed %s for %d min: %s'):format(targetName, minutes, reason)
    RecordEvidence('jail', suspect, targetName, summary, JailCfg.name, '10-15')
    say(targetId, ('You were jailed for %d minute(s): %s.'):format(minutes, reason))
    TriggerEvent('crime:playerJailed', targetId, suspect, minutes, reason)
    cb(true, nil, { account = suspect, releaseAt = entry.releaseAt, minutes = minutes })
end
exports('JailPlayer', JailPlayer)

--- Early release by on-duty police (or server).
function ReleasePlayer(targetId, reason)
    local account = type(targetId) == 'string' and not tonumber(targetId) and targetId or playerAccount(targetId)
    if not account then return false, 'unknown player' end
    local entry = Jailed[account]
    if not entry then return false, 'not jailed' end
    Jailed[account] = nil
    deleteJailRow(account)
    local pid = onlineByAccount(account)
    if pid then
        teleportRelease(pid, entry)
        say(pid, reason and ('You have been released from jail (%s).'):format(reason) or 'You have been released from jail.')
    end
    TriggerEvent('crime:jailReleased', pid, account, reason or 'served')
    return true
end
exports('ReleasePlayer', ReleasePlayer)

function IsJailed(player)
    local account = type(player) == 'string' and not tonumber(player) and player or playerAccount(player)
    local entry = account and Jailed[account]
    if not entry then return false, 0, nil end
    local rem = math.max(0, entry.releaseAt - now())
    if rem == 0 then return false, 0, nil end
    return true, rem, entry.reason
end
exports('IsJailed', IsJailed)

--- Server-enforced jail tick: releases finished sentences and teleports back any escape attempt.
function TickJail(at)
    at = tonumber(at) or now()
    local cell = resolveJailCoords()
    local radius = JailCfg.radius or 30.0
    local released = 0
    local returned = 0
    for account, entry in pairs(Jailed) do
        local pid = onlineByAccount(account)
        if at >= entry.releaseAt then
            Jailed[account] = nil
            deleteJailRow(account)
            released = released + 1
            if pid then
                teleportRelease(pid, entry)
                say(pid, 'Your jail sentence is complete. You have been released.')
            end
            TriggerEvent('crime:jailReleased', pid, account, 'served')
        elseif pid then
            local pos = playerPos(pid)
            if pos and dist3(pos, cell) > radius then
                sendToCell(pid, entry)
                returned = returned + 1
                local remMin = math.ceil((entry.releaseAt - at) / 60)
                say(pid, ('Stay in jail: %d minute(s) remaining.'):format(remMin))
            end
        end
    end
    return released, returned
end
exports('TickJail', TickJail)

-- ---- 2. Gang turf (polygons & circles, capture, map blips, treasury) --------------------------------------------------
local function pointInCircle(x, y, cx, cy, r)
    local dx, dy = x - cx, y - cy
    return dx * dx + dy * dy <= r * r
end

local function pointInPolygon(x, y, pts)
    local n = #pts
    if n < 3 then return false end
    local inside = false
    local j = n
    for i = 1, n do
        local xi, yi = pts[i][1], pts[i][2]
        local xj, yj = pts[j][1], pts[j][2]
        local intersect = ((yi > y) ~= (yj > y)) and (x < (xj - xi) * (y - yi) / ((yj - yi) ~= 0 and (yj - yi) or 1e-9) + xi)
        if intersect then inside = not inside end
        j = i
    end
    return inside
end

local function inTurfZone(def, x, y)
    if def.shape == 'polygon' and #def.points >= 3 then
        return pointInPolygon(x, y, def.points)
    end
    return def.center and pointInCircle(x, y, def.center.x, def.center.y, def.radius)
end

function GetTurfAt(x, y)
    x, y = tonumber(x), tonumber(y)
    if not (x and y) then return nil end
    for _, id in ipairs(TurfOrder) do
        local def = TurfDefs[id]
        if inTurfZone(def, x, y) then
            return id, def, TurfState[id]
        end
    end
    return nil
end
exports('GetTurfAt', GetTurfAt)

function GetTurf(zoneId)
    zoneId = tostring(zoneId or '')
    local def = TurfDefs[zoneId]
    local st = TurfState[zoneId]
    if not def or not st then return nil end
    return {
        id = def.id,
        name = def.name,
        area = def.area,
        shape = def.shape,
        center = def.center,
        coordsTodo = def.coordsTodo,
        radius = def.radius,
        points = def.points,
        cutBp = def.cutBp,
        captureSeconds = turfCaptureOverride() > 0 and turfCaptureOverride() or def.captureSeconds,
        ownerCrewId = st.ownerCrewId,
        ownerCrewName = st.ownerCrewName,
        bank = st.bank,
        capturedAt = st.capturedAt,
        challengerId = st.challengerId,
        challengerName = st.challengerName,
        progress = st.progress,
        contested = st.contested,
    }
end
exports('GetTurf', GetTurf)

function ListTurfs()
    local out = {}
    for _, id in ipairs(TurfOrder) do
        out[#out + 1] = GetTurf(id)
    end
    return out
end
exports('ListTurfs', ListTurfs)

local function refreshTurfPrompt(zoneId)
    local old = TurfPrompts[zoneId]
    if old then
        TurfPrompts[zoneId] = nil
        removePrompt(old)
    end
    local def = TurfDefs[zoneId]
    local st = TurfState[zoneId]
    if not def or not def.center or def.coordsTodo then return end
    local ownerLabel = (st and st.ownerCrewName and st.ownerCrewName ~= '') and st.ownerCrewName or 'Unclaimed'
    local pid = addPromptFor(-1, {
        coords = { def.center.x, def.center.y, def.center.z },
        radius = 3.0,
        bucket = 0,
        label = ('Turf: %s (%s)'):format(def.name, ownerLabel),
        hold = 0.6,
        marker = true,
        blip = true,
        event = 'lisan-crime:turfStatusPrompt',
    })
    if pid then TurfPrompts[zoneId] = pid end
end

local function syncTurfClients()
    TriggerClientEvent('lisan-crime:turfSync', -1, ListTurfs())
end

--- Advance gang turf capture state at timestamp `at` (seconds). Exported for tests.
function TickTurf(at)
    at = tonumber(at) or now()
    local dt = 0
    if lastTurfTick ~= nil then
        dt = math.max(0, at - lastTurfTick)
    end
    lastTurfTick = at

    -- Gather crew presence per zone (bucket 0 only).
    local presence = {} -- zoneId -> { [crewId] = { name = ..., count = n, players = {} } }
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        if pid and GetPlayerRoutingBucket(pid) == 0 then
            local pos = playerPos(pid)
            if pos then
                local ok, crew = pcall(function() return exports.vimp:GetCrew(pid) end)
                if ok and type(crew) == 'table' and crew.id then
                    local zoneId = GetTurfAt(pos.x, pos.y)
                    if zoneId then
                        presence[zoneId] = presence[zoneId] or {}
                        local row = presence[zoneId][crew.id]
                        if not row then
                            row = { id = crew.id, name = crew.name or ('Crew ' .. crew.id), count = 0, players = {} }
                            presence[zoneId][crew.id] = row
                        end
                        row.count = row.count + 1
                        row.players[#row.players + 1] = pid
                    end
                end
            end
        end
    end

    local changed = false
    local capOverride = turfCaptureOverride()
    for _, zoneId in ipairs(TurfOrder) do
        local def = TurfDefs[zoneId]
        local st = TurfState[zoneId]
        local need = capOverride > 0 and capOverride or def.captureSeconds
        local present = presence[zoneId] or {}
        local crews = {}
        for _, row in pairs(present) do crews[#crews + 1] = row end

        if #crews == 0 then
            st.contested = false
            if dt > 0 and st.progress > 0 then
                st.progress = math.max(0, st.progress - dt)
                if st.progress == 0 then
                    st.challengerId = nil
                    st.challengerName = nil
                end
            end
        elseif #crews >= 2 then
            -- Rivals present simultaneously: zone is contested, capture pauses.
            st.contested = true
        else
            st.contested = false
            local holder = crews[1]
            if st.ownerCrewId == holder.id then
                -- Defending crew holds its own turf: clear any rival capture progress.
                st.challengerId = nil
                st.challengerName = nil
                st.progress = 0
            else
                if st.challengerId ~= holder.id then
                    st.challengerId = holder.id
                    st.challengerName = holder.name
                    st.progress = 0
                end
                if dt > 0 then
                    st.progress = st.progress + dt
                    if st.progress >= need then
                        local prevOwner = st.ownerCrewName
                        st.ownerCrewId = holder.id
                        st.ownerCrewName = holder.name
                        st.capturedAt = at
                        st.challengerId = nil
                        st.challengerName = nil
                        st.progress = 0
                        saveTurf(zoneId)
                        refreshTurfPrompt(zoneId)
                        changed = true
                        for _, pid in ipairs(holder.players) do
                            say(pid, ('Your crew %s captured %s!'):format(holder.name, def.name))
                        end
                        local summary = ('Gang turf %s captured by %s%s'):format(
                            def.name, holder.name, prevOwner and (' (from ' .. prevOwner .. ')') or '')
                        RecordEvidence('turf_capture', '', holder.name, summary, def.area, '10-32')
                        TriggerEvent('crime:turfCaptured', zoneId, holder.id, holder.name)
                    end
                end
            end
        end
    end
    if changed then syncTurfClients() end
end
exports('TickTurf', TickTurf)

--- Claim accumulated street-deal cut from an owned turf zone (crew leader or officer).
function ClaimTurfBank(player, zoneId, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    zoneId = tostring(zoneId or '')
    local st = TurfState[zoneId]
    local def = TurfDefs[zoneId]
    if not def or not st then return cb(false, 'unknown turf zone') end
    local ok, crew = pcall(function() return exports.vimp:GetCrew(player) end)
    if not ok or type(crew) ~= 'table' or crew.id ~= st.ownerCrewId then
        return cb(false, 'your crew does not own this turf')
    end
    if crew.rank ~= 'leader' and crew.rank ~= 'officer' then
        return cb(false, 'only crew leaders and officers may claim turf income')
    end
    local amount = st.bank or 0
    if amount <= 0 then return cb(false, 'turf treasury is empty') end
    local busyKey = 'turf:' .. zoneId
    if Busy[busyKey] then return cb(false, 'busy') end
    Busy[busyKey] = true
    st.bank = 0
    local req = nextRequest('turf', playerAccount(player))
    AddMoney(player, 'dirty', amount, req, function(_, err)
        Busy[busyKey] = nil
        if err then
            st.bank = st.bank + amount
            return cb(false, moneyErr(err))
        end
        saveTurf(zoneId)
        say(player, ('Claimed %s dirty money from %s.'):format(money(amount), def.name))
        cb(true, nil, amount)
    end)
end
exports('ClaimTurfBank', ClaimTurfBank)

-- ---- 3. Black market (daily-rotating hidden vendor) -------------------------------------------------------------------
function GetActiveBlackMarket(at)
    at = tonumber(at) or now()
    if #BmLocations == 0 then return nil end
    local day = math.floor(at / 86400)
    local idx = (day % #BmLocations) + 1
    local loc = BmLocations[idx]
    local items = {}
    for _, id in ipairs(BmItemOrder) do
        items[#items + 1] = BmItems[id]
    end
    return { day = day, index = idx, location = loc, items = items }
end
exports('GetActiveBlackMarket', GetActiveBlackMarket)

local function refreshBlackMarketPrompt(at)
    local bm = GetActiveBlackMarket(at)
    if not bm or not bm.location then return end
    if activeBmDay == bm.day and activeBmPromptId then return end
    if activeBmPromptId then
        removePrompt(activeBmPromptId)
        activeBmPromptId = nil
    end
    activeBmDay = bm.day
    local loc = bm.location
    if loc.coords then
        -- Hidden vendor: blip = false so it never broadcasts to the whole map.
        activeBmPromptId = addPromptFor(-1, {
            coords = { loc.coords.x, loc.coords.y, loc.coords.z },
            radius = 2.5,
            bucket = 0,
            label = 'Black Market — ' .. loc.name,
            hold = 0.6,
            marker = true,
            blip = false,
            event = 'lisan-crime:blackMarketPrompt',
        })
    end
end

--- Buy an illegal item from today's active black market vendor using dirty or cash (clean) money.
function BuyBlackMarket(player, itemId, amount, wallet, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    itemId = tostring(itemId or '')
    local item = BmItems[itemId]
    if not item then return cb(false, 'unknown black market item') end
    amount = math.floor(tonumber(amount) or 1)
    if amount < 1 or amount > 50 then return cb(false, 'amount must be 1 to 50') end
    wallet = tostring(wallet or 'dirty'):lower()
    if wallet == 'clean' then wallet = 'cash' end
    if wallet ~= 'dirty' and wallet ~= 'cash' then return cb(false, 'wallet must be dirty or cash') end

    local bm = GetActiveBlackMarket()
    if not bm or not bm.location then return cb(false, 'black market unavailable') end
    local loc = bm.location
    if loc.coords then
        local pos = playerPos(player)
        if not pos or dist3(pos, loc.coords) > bmRadius() then
            return cb(false, 'too far from today\'s black market vendor')
        end
    end

    local unit = wallet == 'dirty' and item.priceDirty or item.priceClean
    local total = unit * amount
    local req = nextRequest('bm', account)
    local inv = exports.vimp
    if not inv then return cb(false, 'inventory unavailable') end

    inv:CanCarry(player, itemId, amount, function(can, carryErr)
        if carryErr then return cb(false, tostring(carryErr)) end
        if not can then return cb(false, 'cannot carry that much') end
        RemoveMoney(player, wallet, total, req, function(_, payErr)
            if payErr then return cb(false, moneyErr(payErr)) end
            inv:AddItem(player, itemId, amount, req, function(ok, itemErr)
                if not ok then
                    AddMoney(player, wallet, total, req .. ':rf', function() end)
                    return cb(false, tostring(itemErr or 'delivery failed'))
                end
                say(player, ('Bought %dx %s for %s (%s).'):format(amount, item.label, money(total), wallet))
                cb(true, nil, { item = itemId, amount = amount, total = total, wallet = wallet })
            end)
        end)
    end)
end
exports('BuyBlackMarket', BuyBlackMarket)

-- ---- 1. Drug labs inside properties & street deals --------------------------------------------------------------------
local function syncLabObjectState(lab)
    if not lab.objectId or lab.objectId == 0 then return end
    pcall(function()
        exports.objects:SetState(lab.objectId, 'supplies', lab.supplies)
        exports.objects:SetState(lab.objectId, 'ready', lab.ready)
    end)
end

local function clearLabWorld(lab)
    if lab.objectId and lab.objectId ~= 0 then
        pcall(function() exports.objects:Remove(lab.objectId) end)
        lab.objectId = 0
    end
    if lab.promptId and lab.promptId ~= 0 then
        removePrompt(lab.promptId)
        lab.promptId = nil
    end
end

function GetLab(propertyId)
    local lab = Labs[tostring(propertyId or '')]
    if not lab then return nil end
    local def = LabDefs[lab.kind]
    return {
        propertyId = lab.propertyId,
        ownerAccount = lab.ownerAccount,
        kind = lab.kind,
        label = def and def.label or lab.kind,
        supplies = lab.supplies,
        ready = lab.ready,
        lastTick = lab.lastTick,
        objectId = lab.objectId,
        outputItem = def and def.outputItem or nil,
        supplyPerBatch = def and def.supplyPerBatch or 0,
        batchSeconds = def and def.batchSeconds or 0,
    }
end
exports('GetLab', GetLab)

--- Install a drug lab inside an owned property (owner must be inside).
function InstallLab(player, propertyId, labKind, wallet, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    propertyId = tostring(propertyId or '')
    labKind = tostring(labKind or ''):lower()
    wallet = tostring(wallet or 'dirty'):lower()
    if wallet == 'clean' then wallet = 'cash' end
    if wallet ~= 'dirty' and wallet ~= 'cash' and wallet ~= 'bank' then
        return cb(false, 'wallet must be dirty, cash or bank')
    end
    if not started('lisan-property') then return cb(false, 'lisan-property not started') end
    local def = LabDefs[labKind]
    if not def then return cb(false, 'unknown lab type (weed, coke, meth)') end
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    if not exports['lisan-property']:IsOwner(player, propertyId) then
        return cb(false, 'you do not own this property')
    end
    if exports['lisan-property']:GetInside(player) ~= propertyId then
        return cb(false, 'go inside your property first')
    end
    if Labs[propertyId] then return cb(false, 'this property already has a lab') end
    local busyKey = 'lab:' .. propertyId
    if Busy[busyKey] then return cb(false, 'busy') end
    Busy[busyKey] = true

    local req = nextRequest('labinst', account)
    RemoveMoney(player, wallet, def.installCost, req, function(_, payErr)
        Busy[busyKey] = nil
        if payErr then return cb(false, moneyErr(payErr)) end
        if Labs[propertyId] then
            AddMoney(player, wallet, def.installCost, req .. ':rf', function() end)
            return cb(false, 'this property already has a lab')
        end
        local bucket = exports['lisan-property']:GetBucket(propertyId) or GetPlayerRoutingBucket(player)
        local coords = nil
        local okC, resolved = pcall(function() return exports['lisan-property']:ResolveCoords(propertyId) end)
        if okC and type(resolved) == 'table' then
            coords = resolved.spawn or resolved.door
        end
        if not coords then
            coords = playerPos(player) or { x = 0.0, y = 0.0, z = 0.0 }
        end

        local objectId = 0
        local okObj, oid = pcall(function()
            return exports.objects:Create(def.propModel, { coords.x, coords.y, coords.z }, { 0.0, 0.0, 0.0 }, {
                bucket = bucket,
                owner = 'crime:lab:' .. propertyId,
                persistent = true,
                state = { kind = labKind, supplies = 0, ready = 0 },
            })
        end)
        if okObj and oid and oid > 0 then objectId = oid end

        local promptId = addPromptFor(-1, {
            coords = { coords.x, coords.y, coords.z },
            radius = 2.0,
            bucket = bucket,
            label = def.label .. ' — Collect / Status',
            hold = 0.6,
            marker = true,
            blip = false,
            event = 'lisan-crime:labPrompt',
        })

        local lab = {
            propertyId = propertyId,
            ownerAccount = account,
            kind = labKind,
            supplies = 0,
            ready = 0,
            lastTick = now(),
            objectId = objectId,
            promptId = promptId,
        }
        Labs[propertyId] = lab
        saveLab(lab)
        say(player, ('Installed %s in %s for %s (%s).'):format(def.label, propertyId, money(def.installCost), wallet))
        TriggerEvent('crime:labInstalled', propertyId, labKind, player)
        cb(true, nil, GetLab(propertyId))
    end)
end
exports('InstallLab', InstallLab)

--- Stock lab_supplies from player inventory into the property's lab.
function StockLab(player, propertyId, amount, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    propertyId = tostring(propertyId or '')
    amount = math.floor(tonumber(amount) or 0)
    if amount < 1 then return cb(false, 'amount must be at least 1') end
    if not started('lisan-property') then return cb(false, 'lisan-property not started') end
    local lab = Labs[propertyId]
    if not lab then return cb(false, 'no lab in this property') end
    if not exports['lisan-property']:HasKey(player, propertyId) then
        return cb(false, 'only the owner and key holders may stock this lab')
    end
    if exports['lisan-property']:GetInside(player) ~= propertyId then
        return cb(false, 'go inside the property first')
    end
    local def = LabDefs[lab.kind]
    if not def then return cb(false, 'invalid lab config') end
    local req = nextRequest('labstk', playerAccount(player))
    exports.vimp:RemoveItem(player, def.supplyItem, amount, req, function(ok, err)
        if not ok then return cb(false, tostring(err or 'missing supplies')) end
        if lab.supplies < def.supplyPerBatch then
            lab.lastTick = now()
        end
        lab.supplies = lab.supplies + amount
        saveLab(lab)
        syncLabObjectState(lab)
        say(player, ('Stocked %d supplies (%d total).'):format(amount, lab.supplies))
        cb(true, nil, GetLab(propertyId))
    end)
end
exports('StockLab', StockLab)

--- Advance production for all active labs at timestamp `at`. Exported for tests.
function TickLabs(at)
    at = tonumber(at) or now()
    local totalProduced = 0
    for _, lab in pairs(Labs) do
        local def = LabDefs[lab.kind]
        if def and lab.supplies >= def.supplyPerBatch then
            local elapsed = at - (lab.lastTick or at)
            if elapsed >= def.batchSeconds then
                local maxByTime = math.floor(elapsed / def.batchSeconds)
                local maxBySup = math.floor(lab.supplies / def.supplyPerBatch)
                local batches = math.min(maxByTime, maxBySup)
                if batches > 0 then
                    lab.supplies = lab.supplies - batches * def.supplyPerBatch
                    local made = batches * def.outputCount
                    lab.ready = lab.ready + made
                    lab.lastTick = (lab.lastTick or at) + batches * def.batchSeconds
                    totalProduced = totalProduced + made
                    saveLab(lab)
                    syncLabObjectState(lab)
                end
            end
        elseif def then
            lab.lastTick = at
        end
    end
    return totalProduced
end
exports('TickLabs', TickLabs)

--- Collect finished product from the lab into the player's inventory.
function CollectLab(player, propertyId, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    propertyId = tostring(propertyId or '')
    if not started('lisan-property') then return cb(false, 'lisan-property not started') end
    local lab = Labs[propertyId]
    if not lab then return cb(false, 'no lab in this property') end
    if not exports['lisan-property']:HasKey(player, propertyId) then
        return cb(false, 'only the owner and key holders may collect from this lab')
    end
    if exports['lisan-property']:GetInside(player) ~= propertyId then
        return cb(false, 'go inside the property first')
    end
    TickLabs()
    if lab.ready < 1 then return cb(false, 'nothing ready yet') end
    local def = LabDefs[lab.kind]
    local qty = lab.ready
    local busyKey = 'labcol:' .. propertyId
    if Busy[busyKey] then return cb(false, 'busy') end
    Busy[busyKey] = true
    lab.ready = 0
    local req = nextRequest('labcol', playerAccount(player))
    exports.vimp:AddItem(player, def.outputItem, qty, req, function(ok, err)
        Busy[busyKey] = nil
        if not ok then
            lab.ready = lab.ready + qty
            return cb(false, tostring(err or 'cannot carry product'))
        end
        saveLab(lab)
        syncLabObjectState(lab)
        say(player, ('Collected %dx %s.'):format(qty, def.outputLabel))
        cb(true, nil, { item = def.outputItem, count = qty })
    end)
end
exports('CollectLab', CollectLab)

--- Police raid on a property drug lab: requires on-duty police, inside the property, and an active MDT warrant on owner.
function RaidLab(officer, propertyId, cb)
    cb = cb or function() end
    officer = tonumber(officer) or 0
    propertyId = tostring(propertyId or '')
    local allowed, why = isPoliceOnDuty(officer)
    if not allowed then return cb(false, why or 'not police on duty') end
    if not started('lisan-property') then return cb(false, 'lisan-property not started') end
    local lab = Labs[propertyId]
    if not lab then return cb(false, 'no lab found in this property') end
    if exports['lisan-property']:GetInside(officer) ~= propertyId then
        return cb(false, 'enter the property first')
    end
    local busyKey = 'labraid:' .. propertyId
    if Busy[busyKey] then return cb(false, 'raid in progress') end
    Busy[busyKey] = true

    local ownerAcc = lab.ownerAccount
    exports['lisan-mdt']:HasActiveWarrant(ownerAcc, function(active, wErr)
        Busy[busyKey] = nil
        if wErr or not active then
            return cb(false, wErr or 'active MDT warrant on the owner is required')
        end
        local cur = Labs[propertyId]
        if not cur then return cb(false, 'lab already seized') end
        TickLabs()
        local seized = {
            propertyId = propertyId,
            kind = cur.kind,
            ownerAccount = cur.ownerAccount,
            supplies = cur.supplies,
            ready = cur.ready,
        }
        clearLabWorld(cur)
        Labs[propertyId] = nil
        deleteLabRow(propertyId)

        local offName = GetPlayerName(officer) or ('#' .. officer)
        local summary = ('Raided %s lab in %s (seized %d supplies, %d ready) by Officer %s'):format(
            seized.kind, propertyId, seized.supplies, seized.ready, offName)
        RecordEvidence('lab_raid', seized.ownerAccount, '', summary, propertyId, '10-66')
        say(officer, ('Seized %s lab in %s (%d supplies, %d product).'):format(seized.kind, propertyId, seized.supplies, seized.ready))
        TriggerEvent('crime:labRaided', propertyId, officer, seized)
        cb(true, nil, seized)
    end)
end
exports('RaidLab', RaidLab)

--- Street deal: sell drug output to NPC buyers for dirty money, paying a turf cut to the owning crew, with police alert risk.
function SellStreet(player, item, amount, spotId, cb)
    cb = cb or function() end
    player = tonumber(player) or 0
    local account = playerAccount(player)
    if not account then return cb(false, 'unknown player') end
    item = tostring(item or '')
    local labKind = ProductToLab[item]
    local def = labKind and LabDefs[labKind]
    if not def then return cb(false, 'that item cannot be sold on the street') end
    amount = math.floor(tonumber(amount) or 1)
    if amount < 1 or amount > 20 then return cb(false, 'amount must be 1 to 20') end

    local pos = playerPos(player)
    local spot = spotId and DealSpots[tostring(spotId)] or nil
    if spot and spot.coords then
        if not pos or dist3(pos, spot.coords) > dealRadius() then
            return cb(false, 'too far from the buyer')
        end
    end

    local zoneId, zoneDef, zoneState
    if pos then
        zoneId, zoneDef, zoneState = GetTurfAt(pos.x, pos.y)
    end
    if not zoneId and spot and spot.turfId and TurfDefs[spot.turfId] then
        zoneId = spot.turfId
        zoneDef = TurfDefs[zoneId]
        zoneState = TurfState[zoneId]
    end

    local gross = amount * def.streetPrice
    local turfCut = 0
    local sellerPay = gross
    local turfCrewId = zoneState and zoneState.ownerCrewId or nil
    if turfCrewId and zoneDef and zoneDef.cutBp > 0 then
        turfCut = math.floor(gross * zoneDef.cutBp / 10000)
        local okCrew, sellerCrew = pcall(function() return exports.vimp:GetCrew(player) end)
        local inOwnerCrew = okCrew and type(sellerCrew) == 'table' and sellerCrew.id == turfCrewId
        if not inOwnerCrew then
            sellerPay = math.max(1, gross - turfCut)
        end
    end

    local req = nextRequest('deal', account)
    exports.vimp:RemoveItem(player, item, amount, req, function(ok, remErr)
        if not ok then return cb(false, tostring(remErr or 'missing product')) end
        AddMoney(player, 'dirty', sellerPay, req, function(_, payErr)
            if payErr then
                exports.vimp:AddItem(player, item, amount, req .. ':rf', function() end)
                return cb(false, moneyErr(payErr))
            end
            if turfCut > 0 and zoneId and zoneState then
                zoneState.bank = (zoneState.bank or 0) + turfCut
                saveTurf(zoneId)
            end

            local alerted = rollBasisPoints() <= def.alertChanceBp
            if alerted then
                local pname = GetPlayerName(player) or account
                local locStr = (zoneDef and zoneDef.name) or (spot and spot.area) or 'Unknown street'
                local summary = ('Suspected narcotics sale (%dx %s) by %s'):format(amount, def.outputLabel, pname)
                RecordEvidence('street_deal', account, pname, summary, locStr, '10-31')
            end

            local cutNote = turfCut > 0 and (' (turf cut ' .. money(turfCut) .. ' to ' .. tostring(zoneState.ownerCrewName) .. ')') or ''
            say(player, ('Sold %dx %s for %s dirty money%s.'):format(amount, def.outputLabel, money(sellerPay), cutNote))
            cb(true, nil, {
                item = item,
                amount = amount,
                gross = gross,
                sellerPay = sellerPay,
                turfId = zoneId,
                turfCut = turfCut,
                alerted = alerted,
            })
        end)
    end)
end
exports('SellStreet', SellStreet)

-- ---- prompts & server event hooks -------------------------------------------------------------------------------------
local function buildDealPrompts()
    for id, pid in pairs(DealPrompts) do
        removePrompt(pid)
        DealPrompts[id] = nil
    end
    for _, id in ipairs(DealOrder) do
        local sp = DealSpots[id]
        if sp.coords then
            local pid = addPromptFor(-1, {
                coords = { sp.coords.x, sp.coords.y, sp.coords.z },
                radius = sp.radius or 2.5,
                bucket = 0,
                label = 'Street Deal — ' .. sp.name,
                hold = 0.6,
                marker = true,
                blip = false,
                event = 'lisan-crime:streetDealPrompt',
            })
            if pid then DealPrompts[id] = pid end
        end
    end
end

local function buildTurfPrompts()
    for _, id in ipairs(TurfOrder) do
        refreshTurfPrompt(id)
    end
end

RegisterNetEvent('lisan-crime:turfStatusPrompt', function()
    local src = source
    local pos = playerPos(src)
    local zoneId = pos and GetTurfAt(pos.x, pos.y) or nil
    if not zoneId then return say(src, 'Not inside a turf zone.') end
    local t = GetTurf(zoneId)
    local owner = t.ownerCrewName or 'Unclaimed'
    say(src, ('%s (%s) — Owner: %s, cut: %.0f%%, treasury: %s.'):format(
        t.name, t.area, owner, t.cutBp / 100, money(t.bank)))
end)

RegisterNetEvent('lisan-crime:blackMarketPrompt', function()
    local src = source
    local bm = GetActiveBlackMarket()
    if not bm then return say(src, 'Black market is closed.') end
    local list = {}
    for _, it in ipairs(bm.items) do
        list[#list + 1] = ('%s (%s dirty / %s cash)'):format(it.id, money(it.priceDirty), money(it.priceClean))
    end
    say(src, ('Black Market [%s]: %s. Buy with /crime market buy <item> [qty] [dirty|cash].'):format(
        bm.location.name, table.concat(list, ', ')))
end)

RegisterNetEvent('lisan-crime:labPrompt', function()
    local src = source
    if not started('lisan-property') then return end
    local propId = exports['lisan-property']:GetInside(src)
    if not propId then return end
    local lab = Labs[propId]
    if not lab then return end
    TickLabs()
    if exports['lisan-property']:HasKey(src, propId) and lab.ready > 0 then
        CollectLab(src, propId, function(ok, err)
            if not ok then say(src, 'Lab: ' .. tostring(err)) end
        end)
    else
        say(src, ('%s — supplies: %d, ready: %d. Use /crime lab stock|collect|raid.'):format(
            LabDefs[lab.kind].label, lab.supplies, lab.ready))
    end
end)

RegisterNetEvent('lisan-crime:streetDealPrompt', function()
    local src = source
    local pos = playerPos(src)
    local nearSpot
    if pos then
        for _, id in ipairs(DealOrder) do
            local sp = DealSpots[id]
            if sp.coords and dist3(pos, sp.coords) <= dealRadius() then
                nearSpot = id
                break
            end
        end
    end
    -- Try selling 1 unit of the first drug item the player holds.
    local items = {}
    for item in pairs(ProductToLab) do items[#items + 1] = item end
    table.sort(items)
    local function tryNext(i)
        local item = items[i]
        if not item then
            return say(src, 'Bring product (weed_bag, coke_brick, meth_bag) or use /crime sell <item> <amount>.')
        end
        exports.vimp:GetItemCount(src, item, function(cnt)
            if (tonumber(cnt) or 0) > 0 then
                SellStreet(src, item, 1, nearSpot, function(ok, err)
                    if not ok then say(src, 'Deal failed: ' .. tostring(err)) end
                end)
            else
                tryNext(i + 1)
            end
        end)
    end
    tryNext(1)
end)

-- Evidence hooks for staged heists & store robberies + property release cleanup
AddEventHandler('heistStageStarted', function(info)
    if type(info) ~= 'table' or not info.police then return end
    local loc = info.x and ('%.0f, %.0f'):format(tonumber(info.x) or 0, tonumber(info.y) or 0) or ''
    local summary = ('Heist "%s" stage %s (%s) — crew %s'):format(
        tostring(info.plan or '?'), tostring(info.kind or '?'), tostring(info.label or ''), tostring(info.crew or '?'))
    RecordEvidence('heist_stage', '', tostring(info.crew or ''), summary, loc, '10-90')
end)

AddEventHandler('heistEnded', function(info)
    if type(info) ~= 'table' then return end
    local summary = ('Heist "%s" (%s) ended: %s (%s, paid %s)'):format(
        tostring(info.plan or '?'), tostring(info.crew or '?'),
        tostring(info.result or '?'), tostring(info.reason or ''), money(info.paid or 0))
    RecordEvidence('heist_end', '', tostring(info.crew or ''), summary, '', false)
end)

AddEventHandler('lisan:heist:robberyStarted', function(store, x, y, _z, suspectId, suspectName)
    local loc = ('%.0f, %.0f'):format(tonumber(x) or 0, tonumber(y) or 0)
    local acc = playerAccount(suspectId) or ''
    local summary = ('Robbery at %s by %s'):format(tostring(store), tostring(suspectName))
    -- lisan-mdt already posts the 10-90 dispatch for robberyStarted, so skip duplicate dispatch.
    RecordEvidence('robbery', acc, tostring(suspectName or ''), summary, loc, false)
end)

AddEventHandler('propertyReleased', function(propId)
    local lab = Labs[tostring(propId or '')]
    if not lab then return end
    clearLabWorld(lab)
    Labs[lab.propertyId] = nil
    deleteLabRow(lab.propertyId)
end)

-- ---- test & admin helpers ---------------------------------------------------------------------------------------------
function SetCrimeClock(t) clockOverride = tonumber(t) end
exports('SetCrimeClock', SetCrimeClock)

function SetAlertRoll(v) alertRollOverride = v ~= nil and tonumber(v) or nil end
exports('SetAlertRoll', SetAlertRoll)

-- ---- commands ---------------------------------------------------------------------------------------------------------
local HELP = '/crime lab install <weed|coke|meth> [dirty|cash|bank] | lab stock <n> | lab collect | lab status | lab raid | '
    .. 'sell <item> <n> | turf | turf claim <zone> | market | market buy <item> [n] [dirty|cash] | evidence [n]'

RegisterCommand('crime', function(src, args)
    local sub = (args[1] or ''):lower()
    if sub == 'lab' then
        local act = (args[2] or ''):lower()
        local propId = started('lisan-property') and exports['lisan-property']:GetInside(src) or nil
        if not propId then return say(src, 'Go inside a property first.') end
        if act == 'install' and args[3] then
            InstallLab(src, propId, args[3], args[4], function(ok, err)
                if not ok then say(src, 'Failed: ' .. tostring(err)) end
            end)
        elseif act == 'stock' and args[3] then
            StockLab(src, propId, tonumber(args[3]), function(ok, err)
                if not ok then say(src, 'Failed: ' .. tostring(err)) end
            end)
        elseif act == 'collect' then
            CollectLab(src, propId, function(ok, err)
                if not ok then say(src, 'Failed: ' .. tostring(err)) end
            end)
        elseif act == 'raid' then
            RaidLab(src, propId, function(ok, err)
                if not ok then say(src, 'Raid failed: ' .. tostring(err)) end
            end)
        else
            TickLabs()
            local lab = GetLab(propId)
            if not lab then return say(src, 'No lab in this property.') end
            say(src, ('%s: supplies=%d, ready=%d (%s).'):format(lab.label, lab.supplies, lab.ready, tostring(lab.outputItem)))
        end
    elseif sub == 'sell' and args[2] then
        SellStreet(src, args[2], tonumber(args[3]) or 1, nil, function(ok, err)
            if not ok then say(src, 'Failed: ' .. tostring(err)) end
        end)
    elseif sub == 'turf' then
        if (args[2] or ''):lower() == 'claim' and args[3] then
            ClaimTurfBank(src, args[3], function(ok, err)
                if not ok then say(src, 'Failed: ' .. tostring(err)) end
            end)
        else
            for _, t in ipairs(ListTurfs()) do
                say(src, ('%s (%s): owner=%s, cut=%.0f%%, bank=%s%s'):format(
                    t.id, t.name, t.ownerCrewName or 'unclaimed', t.cutBp / 100, money(t.bank),
                    t.contested and ' [CONTESTED]' or (t.challengerName and (' [capturing: ' .. t.challengerName .. ']') or '')))
            end
        end
    elseif sub == 'market' then
        if (args[2] or ''):lower() == 'buy' and args[3] then
            BuyBlackMarket(src, args[3], tonumber(args[4]) or 1, args[5] or 'dirty', function(ok, err)
                if not ok then say(src, 'Failed: ' .. tostring(err)) end
            end)
        else
            local bm = GetActiveBlackMarket()
            if not bm then return say(src, 'Black market unavailable.') end
            local list = {}
            for _, it in ipairs(bm.items) do
                list[#list + 1] = ('%s (%s dirty / %s cash)'):format(it.id, money(it.priceDirty), money(it.priceClean))
            end
            say(src, 'Black market catalog: ' .. table.concat(list, ', '))
        end
    elseif sub == 'evidence' then
        local allowed, why = isPoliceOnDuty(src)
        if not allowed then return say(src, 'Denied: ' .. tostring(why or 'police only')) end
        GetRecentEvidence(tonumber(args[2]) or 10, function(rows, err)
            if err then return say(src, 'Error: ' .. tostring(err)) end
            if #rows == 0 then return say(src, 'No evidence records.') end
            for _, r in ipairs(rows) do
                say(src, ('#%d [%s] %s (%s)'):format(r.id, r.kind, r.summary, r.location ~= '' and r.location or 'n/a'))
            end
        end)
    else
        say(src, HELP)
    end
end, false)

RegisterCommand('fine', function(src, args)
    local target = tonumber(args[1])
    local amount = tonumber(args[2])
    local reason = table.concat(args, ' ', 3)
    if not target or not amount or reason == '' then
        return say(src, 'Usage: /fine <playerId> <amount> <reason>')
    end
    IssueFine(src, target, amount, reason, function(ok, err, res)
        if ok then say(src, ('Issued fine of %s (%s).'):format(money(res.amount), res.paid and 'paid' or 'unpaid'))
        else say(src, 'Fine failed: ' .. tostring(err)) end
    end)
end, false)

RegisterCommand('jail', function(src, args)
    local target = tonumber(args[1])
    local minutes = tonumber(args[2])
    local reason = table.concat(args, ' ', 3)
    if not target or not minutes or reason == '' then
        return say(src, 'Usage: /jail <playerId> <minutes> <reason>')
    end
    JailPlayer(src, target, minutes, reason, function(ok, err)
        if ok then say(src, ('Jailed player #%d for %d minute(s).'):format(target, minutes))
        else say(src, 'Jail failed: ' .. tostring(err)) end
    end)
end, false)

RegisterCommand('unjail', function(src, args)
    local allowed, why = isPoliceOnDuty(src)
    if not allowed then return say(src, 'Denied: ' .. tostring(why or 'police only')) end
    local target = tonumber(args[1])
    if not target then return say(src, 'Usage: /unjail <playerId>') end
    local ok, err = ReleasePlayer(target, 'released by police')
    say(src, ok and ('Released player #%d.'):format(target) or ('Failed: ' .. tostring(err)))
end, false)

-- ---- lifecycle & loops ------------------------------------------------------------------------------------------------
local function loadState(done)
    local pending = 3
    local function step()
        pending = pending - 1
        if pending == 0 and done then done() end
    end
    MySQL.query('SELECT * FROM crime_labs', {}, function(rows, err)
        if err then print('[lisan-crime] load labs: ' .. err) end
        for _, r in ipairs(rows or {}) do
            if LabDefs[r.kind] then
                Labs[r.property_id] = {
                    propertyId = r.property_id,
                    ownerAccount = r.owner_account,
                    kind = r.kind,
                    supplies = tonumber(r.supplies) or 0,
                    ready = tonumber(r.ready) or 0,
                    lastTick = tonumber(r.last_tick) or now(),
                    objectId = tonumber(r.object_id) or 0,
                    promptId = nil,
                }
            end
        end
        step()
    end)
    MySQL.query('SELECT * FROM crime_turf', {}, function(rows, err)
        if err then print('[lisan-crime] load turf: ' .. err) end
        for _, r in ipairs(rows or {}) do
            if TurfState[r.zone_id] then
                local cid = tonumber(r.crew_id) or 0
                TurfState[r.zone_id].ownerCrewId = cid > 0 and cid or nil
                TurfState[r.zone_id].ownerCrewName = cid > 0 and tostring(r.crew_name or '') or nil
                TurfState[r.zone_id].bank = tonumber(r.bank) or 0
                TurfState[r.zone_id].capturedAt = tonumber(r.captured_at) or 0
            end
        end
        step()
    end)
    MySQL.query('SELECT * FROM crime_jail', {}, function(rows, err)
        if err then print('[lisan-crime] load jail: ' .. err) end
        for _, r in ipairs(rows or {}) do
            Jailed[r.account] = {
                account = r.account,
                name = r.name,
                officerAccount = r.officer_account,
                reason = r.reason,
                releaseAt = tonumber(r.release_at) or 0,
                usedPlace = (tonumber(r.used_place) or 0) ~= 0,
                placeId = (r.place_id and r.place_id ~= '') and r.place_id or nil,
            }
        end
        step()
    end)
end

AddEventHandler('onResourceStart', function(name)
    if name ~= RES then return end
    loadData()
    ensureSchema()
    loadState(function()
        registerCrimeItems(function()
            buildTurfPrompts()
            buildDealPrompts()
            refreshBlackMarketPrompt()
            print(('crime ready: %d labs, %d turfs, %d market items'):format(
                (function() local n = 0 for _ in pairs(LabDefs) do n = n + 1 end return n end)(),
                #TurfOrder,
                #BmItemOrder
            ))
        end)
    end)
end)

AddEventHandler('onResourceStop', function(name)
    if name ~= RES then return end
    for _, pid in pairs(TurfPrompts) do removePrompt(pid) end
    for _, pid in pairs(DealPrompts) do removePrompt(pid) end
    for _, lab in pairs(Labs) do
        if lab.promptId then removePrompt(lab.promptId) end
    end
    if activeBmPromptId then removePrompt(activeBmPromptId) end
    TurfPrompts, DealPrompts, activeBmPromptId = {}, {}, nil
end)

AddEventHandler('playerJoining', function()
    local src = source
    SetTimeout(3000, function()
        if not GetPlayerName(src) then return end
        local acc = playerAccount(src)
        local entry = acc and Jailed[acc]
        if entry then
            if now() >= entry.releaseAt then
                ReleasePlayer(src, 'served while offline')
            else
                sendToCell(src, entry)
                local remMin = math.ceil((entry.releaseAt - now()) / 60)
                say(src, ('Returning you to jail: %d minute(s) remaining.'):format(remMin))
            end
        end
        TriggerClientEvent('lisan-crime:turfSync', src, ListTurfs())
    end)
end)

CreateThread(function()
    while true do
        Wait(convarInt('crime_tick_seconds', 5, 1) * 1000)
        TickLabs()
        TickTurf()
        TickJail()
        refreshBlackMarketPrompt()
    end
end)
