local peer
RegisterNetEvent('lisan-social:call', function(id)
    if peer then MumbleSetVolumeOverrideByServerId(peer, -1.0) end
    peer = id ~= 0 and id or nil
    if peer then MumbleSetVolumeOverrideByServerId(peer, 1.0) end
end)
