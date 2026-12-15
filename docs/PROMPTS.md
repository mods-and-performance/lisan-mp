# Prompts and markers

Hold **Triangle** (PlayStation pad) or **E** (keyboard) at interaction points. The client shows a lime-on-graphite bar prompt (same family as robbery holds in `client/ui_kit.h`), optional ground marker and map blip, and runs your Lua when the hold finishes.

## Resource

Ensure `prompts` on the server. Other resources call:

```lua
-- Client-only point (callback via clientEvent)
exports.prompts:Add({
    coords = { x, y, z },
    radius = 1.5,
    bucket = 0,
    label = 'Enter Bayside Apartment',
    hold = 0.6,
    marker = true,
    blip = false,
    clientEvent = 'my-resource:used',
})
exports.prompts:Remove(id)

-- Server-owned (hold completion fires a server event on the player)
exports.prompts:AddFor(source, { ... same fields ..., event = 'my-resource:enter' })
exports.prompts:AddFor(-1, { ... })  -- all players
exports.prompts:Remove(id)
```

| Field | Meaning |
|--------|---------|
| `coords` / `x,y,z` | World position |
| `radius` | Metres; nearest eligible point wins |
| `bucket` | Routing bucket (`0` = default world) |
| `label` | Prompt text |
| `hold` | Seconds to hold (default `0.6`) |
| `marker` | Ground ring (native `DrawMarker` when it works, else a screen fallback) |
| `blip` | Buddy-style map blip at the coords |
| `event` | **Server only:** `RegisterNetEvent` name; server checks range then dispatches |
| `clientEvent` | **Client only:** local event with the prompt id (msgpack) |

Rules on the client: on foot, within `radius`, facing roughly toward the point, matching `bucket` (synced from the server with server-owned points).

Protocol: blob kind **25** (`proto/src/blob.rs`, `KIND_PROMPT`).

## Dev test

With `dev=1` in `vimp.ini`, type **`/prompttest`** in chat. A test point is placed at your feet; hold Triangle or E; the client logs and fires `prompts:devTest`.

## Phase 0 note

Native in-game help (`_UI_PROMPT_*`) is not wired yet; UI matches VI:MP’s hold prompts. In-game look, marker natives, and pad glyph rendering are not fully proven on build 1.0.2.1.