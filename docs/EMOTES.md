# Emotes on build 1794606036

Use matching server and client builds. Add `ensure lisan-emotes` to server.cfg and leave client scripts enabled for the NUI and Lua API. The native client also accepts `/e <name>` without the resource.

Open the menu with `/e` or `/emotes`. Arrows wrap, Enter selects and Escape closes without stopping the current action. Controller navigation uses the NUI host's arrow and Enter mapping. Use `/e c` or move to stop. Start while stationary on foot.

| Command | Task or proposed scenario |
| --- | --- |
| /e handsup | TASK_HANDS_UP |
| /e cower | TASK_COWER |
| /e duck | TASK_DUCK |
| /e sit | WORLD_HUMAN_SIT_GROUND |
| /e lean | WORLD_HUMAN_LEANING |
| /e phone | WORLD_HUMAN_STAND_MOBILE |
| /e smoke | WORLD_HUMAN_SMOKING |

## Client scripts

```lua
local accepted = exports['lisan-emotes']:PlayEmote('handsup')
TriggerEvent('lisan-emotes:play', 'c')
```

A server resource can also call `TriggerClientEvent('lisan-emotes:play', playerId, 'duck')`. The export reports whether the request was accepted. It cannot confirm a visible action.

Reliable blob 22 starts with an empty client hello. Subsequent client bodies are one byte, 1 through 7 in table order or 0 to clear. The server attaches the sender's little-endian u16 id, limits delivery to participating peers in the same bucket and replays active actions on join and bucket entry. Each client starts its own task immediately. Copies apply the latest action when available, including after respawn. Sync covers action choice and cancellation, without aligning animation frames.

## Evidence and in-game check

ViceHook's natives-1794606036.json marks the three direct tasks and TASK_START_SCENARIO_IN_PLACE_HASH as corroborated. The SDK exposes matching signatures. Neither file supplied TASK_PLAY_ANIM. The gesture permission setter does not initiate a gesture. The existing pillar probes show how to call hands-up and hash scenario names. These task calls return void. The asynchronous give_type token machinery does not apply.

Playback on player peds and copies, indefinite duration (-1), movement control hashes and all four scenario names need in-game verification. A scenario may need a compatible location. The menu marks these four experimental.

1. Set `dev=1` on both clients. Stand still together on foot. Run `/e probe` once and allow about 25 seconds. Each candidate gets 3.5 seconds, followed by cancellation. Compare both views with the `emote probe:` log lines on each client.
2. The log samples task indices after 1.2 seconds. For hands-up, -1 means visual confirmation needed. For the rest, check the cower, duck or exact scenario query against what is visible. The cower query has only guide confidence. A zero at the sample time is inconclusive.
3. Test menu focus, arrow and controller navigation, Enter, Escape, switching actions, walking with keyboard and stick, and `/e c`. Confirm both players resume normal movement.
4. Join late during an action, change buckets and disconnect. Verify the copy shows the action only while visible in the same bucket and clears on departure.
5. With `vimp_db` configured, share a key, lock the car and restart. Retrieve the car if impounded. Verify the recipient can unlock it, revoke the key, restart and verify the unlocked state and denied access.
