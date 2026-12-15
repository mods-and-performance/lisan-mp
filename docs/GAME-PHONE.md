# The game's own phone (research)

Roadmap Phase 0, item 4. Goal: our apps (messages, bank, contacts, later homes and businesses) inside GTA VI's own
phone, held in the hand and driven by the pad like the game's apps, instead of the `lisan-phone` web page that
`vimp nui` draws in a WebView window over the game (with its focus and cursor problems).

Status, 2026-12-14: offline research done, prototype `/gphone` written (dev=1). **Nothing below has been tried in
game yet.** One session with the test at the end of this page decides which path we take.

## What we know

Marked **corroborated** when it was read from the game's files on disk or its code, **guessed** when it comes from
names, analogy with Red Dead Redemption 2 (the same generation of Rockstar's UI) or reasoning.

### The UI is data-bound Scaleform, not script drawing

- **Corroborated.** The executable carries Scaleform GFx with ActionScript 3: `scaleform.gfx`, `flash.display.*`,
  `flash.events.*`, `scaleform_shaders_*`, `gfxfontlib.swf`, `font_lib_efigs.swf`, `gamepad_icons.gfx`, and HUD
  classes such as `general.hud.Compass`, `general.minimap.Altimeter`, `general.hud.ThreatRing`. UI data comes from
  `platform:/data/ui/loose/...` (`uiConditionStore`, `helpDataset_core`, `feeds/uiFeedConditions`, `main_colortable`).
  Phone sounds are named too: `Phone_SoundSet_Default`, `MOBILE_PRERING`.
- **Corroborated.** There are no script drawing natives (ViceHook's README; the NativeDB has no `DRAW_RECT`,
  `DRAW_TEXT`, `REQUEST_SCALEFORM_MOVIE`, `BEGIN_SCALEFORM_MOVIE_METHOD`). Scripts cannot draw on screen; they fill
  data the movies are bound to.
- **Corroborated (the handlers exist; their names are third-party).** The NativeDB has the RDR 2-generation UI
  namespaces: `DATABINDING` (`_DATABINDING_ADD_DATA_CONTAINER_BY_HASH`, `_ADD_DATA_INT_BY_HASH`,
  `_ADD_DATA_BOOL_BY_HASH`, `_WRITE_DATA_INT/FLOAT/BOOL`, `_REMOVE_DATA_ENTRY`, `READ_*`), `UIEVENTS`
  (`EVENTS_UI_IS_PENDING`, `EVENTS_UI_PEEK_MESSAGE`, `EVENTS_UI_POP_MESSAGE`), `UIAPPS` (`_CLOSE_ALL_UIAPPS`),
  `UILOG`, and the `UI_PROMPT_*` family. Disassembled, each handler is a thin wrapper (script lock, one call into the
  engine, result stored): they are real commands, but their names are `guide` or `guide-order-conflict` confidence,
  and argument meanings are unknown.
- **Corroborated.** Script strings are hashes in this VM (ViceHook's console hashes `"text"`), which fits the
  `*_BY_HASH` data-binding commands.
- **Corroborated.** These handlers sit together in one run of the code (rva `0x44BB000..0x4510000`), with about 700
  unnamed natives that take no entity and no position: UI commands nobody has named yet. `tools/gphone_ids.py` lists
  them (plus `PAD` and the named UI namespaces, 717 natives) for the tracer.

### The phone itself

- **Corroborated (name only).** Of GTA V's phone natives only `IS_PED_RUNNING_MOBILE_PHONE_TASK` (ped, bool) has a
  name, from its place in the code layout. `CREATE_MOBILE_PHONE`, `DESTROY_MOBILE_PHONE`, `CELL_CAM_*`,
  `TASK_USE_MOBILE_PHONE`, `GET_MOBILE_PHONE_RENDER_ID`, `SCRIPT_IS_MOVING_MOBILE_PHONE_OFFSCREEN` have none. Its
  handler reads the ped's id (`+0x9C`) and calls `0x52DD5F0` -> `0x52FEC40`, which `IS_PED_STOPPED`,
  `IS_PED_SWIMMING` and several object natives call too: a generic lookup, so the code does not prove the name.
  The in-game test checks it.
- **Corroborated.** The executable names no phone script or app (`cellphone`, `app...` do not appear as plain
  strings: names are hashed). The scripts are in `script.rpf` and the movies in the data archives, which are RPF9
  with an encrypted table of contents (every archive's header carries the same 32-byte block at `0x40`). We cannot
  list or read them offline.
- **Guessed, from RDR 2.** The phone is a UI app: a Scaleform movie bound to a tree of data containers that a
  controller script fills (lists of items: text, icon hash, state), and the movie sends the pad's choices back as UI
  events on the app's channel hash, which the script reads with `EVENTS_UI_PEEK/POP_MESSAGE`. Apps inside it are
  states of that app. The pad reaches the movie through the game's control actions (hashed `INPUT_*` names).
- **Guessed.** The "PandaMart" single-player mod (a shop app inside the real phone, list rows, green buttons,
  images) either fills an existing list-style app through data binding at runtime, or replaces data files in the
  archives. Getting that mod's files tells which: an `.asi` alone means runtime binding (our path); `.gfx`/`.ymt`/
  archive files mean data replacement (needs the archive key; not something we can ship).

### Opening it and reading the pad

- **Guessed.** The phone opens on a control action (d-pad up in GTA V). Under VIctory the keyboard's arrow keys are
  the d-pad (ViceHook's README), so a synthetic Up key may open it; `SET_CONTROL_VALUE_NEXT_FRAME` (corroborated
  name) may too, once we know the action's hash.
- **Corroborated.** ViceHook's `getPadState` reads the pad whatever the game does with it, and `blockGameInput`
  keeps the d-pad, A and B from the game: we can read and own the pad while any phone is up. `IS_CONTROL_*` and
  `DISABLE_CONTROL_ACTION` are named and verified, but the control hashes are not known (`joaat("INPUT_MOVE_LR")` is
  used by `emotes.h` and unproven).

## The ways to get there

| Path | (a) phone in hand | (b) our app | (c) our rows, buttons, images | (d) pad | Verdict |
|---|---|---|---|---|---|
| 1. Data binding into the game's phone | the game's own, opened by control or key | take over a list-style app | the app's own rows and buttons; images only from game texture dictionaries | the app's UI events, or `getPadState` | **recommended if the trace shows the phone's containers** |
| 2. Replace the phone's data files | the game's own | a new movie | anything | the movie's | blocked: encrypted archives, and not shippable |
| 3. Our UI as a texture on the phone's screen | the game's own | ours | anything | `getPadState` | not now: no render-target natives to draw into; would mean hooking the emulator layer's D3D12 to find the phone's screen texture |
| 4. Our phone drawn by ViceHook's overlay | the game's phone prop in the hand (attached by us) | ours | anything (rects, text, images) | `getPadState` + `blockGameInput` | **fallback, works today**: `/gphone ui` |

Path 4 has no focus or cursor problem (the overlay is click-through and the pad is read directly), but it is
ViceHook's layered window over the game, composited after the game's frame, not inside the game's render: it does
not show in the game's own photos and does not take the game's lighting. Every vimp HUD already works this way.

## Recommended architecture

1. **One app model, two renderers.** Describe our apps as data: screens of rows (title, detail, icon, badge),
   buttons (label, style: primary green, danger) and actions that call the existing `lisan-phone` RPCs. The server
   side does not change. The NUI page renders it today; the game-phone bridge (path 1) or the overlay phone (path 4)
   renders it in game. Start this split now: it pays off whichever renderer wins.
2. **Game-phone bridge (path 1), in the client (C++):** open the phone the game's way; switch to the app we take
   over; write the current screen's rows into that app's data containers (paths and field hashes learned from the
   trace); read the app's UI events (or `getPadState` while it is up) and map them to our actions; stop the game's
   own script for that app (`TERMINATE_THREAD` on its thread) or pick an app the game leaves empty, so it does not
   overwrite our rows.
3. **Overlay phone (path 4)** stays as the fallback and for anything the bridge cannot show (photos, maps,
   avatars), with the game's phone prop in the hand so it reads as the phone.

## Risks

- The UI natives' names come from a third-party guide and their arguments are unknown: everything about path 1 must
  come from the trace, and an update of the game moves it.
- The game's phone script owns the phone. Writing into containers it also writes gives flicker or loses; stopping
  its script may break story missions or leave the phone half open. Test in free roam only.
- Story progress may lock apps or the phone itself.
- Opening by key needs the game in front and VIctory's key-to-d-pad mapping; under larp (SDL pads) the key may do
  nothing.
- Images in the game's phone must be game textures: player photos or custom logos need path 4.
- `/gphone trace` leaves its hooks in place until the game restarts (logging closes; only the hooks' small cost
  remains), and ViceHook's `trace count` turns them off.

## The prototype: `/gphone` (dev=1)

`client/gphone.h`, chat commands, only with `dev=1` in `vimp.ini`:

| Command | Does |
|---|---|
| `/gphone` | status: ViceHook exports (`vhTrace`, `vhTraceGate`, `getPadState`), the phone task now, how many traced natives exist in this game |
| `/gphone watch` | on/off. Logs to `vimp.log`: every change of `IS_PED_RUNNING_MOBILE_PHONE_TASK` (both bool values), pad buttons, 48 candidate control names in control groups 0 and 2, scripts starting and stopping (thread id and name hash, named when it matches a list of likely phone script names), objects appearing near the hands (the phone prop's model key). Lines seen while the phone is open end in `[phone open]` |
| `/gphone trace` | on/off. Hooks the 717 natives of `client/gphone_ids.inc` (40 a frame), logs their calls in a 4 s baseline (phone closed), then again each time the phone is open (until 1.5 s after it closes), into `ViceTrace.log` between `=== gphone:` markers |
| `/gphone count [s] [label]` | ViceHook's `trace count` over every native for `s` seconds (8 by default), written to `ViceConsole.run` |
| `/gphone open` | tries `SET_CONTROL_VALUE_NEXT_FRAME(0, INPUT_PHONE)` for 300 ms, then the Up key (VIctory's d-pad up); `/gphone open ctl NAME|0xHASH` or `/gphone open key` tries one. Logs whether the phone opened and after how long |
| `/gphone ui` | on/off: our phone on the overlay (bottom right): five rows, two with green BUY buttons, d-pad or arrows to move, A or Enter to choose, B or Backspace to close; the game does not get the d-pad, A and B meanwhile |
| F7 | while watch or trace is on: marks the phone open/closed by hand, for when the task check does not see it |

`tools/gphone_report.py --trace <mods>/ViceTrace.log --vimp <vimp.log>` reads the session: the natives and calls
made only while the phone was open, by script thread; the last two counts side by side; the watch's lines.
`tools/native_bracket.py NAME...` lists the unnamed natives whose place in the code fits a name (a guess, for naming
what the trace finds).

## The in-game test

Free roam, alone (no other players), on foot, `dev=1`, the latest `ViceHook.dll`. Keep `vimp.log` and
`ViceTrace.log` (in the mods folder) and run `tools/gphone_report.py` on them.

1. `/gphone`. **Check:** `vhTrace yes, vhTraceGate yes, getPadState yes`; about 717 traced natives bound; task `0/0`.
2. `/gphone watch`, walk a few steps. **Check:** `control + INPUT_MOVE_LR` or `INPUT_MOVE_UD` appear. If not,
   hashed control names do not work in this build, and (d) by controls is out (the pad lines still work).
3. Open the phone the normal way, open two apps, scroll, go back, close it. **Check:** the pad button that opened it;
   `phone task ... -> 1` (if it never changes, the name is wrong: press F7 when it opens and closes); `script +` lines
   while it opens (the phone's scripts, their hashes); `object +` near the hands (the phone prop's key); `control +`
   lines during use (the phone's controls).
4. `/gphone count 8 closed` and wait 8 s with the phone closed; then open the phone and `/gphone count 8 open`
   (type it before opening, or open it right after) and use it for 8 s. **Check:** the report's count section lists
   natives called only with the phone open.
5. `/gphone trace`, wait for "trace ready" (phone closed), then open the phone, open an app with a list, move in
   it, close it; do it twice. `/gphone trace` again to stop. **Check:** the report's trace section: one or more
   threads the baseline never saw, calling `DATABINDING`/unnamed UI natives with hashes and container handles
   (path 1 is open), or nothing new (path 1 is doubtful: the phone is driven from code we cannot see).
6. With the phone closed: `/gphone open`. **Check:** `the phone OPENED ... after SET_CONTROL_VALUE_NEXT_FRAME` or
   `the Up key`, or `not opened` (then repeat with `/gphone open ctl <the control seen in step 3>`).
7. `/gphone ui`, move, choose a BUY row, close with B. **Check:** rows and the green button draw, the character does
   not react to the d-pad, A or B while it is up, `ui: chose` lines in `vimp.log`. Then open the game's phone with
   `/gphone ui` on and see whether the two fight over the pad.

Pass for path 1: steps 3 and 5 name the phone's script and show its data-binding calls, and step 6 opens it.
Otherwise path 4 is the plan, with step 3's prop key for the phone in the hand.
