-- lisan-social: calls, the Bayline feed, camera and gallery, the marketplace, events and races (docs/SOCIAL.md).
-- Shared helpers. Every server file of this resource adds to the global table `Social` (one Lua state per resource).
--
-- Memory decides at once and the database follows (as lisan-property does): ids are handed out here, rows are
-- written behind. Money only moves through the economy natives with stable request ids.

Social = Social or {}
local S = Social

S.RES = GetCurrentResourceName()

-- ---- settings ---------------------------------------------------------------------------------------------------------
function S.int(name, def, min, max)
    local n = math.floor(tonumber(GetConvar(name, tostring(def))) or def)
    if min and n < min then return def end
    if max and n > max then return max end
    return n
end

-- ---- clock ------------------------------------------------------------------------------------------------------------
local clockOverride, msOverride
function S.now() return clockOverride or os.time() end
function S.ms() return msOverride or GetGameTimer() end
--- Tests only: pin the clock (seconds since 1970) and the race timer (milliseconds); nil follows the real ones.
function SetSocialClock(t, ms)
    clockOverride = tonumber(t)
    msOverride = tonumber(ms)
end

-- ---- players ----------------------------------------------------------------------------------------------------------
function S.account(src)
    src = tonumber(src) or 0
    if not GetPlayerName(src) then return nil end
    return GetPlayerAccount(src)
end

function S.name(src) return GetPlayerName(tonumber(src) or 0) end

function S.online()
    local out = {}
    for _, sid in ipairs(GetPlayers()) do out[#out + 1] = tonumber(sid) end
    return out
end

--- The online player with this account key, or nil.
function S.byAccount(account)
    if type(account) ~= 'string' or account == '' then return nil end
    for _, pid in ipairs(S.online()) do
        if S.account(pid) == account then return pid end
    end
    return nil
end

--- An online player from a server id or a unique (partial) name, as the phone's bank transfer does.
function S.resolve(target)
    if type(target) ~= 'string' and type(target) ~= 'number' then return nil end
    local id = tonumber(target)
    if id and GetPlayerName(id) then return id end
    local want = tostring(target):lower()
    if want == '' then return nil end
    local partial
    for _, pid in ipairs(S.online()) do
        local low = (GetPlayerName(pid) or ''):lower()
        if low == want then return pid end
        if low:find(want, 1, true) then
            if partial then partial = false elseif partial == nil then partial = pid end
        end
    end
    return partial or nil
end

function S.pos(src)
    local p = GetEntityCoords(GetPlayerPed(src))
    return { x = p.x + 0.0, y = p.y + 0.0, z = p.z + 0.0 }
end

function S.bucket(src) return GetPlayerRoutingBucket(src) or 0 end

function S.dist(a, b)
    local dx, dy, dz = a.x - b.x, a.y - b.y, (a.z or 0) - (b.z or 0)
    return math.sqrt(dx * dx + dy * dy + dz * dz)
end

--- Both online, in the same routing bucket, and within `metres` of each other (server positions).
function S.near(a, b, metres)
    if not GetPlayerName(a) or not GetPlayerName(b) then return false end
    if not DoesEntityExist(a) or not DoesEntityExist(b) then return false end
    if S.bucket(a) ~= S.bucket(b) then return false end
    return S.dist(S.pos(a), S.pos(b)) <= metres
end

function S.isModerator(src)
    return IsPlayerAceAllowed ~= nil and IsPlayerAceAllowed(src, 'social.moderate') == true
end

function S.started(res) return GetResourceState(res) == 'started' end

-- ---- text -------------------------------------------------------------------------------------------------------------
--- Trimmed text without control characters, or nil and why.
function S.text(raw, max, what)
    local s = tostring(raw or ''):gsub('[%c]', ' '):gsub('^%s+', ''):gsub('%s+$', '')
    if s == '' then return nil, (what or 'text') .. ' is empty' end
    if #s > max then return nil, ('%s too long (max %d)'):format(what or 'text', max) end
    return s
end

function S.money(n)
    local s = tostring(math.floor(tonumber(n) or 0))
    local out = s:reverse():gsub('(%d%d%d)', '%1,'):reverse()
    return '$' .. out:gsub('^,', ''):gsub('^%-,', '-')
end

-- ---- telling players --------------------------------------------------------------------------------------------------
function S.say(src, msg)
    if not src or not GetPlayerName(src) then return end
    TriggerClientEvent('chat:addMessage', src, { args = { 'Phone', msg } })
end

--- A phone notification (lisan-phone shows it as a toast; social.js handles kinds it knows).
function S.notify(src, note)
    if not src or not GetPlayerName(src) then return end
    TriggerClientEvent('lisan-phone:notify', src, note)
end

function S.notifyAccount(account, note, chat)
    local pid = S.byAccount(account)
    if not pid then return end
    S.notify(pid, note)
    if chat then S.say(pid, chat) end
end

-- ---- database ---------------------------------------------------------------------------------------------------------
S.ready = false
S.loaders = {}   -- functions(done) run once the schema exists
S.schema = {}    -- SQL statements, one per table

function S.exec(sql, params)
    MySQL.update(sql, params or {}, function(_, err)
        if err then print(('[lisan-social] %s: %s'):format(sql:sub(1, 40), err)) end
    end)
end

function S.query(sql, params, cb)
    MySQL.query(sql, params or {}, function(rows, err)
        if err then print(('[lisan-social] %s: %s'):format(sql:sub(1, 40), err)) end
        cb(rows or {})
    end)
end

-- Request ids for money moves: unique per resource and run, stable for one logical write.
local reqSeq, boot = 0, math.random(1,2147483646)
function S.req(tag)
    reqSeq = reqSeq + 1
    return ('social:%s:%d:%d:%d'):format(tag, S.now(), boot, reqSeq)
end

-- ---- phone RPC --------------------------------------------------------------------------------------------------------
S.methods = {} -- 'feed.post' -> function(src, args, cb)

function S.method(name, fn) S.methods[name] = fn end

--- lisan-phone forwards `calls.*`, `feed.*`, `gallery.*`, `camera.*`, `market.*`, `events.*`, `races.*` here.
--- `cb(data)` on success, `cb(nil, err)` on failure.
function PhoneCall(src, method, args, cb)
    cb = cb or function() end
    args = type(args) == 'table' and args or {}
    if not S.account(src) then return cb(nil, 'unknown player') end
    if not S.ready then return cb(nil, 'starting, try again') end
    local fn = S.methods[tostring(method or '')]
    if not fn then return cb(nil, 'unknown method') end
    local ok, err = pcall(fn, tonumber(src), args, cb)
    if not ok then
        print(('[lisan-social] %s: %s'):format(method, err))
        cb(nil, 'failed')
    end
end
exports('PhoneCall', PhoneCall)

-- ---- ticks ------------------------------------------------------------------------------------------------------------
S.tickers = {} -- functions(now) run once a second

--- One pass of every timer (ring timeouts, reminders, race checkpoints, listing expiry). Tests call it directly.
function RunSocialTick()
    if not S.ready then return end
    for _, fn in ipairs(S.tickers) do
        local ok, err = pcall(fn, S.now())
        if not ok then print('[lisan-social] tick: ' .. tostring(err)) end
    end
end
