local RES = GetCurrentResourceName()

local function playerAccount(id)
    id = tonumber(id) or 0
    if not GetPlayerName(id) then return nil end
    local lic = GetPlayerIdentifierByType(id, 'license')
    if lic then return lic:sub(9) end
    return 'name:' .. GetPlayerName(id)
end

--- Exported for script-runtime tests: on-duty police only.
function ValidateMdtAccess(playerId)
    playerId = tonumber(playerId) or 0
    if not GetPlayerName(playerId) then return false, 'unknown player' end
    local jobs = exports['lisan-jobs']
    local info = jobs:GetJob(playerId)
    if not info or info.name ~= 'police' then return false, 'not police' end
    if not info.onDuty then return false, 'off duty' end
    return true, nil
end
exports('ValidateMdtAccess', ValidateMdtAccess)

local function isPoliceOnDuty(src)
    return ValidateMdtAccess(src)
end

local function notifyPolice(payload)
    local ids = exports['lisan-jobs']:GetPlayersWithJob('police', true)
    for i = 1, #ids do
        TriggerClientEvent('lisan-mdt:notify', ids[i], payload)
    end
end

local function reply(id, payload)
    TriggerClientEvent('lisan-mdt:rpc:reply', source, id, payload)
end

local function ok(id, data)
    reply(id, { ok = true, data = data })
end

local function fail(id, err)
    reply(id, { ok = false, error = tostring(err or 'failed') })
end

local function ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS mdt_notes (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            subject_account TEXT NOT NULL,
            author_account TEXT NOT NULL,
            body TEXT NOT NULL,
            created_at TEXT NOT NULL DEFAULT (datetime('now'))
        );
        CREATE INDEX IF NOT EXISTS mdt_notes_subject ON mdt_notes(subject_account, id DESC);
        CREATE TABLE IF NOT EXISTS mdt_warrants (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            subject_account TEXT NOT NULL,
            author_account TEXT NOT NULL,
            reason TEXT NOT NULL,
            active INTEGER NOT NULL DEFAULT 1,
            created_at TEXT NOT NULL DEFAULT (datetime('now')),
            closed_at TEXT
        );
        CREATE INDEX IF NOT EXISTS mdt_warrants_subject ON mdt_warrants(subject_account, active, id DESC);
        CREATE TABLE IF NOT EXISTS mdt_bolos (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            title TEXT NOT NULL,
            body TEXT NOT NULL,
            author_account TEXT NOT NULL,
            active INTEGER NOT NULL DEFAULT 1,
            created_at TEXT NOT NULL DEFAULT (datetime('now')),
            closed_at TEXT
        );
        CREATE INDEX IF NOT EXISTS mdt_bolos_active ON mdt_bolos(active, id DESC);
        CREATE TABLE IF NOT EXISTS mdt_dispatch (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            code TEXT NOT NULL,
            message TEXT NOT NULL,
            location TEXT,
            created_at TEXT NOT NULL DEFAULT (datetime('now'))
        );
        CREATE INDEX IF NOT EXISTS mdt_dispatch_recent ON mdt_dispatch(id DESC);
    ]], {}, function(_, err)
        if err then print(('[lisan-mdt] schema: %s'):format(err)) end
    end)
end

AddEventHandler('onResourceStart', function(name)
    if name ~= RES then return end
    ensureSchema()
end)

local function resolveSubject(query)
    query = tostring(query or ''):gsub('^%s+', ''):gsub('%s+$', '')
    if query == '' then return nil, 'empty query' end
    local want = query:lower()
    local hits = {}
    for _, sid in ipairs(GetPlayers()) do
        local id = tonumber(sid)
        local name = GetPlayerName(id)
        if name and name:lower():find(want, 1, true) then
            local account = playerAccount(id)
            if account then
                hits[#hits + 1] = { account = account, name = name, playerId = id }
            end
        end
    end
    return hits
end

local function subjectJob(playerId)
    if not playerId then return nil end
    return exports['lisan-jobs']:GetJob(playerId)
end

local function loadSubjectRecord(h, cb)
    MySQL.query(
        'SELECT id, body, author_account, created_at FROM mdt_notes WHERE subject_account = ? ORDER BY id DESC LIMIT 20',
        { h.account },
        function(notes, errNotes)
            if errNotes then return cb(nil, errNotes) end
            MySQL.query(
                'SELECT id, reason, author_account, active, created_at FROM mdt_warrants WHERE subject_account = ? ORDER BY id DESC LIMIT 20',
                { h.account },
                function(warrants, errWarrants)
                    if errWarrants then return cb(nil, errWarrants) end
                    cb({
                        account = h.account,
                        name = h.name,
                        playerId = h.playerId,
                        job = subjectJob(h.playerId),
                        notes = notes or {},
                        warrants = warrants or {},
                    })
                end
            )
        end
    )
end

local function searchPeople(src, args, id)
    local allowed = isPoliceOnDuty(src)
    if not allowed then return fail(id, 'not allowed') end
    local hits = resolveSubject(args.q)
    if type(hits) == 'string' then return fail(id, hits) end
    if #hits == 0 then return ok(id, { results = {} }) end
    local pending = #hits
    local results = {}
    local err
    for i = 1, #hits do
        loadSubjectRecord(hits[i], function(row, e)
            if e then err = e elseif row then results[#results + 1] = row end
            pending = pending - 1
            if pending == 0 then
                if err then fail(id, err) else ok(id, { results = results }) end
            end
        end)
    end
end

local NOTE_MAX = 512
local WARRANT_MAX = 256

local function addNote(src, args, id)
    local allowed, why = isPoliceOnDuty(src)
    if not allowed then return fail(id, why or 'not allowed') end
    local account = tostring(args.account or '')
    local body = tostring(args.body or ''):gsub('^%s+', ''):gsub('%s+$', '')
    if account == '' then return fail(id, 'missing subject') end
    if body == '' then return fail(id, 'empty note') end
    if #body > NOTE_MAX then return fail(id, ('note too long (max %d)'):format(NOTE_MAX)) end
    local author = playerAccount(src)
    if not author then return fail(id, 'unknown officer') end
    MySQL.insert('INSERT INTO mdt_notes (subject_account, author_account, body) VALUES (?, ?, ?)', { account, author, body }, function(_, err)
        if err then fail(id, err) else ok(id, { saved = true }) end
    end)
end

local function addWarrant(src, args, id)
    local allowed, why = isPoliceOnDuty(src)
    if not allowed then return fail(id, why or 'not allowed') end
    local account = tostring(args.account or '')
    local reason = tostring(args.reason or ''):gsub('^%s+', ''):gsub('%s+$', '')
    if account == '' then return fail(id, 'missing subject') end
    if reason == '' then return fail(id, 'reason required') end
    if #reason > WARRANT_MAX then return fail(id, ('reason too long (max %d)'):format(WARRANT_MAX)) end
    local author = playerAccount(src)
    if not author then return fail(id, 'unknown officer') end
    MySQL.insert(
        'INSERT INTO mdt_warrants (subject_account, author_account, reason, active) VALUES (?, ?, ?, 1)',
        { account, author, reason },
        function(rowId, err)
            if err then fail(id, err) else ok(id, { id = rowId }) end
        end
    )
end

local function listBolos(src, id)
    local allowed = isPoliceOnDuty(src)
    if not allowed then return fail(id, 'not allowed') end
    MySQL.query(
        'SELECT id, title, body, author_account, created_at FROM mdt_bolos WHERE active = 1 ORDER BY id DESC LIMIT 30',
        {},
        function(rows, err)
            if err then return fail(id, err) end
            ok(id, { bolos = rows or {} })
        end
    )
end

local function createBolo(src, args, id)
    local allowed = isPoliceOnDuty(src)
    if not allowed then return fail(id, 'not allowed') end
    local title = tostring(args.title or ''):gsub('^%s+', ''):gsub('%s+$', '')
    local body = tostring(args.body or ''):gsub('^%s+', ''):gsub('%s+$', '')
    if title == '' then return fail(id, 'title required') end
    if body == '' then return fail(id, 'body required') end
    local author = playerAccount(src)
    if not author then return fail(id, 'unknown officer') end
    MySQL.insert('INSERT INTO mdt_bolos (title, body, author_account, active) VALUES (?, ?, ?, 1)', { title, body, author }, function(rowId, err)
        if err then return fail(id, err) end
        local officer = GetPlayerName(src)
        notifyPolice({
            kind = 'bolo',
            title = title,
            body = body,
            from = officer,
            id = rowId,
        })
        ok(id, { id = rowId })
    end)
end

local function closeBolo(src, args, id)
    local allowed = isPoliceOnDuty(src)
    if not allowed then return fail(id, 'not allowed') end
    local boloId = tonumber(args.id)
    if not boloId then return fail(id, 'missing id') end
    MySQL.update(
        'UPDATE mdt_bolos SET active = 0, closed_at = datetime(\'now\') WHERE id = ? AND active = 1',
        { boloId },
        function(_, err)
            if err then fail(id, err) else ok(id, { closed = boloId }) end
        end
    )
end

local function listDispatch(src, id)
    local allowed = isPoliceOnDuty(src)
    if not allowed then return fail(id, 'not allowed') end
    MySQL.query('SELECT id, code, message, location, created_at FROM mdt_dispatch ORDER BY id DESC LIMIT 40', {}, function(rows, err)
        if err then return fail(id, err) end
        ok(id, { calls = rows or {} })
    end)
end

function PostDispatch(code, message, location)
    code = tostring(code or '10-31'):sub(1, 32)
    message = tostring(message or ''):gsub('^%s+', ''):gsub('%s+$', '')
    location = location and tostring(location):sub(1, 128) or nil
    if message == '' then return false, 'empty message' end
    MySQL.insert('INSERT INTO mdt_dispatch (code, message, location) VALUES (?, ?, ?)', { code, message, location }, function(rowId, err)
        if err then
            print(('[lisan-mdt] dispatch: %s'):format(err))
            return
        end
        notifyPolice({
            kind = 'dispatch',
            code = code,
            message = message,
            location = location,
            id = rowId,
        })
    end)
    return true
end
exports('PostDispatch', PostDispatch)

--- Whether an account (license key or name:<name>) has an active warrant. cb(active, err). Used by lisan-property for
--- police entry.
function HasActiveWarrant(account, cb)
    cb = cb or function() end
    account = tostring(account or '')
    if account == '' then return cb(false, 'missing account') end
    MySQL.scalar('SELECT COUNT(*) FROM mdt_warrants WHERE subject_account = ? AND active = 1', { account }, function(n, err)
        if err then return cb(false, err) end
        cb((tonumber(n) or 0) > 0, nil)
    end)
end
exports('HasActiveWarrant', HasActiveWarrant)

RegisterNetEvent('lisan-mdt:toggle', function()
    local src = source
    local allowed = isPoliceOnDuty(src)
    TriggerClientEvent('lisan-mdt:setOpen', src, allowed and true or false)
end)

RegisterNetEvent('lisan-mdt:rpc', function(reqId, method, args)
    local src = source
    if type(reqId) ~= 'string' or reqId == '' then return end
    method = tostring(method or '')
    args = type(args) == 'table' and args or {}

    if method == 'people.search' then
        searchPeople(src, args, reqId)
    elseif method == 'people.note' then
        addNote(src, args, reqId)
    elseif method == 'people.warrant' then
        addWarrant(src, args, reqId)
    elseif method == 'bolo.list' then
        listBolos(src, reqId)
    elseif method == 'bolo.create' then
        createBolo(src, args, reqId)
    elseif method == 'bolo.close' then
        closeBolo(src, args, reqId)
    elseif method == 'dispatch.list' then
        listDispatch(src, reqId)
    elseif method:sub(1, 9) == 'vehicles.' then
        -- Plate checks and impound: lisan-garages answers (docs/GARAGES.md).
        if GetResourceState('lisan-garages') ~= 'started' then return fail(reqId, 'vehicles are not available on this server') end
        exports['lisan-garages']:PoliceCall(src, method, args, function(data, err)
            TriggerClientEvent('lisan-mdt:rpc:reply', src, reqId, err and { ok = false, error = tostring(err) } or { ok = true, data = data or {} })
        end)
    else
        fail(reqId, 'unknown method')
    end
end)

AddEventHandler('lisan:heist:robberyStarted', function(store, x, y, z, suspectId, suspectName)
    local loc = ('%.0f, %.0f'):format(tonumber(x) or 0, tonumber(y) or 0)
    local msg = ('Store robbery at %s — suspect %s (#%s)'):format(tostring(store), tostring(suspectName), tostring(suspectId))
    PostDispatch('10-90', msg, loc)
end)