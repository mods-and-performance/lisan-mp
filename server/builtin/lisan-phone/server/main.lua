local RES = GetCurrentResourceName()

local function playerAccount(id)
    id = tonumber(id) or 0
    if not GetPlayerName(id) then return nil end
    local lic = GetPlayerIdentifierByType(id, 'license')
    if lic then return lic:sub(9) end
    return 'name:' .. GetPlayerName(id)
end

local bots = GetConvar('phone_demo', '0') == '1' and {
    ['demo:rosa'] = { name = 'Rosa', text = 'Welcome! Check Events for the meetup.' },
    ['demo:leo'] = { name = 'Leo', text = 'Open Camera to attach a map photo to your next message.' },
} or {}
local removedBots = {}

local function accountName(key)
    if bots[key] then return bots[key].name end
    if key:sub(1, 5) == 'name:' then return key:sub(6) end
    for _, sid in ipairs(GetPlayers()) do
        local id = tonumber(sid)
        if playerAccount(id) == key then return GetPlayerName(id) end
    end
    return key:sub(1, 8) .. '…'
end

local function resolveOnlineId(target)
    if type(target) ~= 'string' and type(target) ~= 'number' then return nil end
    local id = tonumber(target)
    if id and GetPlayerName(id) then return id end
    local want = tostring(target):lower()
    local partial
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        local n = GetPlayerName(pid)
        if n then
            local low = n:lower()
            if low == want then return pid end
            if want ~= '' and low:find(want, 1, true) then
                -- Money must not go to whoever happens to match: a partial name counts only when it is unique.
                if partial then partial = false elseif partial == nil then partial = pid end
            end
        end
    end
    return partial or nil
end

--- Exported for runtime tests in script.rs.
function ResolveOnlineId(target)
    return resolveOnlineId(target)
end
exports('ResolveOnlineId', ResolveOnlineId)

local function onlinePlayerEntries(excludeSrc)
    local out = {}
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        if pid and pid ~= excludeSrc then
            local n = GetPlayerName(pid)
            local peer = playerAccount(pid)
            if n and peer then
                out[#out + 1] = { id = pid, name = n, peer = peer }
            end
        end
    end
    table.sort(out, function(a, b) return a.name:lower() < b.name:lower() end)
    return out
end

local function findOnlineByPeer(peer)
    if type(peer) ~= 'string' or peer == '' then return nil end
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        if playerAccount(pid) == peer then return pid end
    end
    return nil
end

local function maxTransfer()
    local n = tonumber(GetConvar('phone_max_transfer', '100000'))
    if not n or n < 1 then return 100000 end
    return math.floor(n)
end

local function parseTransferAmount(raw)
    local amount = math.floor(tonumber(raw) or 0)
    if amount < 1 then return nil, 'amount must be at least 1' end
    local cap = maxTransfer()
    if amount > cap then return nil, ('amount exceeds limit (%d)'):format(cap) end
    return amount
end

--- Exported for runtime tests in script.rs.
function ValidatePhoneTransfer(src, targetRaw, amountRaw)
    src = tonumber(src) or 0
    if not GetPlayerName(src) then return false, 'unknown sender' end
    local amount, err = parseTransferAmount(amountRaw)
    if not amount then return false, err end
    local targetId = resolveOnlineId(targetRaw)
    if not targetId then return false, 'recipient not online' end
    if targetId == src then return false, 'cannot transfer to yourself' end
    return true, nil, amount, targetId
end
exports('ValidatePhoneTransfer', ValidatePhoneTransfer)

local function reply(id, payload)
    TriggerClientEvent('lisan-phone:rpc:reply', id.player, id.token, payload)
end

local function ok(id, data)
    reply(id, { ok = true, data = data })
end

local function fail(id, err)
    reply(id, { ok = false, error = tostring(err or 'failed') })
end

local function ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS phone_messages (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            sender TEXT NOT NULL,
            recipient TEXT NOT NULL,
            body TEXT NOT NULL,
            created_at TEXT NOT NULL DEFAULT (datetime('now')),
            read_at TEXT
        );
        CREATE INDEX IF NOT EXISTS phone_messages_inbox ON phone_messages(recipient, id DESC);
        CREATE TABLE IF NOT EXISTS phone_contacts (
            owner TEXT NOT NULL,
            peer TEXT NOT NULL,
            label TEXT NOT NULL,
            PRIMARY KEY(owner, peer)
        );
    ]], {}, function(_, err)
        if err then print(('[lisan-phone] schema: %s'):format(err)) end
    end)
end

AddEventHandler('onResourceStart', function(name)
    if name ~= RES then return end
    ensureSchema()
end)

local function bankKey(account)
    return 'bank:' .. account
end

local function fetchBalances(src, cb)
    local names = { 'cash', 'bank', 'dirty' }
    local pending, wallets, err = #names, {}
    for _, wallet in ipairs(names) do
        GetMoney(src, wallet, function(balance, e)
            if e then err = e else wallets[wallet] = balance end
            pending = pending - 1
            if pending == 0 then cb(wallets, err) end
        end)
    end
end

local function transferBank(src, targetRaw, amountRaw, id)
    local okTransfer, err, amount, targetId = ValidatePhoneTransfer(src, targetRaw, amountRaw)
    if not okTransfer then
        fail(id, err)
        return
    end
    local req = ('phone:%s:%d:%d:%d:%d'):format(playerAccount(src) or src, src, targetId, amount, math.random(1, 2147483646))
    TransferMoney(src, targetId, 'bank', amount, req, function(balance, e, duplicate)
        if e then
            fail(id, e)
            return
        end
        ok(id, { balance = balance, duplicate = duplicate and true or false })
    end)
end

local function bankHistory(src, id)
    local account = playerAccount(src)
    if not account then return fail(id, 'unknown player') end
    local key = bankKey(account)
    MySQL.query(
        'SELECT seq, amount, reason, request_id FROM ledger WHERE player = ? ORDER BY seq DESC LIMIT 50',
        { key },
        function(rows, err)
            if err then return fail(id, err) end
            local out = {}
            for i = 1, #(rows or {}) do
                local r = rows[i]
                out[i] = {
                    seq = r.seq,
                    amount = r.amount,
                    reason = r.reason,
                    requestId = r.request_id,
                }
            end
            ok(id, { entries = out })
        end
    )
end

local MESSAGE_MAX = 512

local function resolveMessageTarget(src, args)
    local account = playerAccount(src)
    if not account then return nil, nil, 'unknown player' end
    local peer = tostring(args.peer or '')
    local targetId = resolveOnlineId(args.to)
    if peer == '' and targetId then peer = playerAccount(targetId) or '' end
    if peer ~= '' then targetId = findOnlineByPeer(peer) end
    if peer == '' or (not targetId and not bots[peer]) then return nil, nil, 'recipient not online' end
    if peer == account then return nil, nil, 'cannot message yourself' end
    local body = tostring(args.body or ''):gsub('^%s+', ''):gsub('%s+$', '')
    if body == '' then return nil, nil, 'empty message' end
    if #body > MESSAGE_MAX then return nil, nil, ('message too long (max %d)'):format(MESSAGE_MAX) end
    return account, { peer = peer, targetId = targetId, body = body }, nil
end

local function deliverMessage(src, args, onDone)
    local account, target, err = resolveMessageTarget(src, args)
    if not account then
        if onDone then onDone(false, err) end
        return
    end
    MySQL.insert(
        'INSERT INTO phone_messages (sender, recipient, body) VALUES (?, ?, ?)',
        { account, target.peer, target.body },
        function(rowId, insErr)
            if insErr then
                if onDone then onDone(false, insErr) end
                return
            end
            local bot = bots[target.peer]
            if bot then
                return MySQL.insert('INSERT INTO phone_messages (sender, recipient, body) VALUES (?, ?, ?)',
                    { target.peer, account, bot.text }, function()
                        if onDone then onDone(true, nil, rowId) end
                    end)
            end
            local fromName = GetPlayerName(src)
            TriggerClientEvent('lisan-phone:notify', target.targetId, {
                kind = 'message',
                from = fromName,
                fromAccount = account,
                preview = target.body:sub(1, 80),
                messageId = rowId,
            })
            if onDone then onDone(true, nil, rowId) end
        end
    )
end

--- Exported for runtime tests in script.rs.
function PhoneDeliverMessage(src, args, cb)
    deliverMessage(src, args or {}, cb)
end
exports('PhoneDeliverMessage', PhoneDeliverMessage)

local function sendMessage(src, args, id)
    deliverMessage(src, args, function(done, err, rowId)
        if not done then return fail(id, err) end
        ok(id, { id = rowId })
    end)
end

local function listOnlinePlayers(src, id)
    if not playerAccount(src) then return fail(id, 'unknown player') end
    ok(id, { players = onlinePlayerEntries(src) })
end

local function listThreads(src, id)
    local account = playerAccount(src)
    if not account then return fail(id, 'unknown player') end
    MySQL.query(
        [[
        SELECT peer, MAX(last_id) AS last_id FROM (
            SELECT recipient AS peer, MAX(id) AS last_id FROM phone_messages WHERE sender = ?
            GROUP BY recipient
            UNION ALL
            SELECT sender AS peer, MAX(id) AS last_id FROM phone_messages WHERE recipient = ?
            GROUP BY sender
        ) GROUP BY peer ORDER BY last_id DESC LIMIT 40
        ]],
        { account, account },
        function(peers, err)
            if err then return fail(id, err) end
            local list = {}
            for i = 1, #(peers or {}) do
                local peer = peers[i].peer
                list[i] = { peer = peer, name = accountName(peer) }
            end
            ok(id, { threads = list })
        end
    )
end

local function loadThread(src, args, id)
    local account = playerAccount(src)
    if not account then return fail(id, 'unknown player') end
    local peer = tostring(args.peer or '')
    if peer == '' then return fail(id, 'missing peer') end
    MySQL.query(
        [[SELECT id, sender, recipient, body, created_at, read_at FROM phone_messages
          WHERE (sender = ? AND recipient = ?) OR (sender = ? AND recipient = ?)
          ORDER BY id DESC LIMIT 80]],
        { account, peer, peer, account },
        function(rows, err)
            if err then return fail(id, err) end
            MySQL.update(
                'UPDATE phone_messages SET read_at = datetime(\'now\') WHERE recipient = ? AND sender = ? AND read_at IS NULL',
                { account, peer },
                function() end
            )
            local msgs = {}
            for i = #(rows or {}), 1, -1 do
                local r = rows[i]
                msgs[#msgs + 1] = {
                    id = r.id,
                    mine = r.sender == account,
                    body = r.body,
                    at = r.created_at,
                }
            end
            ok(id, { peer = peer, name = accountName(peer), messages = msgs })
        end
    )
end

local function listContacts(src, id)
    local account = playerAccount(src)
    if not account then return fail(id, 'unknown player') end
    MySQL.query(
        'SELECT peer, label FROM phone_contacts WHERE owner = ? ORDER BY label',
        { account },
        function(rows, err)
            if err then return fail(id, err) end
            local out = {}
            for i = 1, #(rows or {}) do
                local r = rows[i]
                out[i] = { peer = r.peer, label = r.label, name = accountName(r.peer) }
            end
            for peer, bot in pairs(bots) do
                if not (removedBots[account] or {})[peer] then
                    out[#out+1] = { peer = peer, label = bot.name, name = 'Demo guide' }
                end
            end
            ok(id, { contacts = out })
        end
    )
end

local function addContact(src, args, id)
    local account = playerAccount(src)
    if not account then return fail(id, 'unknown player') end
    local label = tostring(args.label or ''):gsub('^%s+', ''):gsub('%s+$', '')
    if label == '' then return fail(id, 'label required') end
    if #label > 64 then return fail(id, 'label too long') end
    local peer = tostring(args.peer or '')
    local targetId
    if peer ~= '' then
        targetId = findOnlineByPeer(peer)
    else
        targetId = resolveOnlineId(args.to)
        if targetId then peer = playerAccount(targetId) or '' end
    end
    if not targetId or peer == '' then return fail(id, 'player not online') end
    MySQL.insert(
        'INSERT INTO phone_contacts (owner, peer, label) VALUES (?, ?, ?) ON CONFLICT(owner, peer) DO UPDATE SET label = excluded.label',
        { account, peer, label },
        function(_, err)
            if err then return fail(id, err) end
            ok(id, { peer = peer, label = label, name = GetPlayerName(targetId) })
        end
    )
end

local function removeContact(src, args, id)
    local account = playerAccount(src)
    if not account then return fail(id, 'unknown player') end
    local peer = tostring(args.peer or '')
    if peer == '' then return fail(id, 'missing peer') end
    if bots[peer] then
        removedBots[account] = removedBots[account] or {}
        removedBots[account][peer] = true
        return ok(id, { removed = peer })
    end
    MySQL.update('DELETE FROM phone_contacts WHERE owner = ? AND peer = ?', { account, peer }, function(_, err)
        if err then return fail(id, err) end
        ok(id, { removed = peer })
    end)
end

RegisterNetEvent('lisan-phone:rpc', function(reqId, method, args)
    local src = source
    if type(reqId) ~= 'string' or reqId == '' then return end
    method = tostring(method or '')
    args = type(args) == 'table' and args or {}

    -- Async callbacks run after the event's global source has been restored.
    local request = { player = src, token = reqId }
    if method == 'bank.balances' then
        fetchBalances(src, function(wallets, err)
            if err then fail(request, err) else ok(request, { wallets = wallets }) end
        end)
    elseif method == 'bank.transfer' then
        transferBank(src, args.to, args.amount, request)
    elseif method == 'bank.history' then
        bankHistory(src, request)
    elseif method == 'messages.threads' then
        listThreads(src, request)
    elseif method == 'messages.thread' then
        loadThread(src, args, request)
    elseif method == 'messages.send' then
        sendMessage(src, args, request)
    elseif method == 'contacts.list' then
        listContacts(src, request)
    elseif method == 'contacts.add' then
        addContact(src, args, request)
    elseif method == 'contacts.remove' then
        removeContact(src, args, request)
    elseif method == 'players.online' then
        listOnlinePlayers(src, request)
    elseif method == 'services' then
        if GetResourceState('lisan-workjobs') ~= 'started' then
            return fail(request, 'Dispatch unavailable')
        end
        ok(request, exports['lisan-workjobs']:Services(src, args.action, args.id))
    elseif ({calls=true,feed=true,gallery=true,market=true,events=true,races=true})[method:match('^(%w+)%.')] then
        if GetResourceState('lisan-social') ~= 'started' then return fail(request, 'Social unavailable') end
        exports['lisan-social']:PhoneCall(src, method, args, function(data, err)
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, err and {ok=false,error=err} or {ok=true,data=data or {}})
        end)
    elseif method:sub(1, 7) == 'garage.' then
        -- The Garage app: lisan-garages answers (docs/GARAGES.md).
        if GetResourceState('lisan-garages') ~= 'started' then
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, { ok = false, error = 'garages are not available on this server' })
            return
        end
        exports['lisan-garages']:PhoneCall(src, method, args, function(data, err)
            local payload = err and { ok = false, error = tostring(err) } or { ok = true, data = data or {} }
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, payload)
        end)
    elseif method:sub(1, 6) == 'homes.' then
        -- The Homes app: lisan-property answers (docs/PROPERTY.md).
        if GetResourceState('lisan-property') ~= 'started' then
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, { ok = false, error = 'homes are not available on this server' })
            return
        end
        exports['lisan-property']:PhoneCall(src, method, args, function(data, err)
            local payload = err and { ok = false, error = tostring(err) } or { ok = true, data = data or {} }
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, payload)
        end)
    elseif method:sub(1, 9) == 'business.' then
        -- The Business app: lisan-business answers (docs/BUSINESS.md).
        if GetResourceState('lisan-business') ~= 'started' then
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, { ok = false, error = 'businesses are not available on this server' })
            return
        end
        exports['lisan-business']:PhoneCall(src, method, args, function(data, err)
            local payload = err and { ok = false, error = tostring(err) } or { ok = true, data = data or {} }
            TriggerClientEvent('lisan-phone:rpc:reply', src, reqId, payload)
        end)
    else
        fail(request, 'unknown method')
    end
end)