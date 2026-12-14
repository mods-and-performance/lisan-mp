# Downed players

Enable the feature in server.cfg with these settings.

```cfg
set downed_enabled 1
set downed_seconds 180
set downed_finish 0
```

The default mode is off. The timer accepts 1?86400 seconds and applies to new knockdowns. Set downed_finish to 1 to let a further accepted hit end the timer immediately. Disabling the mode revives everyone currently down.

Hold E within three metres of the nearest downed player for three seconds. Releasing E, walking away or changing routing buckets interrupts the hold. An administrator can run `revive 7` in the server console to revive player 7 without a distance check.

Server Lua provides `IsPlayerDowned(id)`, `RevivePlayer(id)` and `SetDownedEnabled(boolean)`. The server emits `playerDowned`, `playerRevived` and `playerBledOut` with the affected player ID as a string and as the event source. Finishing a player also emits `playerBledOut`. Revive requests are processed when the runtime flushes script output.

Clients advertise support with an empty KIND_DOWNED blob. Legacy clients continue to die and respawn normally and cannot display the new state. The server tracks accepted damage against reported health, intercepts lethal hits and also handles zero-health or death reports from the game. It validates revive heartbeats using server time and the latest network positions. Health and positions still originate on clients.
