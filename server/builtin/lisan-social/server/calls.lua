-- Calls: phone to phone over vimp's voice. A call that is answered is a private voice link (SetPlayerVoiceCall): the
-- two hear each other at any distance and across routing buckets, with outgoing audio confined to the call. Ring, accept or decline, hang up; every call ends up in the history.
local S = Social

local function ringSeconds() return S.int('social_call_ring_seconds', 30, 5, 300) end

local Calls = {}     -- call id -> { id, a, b, aAcc, bAcc, aName, bName, state = 'ringing'|'active', at, answered, row }
local ByPlayer = {}  -- server id -> call id
local nextCall = 0   -- voice call number (u32), per run
local nextRow = 0    -- social_calls.id

S.schema[#S.schema + 1] = [[
    CREATE TABLE IF NOT EXISTS social_calls (
        id INTEGER PRIMARY KEY,
        caller TEXT NOT NULL, caller_name TEXT NOT NULL,
        callee TEXT NOT NULL, callee_name TEXT NOT NULL,
        started_at INTEGER NOT NULL, answered_at INTEGER, ended_at INTEGER,
        status TEXT NOT NULL
    );
    CREATE INDEX IF NOT EXISTS social_calls_caller ON social_calls(caller, id DESC);
    CREATE INDEX IF NOT EXISTS social_calls_callee ON social_calls(callee, id DESC);
]]

S.loaders[#S.loaders + 1] = function(done)
    S.query('SELECT COALESCE(MAX(id), 0) AS n FROM social_calls', {}, function(rows)
        nextRow = tonumber(rows[1] and rows[1].n) or 0
        -- A call still open when the server stopped did not end well.
        S.exec("UPDATE social_calls SET status = 'dropped', ended_at = started_at WHERE status IN ('ringing', 'active')")
        done()
    end)
end

local function log(c, status)
    S.exec('UPDATE social_calls SET status = ?, answered_at = NULLIF(?, 0), ended_at = ? WHERE id = ?',
        { status, c.answered or 0, S.now(), c.row })
end

local function voice(c, on)
    SetPlayerVoiceCall(c.a, on and c.id or 0)
    SetPlayerVoiceCall(c.b, on and c.id or 0)
    -- The client plays the other end flat, as a phone (client/main.lua).
    TriggerClientEvent('lisan-social:call', c.a, on and c.b or 0, c.bName)
    TriggerClientEvent('lisan-social:call', c.b, on and c.a or 0, c.aName)
end

local function note(c, state, extra)
    local base = { kind = 'call', state = state, call = c.id }
    for _, who in ipairs({ { c.a, c.bName, 'out' }, { c.b, c.aName, 'in' } }) do
        local n = { kind = base.kind, state = state, call = c.id, with = who[2], direction = who[3] }
        for k, v in pairs(extra or {}) do n[k] = v end
        S.notify(who[1], n)
    end
end

--- Ends a call: `status` is what the history says (ended, declined, missed, cancelled, dropped).
local function finish(c, status)
    if not Calls[c.id] then return end
    Calls[c.id] = nil
    if ByPlayer[c.a] == c.id then ByPlayer[c.a] = nil end
    if ByPlayer[c.b] == c.id then ByPlayer[c.b] = nil end
    if c.state == 'active' then voice(c, false) end
    log(c, status)
    note(c, 'ended', { status = status, seconds = c.answered and (S.now() - c.answered) or 0 })
    if status == 'missed' or status == 'cancelled' then
        S.say(c.b, ('Missed call from %s.'):format(c.aName))
    end
    TriggerEvent('socialCallEnded', c.id, c.aAcc, c.bAcc, status)
end

--- Rings `target` from `src`. Returns the call id, or nil and why.
function Dial(src, target)
    local aAcc = S.account(src)
    if not aAcc then return nil, 'unknown player' end
    if ByPlayer[src] then return nil, 'you are already on a call' end
    local b = tonumber(target)
    if not b or not GetPlayerName(b) then return nil, 'not reachable' end
    local bAcc = S.account(b)
    if b == src or bAcc == aAcc then return nil, 'you cannot call yourself' end
    nextRow = nextRow + 1
    local row = nextRow
    local aName, bName = S.name(src), S.name(b)
    if ByPlayer[b] then
        S.exec('INSERT INTO social_calls (id, caller, caller_name, callee, callee_name, started_at, ended_at, status) VALUES (?, ?, ?, ?, ?, ?, ?, ?)',
            { row, aAcc, aName, bAcc, bName, S.now(), S.now(), 'busy' })
        S.say(b, ('%s tried to call you while you were on the line.'):format(aName))
        return nil, 'line busy'
    end
    nextCall = nextCall % 0x7FFFFFFF + 1
    local c = { id = nextCall, a = src, b = b, aAcc = aAcc, bAcc = bAcc, aName = aName, bName = bName,
                state = 'ringing', at = S.now(), row = row }
    Calls[c.id], ByPlayer[src], ByPlayer[b] = c, c.id, c.id
    S.exec('INSERT INTO social_calls (id, caller, caller_name, callee, callee_name, started_at, status) VALUES (?, ?, ?, ?, ?, ?, ?)',
        { row, aAcc, aName, bAcc, bName, c.at, 'ringing' })
    note(c, 'ringing')
    S.say(b, aName .. ' is calling. Open Calls, /answer or /decline.')
    return c.id
end
exports('Dial', Dial)

function AnswerCall(src)
    local c = Calls[ByPlayer[src] or 0]
    if not c then return false, 'no call' end
    if c.b ~= src then return false, 'you placed this call' end
    if c.state ~= 'ringing' then return false, 'already answered' end
    c.state, c.answered = 'active', S.now()
    S.exec("UPDATE social_calls SET status = 'active', answered_at = ? WHERE id = ?", { c.answered, c.row })
    voice(c, true)
    note(c, 'active')
    return true
end
exports('AnswerCall', AnswerCall)

function DeclineCall(src)
    local c = Calls[ByPlayer[src] or 0]
    if not c or c.state ~= 'ringing' or c.b ~= src then return false, 'no call ringing' end
    finish(c, 'declined')
    return true
end
exports('DeclineCall', DeclineCall)

--- Hangs up (or cancels a call still ringing).
function HangUp(src)
    local c = Calls[ByPlayer[src] or 0]
    if not c then return false, 'no call' end
    if c.state == 'ringing' then
        finish(c, c.a == src and 'cancelled' or 'declined')
    else
        finish(c, 'ended')
    end
    return true
end
exports('HangUp', HangUp)

--- The call a player is on: { id, with, state, seconds, direction } or nil.
function GetCall(src)
    local c = Calls[ByPlayer[tonumber(src) or 0] or 0]
    if not c then return nil end
    local out = src == c.a
    return { id = c.id, with = out and c.bName or c.aName, withId = out and c.b or c.a, state = c.state,
             direction = out and 'out' or 'in', seconds = c.answered and (S.now() - c.answered) or 0 }
end
exports('GetCall', GetCall)

S.tickers[#S.tickers + 1] = function(now)
    for _, c in pairs(Calls) do
        if c.state == 'ringing' and now - c.at >= ringSeconds() then finish(c, 'missed') end
    end
end

AddEventHandler('playerDropped', function()
    local src = tonumber(source)
    local c = Calls[ByPlayer[src] or 0]
    if c then finish(c, c.state == 'active' and 'dropped' or (c.a == src and 'cancelled' or 'missed')) end
end)

AddEventHandler('onResourceStop',function(name)
    if name == S.RES then
        for _,c in pairs(Calls) do finish(c,'dropped') end
    end
end)

-- ---- phone ------------------------------------------------------------------------------------------------------------
S.method('calls.dial', function(src, args, cb)
    local target = args.to and S.resolve(args.to) or S.byAccount(args.peer)
    local id, err = Dial(src, target)
    if not id then return cb(nil, err) end
    cb({ call = GetCall(src) })
end)
S.method('calls.answer', function(src, _, cb)
    local ok, err = AnswerCall(src)
    if not ok then return cb(nil, err) end
    cb({ call = GetCall(src) })
end)
S.method('calls.decline', function(src, _, cb)
    local ok, err = DeclineCall(src)
    if ok then cb({}) else cb(nil, err) end
end)
S.method('calls.hangup', function(src, _, cb)
    local ok, err = HangUp(src)
    if ok then cb({}) else cb(nil, err) end
end)
S.method('calls.current', function(src, _, cb) cb({ call = GetCall(src) }) end)
S.method('calls.history', function(src, _, cb)
    local acc = S.account(src)
    S.query([[SELECT id, caller, caller_name, callee, callee_name, started_at, answered_at, ended_at, status
              FROM social_calls WHERE caller = ? OR callee = ? ORDER BY id DESC LIMIT 30]], { acc, acc }, function(rows)
        local out = {}
        for _, r in ipairs(rows) do
            local outgoing = r.caller == acc
            local peer = outgoing and r.callee or r.caller
            out[#out + 1] = {
                id = r.id, direction = outgoing and 'out' or 'in', peer = peer,
                name = outgoing and r.callee_name or r.caller_name, online = S.byAccount(peer) ~= nil,
                status = r.status, at = r.started_at,
                seconds = (r.answered_at and r.ended_at) and math.max(0, r.ended_at - r.answered_at) or 0,
            }
        end
        cb({ calls = out, current = GetCall(src) })
    end)
end)

-- ---- chat -------------------------------------------------------------------------------------------------------------
RegisterCommand('call', function(src, args)
    if src == 0 then return end
    local id, err = Dial(src, S.resolve(table.concat(args, ' ')))
    S.say(src, id and 'Ringing…' or ('Call failed: ' .. tostring(err)))
end, false)
RegisterCommand('answer', function(src)
    if src == 0 then return end
    local ok, err = AnswerCall(src)
    if not ok then S.say(src, tostring(err)) end
end, false)
RegisterCommand('decline', function(src)
    if src == 0 then return end
    local ok, err = DeclineCall(src)
    if not ok then S.say(src, tostring(err)) end
end, false)
RegisterCommand('hangup', function(src)
    if src == 0 then return end
    local ok, err = HangUp(src)
    if not ok then S.say(src, tostring(err)) end
end, false)
