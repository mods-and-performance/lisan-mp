local RES = GetCurrentResourceName()

local state = {}
local payPeriod = 0

local function playerAccount(id)
    id = tonumber(id) or 0
    if not GetPlayerName(id) then return nil end
    local lic = GetPlayerIdentifierByType(id, 'license')
    if lic then return lic:sub(9) end
    return 'name:' .. GetPlayerName(id)
end

local function jobDef(name)
    return Config.Jobs[tostring(name or '')]
end

local function gradeDef(job, grade)
    local j = jobDef(job)
    if not j then return nil end
    return j.grades[tonumber(grade) or 0]
end

local function defaultJob()
    return { job = 'unemployed', grade = 0, onDuty = false }
end

local function ensureState(id)
    local account = playerAccount(id)
    if not account then return nil, nil end
    if not state[account] then
        state[account] = defaultJob()
    end
    return account, state[account]
end

function JobLabel(job)
    local j = jobDef(job)
    return j and j.label or job
end

function GradeLabel(job, grade)
    local g = gradeDef(job, grade)
    return g and g.label or ('Grade ' .. tostring(grade))
end

function PaycheckSalary(job, grade)
    local g = gradeDef(job, grade)
    return g and math.max(0, math.floor(g.salary or 0)) or 0
end

--- Stable economy request id for one pay period and player (exported for tests).
function BuildPaycheckRequestId(account, period)
    return ('jobs:pay:%s:%s'):format(tostring(account), tostring(period))
end
exports('BuildPaycheckRequestId', BuildPaycheckRequestId)

--- Whether job name and grade exist (exported for tests).
function ValidateSetJob(jobName, grade)
    local job = tostring(jobName or '')
    local g = tonumber(grade)
    if not jobDef(job) then return false, 'unknown job' end
    if g == nil or g < 0 or math.floor(g) ~= g then return false, 'invalid grade' end
    if not gradeDef(job, g) then return false, 'unknown grade' end
    return true, nil
end
exports('ValidateSetJob', ValidateSetJob)

--- Add a job at runtime (another resource's, e.g. lisan-business's `business:<id>`), so /duty and GetPlayersWithJob
--- work for it. grades: { [0] = { label, salary } , ... }; salary is what lisan-jobs pays itself (0: the owner pays).
--- Kept in memory only: the registering resource registers again when lisan-jobs restarts.
function RegisterJob(name, label, grades)
    name = tostring(name or '')
    if name == '' or Config.Jobs[name] and not Config.Jobs[name].dynamic then return false, 'job exists' end
    if type(grades) ~= 'table' or not grades[0] then grades = { [0] = { label = 'Staff', salary = 0 } } end
    Config.Jobs[name] = { label = tostring(label or name), grades = grades, dynamic = true }
    return true
end
exports('RegisterJob', RegisterJob)

--- Remove a job added with RegisterJob. Players who hold it keep the name until their job is set again.
function UnregisterJob(name)
    local j = Config.Jobs[tostring(name or '')]
    if not j or not j.dynamic then return false end
    Config.Jobs[tostring(name)] = nil
    return true
end
exports('UnregisterJob', UnregisterJob)

local function packJob(id, row)
    local job = row.job
    local grade = row.grade
    return {
        name = job,
        label = JobLabel(job),
        grade = grade,
        gradeLabel = GradeLabel(job, grade),
        onDuty = row.onDuty and true or false,
        salary = PaycheckSalary(job, grade),
        playerId = id,
    }
end

local function setRow(id, account, row, persist)
    state[account] = row
    if persist then
        MySQL.update(
            'INSERT INTO player_jobs (account, job, grade, on_duty) VALUES (?, ?, ?, ?) ON CONFLICT(account) DO UPDATE SET job = excluded.job, grade = excluded.grade, on_duty = excluded.on_duty',
            { account, row.job, row.grade, row.onDuty and 1 or 0 },
            function() end
        )
    end
    TriggerEvent('jobChanged', id, packJob(id, row))
end

local function setDuty(id, account, row, onDuty)
    local was = row.onDuty
    row.onDuty = onDuty and true or false
    MySQL.update(
        'INSERT INTO player_jobs (account, job, grade, on_duty) VALUES (?, ?, ?, ?) ON CONFLICT(account) DO UPDATE SET on_duty = excluded.on_duty',
        { account, row.job, row.grade, row.onDuty and 1 or 0 },
        function() end
    )
    if was ~= row.onDuty then
        TriggerEvent('dutyChanged', id, row.onDuty)
    end
end

function GetJob(playerId)
    playerId = tonumber(playerId) or 0
    local account, row = ensureState(playerId)
    if not account then return nil end
    return packJob(playerId, row)
end
exports('GetJob', GetJob)

function IsOnDuty(playerId)
    local info = GetJob(playerId)
    return info and info.onDuty or false
end
exports('IsOnDuty', IsOnDuty)

function GetPlayersWithJob(jobName, onDutyOnly)
    jobName = tostring(jobName or '')
    onDutyOnly = onDutyOnly and true or false
    local out = {}
    for _, sid in ipairs(GetPlayers()) do
        local id = tonumber(sid)
        local account, row = ensureState(id)
        if account and row.job == jobName and (not onDutyOnly or row.onDuty) then
            out[#out + 1] = id
        end
    end
    return out
end
exports('GetPlayersWithJob', GetPlayersWithJob)

function SetJob(playerId, jobName, grade)
    playerId = tonumber(playerId) or 0
    local ok, err = ValidateSetJob(jobName, grade)
    if not ok then return false, err end
    if not GetPlayerName(playerId) then return false, 'player not online' end
    local account, row = ensureState(playerId)
    if not account then return false, 'unknown player' end
    row.job = tostring(jobName)
    row.grade = math.floor(tonumber(grade))
    row.onDuty = false
    setRow(playerId, account, row, true)
    return true, nil
end
exports('SetJob', SetJob)

local function ensureSchema()
    MySQL.rawExecute([[
        CREATE TABLE IF NOT EXISTS player_jobs (
            account TEXT PRIMARY KEY,
            job TEXT NOT NULL,
            grade INTEGER NOT NULL DEFAULT 0,
            on_duty INTEGER NOT NULL DEFAULT 0
        );
    ]], {}, function(_, err)
        if err then print(('[lisan-jobs] schema: %s'):format(err)) end
    end)
end

local function loadPlayer(id)
    local account = playerAccount(id)
    if not account then return end
    MySQL.query('SELECT job, grade, on_duty FROM player_jobs WHERE account = ? LIMIT 1', { account }, function(rows, err)
        if err then
            print(('[lisan-jobs] load: %s'):format(err))
            state[account] = defaultJob()
            return
        end
        local r = rows and rows[1]
        if not r then
            state[account] = defaultJob()
            return
        end
        local valid = ValidateSetJob(r.job, r.grade)
        if not valid then
            state[account] = defaultJob()
            return
        end
        state[account] = {
            job = r.job,
            grade = tonumber(r.grade) or 0,
            onDuty = (tonumber(r.on_duty) or 0) ~= 0,
        }
    end)
end

local function payIntervalMs()
    local m = tonumber(GetConvar('jobs_pay_interval_minutes', tostring(Config.PayIntervalMinutes))) or Config.PayIntervalMinutes
    if m < 1 then m = Config.PayIntervalMinutes end
    return math.floor(m * 60 * 1000)
end

local function runPayroll()
    payPeriod = payPeriod + 1
    for _, sid in ipairs(GetPlayers()) do
        local id = tonumber(sid)
        local account, row = ensureState(id)
        if account and row.onDuty then
            local amount = PaycheckSalary(row.job, row.grade)
            if amount > 0 then
                local req = BuildPaycheckRequestId(account, payPeriod)
                AddMoney(id, 'bank', amount, req, function(balance, err, duplicate)
                    if err and not duplicate then
                        print(('[lisan-jobs] paycheck %s: %s'):format(account, err))
                    end
                end)
            end
        end
    end
end

AddEventHandler('onResourceStart', function(name)
    if name ~= RES then return end
    ensureSchema()
    for _, sid in ipairs(GetPlayers()) do
        loadPlayer(tonumber(sid))
    end
end)

AddEventHandler('playerJoining', function()
    loadPlayer(source)
end)

AddEventHandler('playerDropped', function()
    local account = playerAccount(source)
    if account then state[account] = nil end
end)

RegisterCommand('duty', function(src)
    if src == 0 then return end
    local account, row = ensureState(src)
    if not account then return end
    setDuty(src, account, row, not row.onDuty)
end, false)

RegisterCommand('setjob', function(src, args)
    if src ~= 0 and not IsPlayerAceAllowed(src, 'command.setjob') then
        if src ~= 0 then
            TriggerClientEvent('chat:addMessage', src, { args = { '', 'Not allowed.' } })
        end
        return
    end
    local target = tonumber(args[1])
    local jobName = args[2]
    local grade = args[3]
    if not target or not jobName or grade == nil then
        local msg = 'Usage: /setjob <id> <job> <grade>'
        if src == 0 then print(msg) else TriggerClientEvent('chat:addMessage', src, { args = { '', msg } }) end
        return
    end
    local ok, err = SetJob(target, jobName, grade)
    local line = ok and ('Set job for %d to %s grade %s'):format(target, jobName, grade) or ('setjob failed: %s'):format(err)
    if src == 0 then print(line) else TriggerClientEvent('chat:addMessage', src, { args = { '', line } }) end
end, true)

CreateThread(function()
    local interval = payIntervalMs()
    while true do
        Wait(interval)
        runPayroll()
    end
end)