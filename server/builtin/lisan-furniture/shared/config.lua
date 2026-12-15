Config = Config or {}

--- Prompt label per `state.use` (align with `data/furniture.json` on build-mode branch).
--- Game-radio station indices for property TVs and radios (`ch` in object state is 1-based).
Config.MediaChannels = {
    { label = 'Pop' },
    { label = 'Rock' },
    { label = 'Hip-hop' },
    { label = 'Electronic' },
    { label = 'Talk' },
    { label = 'News' },
}

Config.UseLabels = {
    sit = 'Sit',
    sleep = 'Sleep',
    eat = 'Eat',
    shower = 'Shower',
    wardrobe = 'Wardrobe',
    storage = 'Storage',
    safe = 'Safe',
    tv = 'Television',
    radio = 'Radio',
    gym = 'Work out',
    light = 'Light',
    art = 'Picture',
    none = nil,
}

--- Fallback when `state.use` is absent (hex model keys as Lua integers).
Config.ModelUse = {
    [0x69A90EE1885248A2] = 'sit',
}

Config.DefaultSeat = { forward = 0.0, right = 0.0, up = 0.45, heading = 180.0 }

Config.SeatOffsets = {
    -- [model] = { forward, right, up, heading } in object-local metres / degrees
}

function Config.ResolveUse(model, state)
    if type(state) == 'table' and state.use and Config.UseLabels[state.use] ~= nil then
        return state.use
    end
  if type(model) == 'number' then
        return Config.ModelUse[model]
    end
    return nil
end

function Config.UseLabel(use)
    return Config.UseLabels[use]
end