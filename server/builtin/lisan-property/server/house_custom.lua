-- Server-authoritative house customization (docs/HOUSE_CUSTOM.md).
HouseCustom = HouseCustom or {}

local Ctx -- set by HouseCustom.bind from main.lua

local Custom = {}       -- property id -> { displayName, interiorStyle, lightingMood, partyMode, partyChannel }
local GuestBook = {}    -- property id -> { { account, name, message, at }, ... } (newest first, max 50)
local Templates = {}    -- template id -> { owner, name, interior, layoutJson, createdAt }
local Codes = {}        -- code -> template id
local Mailbox = {}      -- property id -> { { kind, fromName, body, itemId, itemCount, at, id }, ... }
local PendingRing = {}  -- property id -> { visitorId, visitorName, atMs }

local MOODS = { day = true, evening = true, party = true }
local MAX_GUESTBOOK = 50
local MAX_MAILBOX = 30

function HouseCustom.bind(ctx)
    Ctx = ctx
end

local function logErr(what)
    return function(_, err)
        if err then print(('house_custom %s: %s'):format(what, err)) end
    end
end

local function devStyles()
    return GetConvarInt('dev', 0) == 1 or GetConvarInt('property_dev_styles', 0) == 1
end

local function customOf(id)
    local c = Custom[id]
    if not c then
        c = { displayName = nil, interiorStyle = nil, lightingMood = 'day', partyMode = false, partyChannel = 1 }
        Custom[id] = c
    end
    return c
end

local function saveCustom(id)
    local c = customOf(id)
    MySQL.update([[INSERT INTO property_custom (property_id, display_name, interior_style, lighting_mood, party_mode, party_channel)
        VALUES (?, ?, ?, ?, ?, ?)
        ON CONFLICT(property_id) DO UPDATE SET
            display_name = excluded.display_name, interior_style = excluded.interior_style,
            lighting_mood = excluded.lighting_mood, party_mode = excluded.party_mode,
            party_channel = excluded.party_channel]],
        { id, c.displayName or '', c.interiorStyle or '', c.lightingMood or 'day', c.partyMode and 1 or 0, c.partyChannel or 1 },
        logErr('save custom'))
end

function HouseCustom.ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS property_custom (
            property_id TEXT PRIMARY KEY,
            display_name TEXT NOT NULL DEFAULT '',
            interior_style TEXT NOT NULL DEFAULT '',
            lighting_mood TEXT NOT NULL DEFAULT 'day',
            party_mode INTEGER NOT NULL DEFAULT 0,
            party_channel INTEGER NOT NULL DEFAULT 1
        );
        CREATE TABLE IF NOT EXISTS property_guestbook (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            property_id TEXT NOT NULL,
            visitor_account TEXT NOT NULL,
            visitor_name TEXT NOT NULL,
            message TEXT NOT NULL DEFAULT '',
            visited_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS property_guestbook_prop ON property_guestbook(property_id);
        CREATE TABLE IF NOT EXISTS property_layout_templates (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            owner TEXT NOT NULL,
            name TEXT NOT NULL,
            interior TEXT NOT NULL DEFAULT '',
            layout_json TEXT NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS property_layout_templates_owner ON property_layout_templates(owner);
        CREATE TABLE IF NOT EXISTS property_layout_codes (
            code TEXT PRIMARY KEY,
            template_id INTEGER NOT NULL,
            owner TEXT NOT NULL,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS property_mailbox (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            property_id TEXT NOT NULL,
            kind TEXT NOT NULL,
            from_name TEXT NOT NULL,
            body TEXT NOT NULL DEFAULT '',
            item_id TEXT,
            item_count INTEGER NOT NULL DEFAULT 0,
            created_at INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS property_mailbox_prop ON property_mailbox(property_id);
    ]], {}, logErr('schema'))
end

function HouseCustom.load(done)
    local pending = 4
    local function step()
        pending = pending - 1
        if pending == 0 and done then done() end
    end
    MySQL.query('SELECT * FROM property_custom', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Custom[r.property_id] = {
                displayName = (r.display_name or '') ~= '' and r.display_name or nil,
                interiorStyle = (r.interior_style or '') ~= '' and r.interior_style or nil,
                lightingMood = r.lighting_mood or 'day',
                partyMode = (tonumber(r.party_mode) or 0) ~= 0,
                partyChannel = tonumber(r.party_channel) or 1,
            }
        end
        step()
    end)
    MySQL.query('SELECT * FROM property_layout_templates ORDER BY id', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Templates[tonumber(r.id)] = {
                owner = r.owner, name = r.name, interior = r.interior or '',
                layoutJson = r.layout_json, createdAt = tonumber(r.created_at) or 0,
            }
        end
        step()
    end)
    MySQL.query('SELECT * FROM property_layout_codes', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Codes[r.code] = tonumber(r.template_id)
        end
        step()
    end)
    MySQL.query('SELECT property_id, id, kind, from_name, body, item_id, item_count, created_at FROM property_mailbox ORDER BY id DESC', {}, function(rows)
        for _, r in ipairs(rows or {}) do
            Mailbox[r.property_id] = Mailbox[r.property_id] or {}
            local box = Mailbox[r.property_id]
            box[#box + 1] = {
                id = tonumber(r.id), kind = r.kind, fromName = r.from_name, body = r.body or '',
                itemId = r.item_id, itemCount = tonumber(r.item_count) or 0, at = tonumber(r.created_at) or 0,
            }
        end
        step()
    end)
end

local function placesResolve(interiorName)
    local ok, place = pcall(function()
        return exports.places and exports.places:Resolve(interiorName)
    end)
    if ok and type(place) == 'table' then return place end
    return nil
end

local function styleCatalog(propertyId)
    local def = Ctx.Props[propertyId]
    if not def or def.interior == '' then return {} end
    local place = placesResolve(def.interior)
    if not place or type(place.styles) ~= 'table' then return {} end
    return place.styles
end

local function entitySetForStyle(propertyId, styleId)
    if not styleId or styleId == '' then return nil end
    for _, row in ipairs(styleCatalog(propertyId)) do
        if row.id == styleId then return row.entity_set end
    end
    if devStyles() then return styleId end
    return nil
end

local function displayName(propertyId)
    local c = customOf(propertyId)
    local n = c.displayName
    if n and n ~= '' then return n end
    local d = Ctx.Props[propertyId]
    return d and d.name or propertyId
end

function HouseCustom.syncBucket(propertyId, targetPlayer)
    local bucket = Ctx.Buckets[propertyId]
    if not bucket then return end
    local c = customOf(propertyId)
    local payload = {
        propertyId = propertyId,
        displayName = displayName(propertyId),
        interiorStyle = c.interiorStyle,
        entitySet = entitySetForStyle(propertyId, c.interiorStyle),
        lightingMood = c.lightingMood,
        partyMode = c.partyMode,
        partyChannel = c.partyChannel,
    }
    if targetPlayer then
        TriggerClientEvent('lisan-house:custom', targetPlayer, payload)
        return
    end
    for _, pid in ipairs(Ctx.GetPlayersInside(propertyId)) do
        TriggerClientEvent('lisan-house:custom', pid, payload)
    end
end

function HouseCustom.onEnter(player, propertyId, how)
    HouseCustom.syncBucket(propertyId, player)
    local account = Ctx.playerAccount(player)
    if not account or how == 'owner' or how == 'key' or how == 'crew' then return end
    if how == 'guest' or how == 'admitted' or how == 'open' or how == 'unlocked' then
        GuestBook[propertyId] = GuestBook[propertyId] or {}
        local book = GuestBook[propertyId]
        book[#book + 1] = {
            account = account, name = GetPlayerName(player) or account,
            message = ('Visited (%s)'):format(how), at = Ctx.now(),
        }
        while #book > MAX_GUESTBOOK do table.remove(book, 1) end
        MySQL.insert('INSERT INTO property_guestbook (property_id, visitor_account, visitor_name, message, visited_at) VALUES (?, ?, ?, ?, ?)',
            { propertyId, account, book[#book].name, book[#book].message, book[#book].at }, logErr('guestbook'))
    end
end

function HouseCustom.onRelease(propertyId)
    Custom[propertyId] = nil
    GuestBook[propertyId] = nil
    Mailbox[propertyId] = nil
    PendingRing[propertyId] = nil
    MySQL.update('DELETE FROM property_custom WHERE property_id = ?', { propertyId }, logErr('release custom'))
    MySQL.update('DELETE FROM property_guestbook WHERE property_id = ?', { propertyId }, logErr('release guestbook'))
    MySQL.update('DELETE FROM property_mailbox WHERE property_id = ?', { propertyId }, logErr('release mailbox'))
end

local function furnitureRows(propertyId)
    -- objects is a runtime export, not a separately started resource.
    local owner = 'property:' .. propertyId
    local bucket = Ctx.Buckets[propertyId]
    local out = {}
    for _, p in ipairs(exports.objects:GetByOwner(owner)) do
        if p.bucket == bucket and p.persistent and type(p.state) == 'table' and p.state.furniture then
            out[#out + 1] = {
                furniture = p.state.furniture,
                coords = { p.coords[1], p.coords[2], p.coords[3] },
                rot = p.rot[3] or 0,
                paid = tonumber(p.state.paid) or 0,
                model = p.model,
                state = p.state,
            }
        end
    end
    return out
end

local function furnitureCount(propertyId)
    return #furnitureRows(propertyId)
end

local function buildLimit()
    return math.max(1, math.min(48, tonumber(GetConvar('build_limit', '40')) or 40))
end

function HouseCustom.pack(propertyId, viewerAccount, base)
    if not Ctx then return base end
    local c = customOf(propertyId)
    local o = Ctx.Owners[propertyId]
    if not o then return base end
    base.customName = displayName(propertyId)
    base.lightingMood = c.lightingMood
    base.partyMode = c.partyMode
    base.furnitureCount = furnitureCount(propertyId)
    base.furnitureLimit = buildLimit()
    if viewerAccount and o.owner == viewerAccount then
        base.interiorStyle = c.interiorStyle
        base.styleOptions = styleCatalog(propertyId)
        base.guestBook = GuestBook[propertyId] or {}
        base.mailbox = Mailbox[propertyId] or {}
        base.mailboxUnread = 0
        for _, m in ipairs(base.mailbox) do
            if not m.read then base.mailboxUnread = base.mailboxUnread + 1 end
        end
        local templates = {}
        for tid, t in pairs(Templates) do
            if t.owner == viewerAccount then
                templates[#templates + 1] = { id = tid, name = t.name, interior = t.interior, createdAt = t.createdAt }
            end
        end
        table.sort(templates, function(a, b) return (a.createdAt or 0) > (b.createdAt or 0) end)
        base.layoutTemplates = templates
        local ring = PendingRing[propertyId]
        if ring then base.doorbell = ring end
    end
    return base
end

local function ownerOnly(player, propertyId)
    if not Ctx then return false, 'not ready' end
    if not Ctx.IsOwner(player, propertyId) then return false, 'not yours' end
    return true
end

function HouseCustom.setDisplayName(player, propertyId, name)
    local ok, err = ownerOnly(player, propertyId)
    if not ok then return false, err end
    name = tostring(name or ''):sub(1, 48)
    if name == '' then name = nil end
    customOf(propertyId).displayName = name
    saveCustom(propertyId)
    HouseCustom.syncBucket(propertyId)
    return true
end

function HouseCustom.setInteriorStyle(player, propertyId, styleId)
    local ok, err = ownerOnly(player, propertyId)
    if not ok then return false, err end
    styleId = styleId and tostring(styleId) or nil
    if styleId == '' then styleId = nil end
    if styleId and not entitySetForStyle(propertyId, styleId) then
        return false, 'style not allowed for this interior'
    end
    customOf(propertyId).interiorStyle = styleId
    saveCustom(propertyId)
    local es = entitySetForStyle(propertyId, styleId)
    print(('house_custom: property %s style=%s entity_set=%s (dev=%s)'):format(
        propertyId, tostring(styleId), tostring(es), tostring(devStyles())))
    HouseCustom.syncBucket(propertyId)
    return true
end

function HouseCustom.setLightingMood(player, propertyId, mood)
    local ok, err = ownerOnly(player, propertyId)
    if not ok then return false, err end
    mood = tostring(mood or 'day')
    if not MOODS[mood] then return false, 'mood must be day, evening or party' end
    customOf(propertyId).lightingMood = mood
    saveCustom(propertyId)
    HouseCustom.syncBucket(propertyId)
    return true
end

function HouseCustom.setPartyMode(player, propertyId, on, channel)
    local ok, err = ownerOnly(player, propertyId)
    if not ok then return false, err end
    local c = customOf(propertyId)
    c.partyMode = on and true or false
    c.partyChannel = math.max(1, math.min(6, math.floor(tonumber(channel) or c.partyChannel or 1)))
    if c.partyMode then
        Ctx.settingsOf(propertyId).openHouse = true
        Ctx.saveSettings(propertyId)
        TriggerEvent('housePartyStarted', propertyId, player, {
            name = displayName(propertyId),
            channel = c.partyChannel,
        })
    end
    saveCustom(propertyId)
    HouseCustom.syncBucket(propertyId)
    return true
end

local function cataloguePrice(furnitureId)
    if GetResourceState('lisan-build') ~= 'started' then return 0 end
    local ok, price = pcall(function()
        local file = LoadResourceFile('lisan-build', 'data/furniture.json')
        local data = json.decode(file or '[]')
        for _, item in ipairs(type(data) == 'table' and data or {}) do
            if item.id == furnitureId then return math.floor(tonumber(item.price) or 0) end
        end
        return 0
    end)
    return ok and price or 0
end

function HouseCustom.saveTemplate(player, propertyId, templateName, saved)
    local ok, err = ownerOnly(player, propertyId)
    if not ok then return false, err end
    if Ctx.GetInside(player) ~= propertyId then return false, 'go inside first' end
    templateName = tostring(templateName or ''):sub(1, 40)
    if templateName == '' then return false, 'name the template' end
    local account = Ctx.playerAccount(player)
    local layout = furnitureRows(propertyId)
    local def = Ctx.Props[propertyId]
    local interior = def and def.interior or ''
    local layoutJson = json.encode(layout)
    MySQL.insert('INSERT INTO property_layout_templates (owner, name, interior, layout_json, created_at) VALUES (?, ?, ?, ?, ?)',
        { account, templateName, interior, layoutJson, Ctx.now() },
        function(id, e)
            if e or not id then
                if saved then saved(nil, e or 'Could not save template') end
                return
            end
            Templates[id] = { owner = account, name = templateName, interior = interior, layoutJson = layoutJson, createdAt = Ctx.now() }
            if saved then saved({ ok = true, info = { id = id, pieceCount = #layout } }) end
        end)
    return true, nil, { pieceCount = #layout }
end

local function layoutCost(layout)
    local total = 0
    for _, row in ipairs(layout or {}) do
        total = total + (tonumber(row.paid) or cataloguePrice(row.furniture))
    end
    return total
end

function HouseCustom.loadTemplate(player, targetPropertyId, templateId, cb)
    cb = cb or function() end
    local ok, err = ownerOnly(player, targetPropertyId)
    if not ok then cb(false, err) return false, err end
    templateId = tonumber(templateId)
    local tpl = templateId and Templates[templateId]
    if not tpl or tpl.owner ~= Ctx.playerAccount(player) then cb(false, 'unknown template') return false, 'unknown template' end
    if Ctx.GetInside(player) ~= targetPropertyId then cb(false, 'go inside first') return false, 'go inside first' end
    local layout = json.decode(tpl.layoutJson or '[]')
    if type(layout) ~= 'table' then cb(false, 'bad template') return false, 'bad template' end
    local curCost = layoutCost(furnitureRows(targetPropertyId))
    local newCost = layoutCost(layout)
    local delta = newCost - curCost
    local function applyLayout()
        local owner = 'property:' .. targetPropertyId
        local bucket = Ctx.Buckets[targetPropertyId]
        for _, p in ipairs(exports.objects:GetByOwner(owner)) do
            if p.bucket == bucket and p.state and p.state.furniture then
                exports.objects:Remove(p.id)
            end
        end
        for _, row in ipairs(layout) do
            local st = type(row.state) == 'table' and row.state or {}
            st.furniture = row.furniture
            st.paid = tonumber(row.paid) or cataloguePrice(row.furniture)
            exports.objects:Create(row.model, row.coords, { 0, 0, row.rot or 0 }, {
                owner = owner, bucket = bucket, persistent = true, state = st,
            })
        end
        exports.objects:RefreshPlayer(player)
        return true
    end
    if delta <= 0 then
        local aok, aerr = applyLayout()
        cb(aok, aerr)
        return aok, aerr
    end
    Ctx.RemoveMoney(player, 'bank', delta, Ctx.nextRequest('layout', Ctx.playerAccount(player)), function(_, e)
        if e then cb(false, Ctx.moneyErr(e)) return end
        local aok, aerr = applyLayout()
        cb(aok, aerr)
    end)
    return nil, 'charging'
end

local function randomCode()
    local chars = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789'
    local out = {}
    for i = 1, 8 do
        local n = math.random(1, #chars)
        out[i] = chars:sub(n, n)
    end
    return table.concat(out)
end

function HouseCustom.shareTemplate(player, templateId)
    templateId = tonumber(templateId)
    local tpl = templateId and Templates[templateId]
    local account = Ctx.playerAccount(player)
    if not tpl or tpl.owner ~= account then return false, 'unknown template' end
    local code = randomCode()
    while Codes[code] do code = randomCode() end
    Codes[code] = templateId
    MySQL.insert('INSERT INTO property_layout_codes (code, template_id, owner, created_at) VALUES (?, ?, ?, ?)',
        { code, templateId, account, Ctx.now() }, logErr('layout code'))
    return true, nil, { code = code }
end

function HouseCustom.importLayoutCode(player, targetPropertyId, code, cb)
    code = tostring(code or ''):upper()
    local templateId = Codes[code]
    if not templateId then
        if cb then cb(false, 'invalid layout code') end
        return false, 'invalid layout code'
    end
    return HouseCustom.loadTemplate(player, targetPropertyId, templateId, cb)
end

function HouseCustom.signGuestBook(player, propertyId, message)
    if Ctx.GetInside(player) ~= propertyId then return false, 'go inside first' end
    local account = Ctx.playerAccount(player)
    if not account then return false, 'unknown player' end
    if Ctx.IsOwner(player, propertyId) or Ctx.HasKey(player, propertyId) then return false, 'residents do not sign' end
    message = tostring(message or ''):sub(1, 120)
    GuestBook[propertyId] = GuestBook[propertyId] or {}
    local book = GuestBook[propertyId]
    book[#book + 1] = {
        account = account, name = GetPlayerName(player) or account, message = message, at = Ctx.now(),
    }
    while #book > MAX_GUESTBOOK do table.remove(book, 1) end
    MySQL.insert('INSERT INTO property_guestbook (property_id, visitor_account, visitor_name, message, visited_at) VALUES (?, ?, ?, ?, ?)',
        { propertyId, account, book[#book].name, message, book[#book].at }, logErr('guestbook'))
    return true
end

function HouseCustom.mailboxDeliver(propertyId, entry)
    Mailbox[propertyId] = Mailbox[propertyId] or {}
    local box = Mailbox[propertyId]
    while #box >= MAX_MAILBOX do table.remove(box, 1) end
    entry.at = entry.at or Ctx.now()
    MySQL.insert([[INSERT INTO property_mailbox (property_id, kind, from_name, body, item_id, item_count, created_at)
        VALUES (?, ?, ?, ?, ?, ?, ?)]],
        { propertyId, entry.kind or 'message', entry.fromName or 'Delivery', entry.body or '',
            entry.itemId or '', entry.itemCount or 0, entry.at },
        function(id)
            if id then
                entry.id = id
                box[#box + 1] = entry
                local owner = Ctx.Owners[propertyId]
                if owner then
                    local pid = Ctx.onlineByAccount(owner.owner)
                    if pid then
                        TriggerClientEvent('lisan-phone:notify', pid, {
                            kind = 'property', title = 'Mailbox', body = displayName(propertyId),
                        })
                    end
                end
            end
        end)
end

function HouseCustom.onRing(propertyId, visitorId, visitorName)
    PendingRing[propertyId] = { visitorId = visitorId, visitorName = visitorName, atMs = GetGameTimer() }
    Ctx.notifyResidents(propertyId, {
        kind = 'doorbell', property = propertyId, title = displayName(propertyId),
        from = visitorName, fromId = visitorId, actions = true,
    })
end

function HouseCustom.doorbellRespond(player, propertyId, visitorId, allow)
    propertyId = tostring(propertyId or '')
    visitorId = tonumber(visitorId)
    if not Ctx.HasKey(player, propertyId) then return false, 'you have no key' end
    local pending = PendingRing[propertyId]
    if not pending or pending.visitorId ~= visitorId then return false, 'no pending ring' end
    PendingRing[propertyId] = nil
    if not allow then return true end
    return Ctx.LetIn(player, propertyId, visitorId)
end

function HouseCustom.phone(src, method, args, cb)
    args = type(args) == 'table' and args or {}
    local id = tostring(args.id or '')
    local account = Ctx.playerAccount(src)
    if not account then return cb(nil, 'unknown player') end
    local function result(ok, err, extra)
        if ok then cb({ ok = true, extra and extra or nil }) else cb(nil, err) end
    end
    if method == 'homes.custom.get' then
        local p = Ctx.packProperty(id, account)
        if not p then return cb(nil, 'unknown property') end
        cb({ property = HouseCustom.pack(id, account, p) })
    elseif method == 'homes.custom.name' then
        result(HouseCustom.setDisplayName(src, id, args.name))
    elseif method == 'homes.custom.style' then
        result(HouseCustom.setInteriorStyle(src, id, args.style))
    elseif method == 'homes.custom.lighting' then
        result(HouseCustom.setLightingMood(src, id, args.mood))
    elseif method == 'homes.custom.party' then
        result(HouseCustom.setPartyMode(src, id, args.on, args.channel))
    elseif method == 'homes.custom.template.save' then
        local ok, err = HouseCustom.saveTemplate(src, id, args.name, cb)
        if not ok then cb(nil, err) end
    elseif method == 'homes.custom.template.load' then
        HouseCustom.loadTemplate(src, id, args.templateId, function(ok, err) result(ok, err) end)
    elseif method == 'homes.custom.template.import' then
        HouseCustom.importLayoutCode(src, id, args.code, function(ok, err) result(ok, err) end)
    elseif method == 'homes.custom.template.share' then
        local ok, err, info = HouseCustom.shareTemplate(src, args.templateId)
        if ok then cb({ ok = true, code = info and info.code }) else cb(nil, err) end
    elseif method == 'homes.custom.guestbook' then
        result(HouseCustom.signGuestBook(src, id, args.message))
    elseif method == 'homes.custom.doorbell.letin' then
        result(HouseCustom.doorbellRespond(src, id, args.visitorId, true))
    elseif method == 'homes.custom.doorbell.ignore' then
        result(HouseCustom.doorbellRespond(src, id, args.visitorId, false))
    elseif method == 'homes.custom.light.object' then
        local ok, err = ownerOnly(src, id)
        if not ok then return cb(nil, err) end
        if Ctx.GetInside(src) ~= id then return cb(nil, 'go inside first') end
        local objectId = tonumber(args.objectId)
        local preset = tostring(args.preset or 'warm')
        local allowed = { warm = true, cool = true, daylight = true, candle = true, party = true }
        if not allowed[preset] then return cb(nil, 'bad light preset') end
        local prop = exports.objects:Get(objectId)
        if not prop or prop.owner ~= 'property:' .. id then return cb(nil, 'not your furniture') end
        exports.objects:SetState(objectId, 'lp', preset)
        exports.objects:SetState(objectId, 'lit', true)
        TriggerClientEvent('lisan-furniture:light', -1, objectId, true, preset)
        cb({ ok = true })
    elseif method == 'homes.custom.art.set' then
        local ok, err = ownerOnly(src, id)
        if not ok then return cb(nil, err) end
        local objectId = tonumber(args.objectId)
        local imageId = tostring(args.imageId or ''):sub(1, 48)
        if imageId == '' then return cb(nil, 'image id required') end
        local prop = exports.objects:Get(objectId)
        if not prop or prop.owner ~= 'property:' .. id then return cb(nil, 'not your furniture') end
        exports.objects:SetState(objectId, 'img', imageId)
        cb({ ok = true })
    elseif method == 'homes.custom.mailbox.claim' then
        if not Ctx.IsOwner(src, id) then return cb(nil, 'not yours') end
        local box = Mailbox[id] or {}
        local entry = box[tonumber(args.mailId)]
        if not entry then return cb(nil, 'nothing there') end
        if entry.kind == 'parcel' and entry.itemId and entry.itemCount > 0 then
            exports.vimp:AddItem(src, entry.itemId, entry.itemCount, Ctx.nextRequest('mailbox', account), function(ok, e)
                if not ok then return cb(nil, e) end
                MySQL.update('DELETE FROM property_mailbox WHERE id = ?', { entry.id }, logErr('mailbox'))
                for i, m in ipairs(box) do if m.id == entry.id then table.remove(box, i) break end end
                cb({ ok = true })
            end)
        else
            MySQL.update('DELETE FROM property_mailbox WHERE id = ?', { entry.id }, logErr('mailbox'))
            cb({ ok = true })
        end
    else
        return false
    end
    return true
end

exports('MailboxDeliver', function(propertyId, entry) HouseCustom.mailboxDeliver(propertyId, entry) end)
exports('GetDisplayName', displayName)