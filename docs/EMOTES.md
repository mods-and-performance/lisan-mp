# Emotes on build 1794606036

Use matching server and client builds. Add `ensure lisan-emotes` to server.cfg and leave client scripts enabled for the NUI and Lua API. The native client also accepts `/e <name>` without the resource.

Open the menu with `/e` or `/emotes`. Arrows wrap, Enter selects and Escape closes without stopping the current action. Controller navigation uses the NUI host's arrow and Enter mapping. Use `/e c` or move to stop. Start while stationary on foot.

| Command | Started with | Menu |
| --- | --- | --- |
| /e handsup | TASK_HANDS_UP | yes (seen working) |
| /e point | SET_IK_TARGET on the right arm, refreshed every frame, aimed at the nearest player within 20 m and 60 degrees in front (their head), else 5 m ahead | yes, experimental |
| /e cower | TASK_COWER | yes, experimental |
| /e duck | TASK_DUCK | yes, experimental |
| /e sit, lean, phone, smoke | TASK_START_SCENARIO_IN_PLACE_HASH (WORLD_HUMAN_SIT_GROUND, _LEANING, _STAND_MOBILE, _SMOKING) | no: dev=1 only |

The scenario emotes are out of the menu. In the 2026-12-14 probe, sit and lean never reported their scenario (IS_PED_USING_SCENARIO_HASH 0) and left the same task set (14 16 19 267) for two different names. Phone and smoke use the same call and the probe stopped before reaching them. Cower and duck did start tasks: the idle task 14 changed to 46 + 130 (cower) or 46 + 131 (duck). Their `active=0` came from `_IS_PED_COWERING` (guide name) and `IS_PED_DUCKING` (inferred-medium), which are the weakest evidence here. They stay in the menu, marked experimental, until a visual check.

## Client scripts

```lua
local accepted = exports['lisan-emotes']:PlayEmote('handsup')
TriggerEvent('lisan-emotes:play', 'c')
```

A server resource can also call `TriggerClientEvent('lisan-emotes:play', playerId, 'duck')`. The export reports whether the request was accepted. It cannot confirm a visible action.

Reliable blob 23 starts with an empty client hello. Subsequent client bodies are one byte, 1 through 8 in table order (handsup, cower, duck, sit, lean, phone, smoke, point) or 0 to clear. The server attaches the sender's little-endian u16 id, limits delivery to participating peers in the same bucket and replays active actions on join and bucket entry. Each client starts its own task immediately. Copies apply the latest action when available, including after respawn. Sync covers action choice and cancellation, without aligning animation frames.

## Evidence and in-game check

ViceHook's natives-1794606036.json marks TASK_HANDS_UP, TASK_COWER, TASK_DUCK, TASK_START_SCENARIO_IN_PLACE_HASH, TASK_USE_NEAREST_SCENARIO_TO_COORD, TASK_FORCE_MOTION_STATE, GET_SCRIPT_TASK_STATUS and SET_IK_TARGET as corroborated, and the SDK has matching signatures. This build has no named TASK_PLAY_ANIM and no pointing task, so point uses arm IK. That gives an extended arm and maybe not a finger pose. `_INVERSE_KINEMATICS_POINT_AT` exists but takes an unknown struct, so it is not called.

`/e probe` (dev=1) runs every way of every emote, each for 3.5 seconds. Each emote's first way is what play uses:

| Emote | Ways tried |
| --- | --- |
| handsup | TASK_HANDS_UP (control) |
| cower | TASK_COWER from nobody; from the nearest ped |
| duck | TASK_DUCK -1; TASK_DUCK 8000; TASK_FORCE_MOTION_STATE MotionState_Crouch_Idle |
| sit | WORLD_HUMAN_SIT_GROUND; WORLD_HUMAN_PICNIC; TASK_USE_NEAREST_SCENARIO_TO_COORD 4 m; the scenario hash an ambient ped was seen using |
| lean, phone, smoke | their scenario name |
| point | SET_IK_TARGET part 4 (GTA V right arm); part 3 |

The log contains:

- `emote probe: ambient ped N uses a scenario, type 0x...`: scenario hashes the game's own peds use nearby, matched against known names (from IS_PED_USING_ANY_SCENARIO and `_GET_SCENARIO_POINT_TYPE_PED_IS_USING`).
- `emote probe: start ... baseline tasks:`: our tasks before the first way.
- One line per way at 1.2 s and 3.2 s: GET_SCRIPT_TASK_STATUS for its SCRIPT_TASK_* hash (hands-up calibrates which value means running), the specific query (cower, ducking, scenario hash or IK active), any scenario, and every active task index.
- `emote probe: stopped during X way N: <reason>` if movement or anything else ends it early, and `emote probe: done`.

1. Set `dev=1` on both clients. Stand still together on foot, near ambient peds if possible. Run `/e probe` once and allow about 55 seconds. Note what each way looks like on both screens, especially point (arm toward the other player) and cower/duck.
2. Compare that with the log lines. If a way that is not first works better, move it to the front of `ways` in client/emotes.h. Copies always play the first way.
3. Test menu focus, arrow and controller navigation, Enter, Escape, switching actions, walking with keyboard and stick, and `/e c`. Confirm both players resume normal movement.
4. Join late during an action, change buckets and disconnect. Verify the copy shows the action only while visible in the same bucket and clears on departure.
5. With `vimp_db` configured, share a key, lock the car and restart. Retrieve the car if impounded. Verify the recipient can unlock it, revoke the key, restart and verify the unlocked state and denied access.
