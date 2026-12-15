-- Client house customization: interior entity sets, lighting mood, display name (docs/HOUSE_CUSTOM.md).

local active = nil

local MOOD_TIMECYCLE = {
    -- SET_TRANSITION_TIMECYCLE_MODIFIER(int hash, float strength) — hash semantics unverified on build 1794606036.
    day = { hash = 0, strength = 0.0 },
    evening = { hash = 0, strength = 0.65 },
    party = { hash = 0, strength = 0.85 },
}

local function logf(fmt, ...)
    print(('house_custom: ' .. fmt):format(...))
end

local function safeActivateInteriorEntitySet(interiorId, setName)
    if not interiorId or interiorId == 0 or not setName or setName == '' then return end
    local ok, err = pcall(function()
        ActivateInteriorEntitySet(interiorId, setName, 0, true)
    end)
    if ok then
        logf("ACTIVATE_INTERIOR_ENTITY_SET(%d, '%s') ok", interiorId, setName)
    else
        logf("ACTIVATE_INTERIOR_ENTITY_SET(%d, '%s') failed: %s", interiorId, setName, tostring(err))
    end
end

local function applyInteriorStyle(payload)
    if not payload.entitySet then return end
    local ped = PlayerPedId()
    local interior = GetInteriorFromEntity(ped)
    if interior == 0 then
        local coords = GetEntityCoords(ped)
        interior = GetInteriorAtCoords(coords.x, coords.y, coords.z)
    end
    safeActivateInteriorEntitySet(interior, payload.entitySet)
end

local function applyMood(mood)
    mood = mood or 'day'
    if mood == 'day' then
        pcall(function() ClearTimecycleModifier() end)
        logf('lighting mood day (cleared timecycle)')
        return
    end
    local spec = MOOD_TIMECYCLE[mood]
    if not spec or not spec.hash or spec.hash == 0 then
        logf('lighting mood %s skipped (no verified timecycle hash)', mood)
        return
    end
    local ok, err = pcall(function()
        SetTransitionTimecycleModifier(spec.hash, spec.strength)
    end)
    if ok then
        logf('SET_TRANSITION_TIMECYCLE_MODIFIER mood=%s hash=0x%X strength=%.2f', mood, spec.hash, spec.strength)
    else
        logf('timecycle mood %s failed: %s', mood, tostring(err))
    end
end

local function applyPayload(payload)
    if not payload then return end
    active = payload
    applyInteriorStyle(payload)
    applyMood(payload.lightingMood)
end

RegisterNetEvent('lisan-house:custom', function(payload)
    applyPayload(payload)
end)

RegisterNetEvent('lisan-house:inside', function(propertyId)
    if propertyId and active and active.propertyId == propertyId then
        applyPayload(active)
    elseif not propertyId then
        pcall(function() ClearTimecycleModifier() end)
        active = nil
    end
end)

exports('GetHouseDisplayName', function(propertyId)
    if active and (not propertyId or active.propertyId == propertyId) then
        return active.displayName
    end
    return nil
end)