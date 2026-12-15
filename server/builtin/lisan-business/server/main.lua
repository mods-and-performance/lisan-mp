-- lisan-business: businesses on top of lisan-property (docs/BUSINESS.md).
-- A business is a property of kind `business` (bought, rented, mortgaged, entered and locked in lisan-property);
-- businesses.json adds what makes it a business: income, a till, upgrades, laundering, staff and stock.
-- Money lives in the economy under the account `business:<id>`: its cash wallet is the till, its dirty wallet the money
-- waiting to be laundered. Every dollar in or out is a ledger row with a stable request id, online owner or not.

local RES = GetCurrentResourceName()
local PROP = 'lisan-property'
local JOBS = 'lisan-jobs'

-- ---- settings ---------------------------------------------------------------------------------------------------------
local function convarInt(name, def, min)
    local n = math.floor(tonumber(GetConvar(name, tostring(def))) or def)
    if min and n < min then return def end
    return n
end

local function daySeconds() return convarInt('business_day_minutes', 48, 1) * 60 end -- one in-game day
local function tillDays() return convarInt('business_till_days', 2, 1) end
local function safeDays() return convarInt('business_safe_days', 4, 1) end
local function closedBp() return math.min(10000, convarInt('business_closed_income_bp', 5000, 0)) end
local function emptyBp() return math.min(10000, convarInt('business_empty_income_bp', 2500, 0)) end
local function payMinutes() return convarInt('business_pay_minutes', 15, 1) end
local function restockAuto() return convarInt('business_restock_auto_seconds', 600, 0) end
local function launderDays() return convarInt('business_launder_max_days', 5, 1) end
local function maxWage() return convarInt('business_max_wage', 5000, 1) end

local UPGRADES = {
    { name = 'income1', label = '+25% income' },
    { name = 'income2', label = '+25% more income', needs = 'income1' },
    { name = 'safe', label = 'Night safe (till holds 4 days)' },
}
local UPGRADE = {}
for _, u in ipairs(UPGRADES) do UPGRADE[u.name] = u end

-- ---- state ------------------------------------------------------------------------------------------------------------
local Defs = {}      -- id (= property id) -> definition (businesses.json)
local Order = {}     -- ids in file order
local State = {}     -- id -> { owner, ownerName, gen, income1, income2, safe, stock, held, incomeThrough, washAt }
local Staff = {}     -- id -> { [account] = { name, wage } }
local Till = {}      -- id -> dollars in the till (mirror of the economy's cash wallet of business:<id>)
local Washing = {}   -- id -> dirty dollars waiting to be laundered (mirror of its dirty wallet)
local Orders = {}    -- restock order id -> { id, business, gen, units, cost, orderedAt }
local Duty = {}      -- player -> business id (on duty, when lisan-jobs is not running)
local Prompts = {}   -- business id -> prompt id; and PromptBiz: prompt id -> business id
local PromptBiz = {}
local BusyIncome, BusyWash, BusyClose = {}, {}, {}
local Loaded = false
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

--- An online player by id or name (whole, or the start of exactly one name).
local function resolvePlayer(target)
    local id = tonumber(target)
    if id and GetPlayerName(id) then return id end
    local want = tostring(target or ''):lower()
    if want == '' then return nil end
    local found
    for _, sid in ipairs(GetPlayers()) do
        local pid = tonumber(sid)
        local n = (GetPlayerName(pid) or ''):lower()
        if n == want then return pid end
        if n:sub(1, #want) == want then
            if found then found = false elseif found == nil then found = pid end
        end
    end
    return found or nil
end

local function say(src, msg)
    if not src or src == 0 then print(msg) return end
    TriggerClientEvent('chat:addMessage', src, { args = { 'Business', msg } })
end

local function notify(src, title, body)
    if src and src ~= 0 then TriggerClientEvent('lisan-phone:notify', src, { kind = 'business', title = title, body = body }) end
end

local function moneyErr(e)
    e = tostring(e or 'failed')
    if e:find('insufficient funds', 1, true) then return 'not enough money' end
    if e:find('database disabled', 1, true) then return 'the bank is closed (no database)' end
    return e
end

local function money(n) return ('$%s'):format(tostring(math.floor(n or 0)):reverse():gsub('(%d%d%d)', '%1,'):reverse():gsub('^,', '')) end

local function logErr(what)
    return function(_, err)
        if err then print(('%s: %s'):format(what, err)) end
    end
end

--- The economy account of a business: its cash wallet is the till, its dirty wallet the laundering queue.
function BusinessAccount(id) return 'business:' .. tostring(id) end
exports('BusinessAccount', BusinessAccount)

--- The lisan-jobs job of a business's staff.
function BusinessJob(id) return 'business:' .. tostring(id) end
exports('BusinessJob', BusinessJob)

local function nextRequest(tag, id)
    nonce = nonce + 1
    return ('biz:%s:%s:%d:%d'):format(tag, id, now(), nonce)
end

local function prop() return exports[PROP] end

local function propertyOf(id)
    if not started(PROP) then return nil end
    return prop():GetProperty(id)
end

-- ---- data file --------------------------------------------------------------------------------------------------------
local function int(v, def, min)
    local n = math.floor(tonumber(v) or def)
    if min and n < min then return nil end
    return n
end

--- Parse businesses.json text. `kindOf(propertyId)` says the property's kind (nil: unknown). Returns definitions and
--- problems (bad entries are skipped).
function ParseBusinessList(text, kindOf)
    local ok, data = pcall(json.decode, text or '')
    if not ok or type(data) ~= 'table' then return {}, { 'businesses.json: not JSON' } end
    local list, problems, seen = {}, {}, {}
    for i, b in ipairs(type(data.businesses) == 'table' and data.businesses or {}) do
        local id = type(b) == 'table' and tostring(b.property or '') or ''
        local why
        local kind = kindOf and kindOf(id)
        if id == '' then why = 'property missing'
        elseif seen[id] then why = 'duplicate property'
        elseif kindOf and kind == nil then why = 'no such property in lisan-property'
        elseif kindOf and kind ~= 'business' then why = 'the property is not of kind business'
        elseif not int(b.income, 0, 1) then why = 'income must be at least 1'
        end
        local launder, stock
        if not why and type(b.launder) == 'table' then
            launder = { feeBp = int(b.launder.feeBp, 2000, 0), perDay = int(b.launder.perDay, 0, 1) }
            if not launder.perDay or not launder.feeBp or launder.feeBp >= 10000 then why = 'launder needs perDay >= 1 and feeBp below 10000' end
        end
        if not why and type(b.stock) == 'table' then
            stock = { max = int(b.stock.max, 0, 1), perDay = int(b.stock.perDay, 0, 1), unitCost = int(b.stock.unitCost, 0, 0) }
            if not (stock.max and stock.perDay and stock.unitCost) then why = 'stock needs max and perDay >= 1, unitCost >= 0' end
        end
        if why then
            problems[#problems + 1] = ('businesses.json entry %d (%s): %s'):format(i, id, why)
        else
            seen[id] = true
            local up = type(b.upgrades) == 'table' and b.upgrades or {}
            local income = int(b.income, 0)
            local c = type(b.counter) == 'table' and b.counter or nil
            list[#list + 1] = {
                id = id,
                label = tostring(b.label or id),
                income = income,
                maxStaff = int(b.maxStaff, 2, 0) or 2,
                wage = int(b.wage, 100, 0) or 100,
                launder = launder,
                stock = stock,
                upgrades = {
                    income1 = int(up.income1, income * 7, 1) or income * 7,
                    income2 = int(up.income2, income * 11, 1) or income * 11,
                    safe = int(up.safe, income * 3, 1) or income * 3,
                },
                counter = c and tonumber(c[1] or c.x) and { x = tonumber(c[1] or c.x), y = tonumber(c[2] or c.y), z = tonumber(c[3] or c.z) } or nil,
            }
        end
    end
    return list, problems
end
exports('ParseBusinessList', ParseBusinessList)

local function loadDefinitions()
    local text = LoadResourceFile(RES, GetConvar('business_file', 'businesses.json'))
    local list, problems = ParseBusinessList(text, function(pid)
        local p = propertyOf(pid)
        return p and p.kind or nil
    end)
    for _, p in ipairs(problems) do print(p) end
    Defs, Order = {}, {}
    for _, d in ipairs(list) do
        Defs[d.id] = d
        Order[#Order + 1] = d.id
    end
end

-- ---- schema and persistence -------------------------------------------------------------------------------------------
local function ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS business_state (
            business_id TEXT PRIMARY KEY,
            owner TEXT NOT NULL DEFAULT '',
            owner_name TEXT NOT NULL DEFAULT '',
            generation INTEGER NOT NULL DEFAULT 0,
            income1 INTEGER NOT NULL DEFAULT 0,
            income2 INTEGER NOT NULL DEFAULT 0,
            safe INTEGER NOT NULL DEFAULT 0,
            stock INTEGER NOT NULL DEFAULT 0,
            held INTEGER NOT NULL DEFAULT 0,
            income_through INTEGER NOT NULL DEFAULT 0,
            wash_at INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE IF NOT EXISTS business_staff (
            business_id TEXT NOT NULL,
            account TEXT NOT NULL,
            name TEXT NOT NULL,
            wage INTEGER NOT NULL,
            PRIMARY KEY(business_id, account)
        );
        CREATE TABLE IF NOT EXISTS business_restock (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            business_id TEXT NOT NULL,
            generation INTEGER NOT NULL,
            units INTEGER NOT NULL,
            cost INTEGER NOT NULL,
            status TEXT NOT NULL,
            ordered_at INTEGER NOT NULL,
            delivered_at INTEGER
        );
    ]], {}, function(_, err)
        if err then print(('schema: %s'):format(err)) end
    end)
end

local function stateOf(id)
    local s = State[id]
    if not s then
        s = { owner = nil, ownerName = '', gen = 0, income1 = false, income2 = false, safe = false, stock = 0, held = 0,
              incomeThrough = 0, washAt = 0 }
        State[id] = s
    end
    return s
end

local function saveState(id)
    local s = stateOf(id)
    MySQL.update([[INSERT INTO business_state
        (business_id, owner, owner_name, generation, income1, income2, safe, stock, held, income_through, wash_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(business_id) DO UPDATE SET owner = excluded.owner, owner_name = excluded.owner_name,
            generation = excluded.generation, income1 = excluded.income1, income2 = excluded.income2, safe = excluded.safe,
            stock = excluded.stock, held = excluded.held, income_through = excluded.income_through, wash_at = excluded.wash_at]],
        { id, s.owner or '', s.ownerName or '', s.gen, s.income1 and 1 or 0, s.income2 and 1 or 0, s.safe and 1 or 0,
          s.stock, s.held, s.incomeThrough, s.washAt }, logErr('save business'))
end

local function refreshMoney(id, done)
    local pending = 2
    local function step() pending = pending - 1 if pending == 0 and done then done() end end
    GetAccountMoney(BusinessAccount(id), 'cash', function(b) if b then Till[id] = b end step() end)
    GetAccountMoney(BusinessAccount(id), 'dirty', function(b) if b then Washing[id] = b end step() end)
end

local function loadState(done)
    local pending = 3
    local function step()
        pending = pending - 1
        if pending > 0 then return end
        local left = #Order
        if left == 0 then return done() end
        for _, id in ipairs(Order) do
            refreshMoney(id, function()
                left = left - 1
                if left == 0 then done() end
            end)
        end
    end
    MySQL.query('SELECT * FROM business_state', {}, function(rows, err)
        if err then print('load businesses: ' .. err) end
        for _, r in ipairs(rows or {}) do
            if Defs[r.business_id] then
                State[r.business_id] = {
                    owner = r.owner ~= '' and r.owner or nil, ownerName = r.owner_name, gen = tonumber(r.generation) or 0,
                    income1 = (tonumber(r.income1) or 0) ~= 0, income2 = (tonumber(r.income2) or 0) ~= 0,
                    safe = (tonumber(r.safe) or 0) ~= 0, stock = tonumber(r.stock) or 0, held = tonumber(r.held) or 0,
                    incomeThrough = tonumber(r.income_through) or 0, washAt = tonumber(r.wash_at) or 0,
                }
            end
        end
        step()
    end)
    MySQL.query('SELECT * FROM business_staff', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Staff[r.business_id] = Staff[r.business_id] or {}
            Staff[r.business_id][r.account] = { name = r.name, wage = tonumber(r.wage) or 0 }
        end
        step()
    end)
    MySQL.query("SELECT * FROM business_restock WHERE status = 'ordered'", {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Orders[tonumber(r.id)] = { id = tonumber(r.id), business = r.business_id, gen = tonumber(r.generation),
                units = tonumber(r.units), cost = tonumber(r.cost), orderedAt = tonumber(r.ordered_at) }
        end
        step()
    end)
end

-- ---- numbers ----------------------------------------------------------------------------------------------------------
--- Income per in-game day with the upgrades bought (open; closed earns business_closed_income_bp of it).
function DailyIncome(id)
    local d, s = Defs[id], stateOf(id)
    if not d then return 0 end
    return d.income * (4 + (s.income1 and 1 or 0) + (s.income2 and 1 or 0)) // 4
end
exports('DailyIncome', DailyIncome)

--- The most uncollected passive income the till holds: 2 days of income (4 with the night safe). Laundered money does
--- not count against it.
function TillCap(id)
    return DailyIncome(id) * (stateOf(id).safe and safeDays() or tillDays())
end
exports('TillCap', TillCap)

--- The till went down (collected, wages, restock): the income held in it cannot be more than is left.
local function tillSpent(id, left)
    if not left then return end
    Till[id] = left
    local s = stateOf(id)
    if s.held > left then s.held = left saveState(id) end
end

local function isOpen(id)
    local p = propertyOf(id)
    return p ~= nil and p.openHouse == true
end

function IsOpen(id) return isOpen(tostring(id or '')) end
exports('IsOpen', IsOpen)

local function pendingUnits(id)
    local n, gen = 0, stateOf(id).gen
    for _, o in pairs(Orders) do
        if o.business == id and o.gen == gen then n = n + o.units end
    end
    return n
end

-- ---- staff and duty ---------------------------------------------------------------------------------------------------
local function registerJobs()
    if not started(JOBS) then return end
    for _, id in ipairs(Order) do
        local p = propertyOf(id)
        pcall(function()
            exports[JOBS]:RegisterJob(BusinessJob(id), (p and p.name or Defs[id].label), { [0] = { label = 'Staff', salary = 0 } })
        end)
    end
end

local function jobOf(pid)
    if not started(JOBS) then return nil end
    local ok, j = pcall(function() return exports[JOBS]:GetJob(pid) end)
    return ok and j or nil
end

local function onDutyAt(pid, id)
    if started(JOBS) then
        local j = jobOf(pid)
        return j ~= nil and j.name == BusinessJob(id) and j.onDuty == true
    end
    return Duty[pid] == id
end

local function dropJob(account, id)
    local pid = onlineByAccount(account)
    if not pid then return end
    if Duty[pid] == id then Duty[pid] = nil end
    local j = jobOf(pid)
    if j and j.name == BusinessJob(id) then pcall(function() exports[JOBS]:SetJob(pid, 'unemployed', 0) end) end
end

local function clearStaff(id)
    for account in pairs(Staff[id] or {}) do dropJob(account, id) end
    Staff[id] = nil
    MySQL.update('DELETE FROM business_staff WHERE business_id = ?', { id }, logErr('staff'))
end

-- ---- prompts ----------------------------------------------------------------------------------------------------------
local function removePrompt(id)
    local pid = Prompts[id]
    if not pid then return end
    Prompts[id], PromptBiz[pid] = nil, nil
    if started('prompts') then pcall(function() exports.prompts:Remove(pid) end) end
end

local function addPrompt(id)
    local d = Defs[id]
    if Prompts[id] or not d or not d.counter or not started('prompts') then return end
    local bucket = prop():GetBucket(id)
    if not bucket then return end
    local ok, pid = pcall(function()
        return exports.prompts:AddFor(-1, { coords = { d.counter.x, d.counter.y, d.counter.z }, radius = 1.5, bucket = bucket,
            label = 'Collect the till', hold = 0.8, marker = true, event = 'lisan-business:collect' })
    end)
    if ok and pid then Prompts[id], PromptBiz[pid] = pid, id end
end

-- ---- owners -----------------------------------------------------------------------------------------------------------
--- The old owner leaves: the till goes to their bank and the laundering queue back to their dirty money (by account, so
--- also while they are away), the staff are let go and open restock orders are cancelled.
local function closeOut(id, oldOwner, gen)
    clearStaff(id)
    removePrompt(id)
    for oid, o in pairs(Orders) do
        if o.business == id then
            Orders[oid] = nil
            MySQL.update("UPDATE business_restock SET status = 'cancelled' WHERE id = ?", { oid }, logErr('restock'))
        end
    end
    local acc = BusinessAccount(id)
    BusyClose[id] = true
    local pending = 2
    local function step() pending = pending - 1 if pending == 0 then BusyClose[id] = nil end end
    for _, w in ipairs({ { 'cash', 'bank' }, { 'dirty', 'dirty' } }) do
        GetAccountMoney(acc, w[1], function(bal)
            if not bal or bal < 1 then
                if w[1] == 'cash' then Till[id] = 0 else Washing[id] = 0 end
                return step()
            end
            MoveAccountMoney(acc, w[1], oldOwner, w[2], bal, ('biz:close:%s:%d:%s'):format(id, gen, w[1]), function(left, e)
                if e then print(('close-out of %s (%s): %s'):format(id, w[1], e)) end
                if left then
                    if w[1] == 'cash' then Till[id] = left else Washing[id] = left end
                end
                step()
            end)
        end)
    end
end

--- Make the business follow its property's owner (bought, released or transferred, also while this resource was down).
--- `keepUpgrades`: a transfer hands over the business as it is.
local function reconcile(id, keepUpgrades)
    if not started(PROP) or not prop():IsReady() then return end
    local owner = prop():GetOwnerAccount(id)
    local s = stateOf(id)
    if owner == s.owner then return end
    local old, oldGen = s.owner, s.gen
    if old then closeOut(id, old, oldGen) end
    local t = now()
    if owner then
        local p = propertyOf(id)
        s.gen = s.gen + 1
        s.owner, s.ownerName = owner, p and p.owner or owner
        if not keepUpgrades then
            s.income1, s.income2, s.safe = false, false, false
            s.stock = Defs[id].stock and Defs[id].stock.max // 2 or 0
        end
        s.held = 0
        s.incomeThrough, s.washAt = t, t
        prop():SetOpenToPublic(id, true)
        addPrompt(id)
    else
        s.owner, s.ownerName = nil, ''
        s.income1, s.income2, s.safe, s.stock, s.held = false, false, false, 0, 0
    end
    saveState(id)
    TriggerEvent('businessOwnerChanged', id, old, owner)
end

local function ownerCheck(player, id)
    id = tostring(id or '')
    if not Defs[id] then return nil, 'unknown business' end
    reconcile(id)
    local account = playerAccount(player)
    local s = stateOf(id)
    if not account or not s.owner or s.owner ~= account then return nil, 'not yours' end
    return id, account
end

-- ---- views ------------------------------------------------------------------------------------------------------------
local function packBusiness(id, viewer)
    local d = Defs[id]
    local p = propertyOf(id)
    if not d or not p then return nil end
    local s = stateOf(id)
    local b = {
        id = id, name = p.name, label = d.label, area = p.area, price = p.price, rent = p.rent,
        mortgageDown = p.mortgageDown, income = d.income, dailyIncome = DailyIncome(id), owner = p.owner,
        status = p.status, open = p.openHouse == true, doorKnown = p.doorKnown,
        launder = d.launder and { feeBp = d.launder.feeBp, perDay = d.launder.perDay } or nil,
        stock = d.stock and { max = d.stock.max, perDay = d.stock.perDay, unitCost = d.stock.unitCost, level = s.stock } or nil,
        maxStaff = d.maxStaff, wage = d.wage,
    }
    if viewer and s.owner == viewer then
        b.status = 'mine'
        b.till, b.tillCap, b.held, b.washing = Till[id] or 0, TillCap(id), s.held, Washing[id] or 0
        b.launderMax = d.launder and d.launder.perDay * launderDays() or 0
        b.pendingUnits = pendingUnits(id)
        b.upgrades = {}
        for _, u in ipairs(UPGRADES) do
            b.upgrades[#b.upgrades + 1] = { name = u.name, label = u.label, cost = d.upgrades[u.name], owned = s[u.name] == true,
                available = not s[u.name] and (not u.needs or s[u.needs] == true) }
        end
        b.staff = {}
        for account, st in pairs(Staff[id] or {}) do
            local pid = onlineByAccount(account)
            b.staff[#b.staff + 1] = { account = account, name = st.name, wage = st.wage, online = pid ~= nil,
                onDuty = pid ~= nil and onDutyAt(pid, id) }
        end
        table.sort(b.staff, function(x, y) return x.name:lower() < y.name:lower() end)
        local p2 = prop():ListProperties(onlineByAccount(viewer))
        for _, q in ipairs(p2 or {}) do
            if q.id == id then b.mode, b.missed, b.remaining, b.instalment = q.mode, q.missed, q.remaining, q.instalment end
        end
    elseif viewer and Staff[id] and Staff[id][viewer] then
        b.status = 'staff'
        b.myWage = Staff[id][viewer].wage
    end
    return b
end

function GetBusiness(id, player)
    id = tostring(id or '')
    if Defs[id] then reconcile(id) end
    return packBusiness(id, player and playerAccount(player) or nil)
end
exports('GetBusiness', GetBusiness)

function ListBusinesses(player)
    local viewer = player and playerAccount(player) or nil
    local out = {}
    for _, id in ipairs(Order) do
        reconcile(id)
        out[#out + 1] = packBusiness(id, viewer)
    end
    return out
end
exports('ListBusinesses', ListBusinesses)

--- Business ids a player (id or account) owns.
function GetBusinessesOf(who)
    local account = type(who) == 'string' and not tonumber(who) and who or playerAccount(who)
    local out = {}
    for _, id in ipairs(Order) do
        if account and stateOf(id).owner == account then out[#out + 1] = id end
    end
    return out
end
exports('GetBusinessesOf', GetBusinessesOf)

function GetTill(id) return Till[tostring(id or '')] or 0 end
exports('GetTill', GetTill)

function GetWashing(id) return Washing[tostring(id or '')] or 0 end
exports('GetWashing', GetWashing)

function GetStaff(id)
    local out = {}
    for account, s in pairs(Staff[tostring(id or '')] or {}) do out[#out + 1] = { account = account, name = s.name, wage = s.wage } end
    table.sort(out, function(a, b) return a.name:lower() < b.name:lower() end)
    return out
end
exports('GetStaff', GetStaff)

--- The business a player works at and is on duty for, or nil.
function GetEmployer(player)
    local account = playerAccount(player)
    for _, id in ipairs(Order) do
        if account and Staff[id] and Staff[id][account] then return id, onDutyAt(tonumber(player), id) end
    end
    return nil
end
exports('GetEmployer', GetEmployer)

-- ---- income and laundering --------------------------------------------------------------------------------------------
--- Passive income for the whole in-game days since the last payout, into the till, up to its cap; stock is sold
--- along (an empty shelf earns business_empty_income_bp of the day). Days with a full till earn nothing.
local function accrue(id, at)
    local d, s = Defs[id], stateOf(id)
    if not s.owner or BusyIncome[id] or BusyClose[id] then return end
    local day = daySeconds()
    local days = (at - s.incomeThrough) // day
    if days < 1 then return end
    local perDay = DailyIncome(id)
    if not isOpen(id) then perDay = perDay * closedBp() // 10000 end
    local cap, held = TillCap(id), stateOf(id).held
    local stock, total = s.stock, 0
    for _ = 1, days do
        local room = cap - held - total
        if room <= 0 then break end
        local amount = perDay
        if d.stock then
            local need = d.stock.perDay
            if stock >= need then
                stock = stock - need
            else
                amount = perDay * (emptyBp() * need + (10000 - emptyBp()) * stock) // (10000 * need)
                stock = 0
            end
        end
        total = total + math.min(amount, room)
    end
    local fromDay = s.incomeThrough // day
    local through = s.incomeThrough + days * day
    local gen = s.gen
    if total <= 0 then
        s.incomeThrough, s.stock = through, stock
        saveState(id)
        return
    end
    BusyIncome[id] = true
    AddAccountMoney(BusinessAccount(id), 'cash', total, ('biz:income:%s:%d:%d:%d'):format(id, gen, fromDay, through // day), function(bal, e)
        BusyIncome[id] = nil
        if e then return print(('income of %s: %s'):format(id, e)) end
        Till[id] = bal
        if s.gen ~= gen then return end
        s.incomeThrough, s.stock, s.held = through, stock, s.held + total
        saveState(id)
        TriggerEvent('businessIncome', id, total, bal)
    end)
end

--- Dirty money in the laundering queue comes out clean into the till at launder.perDay a day (spread over the day, at
--- most one day's worth at once), less the fee; only while the business is open.
local function wash(id, at)
    local d, s = Defs[id], stateOf(id)
    if not d.launder or not s.owner or BusyWash[id] or BusyClose[id] then return end
    local pending = Washing[id] or 0
    if pending < 1 or not isOpen(id) then
        if pending < 1 then s.washAt = at end
        return
    end
    local day = daySeconds()
    local elapsed = math.min(at - s.washAt, day)
    local amount = math.min(pending, d.launder.perDay * elapsed // day)
    local bps = 10000 - d.launder.feeBp
    local net = amount * bps // 10000
    if net < 1 then return end
    local gen = s.gen
    BusyWash[id] = true
    LaunderAccountMoney(BusinessAccount(id), amount, bps, ('biz:wash:%s:%d:%d'):format(id, gen, at), function(bal, e)
        if e then
            BusyWash[id] = nil
            return print(('laundering at %s: %s'):format(id, e))
        end
        Washing[id] = bal
        if s.gen == gen then
            s.washAt = at
            saveState(id)
        end
        GetAccountMoney(BusinessAccount(id), 'cash', function(t)
            BusyWash[id] = nil
            if t then Till[id] = t end
            TriggerEvent('businessLaundered', id, amount, net, amount - net)
        end)
    end)
end

local function deliverDue(at)
    local wait = restockAuto()
    if wait <= 0 then return end
    for oid, o in pairs(Orders) do
        if at - o.orderedAt >= wait then CompleteRestock(oid, 'auto') end
    end
end

--- One pass at time `at` (seconds; default now): follow owners, pay income, launder, deliver due restocks.
--- Exported so tests and admins can run it at a chosen time.
function RunBusinessTick(at)
    at = tonumber(at) or now()
    if not Loaded then return end
    for _, id in ipairs(Order) do
        reconcile(id)
        accrue(id, at)
        wash(id, at)
    end
    deliverDue(at)
end
exports('RunBusinessTick', RunBusinessTick)

--- Tests only: pin the clock (seconds) or give nil to follow os.time again.
function SetBusinessClock(t) clockOverride = tonumber(t) end
exports('SetBusinessClock', SetBusinessClock)

-- ---- owner actions ----------------------------------------------------------------------------------------------------
--- Empty the till to the owner: at the counter (inside) as cash, or from the phone to the bank. cb(ok, err, amount).
function Collect(player, id, where, cb)
    cb = cb or function() end
    local bid, account = ownerCheck(player, id)
    if not bid then return cb(false, account) end
    local wallet = 'bank'
    if where == 'counter' then
        if prop():GetInside(player) ~= bid then return cb(false, 'go inside first') end
        wallet = 'cash'
    end
    if BusyClose[bid] then return cb(false, 'busy') end
    local acc = BusinessAccount(bid)
    GetAccountMoney(acc, 'cash', function(bal, e)
        if e then return cb(false, moneyErr(e)) end
        if not bal or bal < 1 then Till[bid] = 0 return cb(false, 'the till is empty') end
        MoveAccountMoney(acc, 'cash', account, wallet, bal, nextRequest('collect', bid), function(left, e2)
            if e2 then return cb(false, moneyErr(e2)) end
            tillSpent(bid, left)
            TriggerEvent('businessCollected', bid, account, bal, wallet)
            cb(true, nil, bal, wallet)
        end)
    end)
end
exports('Collect', Collect)

--- Buy an upgrade (income1, income2 after income1, safe) from the owner's bank. The request id is one per upgrade and
--- owner, so a retry cannot charge twice. cb(ok, err).
function BuyUpgrade(player, id, name, cb)
    cb = cb or function() end
    local bid, account = ownerCheck(player, id)
    if not bid then return cb(false, account) end
    local u = UPGRADE[tostring(name or '')]
    if not u then return cb(false, 'income1, income2 or safe') end
    local s = stateOf(bid)
    if s[u.name] then return cb(false, 'already bought') end
    if u.needs and not s[u.needs] then return cb(false, ('needs %s first'):format(u.needs)) end
    local cost, gen = Defs[bid].upgrades[u.name], s.gen
    RemoveAccountMoney(account, 'bank', cost, ('biz:upgrade:%s:%d:%s'):format(bid, gen, u.name), function(_, e)
        if e then return cb(false, moneyErr(e)) end
        if s.gen ~= gen then return cb(false, 'the business changed hands') end
        s[u.name] = true
        saveState(bid)
        TriggerEvent('businessUpgraded', bid, u.name)
        cb(true, nil, cost)
    end)
end
exports('BuyUpgrade', BuyUpgrade)

--- The owner puts dirty money into the laundering queue (at most launder.perDay × business_launder_max_days waiting).
--- cb(ok, err, washing).
function LaunderDeposit(player, id, amount, cb)
    cb = cb or function() end
    local bid, account = ownerCheck(player, id)
    if not bid then return cb(false, account) end
    local d = Defs[bid]
    if not d.launder then return cb(false, 'this business cannot launder') end
    amount = math.floor(tonumber(amount) or 0)
    if amount < 1 then return cb(false, 'amount must be at least 1') end
    local max = d.launder.perDay * launderDays()
    local waiting = Washing[bid] or 0
    if waiting + amount > max then return cb(false, ('at most %s may wait (%s waiting)'):format(money(max), money(waiting))) end
    if BusyClose[bid] then return cb(false, 'busy') end
    local s = stateOf(bid)
    MoveAccountMoney(account, 'dirty', BusinessAccount(bid), 'dirty', amount, nextRequest('launder', bid), function(_, e)
        if e then return cb(false, moneyErr(e)) end
        GetAccountMoney(BusinessAccount(bid), 'dirty', function(bal)
            if waiting < 1 then s.washAt = now() saveState(bid) end
            Washing[bid] = bal or (waiting + amount)
            TriggerEvent('businessLaunderDeposited', bid, account, amount)
            cb(true, nil, Washing[bid])
        end)
    end)
end
exports('LaunderDeposit', LaunderDeposit)

--- Open or close the doors: open, the public may walk in (lisan-property) and the full income is earned.
function SetOpen(player, id, on)
    local bid = ownerCheck(player, id)
    if not bid then return false, 'not yours' end
    local ok, err = prop():SetOpenToPublic(bid, on and true or false)
    if not ok then return false, err end
    TriggerEvent('businessOpenChanged', bid, on and true or false)
    return true
end
exports('SetOpen', SetOpen)

--- Hire an online player (id or name) at a wage per pay interval. Their job becomes business:<id> (lisan-jobs), so
--- /duty clocks them in.
function Hire(player, id, target, wage)
    local bid, account = ownerCheck(player, id)
    if not bid then return false, account end
    local tid = resolvePlayer(target)
    if not tid then return false, 'player not online' end
    local to = playerAccount(tid)
    if to == account then return false, 'you own it' end
    Staff[bid] = Staff[bid] or {}
    if Staff[bid][to] then return false, 'already works here' end
    local n = 0
    for _ in pairs(Staff[bid]) do n = n + 1 end
    if n >= Defs[bid].maxStaff then return false, ('all %d jobs are taken'):format(Defs[bid].maxStaff) end
    wage = math.floor(tonumber(wage) or Defs[bid].wage)
    if wage < 0 or wage > maxWage() then return false, ('wage must be 0 to %s'):format(money(maxWage())) end
    local name = GetPlayerName(tid) or to
    Staff[bid][to] = { name = name, wage = wage }
    MySQL.insert('INSERT INTO business_staff (business_id, account, name, wage) VALUES (?, ?, ?, ?) ON CONFLICT DO NOTHING',
        { bid, to, name, wage }, logErr('hire'))
    if started(JOBS) then
        registerJobs()
        pcall(function() exports[JOBS]:SetJob(tid, BusinessJob(bid), 0) end)
    end
    local pname = propertyOf(bid).name
    say(tid, ('You work at %s now, for %s a shift. /duty to clock in.'):format(pname, money(wage)))
    notify(tid, pname, 'You were hired')
    TriggerEvent('businessHired', bid, to, wage)
    return true
end
exports('Hire', Hire)

local function staffAccount(bid, who)
    local list = Staff[bid] or {}
    if type(who) == 'string' and list[who] then return who end
    local pid = tonumber(who) and GetPlayerName(tonumber(who)) and tonumber(who)
    if pid then
        local a = playerAccount(pid)
        if list[a] then return a end
    end
    local want = tostring(who or ''):lower()
    for a, s in pairs(list) do
        if s.name:lower() == want then return a end
    end
    return nil
end

--- Let someone go: by account, online id or name.
function Fire(player, id, who)
    local bid = ownerCheck(player, id)
    if not bid then return false, 'not yours' end
    local a = staffAccount(bid, who)
    if not a then return false, 'no such employee' end
    Staff[bid][a] = nil
    MySQL.update('DELETE FROM business_staff WHERE business_id = ? AND account = ?', { bid, a }, logErr('fire'))
    dropJob(a, bid)
    local pid = onlineByAccount(a)
    if pid then say(pid, ('You no longer work at %s.'):format(propertyOf(bid).name)) end
    TriggerEvent('businessFired', bid, a)
    return true
end
exports('Fire', Fire)

function SetWage(player, id, who, wage)
    local bid = ownerCheck(player, id)
    if not bid then return false, 'not yours' end
    local a = staffAccount(bid, who)
    if not a then return false, 'no such employee' end
    wage = math.floor(tonumber(wage) or -1)
    if wage < 0 or wage > maxWage() then return false, ('wage must be 0 to %s'):format(money(maxWage())) end
    Staff[bid][a].wage = wage
    MySQL.update('UPDATE business_staff SET wage = ? WHERE business_id = ? AND account = ?', { wage, bid, a }, logErr('wage'))
    return true
end
exports('SetWage', SetWage)

--- Clock in or out without lisan-jobs (with it, /duty does this).
function ToggleDuty(player, id)
    player = tonumber(player) or 0
    id = tostring(id or '')
    local account = playerAccount(player)
    if not account or not (Staff[id] and Staff[id][account]) then return false, 'you do not work there' end
    if started(JOBS) then return false, 'use /duty' end
    Duty[player] = Duty[player] ~= id and id or nil
    return true, Duty[player] == id
end
exports('ToggleDuty', ToggleDuty)

--- Pay every on-duty employee who is online their wage from the till, once per business_pay_minutes period (the request
--- id names the period, so a retry pays once). A till that cannot pay is reported to the employee and the owner.
function RunBusinessPayroll(at)
    at = tonumber(at) or now()
    local period = at // (payMinutes() * 60)
    for _, id in ipairs(Order) do
        local s = stateOf(id)
        if s.owner and not BusyClose[id] then
            for account, st in pairs(Staff[id] or {}) do
                local pid = onlineByAccount(account)
                if pid and st.wage > 0 and onDutyAt(pid, id) then
                    local wage = st.wage
                    local req = ('biz:wage:%s:%d:%s:%d'):format(id, s.gen, account, period)
                    MoveAccountMoney(BusinessAccount(id), 'cash', account, 'bank', wage, req, function(left, e, duplicate)
                        local name = propertyOf(id).name
                        if e then
                            local why = moneyErr(e) == 'not enough money' and 'the till is short' or moneyErr(e)
                            say(pid, ('%s could not pay your wage of %s (%s).'):format(name, money(wage), why))
                            local owner = onlineByAccount(s.owner)
                            if owner then say(owner, ('%s: %s was not paid %s (%s).'):format(name, st.name, money(wage), why)) end
                            TriggerEvent('businessWageMissed', id, account, wage)
                            return
                        end
                        tillSpent(id, left)
                        if not duplicate then
                            say(pid, ('%s paid you %s.'):format(name, money(wage)))
                            TriggerEvent('businessWagePaid', id, account, wage)
                        end
                    end)
                end
            end
        end
    end
end
exports('RunBusinessPayroll', RunBusinessPayroll)

-- ---- stock ------------------------------------------------------------------------------------------------------------
local function packOrder(o)
    local d = Defs[o.business]
    local p = propertyOf(o.business)
    return { id = o.id, business = o.business, name = p and p.name or o.business, area = p and p.area or '',
        units = o.units, cost = o.cost, orderedAt = o.orderedAt, counter = d and d.counter or nil }
end

--- Order stock, paid from the till (units × unitCost). The order waits for a delivery: `businessRestockRequested(order)`
--- fires for delivery jobs, which call CompleteRestock(order.id); with business_restock_auto_seconds > 0 it arrives by
--- itself after that long. cb(ok, err, order).
function Restock(player, id, units, cb)
    cb = cb or function() end
    local bid = ownerCheck(player, id)
    if not bid then return cb(false, 'not yours') end
    local d, s = Defs[bid], stateOf(bid)
    if not d.stock then return cb(false, 'this business keeps no stock') end
    units = math.floor(tonumber(units) or 0)
    if units < 1 then return cb(false, 'units must be at least 1') end
    local room = d.stock.max - s.stock - pendingUnits(bid)
    if units > room then return cb(false, ('room for %d more'):format(math.max(0, room))) end
    local cost, gen, t = units * d.stock.unitCost, s.gen, now()
    MySQL.insert("INSERT INTO business_restock (business_id, generation, units, cost, status, ordered_at) VALUES (?, ?, ?, ?, 'paying', ?)",
        { bid, gen, units, cost, t }, function(oid, err)
            if err or not oid then return cb(false, err or 'order failed') end
            local function placed()
                if s.gen ~= gen then return cb(false, 'the business changed hands') end
                local o = { id = oid, business = bid, gen = gen, units = units, cost = cost, orderedAt = t }
                Orders[oid] = o
                MySQL.update("UPDATE business_restock SET status = 'ordered' WHERE id = ?", { oid }, logErr('restock'))
                local info = packOrder(o)
                TriggerEvent('businessRestockRequested', info)
                cb(true, nil, info)
            end
            if cost == 0 then return placed() end
            RemoveAccountMoney(BusinessAccount(bid), 'cash', cost, ('biz:restock:%s:%d'):format(bid, oid), function(left, e)
                if e then
                    MySQL.update("UPDATE business_restock SET status = 'failed' WHERE id = ?", { oid }, logErr('restock'))
                    return cb(false, moneyErr(e) == 'not enough money' and ('the till cannot pay %s'):format(money(cost)) or moneyErr(e))
                end
                tillSpent(bid, left)
                placed()
            end)
        end)
end
exports('Restock', Restock)

--- A restock order arrives (a delivery job finished it, or the auto-delivery): its units go on the shelf.
function CompleteRestock(orderId, by)
    orderId = tonumber(orderId) or 0
    local o = Orders[orderId]
    if not o then return false, 'no such open order' end
    Orders[orderId] = nil
    local s = stateOf(o.business)
    if s.gen ~= o.gen then
        MySQL.update("UPDATE business_restock SET status = 'cancelled' WHERE id = ?", { orderId }, logErr('restock'))
        return false, 'the business changed hands'
    end
    s.stock = math.min(Defs[o.business].stock.max, s.stock + o.units)
    saveState(o.business)
    MySQL.update("UPDATE business_restock SET status = 'delivered', delivered_at = ? WHERE id = ?", { now(), orderId }, logErr('restock'))
    local owner = onlineByAccount(s.owner)
    if owner then say(owner, ('%s: %d units of stock delivered.'):format(propertyOf(o.business).name, o.units)) end
    TriggerEvent('businessRestockDelivered', packOrder(o), by)
    return true
end
exports('CompleteRestock', CompleteRestock)

function GetRestockOrders(id)
    local out = {}
    for _, o in pairs(Orders) do
        if not id or o.business == id then out[#out + 1] = packOrder(o) end
    end
    table.sort(out, function(a, b) return a.id < b.id end)
    return out
end
exports('GetRestockOrders', GetRestockOrders)

-- ---- phone ------------------------------------------------------------------------------------------------------------
--- lisan-phone forwards its "business.*" calls here. cb(data, err).
function PhoneCall(src, method, args, cb)
    cb = cb or function() end
    args = type(args) == 'table' and args or {}
    local account = playerAccount(src)
    if not account then return cb(nil, 'unknown player') end
    local id = tostring(args.id or '')
    local function result(ok, err) if ok then cb({ ok = true }) else cb(nil, err) end end
    if method == 'business.list' then
        cb({ businesses = ListBusinesses(src), day = daySeconds(), now = now() })
    elseif method == 'business.info' then
        if not Defs[id] then return cb(nil, 'unknown business') end
        reconcile(id)
        cb({ business = packBusiness(id, account) })
    elseif method == 'business.mine' then
        local out = {}
        for _, bid in ipairs(Order) do
            reconcile(bid)
            local s = stateOf(bid)
            if s.owner == account or (Staff[bid] and Staff[bid][account]) then out[#out + 1] = packBusiness(bid, account) end
        end
        cb({ businesses = out, inside = prop():GetInside(src), now = now() })
    elseif method == 'business.buy' or method == 'business.rent' or method == 'business.mortgage' then
        if not Defs[id] then return cb(nil, 'unknown business') end
        local f = ({ ['business.buy'] = 'Buy', ['business.rent'] = 'Rent', ['business.mortgage'] = 'Mortgage' })[method]
        prop()[f](prop(), src, id, function(ok, err)
            if not ok then return cb(nil, err) end
            reconcile(id)
            cb({ business = packBusiness(id, account) })
        end)
    elseif method == 'business.collect' then
        Collect(src, id, args.where == 'counter' and 'counter' or 'bank', function(ok, err, amount)
            if ok then cb({ amount = amount }) else cb(nil, err) end
        end)
    elseif method == 'business.upgrade' then
        BuyUpgrade(src, id, args.name, function(ok, err, cost) if ok then cb({ cost = cost }) else cb(nil, err) end end)
    elseif method == 'business.launder' then
        LaunderDeposit(src, id, args.amount, function(ok, err, w) if ok then cb({ washing = w }) else cb(nil, err) end end)
    elseif method == 'business.open' then
        result(SetOpen(src, id, args.on and true or false))
    elseif method == 'business.hire' then
        result(Hire(src, id, args.to, args.wage))
    elseif method == 'business.fire' then
        result(Fire(src, id, args.account))
    elseif method == 'business.wage' then
        result(SetWage(src, id, args.account, args.wage))
    elseif method == 'business.restock' then
        Restock(src, id, args.units, function(ok, err, o) if ok then cb({ order = o }) else cb(nil, err) end end)
    else
        cb(nil, 'unknown method')
    end
end
exports('PhoneCall', PhoneCall)

-- ---- commands ---------------------------------------------------------------------------------------------------------
local HELP = '/business list | info <id> | buy|rent|mortgage <id> | collect [id] | upgrade <id> income1|income2|safe | '
    .. 'launder <id> <n> | open|close <id> | staff <id> | hire <id> <player> [wage] | fire <id> <player> | '
    .. 'wage <id> <player> <n> | duty <id> | restock <id> <units> | orders [id] | deliver <order> | tick | payroll'

local function reportCb(src, okText)
    return function(ok, err, extra, extra2)
        if ok then say(src, type(okText) == 'function' and okText(extra, extra2) or okText)
        else say(src, 'Failed: ' .. tostring(err)) end
    end
end

local function line(src, ok, err, text) say(src, ok and text or ('Failed: ' .. tostring(err))) end

local function isAdmin(src) return src == 0 or IsPlayerAceAllowed(src, 'command.business') end

RegisterCommand('business', function(src, args)
    local sub = (args[1] or ''):lower()
    local id = args[2]
    if sub == 'list' then
        for _, b in ipairs(ListBusinesses(src)) do
            local tag = b.status == 'available' and ('for sale ' .. money(b.price))
                or b.status == 'mine' and ('yours, till ' .. money(b.till) .. '/' .. money(b.tillCap))
                or b.status == 'staff' and 'you work here'
                or ('owned by ' .. tostring(b.owner))
            say(src, ('%s: %s (%s, %s), %s a day, %s, %s'):format(b.id, b.name, b.label, b.area, money(b.dailyIncome),
                b.open and 'open' or 'closed', tag))
        end
    elseif sub == 'info' and id then
        local b = GetBusiness(id, src)
        if not b then return say(src, 'Unknown business.') end
        say(src, ('%s (%s, %s). Price %s, rent %s/wk. Income %s a day. %s.'):format(b.name, b.label, b.area, money(b.price),
            money(b.rent), money(b.dailyIncome), b.open and 'Open' or 'Closed'))
        if b.launder then say(src, ('Launders up to %s a day for a %d%% fee.'):format(money(b.launder.perDay), b.launder.feeBp // 100)) end
        if b.stock then say(src, ('Stock %d/%d (sells %d a day, %s a unit).'):format(b.stock.level, b.stock.max, b.stock.perDay, money(b.stock.unitCost))) end
        if b.till then
            local ups = {}
            for _, u in ipairs(b.upgrades) do ups[#ups + 1] = ('%s %s'):format(u.name, u.owned and 'yes' or money(u.cost)) end
            say(src, ('Till %s of %s. Laundering %s. Upgrades: %s. Staff %d/%d.'):format(money(b.till), money(b.tillCap),
                money(b.washing), table.concat(ups, ', '), #b.staff, b.maxStaff))
        end
    elseif (sub == 'buy' or sub == 'rent' or sub == 'mortgage') and id then
        PhoneCall(src, 'business.' .. sub, { id = id }, function(d, err)
            if err then say(src, 'Failed: ' .. tostring(err)) else say(src, ('%s is yours.'):format(d.business.name)) end
        end)
    elseif sub == 'collect' then
        local here = id or (src ~= 0 and prop():GetInside(src))
        if not here then return say(src, 'Which business?') end
        local where = (src ~= 0 and prop():GetInside(src) == here) and 'counter' or 'bank'
        Collect(src, here, where, reportCb(src, function(n, w) return ('Collected %s (%s).'):format(money(n), w) end))
    elseif sub == 'upgrade' and id and args[3] then
        BuyUpgrade(src, id, args[3], reportCb(src, function(c) return ('Upgrade bought for %s.'):format(money(c)) end))
    elseif sub == 'launder' and id and args[3] then
        LaunderDeposit(src, id, args[3], reportCb(src, function(w) return ('%s waiting to be laundered.'):format(money(w)) end))
    elseif (sub == 'open' or sub == 'close') and id then
        local ok, err = SetOpen(src, id, sub == 'open')
        line(src, ok, err, sub == 'open' and 'Open for business.' or 'Closed.')
    elseif sub == 'staff' and id then
        local b = GetBusiness(id, src)
        if not b or not b.staff then return say(src, 'Not yours.') end
        if #b.staff == 0 then say(src, 'No staff.') end
        for _, s in ipairs(b.staff) do
            say(src, ('%s: %s a shift, %s'):format(s.name, money(s.wage), s.onDuty and 'on duty' or s.online and 'off duty' or 'away'))
        end
    elseif sub == 'hire' and id and args[3] then
        local ok, err = Hire(src, id, args[3], args[4])
        line(src, ok, err, 'Hired.')
    elseif sub == 'fire' and id and args[3] then
        local ok, err = Fire(src, id, args[3])
        line(src, ok, err, 'Let go.')
    elseif sub == 'wage' and id and args[3] and args[4] then
        local ok, err = SetWage(src, id, args[3], args[4])
        line(src, ok, err, 'Wage set.')
    elseif sub == 'duty' and id then
        local ok, on = ToggleDuty(src, id)
        line(src, ok, on, on and 'On duty.' or 'Off duty.')
    elseif sub == 'restock' and id and args[3] then
        Restock(src, id, args[3], reportCb(src, function(o) return ('Order #%d: %d units for %s, awaiting delivery.'):format(o.id, o.units, money(o.cost)) end))
    elseif sub == 'orders' then
        for _, o in ipairs(GetRestockOrders(id)) do say(src, ('#%d %s: %d units (%s)'):format(o.id, o.business, o.units, money(o.cost))) end
    elseif sub == 'deliver' and id then
        if not isAdmin(src) then return say(src, 'Not allowed.') end
        local ok, err = CompleteRestock(id, 'command')
        line(src, ok, err, 'Delivered.')
    elseif sub == 'tick' or sub == 'payroll' then
        if not isAdmin(src) then return say(src, 'Not allowed.') end
        if sub == 'tick' then RunBusinessTick() else RunBusinessPayroll() end
        say(src, 'Done.')
    else
        say(src, HELP)
    end
end, false)

-- The prompt at the counter (docs/PROMPTS.md): hold to collect the till as cash.
RegisterNetEvent('lisan-business:collect', function(promptId)
    local src = source
    local id = PromptBiz[promptId] or (started(PROP) and prop():GetInside(src))
    if not id or not Defs[id] then return end
    Collect(src, id, 'counter', reportCb(src, function(n) return ('Collected %s.'):format(money(n)) end))
end)

-- ---- lifecycle --------------------------------------------------------------------------------------------------------
local function boot()
    if Loaded or not started(PROP) or not prop():IsReady() then return end
    Loaded = 'loading'
    loadDefinitions()
    ensureSchema()
    loadState(function()
        Loaded = true
        registerJobs()
        for _, id in ipairs(Order) do
            reconcile(id)
            if stateOf(id).owner then addPrompt(id) end
        end
        local n = 0
        for _, id in ipairs(Order) do if stateOf(id).owner then n = n + 1 end end
        print(('%d businesses, %d owned'):format(#Order, n))
    end)
end

AddEventHandler('onResourceStart', function(name)
    if name == RES then boot() end
    if name == JOBS and Loaded == true then registerJobs() end
end)

AddEventHandler('propertyReady', function() boot() end)

AddEventHandler('propertyBought', function(_, id) if Loaded == true and Defs[id] then reconcile(id) end end)
AddEventHandler('propertyReleased', function(id) if Loaded == true and Defs[id] then reconcile(id) end end)
AddEventHandler('propertyTransferred', function(id) if Loaded == true and Defs[id] then reconcile(id, true) end end)

AddEventHandler('playerJoining', function()
    local src = source
    SetTimeout(5000, function()
        -- A former employee who was let go while away holds the job no longer.
        local j = GetPlayerName(src) and jobOf(src)
        if not j or j.name:sub(1, 9) ~= 'business:' then return end
        local id, account = j.name:sub(10), playerAccount(src)
        if not (Staff[id] and Staff[id][account]) then pcall(function() exports[JOBS]:SetJob(src, 'unemployed', 0) end) end
    end)
end)

AddEventHandler('playerDropped', function()
    Duty[source] = nil
end)

AddEventHandler('onResourceStop', function(name)
    if name ~= RES then return end
    for id in pairs(Prompts) do removePrompt(id) end
end)

CreateThread(function()
    while true do
        Wait(convarInt('business_tick_seconds', 60, 5) * 1000)
        if Loaded ~= true then boot() else RunBusinessTick() end
    end
end)

CreateThread(function()
    while true do
        Wait(payMinutes() * 60 * 1000)
        RunBusinessPayroll()
    end
end)
