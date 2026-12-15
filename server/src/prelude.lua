-- VI:MP's FiveM-compatible scripting layer, run in every resource's Lua state before its scripts.
-- The host (Rust) gives `__host` (primitives) and `msgpack`; this builds the FiveM API on them:
-- the scheduler (CreateThread, Wait, SetTimeout, promises), events, exports, commands, convars,
-- state bags, vectors and function references. Shared by the server and, later, vimp.asi.

local host = __host
__host = nil
local RES = host.resource_name()
local IS_SERVER = host.is_server()

if IS_SERVER then
    function GetMoney(player, wallet, cb)
        host.money('get', player, wallet, 0, 0, '', cb)
    end
    function AddMoney(player, wallet, amount, request, cb)
        host.money('add', player, wallet, amount, 0, request, cb)
    end
    function RemoveMoney(player, wallet, amount, request, cb)
        host.money('remove', player, wallet, amount, 0, request, cb)
    end
    function TransferMoney(player, recipient, wallet, amount, request, cb)
        host.money('transfer', player, wallet, amount, recipient, request, cb)
    end
    function LaunderMoney(player, amount, basisPoints, request, cb)
        host.money('launder', player, 'dirty', amount, basisPoints, request, cb)
    end
    -- By account key (a player's license key, `name:<name>`, or a script's own such as `business:<id>`): works
    -- whether or not the owner is online. Same request-id rules and callbacks as the player functions.
    function GetPlayerAccount(player)
        return host.account(math.floor(tonumber(player) or 0))
    end
    function GetAccountMoney(account, wallet, cb)
        host.money_account('get', tostring(account), wallet, 0, 0, nil, nil, '', cb)
    end
    function AddAccountMoney(account, wallet, amount, request, cb)
        host.money_account('add', tostring(account), wallet, amount, 0, nil, nil, request, cb)
    end
    function RemoveAccountMoney(account, wallet, amount, request, cb)
        host.money_account('remove', tostring(account), wallet, amount, 0, nil, nil, request, cb)
    end
    function TransferAccountMoney(account, recipient, wallet, amount, request, cb)
        host.money_account('move', tostring(account), wallet, amount, 0, tostring(recipient), wallet, request, cb)
    end
    function MoveAccountMoney(account, wallet, recipient, recipientWallet, amount, request, cb)
        host.money_account('move', tostring(account), wallet, amount, 0, tostring(recipient), recipientWallet, request, cb)
    end
    function LaunderAccountMoney(account, amount, basisPoints, request, cb)
        host.money_account('launder', tostring(account), 'dirty', amount, basisPoints, nil, nil, request, cb)
    end
    function __vimp_db_call(method, query, parameters, cb, invoker)
        host.sql(method, query, parameters, cb, invoker)
    end
    function __vimp_invoke_cb(cb, ...)
        return cb(...)
    end
end

-- ---- vectors ---------------------------------------------------------------------------------
local vec_mt = {}
local names = { x = 1, y = 2, z = 3, w = 4 }
local function mkvec(n, ...)
	local v = { ... }
	for i = 1, n do v[i] = tonumber(v[i]) or 0.0 end
	return setmetatable(v, vec_mt[n])
end
local function vop(op)
	return function(a, b)
		local n = type(a) == 'table' and rawlen(a) or rawlen(b)
		local r = {}
		for i = 1, n do
			local x, y = a, b
			if type(a) == 'table' then x = rawget(a, i) or 0.0 end
			if type(b) == 'table' then y = rawget(b, i) or 0.0 end
			r[i] = op(x, y)
		end
		return mkvec(n, table.unpack(r, 1, n))
	end
end
for n = 2, 4 do
	vec_mt[n] = {
		__vimp_vec = n,
		__index = function(v, k)
			local i = names[k]
			if i and i <= n then return rawget(v, i) end
			if k == 'xy' then return mkvec(2, v[1], v[2]) end
			if k == 'xyz' and n >= 3 then return mkvec(3, v[1], v[2], v[3]) end
			return nil
		end,
		__newindex = function(v, k, val)
			local i = names[k]
			if i and i <= n then rawset(v, i, val) end
		end,
		__add = vop(function(a, b) return a + b end),
		__sub = vop(function(a, b) return a - b end),
		__mul = vop(function(a, b) return a * b end),
		__div = vop(function(a, b) return a / b end),
		__unm = function(v)
			local r = {}
			for i = 1, n do r[i] = -rawget(v, i) end
			return mkvec(n, table.unpack(r, 1, n))
		end,
		__len = function(v)
			local s = 0
			for i = 1, n do s = s + rawget(v, i) ^ 2 end
			return math.sqrt(s)
		end,
		__eq = function(a, b)
			for i = 1, n do if rawget(a, i) ~= rawget(b, i) then return false end end
			return true
		end,
		__tostring = function(v)
			local p = {}
			for i = 1, n do p[i] = tostring(rawget(v, i)) end
			return ('vector%d(%s)'):format(n, table.concat(p, ', '))
		end,
	}
end
-- CfxLua (third_party/cfxlua) has vectors as a type of its own, FiveM's: these are for a plain Lua.
if not _VERSION:find('LuaGLM', 1, true) then
	function vector2(x, y) return mkvec(2, x, y) end
	function vector3(x, y, z)
		if type(x) == 'table' then return mkvec(3, x[1], x[2], x[3]) end
		return mkvec(3, x, y or x, z or x)
	end
	function vector4(x, y, z, w) return mkvec(4, x, y, z, w) end
	vec = vector3
end

-- ---- the scheduler -----------------------------------------------------------------------------
-- A thread: a coroutine, when it wakes, and the `source` it ran with.
local threads = {}
local current = nil

local function step(t, ...)
	local prev = current
	current = t
	source = t.src
	local ok, res = coroutine.resume(t.co, ...)
	current = prev
	source = prev and prev.src or nil
	if not ok then
		host.error(debug.traceback(t.co, tostring(res)))
		return
	end
	if coroutine.status(t.co) ~= 'dead' then
		t.wake = host.now() + (tonumber(res) or 0)
		threads[#threads + 1] = t
	end
end

local function spawn(fn, src, ...)
	step({ co = coroutine.create(fn), src = src, wake = 0 }, ...)
end

Citizen = {}
function Citizen.CreateThread(fn) spawn(fn, nil) end
function Citizen.CreateThreadNow(fn) spawn(fn, nil) end
function Citizen.Wait(ms)
	if not current or coroutine.running() ~= current.co then
		error('Wait() outside a thread: use CreateThread', 2)
	end
	coroutine.yield(ms or 0)
end
function Citizen.SetTimeout(ms, fn)
	spawn(function()
		Citizen.Wait(ms)
		fn()
	end, nil)
end
function Citizen.Trace(s) host.print(tostring(s)) end
CreateThread = Citizen.CreateThread
CreateThreadNow = Citizen.CreateThreadNow
Wait = Citizen.Wait
SetTimeout = Citizen.SetTimeout

-- The host calls this every tick: wake the threads that are due.
function __vimp_tick()
	local now = host.now()
	local due, keep = {}, {}
	for _, t in ipairs(threads) do
		if t.wake <= now then due[#due + 1] = t else keep[#keep + 1] = t end
	end
	threads = keep
	for _, t in ipairs(due) do step(t) end
end

-- promises (the subset resources use)
promise = {}
promise.__index = promise
function promise.new() return setmetatable({ state = 0 }, promise) end
function promise:resolve(v)
	if self.state == 0 then self.state, self.value = 1, v end
end
function promise:reject(e)
	if self.state == 0 then self.state, self.value = 2, e end
end
function promise:next(f)
	CreateThread(function()
		local v = Citizen.Await(self)
		f(v)
	end)
end
function Citizen.Await(p)
	while p.state == 0 do Citizen.Wait(0) end
	if p.state == 2 then error(p.value, 2) end
	return p.value
end

-- ---- function references -------------------------------------------------------------------------
-- A function passed to another resource (or over the network) travels as "resource:id".
local refs, nextRef = {}, 0
function __vimp_reffunc(fn)
	nextRef = nextRef + 1
	refs[nextRef] = fn
	return RES .. ':' .. nextRef
end
function __vimp_callref(id, payload)
	local fn = refs[tonumber(id)]
	if not fn then error('no such function reference ' .. tostring(id)) end
	return msgpack.pack_args(fn(msgpack.unpack_args(payload)))
end
local ref_mt = {
	__call = function(self, ...)
		return msgpack.unpack_args(host.call_ref(self.__cfx_functionReference, msgpack.pack_args(...)))
	end,
}
function __vimp_makeref(r)
	local res, id = r:match('^(.*):(%d+)$')
	if res == RES then return refs[tonumber(id)] end
	return setmetatable({ __cfx_functionReference = r }, ref_mt)
end

-- ---- events --------------------------------------------------------------------------------------
local handlers, netSafe, nextKey = {}, {}, 0
local invoking = nil

function AddEventHandler(name, fn)
	nextKey = nextKey + 1
	handlers[name] = handlers[name] or {}
	handlers[name][#handlers[name] + 1] = { key = nextKey, fn = fn }
	return { key = nextKey, name = name }
end
function RemoveEventHandler(h)
	local list = h and handlers[h.name]
	if not list then return end
	for i, e in ipairs(list) do
		if e.key == h.key then table.remove(list, i) return end
	end
end
function RegisterNetEvent(name, fn)
	netSafe[name] = true
	if fn then return AddEventHandler(name, fn) end
end
RegisterServerEvent = RegisterNetEvent
AddNetEventHandler = RegisterNetEvent

-- The host: event `name` with packed arguments. `src`: the player it came from (net events) or nil.
function __vimp_dispatch(name, payload, src, fromNet, invoker)
	if fromNet and not netSafe[name] then return 0 end
	local list = handlers[name]
	if not list or #list == 0 then return 0 end
	local args = table.pack(msgpack.unpack_args(payload))
	local prevInv = invoking
	invoking = invoker
	local snap = { table.unpack(list) }
	for _, h in ipairs(snap) do
		spawn(function() h.fn(table.unpack(args, 1, args.n)) end, src)
	end
	invoking = prevInv
	return #snap
end

function TriggerEvent(name, ...)
	host.trigger_local(name, msgpack.pack_args(...))
end

function GetInvokingResource()
	if invoking == RES then return nil end
	return invoking
end

if IS_SERVER then
	function TriggerClientEvent(name, target, ...)
		host.trigger_client(name, tostring(target), msgpack.pack_args(...))
	end
	function TriggerClientEventInternal(name, target, payload, len)
		host.trigger_client(name, tostring(target), payload)
	end
	TriggerLatentClientEvent = function(name, target, bps, ...) TriggerClientEvent(name, target, ...) end
else
	function TriggerServerEvent(name, ...)
		host.trigger_server(name, msgpack.pack_args(...))
	end
	TriggerLatentServerEvent = function(name, bps, ...) TriggerServerEvent(name, ...) end
end

-- ---- exports -------------------------------------------------------------------------------------
local myExports = {}
function __vimp_export(name, payload, invoker)
	local fn = myExports[name]
	if not fn then error(('no such export %s in resource %s'):format(name, RES)) end
	local prev = invoking
	invoking = invoker
	-- In a coroutine of ours: an export may Wait (FiveM allows it). If it does, it carries on as a
	-- thread here and the caller gets no results.
	local t = { co = coroutine.create(fn), src = source, wake = 0 }
	local args = table.pack(msgpack.unpack_args(payload))
	local prevCur = current
	current = t
	local r = table.pack(coroutine.resume(t.co, table.unpack(args, 1, args.n)))
	current = prevCur
	invoking = prev
	if not r[1] then error(debug.traceback(t.co, tostring(r[2])), 0) end
	if coroutine.status(t.co) ~= 'dead' then
		t.wake = host.now() + (tonumber(r[2]) or 0)
		threads[#threads + 1] = t
		return msgpack.pack_args()
	end
	return msgpack.pack_args(table.unpack(r, 2, r.n))
end
-- This build exposes one ordered list of item/variant hashes, including props.
-- Lua arrays start at 1. The native-style position argument starts at 0.
local function outfit(ped)
    local bytes = host.outfit(tonumber(ped) or 0)
    if not bytes then return nil end
    local pieces = {}
    for pos = 1, #bytes, 8 do
        local item, variant = string.unpack('<I4I4', bytes, pos)
        pieces[#pieces+1] = {item=item, variant=variant}
    end
    return pieces
end
local function dress(ped, pieces)
    if type(pieces) ~= 'table' or #pieces < 1 or #pieces > 72 then return false end
    local parts = {}
    for i = 1, #pieces do
        local p = pieces[i]
        if type(p) ~= 'table' then return false end
        local item, variant = math.tointeger(p.item), math.tointeger(p.variant or 0)
        if not item or not variant or item & 0xffffffff == 0 then return false end
        parts[i] = string.pack('<I4I4', item & 0xffffffff, variant & 0xffffffff)
    end
    return host.outfit(tonumber(ped) or 0, table.concat(parts)) ~= nil
end
function GetPedDrawableVariation(ped, pos)
    local piece = (outfit(ped) or {})[pos+1]
    return piece and piece.item or -1
end
function GetPedTextureVariation(ped, pos)
    local piece = (outfit(ped) or {})[pos+1]
    return piece and piece.variant or -1
end
function SetPedComponentVariation(ped, pos, item, variant)
    local pieces = outfit(ped) or {}
    if pos < 0 or pos > #pieces or pos % 1 ~= 0 then return false end
    pieces[pos+1] = {item=item, variant=variant}
    return dress(ped, pieces)
end
GetPedPropIndex, GetPedPropTextureIndex = GetPedDrawableVariation, GetPedTextureVariation
SetPedPropIndex = SetPedComponentVariation
function ClearPedProp(ped, pos)
    local pieces = outfit(ped) or {}
    if pos < 0 or pos >= #pieces then return false end
    table.remove(pieces, pos+1)
    return dress(ped, pieces)
end
local proxies = {}
if IS_SERVER then
    GetPlayerOutfit, SetPlayerOutfit = outfit, dress
end
exports = setmetatable({}, {
	__call = function(_, name, fn) myExports[name] = fn end,
	__index = function(_, res)
		if proxies[res] then return proxies[res] end
		local proxy
		proxy = setmetatable({}, {
			__index = function(_, fname)
				return function(first, ...)
					local args = table.pack(...)
					if first ~= proxy then args = table.pack(first, ...) end
					if not IS_SERVER and res == 'objects' and fname == 'GetByOwner' then
						local rows = host.placed(args[1])
						for i, v in ipairs(rows) do
							rows[i] = {id=v[1], entity=v[2], owner=v[3], state=v[4]}
						end
						return rows
					end
					if IS_SERVER and res == 'objects' then
						if fname == 'Create' or fname == 'Move' then
							for i = 2, 3 do
								local v = args[i]
								if type(v) == 'vector3' then args[i] = {v.x, v.y, v.z} end
							end
						end
						return host.objects[fname](table.unpack(args, 1, args.n))
					end
					if IS_SERVER and res == 'places' and host.places and host.places[fname] then
						return host.places[fname](table.unpack(args, 1, args.n))
					end
					if IS_SERVER and res == 'vimp' then
						if host.inventory and host.inventory[fname] then return host.inventory[fname](table.unpack(args, 1, args.n)) end
						if host.garage and host.garage[fname] then return host.garage[fname](table.unpack(args, 1, args.n)) end
						if host.crews and host.crews[fname] then return host.crews[fname](table.unpack(args, 1, args.n)) end
						if fname == 'GetPlayerOutfit' then return outfit(args[1]) end
						if fname == 'SetPlayerOutfit' then return dress(args[1], args[2]) end
					end
					if res == RES then
						local fn = myExports[fname]
						if not fn then error(('no such export %s in resource %s'):format(fname, res), 2) end
						return fn(table.unpack(args, 1, args.n))
					end
					return msgpack.unpack_args(host.call_export(res, fname, msgpack.pack_args(table.unpack(args, 1, args.n))))
				end
			end,
		})
		proxies[res] = proxy
		return proxy
	end,
})

-- ---- commands --------------------------------------------------------------------------------------
local commands = {}
function RegisterCommand(name, fn, restricted)
	commands[name:lower()] = fn
	host.register_command(name:lower(), restricted and true or false)
end
function __vimp_command(name, src, raw)
	local fn = commands[name]
	if not fn then return end
	local args = {}
	for w in raw:gmatch('%S+') do args[#args + 1] = w end
	table.remove(args, 1)
	spawn(function() fn(src, args, raw) end, src)
end
function ExecuteCommand(line) host.execute(line) end

-- ---- convars ---------------------------------------------------------------------------------------
function GetConvar(name, def) return host.get_convar(name) or def end
function GetConvarInt(name, def)
	local v = tonumber(host.get_convar(name))
	if v then return math.floor(v) end
	return def
end
function GetConvarFloat(name, def) return tonumber(host.get_convar(name)) or def end
function GetConvarBool(name, def)
	local v = host.get_convar(name)
	if v == nil then return def end
	return v == 'true' or v == '1'
end
if IS_SERVER then
	function SetConvar(name, v) host.set_convar(name, tostring(v), false) end
	function SetConvarReplicated(name, v) host.set_convar(name, tostring(v), true) end
	SetConvarServerInfo = SetConvarReplicated
end

-- ---- state bags ------------------------------------------------------------------------------------
local bags = {}
local function bag(name)
	if bags[name] then return bags[name] end
	local b = {}
	local methods = {
		set = function(self, k, v, replicated)
			host.state_set(name, k, msgpack.pack(v), replicated ~= false)
		end,
	}
	setmetatable(b, {
		__index = function(_, k)
			if methods[k] then return methods[k] end
			local p = host.state_get(name, k)
			if p == nil then return nil end
			return msgpack.unpack(p)
		end,
		__newindex = function(_, k, v) host.state_set(name, k, msgpack.pack(v), true) end,
	})
	bags[name] = b
	return b
end
GlobalState = bag('global')
function Player(id) return { state = bag('player:' .. tostring(id)) } end
function Entity(id) return { state = bag('entity:' .. tostring(id)) } end
if not IS_SERVER then
	LocalPlayer = Player(host.my_server_id())
end

local stateHandlers, nextState = {}, 0
function AddStateBagChangeHandler(key, filter, fn)
	nextState = nextState + 1
	stateHandlers[nextState] = { key = key, filter = filter, fn = fn }
	return nextState
end
function RemoveStateBagChangeHandler(id) stateHandlers[id] = nil end
function __vimp_statechange(bagName, key, payload, replicated)
	local value = msgpack.unpack(payload)
	for _, h in pairs(stateHandlers) do
		if (h.key == nil or h.key == '' or h.key == key) and (h.filter == nil or h.filter == '' or h.filter == bagName) then
			spawn(function() h.fn(bagName, key, value, 0, replicated) end, nil)
		end
	end
end
function GetPlayerFromStateBagName(name)
	local id = name:match('^player:(%d+)$')
	return id and tonumber(id) or 0
end
function GetEntityFromStateBagName(name)
	local id = name:match('^entity:(%d+)$')
	return id and tonumber(id) or 0
end

-- ---- players (server) -------------------------------------------------------------------------
-- On the server a player's ped is its id (the network id of its entity).
if IS_SERVER then
	function GetPlayers()
		local r = {}
		for i, id in ipairs(host.players()) do r[i] = tostring(id) end
		return r
	end
	function GetNumPlayerIndices() return #host.players() end
	function GetPlayerFromIndex(i)
		local id = host.players()[i + 1]
		return id and tostring(id) or nil
	end
	function GetPlayerName(id) return host.player_name(tonumber(id) or 0) end
	function GetPlayerStatus(id) return host.player_status(tonumber(id) or 0) end
	function GetPlayerPed(id) return tonumber(id) or 0 end
	function DoesEntityExist(ent) return host.player_pos(tonumber(ent) or 0) ~= nil end
	function GetEntityCoords(ent)
		local p = host.player_pos(tonumber(ent) or 0)
		if not p then return vector3(0.0, 0.0, 0.0) end
		return vector3(p[1], p[2], p[3])
	end
	function GetPlayerIdentifiers(id)
		local n = GetPlayerName(id)
		if not n then return {} end
		return { 'vimp:' .. n }
	end
	function GetPlayerIdentifier(id, i) return GetPlayerIdentifiers(id)[(i or 0) + 1] end
	function GetNumPlayerIdentifiers(id) return #GetPlayerIdentifiers(id) end
	function GetPlayerEndpoint(id) return host.player_endpoint(tonumber(id) or 0) end
	function GetPlayerPing(id) return 0 end
	function DropPlayer(id, reason) host.drop_player(tonumber(id) or 0, tostring(reason or '')) end
	-- Voice: a muted player's voice reaches no one (docs/VOICE.md).
	local muted = {}
	function MumbleSetPlayerMuted(id, m)
		id = tonumber(id) or 0
		muted[id] = m and true or nil
		host.voice_mute(id, m and true or false)
	end
	function MumbleIsPlayerMuted(id) return muted[tonumber(id) or 0] == true end
	-- Phone calls (docs/SOCIAL.md): players in the same call (a number, 0: none) hear each other at any distance
	-- and across routing buckets. Outgoing voice goes only to call participants.
	local calls = {}
	function SetPlayerVoiceCall(id, call)
		id = math.tointeger(tonumber(id) or 0) or 0
		call = math.tointeger(tonumber(call) or 0) or 0
		if call < 0 or call > 0xFFFFFFFF then call = 0 end
		calls[id] = call ~= 0 and call or nil
		host.voice_call(id, call)
	end
	function GetPlayerVoiceCall(id) return calls[tonumber(id) or 0] or 0 end
	function IsPlayerDowned(id) return host.is_downed(tonumber(id) or 0) end
	function IsPlayerCarried(id) return host.is_carried(tonumber(id) or 0) end
	function GetCarrier(id) return host.get_carrier(tonumber(id) or 0) end
	function RevivePlayer(id) host.revive(tonumber(id) or 0) end
	function FurnitureGrantAccess(propertyId, account) host.furniture_grant(tostring(propertyId or ''), tostring(account or '')) end
	function FurnitureCanUse(player, owner) return host.furniture_can_use(tonumber(player) or 0, tostring(owner or '')) end
	function FurnitureSetBed(player, objectId, propertyId, bucket, x, y, z, heading)
		host.furniture_set_bed(tonumber(player) or 0, math.tointeger(objectId) or 0, tostring(propertyId), math.tointeger(bucket) or 0, tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0, tonumber(heading) or 0)
	end
	function FurnitureClearBed(player) host.furniture_clear_bed(tonumber(player) or 0) end
	function FurnitureGetBed(player) return host.furniture_get_bed(tonumber(player) or 0) end
	function FurnitureGym(player, propertyId, gameDay) return host.furniture_gym(tonumber(player) or 0, tostring(propertyId), math.tointeger(gameDay) or 0) end
	function SetDownedEnabled(on) SetConvar('downed_enabled', (on == true or tonumber(on) == 1) and '1' or '0') end
	-- Routing buckets: separate worlds. Who is in one sees, hears and meets only what is in the same one; 0 is
	-- everyone's to start with. A player's entities go with them; a player's ped is the player.
	function SetPlayerRoutingBucket(id, bucket) host.set_bucket(math.tointeger(tonumber(id) or 0) or 0, math.tointeger(tonumber(bucket) or 0) or 0, true) end
	function GetPlayerRoutingBucket(id) return host.get_bucket(math.tointeger(tonumber(id) or 0) or 0) end
	function SetEntityRoutingBucket(ent, bucket) host.set_bucket(math.tointeger(tonumber(ent) or 0) or 0, math.tointeger(tonumber(bucket) or 0) or 0, false) end
	function GetEntityRoutingBucket(ent) return host.get_bucket(math.tointeger(tonumber(ent) or 0) or 0) end
	function SetRoutingBucketPopulationEnabled(bucket, enabled) host.bucket_population(math.tointeger(tonumber(bucket) or 0) or 0, enabled and true or false) end
	function SetRoutingBucketEntityLockdownMode(bucket, mode) host.bucket_lockdown(math.tointeger(tonumber(bucket) or 0) or 0, tostring(mode or 'inactive')) end
	function __vimp_prompts_add_for(target, spec) return host.prompts.add_for(target, spec) end
	function __vimp_prompts_remove(id) return host.prompts.remove(id) end
	if host.menu then
		function __vimp_menu_add(spec) return host.menu.Add(spec) end
		function __vimp_menu_clear() return host.menu.Clear() end
		function __vimp_menu_set_player(player, rows) return host.menu.SetPlayer(player, rows) end
		function __vimp_menu_clear_player(player) return host.menu.ClearPlayer(player) end
		function __vimp_menu_invalidate(target) return host.menu.Invalidate(target) end
		function __vimp_menu_invalidate_all() return host.menu.InvalidateAll() end
		function __vimp_menu_sync(target) return host.menu_sync(target) end
	end
	-- VI:MP: a bucket of the server's choosing, the same one for the same key (per resource) until released, never one
	-- another resource holds or anyone stands in. From 1000 up (routing::FIRST_ALLOCATED).
	function AllocateRoutingBucket(key) return host.alloc_bucket(tostring(key or '')) end
	function ReleaseRoutingBucket(bucket) return host.free_bucket(math.tointeger(tonumber(bucket) or 0) or 0) end
	-- Server-side teleport of a player (the ped of a player is its id): the game's own, as /tp.
	function SetEntityCoords(ent, x, y, z) host['goto'](math.tointeger(tonumber(ent) or 0) or 0, tonumber(x) or 0.0, tonumber(y) or 0.0, tonumber(z) or 0.0, 0.0, '') end
	-- Heading is in radians, as in poses, places and KIND_GOTO.
	function TeleportPlayer(id, x, y, z, heading, label)
		return host['goto'](math.tointeger(tonumber(id) or 0) or 0, tonumber(x) or 0.0, tonumber(y) or 0.0, tonumber(z) or 0.0, tonumber(heading) or 0.0, label and tostring(label) or '')
	end
end

-- ---- players, voice, keys, NUI (client) ----------------------------------------------------------
-- Player indices: ours is the game's own (GetPlayerIndex); another player's is 1000 + its server id
-- (the game has no index for them). Their peds are the ones VI:MP made.
if not IS_SERVER then
	function __vimp_prompt_add(spec) return host.prompt_add(spec) end
	function __vimp_prompt_remove(id) return host.prompt_remove(id) end
	-- FiveM's DeleteVehicle takes a pointer; here the handle (entities are 16-byte references in this game).
	function DeleteVehicle(car) return host.delete_vehicle(math.tointeger(tonumber(car) or 0) or 0) end
	local REMOTE = 1000
	local function nat(n) return host.native(n) end
	local function me() return host.my_server_id() end
	function PlayerId()
		local f = nat('GetPlayerIndex')
		return f and f() or 0
	end
	local function isMe(p) return p == -1 or p == PlayerId() end
	function GetPlayerServerId(p)
		if isMe(p) then return me() end
		if p >= REMOTE then return p - REMOTE end
		return 0
	end
	function GetPlayerFromServerId(id)
		if id == me() then return PlayerId() end
		if host.player_name(id) then return REMOTE + id end
		return -1
	end
	function GetActivePlayers()
		local r = { PlayerId() }
		for _, id in ipairs(host.players()) do r[#r + 1] = REMOTE + id end
		return r
	end
	function GetPlayerPed(p)
		if isMe(p) then return PlayerPedId() end
		if p >= REMOTE then return host.player_ped(p - REMOTE) or 0 end
		return 0
	end
	function GetPlayerName(p)
		if isMe(p) then return host.player_name(me()) end
		if p >= REMOTE then return host.player_name(p - REMOTE) end
		return nil
	end
	function NetworkIsPlayerActive(p) return isMe(p) or (p >= REMOTE and host.player_name(p - REMOTE) ~= nil) end
	NetworkIsPlayerConnected = NetworkIsPlayerActive
	function NetworkIsSessionStarted() return true end
	function NetworkIsInSpectatorMode() return false end
	function GetRenderingCam() return -1 end
	-- Holding INPUT_PUSH_TO_TALK (249) from a script talks (pma-voice's radio does it every frame).
	function SetControlNormal(_, control, value)
		if control == 249 and (value or 0) > 0 and host.voice_ptt then host.voice_ptt() end
	end
	function DisableControlAction() end
	function IsPlayerDead(p)
		if isMe(p) then
			local f = nat('IsPlayerDead')
			return f and f(PlayerId()) or false
		end
		return false
	end

	-- Voice (docs/VOICE.md). Scripts drive it as they drive FiveM's Mumble: the channel we are in,
	-- the channels we listen to, the voice target we talk to (channels and players), the distance
	-- we are heard at, and per-speaker volume and effects. What they set is kept here and handed
	-- to vimp.asi's voice once a frame (host.voice), when it changed. Until a script sets a voice
	-- target, vimp.asi talks to everyone near (its own proximity chat).
	-- proximitySet: false until a script sets a distance, so a resource that only sets a volume or an effect (a
	-- phone call) keeps the player's own voice_range for proximity chat.
	local voice = { proximity = 3.0, proximitySet = false, channel = 0, target = 0, targets = {}, listens = {},
		overrides = {}, submixes = {}, muted = false }
	__vimp_voice = voice
	local voiceDirty = false  -- only a resource that uses voice hands it over
	local function changed() voiceDirty = true end
	CreateThread(function()
		while true do
			if voiceDirty and host.voice then
				voiceDirty = false
				host.voice(voice)
			end
			Wait(0)
		end
	end)
	function MumbleIsConnected() return true end
	function MumbleSetServerAddress() end
	function MumbleSetVoiceTarget(t) voice.target = t; changed() end
	function MumbleClearVoiceTarget(t) voice.targets[t] = nil; changed() end
	local function tgt(t)
		voice.targets[t] = voice.targets[t] or { channels = {}, players = {} }
		changed()
		return voice.targets[t]
	end
	function MumbleClearVoiceTargetChannels(t) tgt(t).channels = {} end
	function MumbleClearVoiceTargetPlayers(t) tgt(t).players = {} end
	function MumbleAddVoiceTargetChannel(t, ch) tgt(t).channels[ch] = true end
	function MumbleRemoveVoiceTargetChannel(t, ch) tgt(t).channels[ch] = nil end
	function MumbleAddVoiceTargetPlayerByServerId(t, id) tgt(t).players[id] = true end
	function MumbleRemoveVoiceTargetPlayerByServerId(t, id) tgt(t).players[id] = nil end
	MumbleAddVoiceTargetPlayer = function(t, p) MumbleAddVoiceTargetPlayerByServerId(t, GetPlayerServerId(p)) end
	function MumbleSetVoiceChannel(ch) voice.channel = ch; changed() end
	function MumbleGetVoiceChannelFromServerId(id)
		if id == me() then return voice.channel end
		return Player(id).state.assignedChannel or 0
	end
	function MumbleAddVoiceChannelListen(ch) voice.listens[ch] = true; changed() end
	function MumbleRemoveVoiceChannelListen(ch) voice.listens[ch] = nil; changed() end
	function MumbleSetTalkerProximity(d) voice.proximity = d; voice.proximitySet = true; changed() end
	function MumbleGetTalkerProximity() return voice.proximity end
	NetworkSetTalkerProximity = MumbleSetTalkerProximity
	NetworkGetTalkerProximity = MumbleGetTalkerProximity
	function MumbleSetAudioInputDistance() end
	function MumbleSetAudioOutputDistance() end
	function MumbleSetAudioInputIntent() end
	-- Talking: our own voice going out, or a frame from that player in the last quarter second.
	function MumbleIsPlayerTalking(p)
		return host.voice_talking and host.voice_talking(GetPlayerServerId(p)) or false
	end
	NetworkIsPlayerTalking = MumbleIsPlayerTalking
	function MumbleSetVolumeOverrideByServerId(id, v) voice.overrides[id] = v; changed() end
	MumbleSetVolumeOverride = function(p, v) MumbleSetVolumeOverrideByServerId(GetPlayerServerId(p), v) end
	-- Any effect a script puts on a speaker plays as a radio (band-limited) voice.
	function MumbleSetSubmixForServerId(id, submix)
		voice.submixes[id] = (submix and submix ~= -1) and submix or nil
		changed()
	end
	function MumbleSetActive(b) voice.muted = not b; changed() end
	function NetworkSetVoiceActive(b) voice.muted = not b; changed() end
	function NetworkSetVoiceChannel(ch) voice.channel = ch; changed() end
	function NetworkClearVoiceChannel() voice.channel = 0; changed() end

	-- FiveM's audio submixes (radio and phone effects): ids, no effect yet.
	local nextSubmix = 0
	function CreateAudioSubmix()
		nextSubmix = nextSubmix + 1
		return nextSubmix
	end
	function AddAudioSubmixOutput() end
	function SetAudioSubmixEffectRadioFx() end
	function SetAudioSubmixEffectParamInt() end
	function SetAudioSubmixEffectParamFloat() end
	function SetAudioSubmixOutputVolumes() end

	-- NUI: the resource's ui_page, shown over the game by `vimp nui` (client/nui.cpp, cli/src/nui).
	-- Without it (no ui_page, nui=0, or no vimp.exe to show pages) these do nothing, except that callbacks
	-- whose name says "ready" or "loaded" are called once, a second after they are set: a resource may wait
	-- for its page to say so (pma-voice waits for 'uiReady').
	local nuiCallbacks = {}
	local function nuiLive() return host.nui_live and host.nui_live() end
	function SendNUIMessage(msg)
		if nuiLive() then host.nui_send(json.encode(msg)) end
	end
	-- FiveM's SendNuiMessage takes the JSON text itself.
	function SendNuiMessage(text)
		if not nuiLive() then return end
		host.nui_send(type(text) == 'string' and text or json.encode(text))
	end
	function RegisterNUICallback(name, cb)
		name = tostring(name)
		nuiCallbacks[name] = cb
		if not nuiLive() then
			local n = name:lower()
			if n:find('ready') or n:find('loaded') then
				SetTimeout(1000, function() cb({}, function() end) end)
			end
		end
	end
	RegisterNuiCallback = RegisterNUICallback
	RegisterNuiCallbackType = function() end
	function SetNuiFocus(focus, cursor) host.nui_focus(focus and true or false, cursor and true or false) end
	function SetNuiFocusKeepInput(keep) host.nui_keep_input(keep and true or false) end
	function IsNuiFocused() return host.nui_focused() end
	function IsNuiFocusKeepingInput() return host.nui_keeping_input() end
	-- A page's fetch('https://<res>/<name>', { body = JSON }): the callback gets the body decoded and a
	-- function to answer with (a table goes back as JSON, a string as it is). True: there is one.
	function __vimp_nui_cb(id, name, body)
		local cb = nuiCallbacks[name]
		if not cb then return false end
		local ok, data = pcall(json.decode, body)
		if not ok or data == nil then data = {} end
		local answered = false
		spawn(function()
			cb(data, function(result)
				if answered then return end
				answered = true
				local text
				if type(result) == 'string' then text = result
				elseif result == nil then text = '{}'
				else text = json.encode(result) end
				host.nui_reply(id, true, text)
			end)
		end, nil)
		return true
	end

	-- Keys: RegisterKeyMapping('+cmd', desc, 'keyboard', 'LMENU') runs +cmd on press and -cmd on release.
	function RegisterKeyMapping(cmd, desc, mapper, key) host.key_mapping(cmd, tostring(mapper or 'keyboard'), tostring(key or '')) end
	local rawKeys = {}
	function RegisterRawKeymap(name, onDown, onUp, vk)
		rawKeys[name] = { down = onDown, up = onUp }
		host.raw_keymap(name, tonumber(vk) or 0)
	end
	function __vimp_rawkey(name, down)
		local k = rawKeys[name]
		local f = k and (down and k.down or k.up)
		if f then spawn(f, nil) end
	end

	-- Key-value storage per resource, kept on disk.
	function SetResourceKvp(k, v) host.kvp_set(k, tostring(v)) end
	SetResourceKvpNoSync = SetResourceKvp
	function SetResourceKvpInt(k, v) host.kvp_set(k, tostring(math.floor(tonumber(v) or 0))) end
	function SetResourceKvpFloat(k, v) host.kvp_set(k, tostring(tonumber(v) or 0.0)) end
	function GetResourceKvpString(k) return host.kvp_get(k) end
	function GetResourceKvpInt(k) return math.floor(tonumber(host.kvp_get(k)) or 0) end
	function GetResourceKvpFloat(k) return tonumber(host.kvp_get(k)) or 0.0 end
	function DeleteResourceKvp(k) host.kvp_set(k, nil) end

	-- FiveM says the voice server is reached; VI:MP's is always "reached".
	-- Each resource hears it once, from its own state (not TriggerEvent: that would reach the others again).
	SetTimeout(500, function() __vimp_dispatch('mumbleConnected', msgpack.pack_args('vimp', false), nil, false, RES) end)

	-- Everything else by its FiveM name: the game's natives (natives_fivem.inc), looked up once.
	local missing = {}
	setmetatable(_G, {
		__index = function(_, k)
			if type(k) ~= 'string' or missing[k] or not k:match('^%u') then return nil end
			local f = host.native(k)
			if f then
				rawset(_G, k, f)
			else
				missing[k] = true
			end
			return f
		end,
	})
end

-- ---- loading scripts -------------------------------------------------------------------------------
-- FiveM's Lua takes `name` as the hash of "name" (a number at compile time); plain Lua does not.
-- The host loads every script through here: backtick literals outside strings and comments become
-- their hash, then the chunk is compiled as text.
local function backticks(src)
	if not src:find('`', 1, true) then return src end
	local out, i, n = {}, 1, #src
	local function long_level(at)
		local j = at + 1
		while src:sub(j, j) == '=' do j = j + 1 end
		if src:sub(j, j) == '[' then return j - at - 1, j + 1 end
		return nil
	end
	local function skip_long(from, level)
		local close = ']' .. string.rep('=', level) .. ']'
		local e = src:find(close, from, true)
		return e and e + #close or n + 1
	end
	local start = 1
	while i <= n do
		local c = src:sub(i, i)
		if c == '-' and src:sub(i + 1, i + 1) == '-' then
			local level, after = nil, nil
			if src:sub(i + 2, i + 2) == '[' then level, after = long_level(i + 2) end
			if level then
				i = skip_long(after, level)
			else
				local e = src:find('\n', i, true)
				i = e and e + 1 or n + 1
			end
		elseif c == '"' or c == "'" then
			i = i + 1
			while i <= n do
				local d = src:sub(i, i)
				if d == '\\' then
					i = i + 2
				elseif d == c or d == '\n' then
					i = i + 1
					break
				else
					i = i + 1
				end
			end
		elseif c == '[' then
			local level, after = long_level(i)
			if level then i = skip_long(after, level) else i = i + 1 end
		elseif c == '`' then
			local e = src:find('`', i + 1, true)
			if not e then break end
			out[#out + 1] = src:sub(start, i - 1)
			out[#out + 1] = tostring(host.joaat(src:sub(i + 1, e - 1)))
			i = e + 1
			start = i
		else
			i = i + 1
		end
	end
	out[#out + 1] = src:sub(start)
	return table.concat(out)
end
local loadText = load
function __vimp_load(src, name)
	return loadText(backticks(src), name, 't')
end

-- ---- the rest -------------------------------------------------------------------------------------
function GetCurrentResourceName() return RES end
function IsDuplicityVersion() return IS_SERVER end
function GetGameName() return host.get_convar('gamename') or 'fivem' end
function GetGameTimer() return host.now() end
function LoadResourceFile(res, path) return host.load_file(res, path) end
function GetResourceState(res) return host.resource_state(res) end
function GetResourcePath(res) return host.resource_path(res) end
function GetNumResources() return #host.resources() end
function GetResourceByFindIndex(i) return host.resources()[i + 1] end
function GetHashKey(s) return host.joaat(tostring(s)) end
joaat = GetHashKey

print = function(...)
	local p = table.pack(...)
	for i = 1, p.n do p[i] = tostring(p[i]) end
	host.print(table.concat(p, ' ', 1, p.n))
end
