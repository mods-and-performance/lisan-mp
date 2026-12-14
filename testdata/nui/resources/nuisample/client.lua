-- The page says it is ready (fetch); we send it a message; it answers through XHR (jQuery's way)
-- and asks for a callback nobody registered, which must come back 404.
local got = {}
local function check()
    if got.ready and got.shown and got.missing then print('NUI round trip ok') end
end

RegisterNUICallback('ready', function(data, cb)
    print('page ready: ' .. tostring(data.from) .. ', resource ' .. tostring(data.res))
    got.ready = true
    cb({ ok = true })
    SendNUIMessage({ action = 'show', text = 'hello from Lua' })
end)

RegisterNUICallback('shown', function(data, cb)
    print('page showed: ' .. tostring(data.text))
    got.shown = data.text == 'hello from Lua'
    cb('plain text')
    check()
end)

RegisterNUICallback('report', function(data, cb)
    print('page report: ' .. tostring(data.what))
    got.missing = data.what == 'missing:404 shown:plain text'
    cb({})
    check()
end)

-- By hand in game: /nuifocus gives the page the mouse and keys for 5 s.
RegisterCommand('nuifocus', function(_, args)
    print('nuifocus ran' .. (args[1] and (' (' .. args[1] .. ')') or ''))
    SetNuiFocus(true, true)
    SendNUIMessage({ action = 'show', text = 'focus for 5 s: click the button' })
    SetTimeout(5000, function() SetNuiFocus(false, false) end)
end)
RegisterNUICallback('clicked', function(_, cb)
    print('the button was clicked')
    SetNuiFocus(false, false)
    cb({})
end)
