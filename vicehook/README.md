# ViceHook: GTA VI script hook, .asi loader and trainer

![ViceHook: script hook and .asi loader for GTA VI story mode under VIctory, with a full cheat menu](assets/social-preview.png)

[![Release](https://img.shields.io/github/v/release/0x000NULL/vicehook?color=ff3e9a)](https://github.com/0x000NULL/vicehook/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/0x000NULL/vicehook/total?color=2ee6d6)](https://github.com/0x000NULL/vicehook/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-30363d)](LICENSE)

**[Download the latest release](https://github.com/0x000NULL/vicehook/releases/latest)** · drop two files into
`%LOCALAPPDATA%\victory\mods` · press **F4** (or RB + d-pad right) in game.

Project page, changelog and a checksummed mirror of every release: **[projects.ethanaldrich.net/vicehook](https://projects.ethanaldrich.net/vicehook/)** · how the GTA VI script VM works: [NATIVES.txt](https://projects.ethanaldrich.net/vicehook/NATIVES.txt.html)

GTA VI mods that run on ViceHook: **[gta6mods.sh](https://gta6mods.sh)** ([ViceHook's page there](https://gta6mods.sh/m/vicehook))

A script hook, `.asi` plugin loader and trainer (mod menu) for GTA VI story mode running under
[VIctory](https://github.com/trustno1-coder/VIctory-NVIDIA), in the spirit of
Script Hook V for GTA V. Plugins register a script, loop with `WAIT`, and call the game's
natives. **ViceMenu**, a full cheat menu, ships with it. For plugin authors and researchers, it also has
an in-game native console, a tracer for the game's own native calls, and hot reload.

Target: the Xbox Series build v1.0.2.1 (`game_scarlett_master.exe`, PE timestamp
`1794606036`) under VIctory-NVIDIA. Offline story mode only; nothing here touches online play.

## Install

1. Run the game under VIctory-NVIDIA once, so `%LOCALAPPDATA%\victory` exists.
2. Copy `ViceHook.dll` and `ViceMenu.asi` (and any other `.asi` plugins) into
   `%LOCALAPPDATA%\victory\mods` (make the `mods` folder if it isn't there).
   VIctory loads every DLL in that folder at start; ViceHook then loads the `.asi`
   files beside it.
3. Start the game as usual. Press **F4** in game.

To uninstall, delete the two files. ViceHook writes `ViceHook.log` in the same folder:
look there first if something doesn't work.

### Other layers

Layers built on VIctory work the same way: copy the same files into that layer's `mods` folder.
ViceHook finds the game by its own debug record (`game_scarlett_master.pdb`), whatever the layer
names the module, and `ViceHook.log` says which module it found.

| Layer | Mods folder | Tested |
|---|---|---|
| VIctory, VIctory-NVIDIA | `%LOCALAPPDATA%\victory\mods` | yes |
| foxhound and other VIctory forks | `%LOCALAPPDATA%\victory\mods` | no |
| darner | `%DARNER_HOME%\mods`, else `%LOCALAPPDATA%\darner\mods` | no |
| larp (listed as CNF) | `mods` in larp's folder, plus the loader in `bin` (below) | yes |
| GIMZZY's larp build (a fork of larp) | the same as larp | yes |

Under darner, the **Gamepad** input mode's Sony fallback and **DualSense (Native)** read the controller
directly, not through XInput: ViceMenu's pad buttons and its input blocking don't see that controller
there. The keyboard works. darner uses F1 for its own settings menu.

**larp** maps the game the same way (`larp-image-*`) but loads no mods folder, so ViceHook ships a
small loader for it: `xinput1_4.dll` (from `bin\larp` in the release, or the `ViceHookLoader` target).
larp's program imports that DLL, and Windows takes the copy beside the program first:

1. Copy `xinput1_4.dll` into larp's `bin` folder, beside `larp.exe`.
2. Make a `mods` folder in larp's own folder (beside `bin`, `series-x.cmd` and `options.ini`) and copy
   `ViceHook.dll` and your `.asi` plugins into it.
3. Start the game with `series-x.cmd` as usual.

The loader hands every XInput call on to the system's `xinput1_4.dll` unchanged, loads
`mods\ViceHook.dll`, and writes one line to `mods\ViceHookLoader.log`. Without a `ViceHook.dll` in `mods`
it does nothing else; delete it from `bin` to undo. larp reads controllers through SDL 3, not XInput, and
ViceHook reads the same SDL gamepads (PlayStation pads included), so pad buttons reach plugins and
`blockGameInput` keeps them from the game as with XInput pads. larp uses F9 and F10 itself.

## ViceMenu

| Keyboard | Xbox pad | |
|---|---|---|
| F4 | RB + d-pad right | open / close |
| Num 8 / Num 2 | d-pad up / down | move |
| Num 4 / Num 6 | d-pad left / right | change a value |
| Num 5 | A | select |
| Num 0 | B | back |

Keep NumLock on: with it off the numpad sends the arrow keys, which VIctory maps to the d-pad. While
the menu is open, the pad's d-pad, A and B don't reach the game (the sticks still do). That works for
Xbox pads, which VIctory reads through XInput, but not for PlayStation or other HID pads.

- **Player**: god mode, heal (health and all six vitals), never wanted, clear or set the
  wanted level, police ignore you, everyone ignores you, no ragdoll, invisible, unlimited
  stamina, fast run with a speed choice, freeze, super jump, launch up, bring the other
  protagonist to you.
- **Weapons**: explosive bullets and one-shot kills (on the target you aim at), infinite ammo
  (no reload), the game's own cheat weapon sets (basic, gunslinger, heavy, stealth).
- **Vehicle**: repair and clean, indestructible, auto repair, engine power (up to x50), speed
  boost, stop, jump, flip upright, fix tyres, open / close all doors, lock / unlock, lights,
  engine on, seatbelt, invisible vehicle, explode.
- **Teleport**: to the map waypoint (waits for the ground to load), into the nearest vehicle,
  to the other protagonist, forward / up / down, three saved positions, no-clip (W/S along the
  camera, Space/Ctrl up and down, Shift faster).
- **Time**: hour ±1, presets, freeze clock, follow the PC clock, game speed (slow motion).
- **Weather**: eleven weather types, keep the weather, back to normal, rain, wind speed.
- **World**: traffic and pedestrian density, no random police / trains / boats, pedestrians
  flee, gravity, clear the area, explosion ahead.
- **Misc**: show position, speedometer, clear screen effects, next radio track, stop camera
  shake, log position.

Toggles are re-applied while on, because the game's own scripts set the same state back.
All of it was tried in game on 2026-11-30, as were the console, tracer, hot reload and notifications below.
Spawning was tried in game on 2026-12-01: objects and vehicles through `spawnObject`/`spawnVehicle` and the
console, and peds with the same calls `spawnPed` makes, from a test plugin.

Not possible yet: single-weapon give, money, vehicle colours.
Objects, vehicles and peds can be spawned through the SDK (`spawnObject`, `spawnVehicle`, `spawnPed`) and
the console's `spawn` command, but not from the menu yet. GTA VI creates entities through async natives that return a
task object. How that was worked out is in [docs/SPAWNING.md](docs/SPAWNING.md).

## Native console

Press **`** (the key left of 1) in game. Type a native's name and its arguments; the result shows
below, and every call and result also goes to `ViceConsole.log`. That leaves a record you can use to
name the 4,700 natives that are still unnamed. While the console is open, keys don't reach the game
or plugins.

```
SET_CLOCK_TIME 12 0 0
GET_ENTITY_COORDS me false          -> $1 = (123.40, -456.70, 21.03)
SET_ENTITY_COORDS me $1 false false false false -1.0
GET_ENTITY_MODEL veh                -> $2 = 0x6B13B6B43F959856   (model keys are 64-bit)
GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD here &0 &1
```

Arguments can be numbers, `true`/`false`, `"text"` (its hash), `me`, `veh` (your vehicle), `here` (your
position), `x y z` for a vector, `$1 $2 ...` for earlier results, and `&0`…`&7` for zeroed buffers, which
are shown after the call (for natives that write through a pointer). Tab completes a name, and the
native's parameter types and confidence show as you type. Also: `find TEXT`, `info NAME`,
`call 0xID cells...` (any id, raw cells), `peek ADDR|$n [bytes]`, `# note`, `help`.
`spawn object|vehicle|ped KEY` creates one 3 m in front of you (`KEY` is a 64-bit model key, such as one from
`GET_ENTITY_MODEL veh`). `tasktypes [token]`, `pin` and `unpin` are for the spawning research.

For scripted tests, put console lines in `ViceConsole.run` beside `ViceHook.dll`: they run each time the
file changes, even with the console closed, and `wait MS` pauses between them. The output goes to
`ViceConsole.log`.

## Native call tracer

From the console:

- `trace NAME`, `trace PREFIX*` or `trace 0xID` logs the game scripts' own calls to those natives to
  `ViceTrace.log`: each distinct call with its decoded arguments, its result and the calling script thread.
  Calls from ViceHook and plugins are left out.
- `trace count 10` counts calls to every native for 10 seconds. Doing something in game during the
  count (opening a door, starting a car) shows which natives it uses.
- `untrace` stops tracing.

This is the quickest way to work out what an unnamed native does.

## Hot reload

**Insert** (or `reload` in the console) unloads every plugin and loads them again. Plugins load from
copies in `%TEMP%\ViceHook`, so you can rebuild an `.asi` straight into the mods folder while the
game runs, then press Insert. `GetModuleFileName` still gives a plugin its path in the mods folder.
A plugin that starts its own threads must stop them in `DLL_PROCESS_DETACH`.

## Writing plugins

The SDK is `sdk/inc` plus `ViceHook.lib` (both in the release zip under `SDK/`).

```cpp
#include "natives.h"   // includes main.h, types.h, nativecaller.h

void scriptMain() {
    for (;;) {
        Ped me = PLAYER::PLAYER_PED_ID();
        Vector3 p = ENTITY::GET_ENTITY_COORDS(me, FALSE);
        char text[64];
        snprintf(text, sizeof(text), "%.1f %.1f %.1f", p.x, p.y, p.z);
        drawRect(0.40f, 0.01f, 0.20f, 0.03f, 0x101418E0);
        drawText(text, 0.50f, 0.014f, 0.018f, 0xFFFFFFFF, 1);
        WAIT(0);
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) scriptRegister(module, scriptMain);
    if (reason == DLL_PROCESS_DETACH) scriptUnregister(module);
    return TRUE;
}
```

Build it as a DLL named `*.asi`, x64, linked against `ViceHook.lib`.

| Export | |
|---|---|
| `scriptRegister(module, main)` / `scriptUnregister(module)` | a script's main runs as a fiber on the game's script update thread |
| `scriptWait(ms)` / `WAIT(ms)` | give the frame back; resume after `ms` (0 = next frame) |
| `nativeInit(id)`, `nativePush64(cell)`, `nativeCall()` | call a native by its 64-bit id; `natives.h` wraps all 6,829 |
| `nativeExists(id)` | whether the id was found in the running game |
| `keyboardHandlerRegister(h)` / `Unregister` | key transitions while the game has focus (Script Hook V's signature); pad buttons (XInput, and SDL 3 under larp) arrive as `VK_GAMEPAD_*` |
| `blockGameInput(VH_BLOCK_KEYBOARD \| VH_BLOCK_PAD_NAV)` | keep keys, or the pad's d-pad, A and B, from the game this frame (call it every frame) |
| `getPadState(&pad)` | every pad merged (XInput, and the layer's SDL 3 gamepads under larp): buttons, sticks, triggers, in `XINPUT_GAMEPAD`'s layout |
| `drawRect`, `drawText` | the 2D overlay: coordinates 0..1 of the window, colours `0xRRGGBBAA`; draw every frame |
| `createTexture(path)`, `drawImage(id, x, y, w, h, opacity)` | PNG/JPEG/BMP images on the overlay; `h <= 0` keeps the aspect ratio |
| `showNotification(text)` | a message in the corner for a few seconds |
| `spawnObject(key, pos, &out)`, `spawnVehicle(key, pos, heading, &out)`, `spawnPed(key, pos, heading, &out)` | create an object, vehicle or ped from a 64-bit model key; waits a few frames, so call it from a script fiber |
| `getGameVersion()`, `getHookVersion()`, `getGameBase()`, `logLine()` | |

### How the GTA VI script VM differs from GTA V

- Natives have no name hashes. Each native's handler carries its own 64-bit id, which it
  writes out when called with a negative argument count. ViceHook reads those ids from the
  game's code at start and binds natives by id, so no addresses are hard-coded: 6,820 of the
  6,829 known ids bind on 1.0.2.1.
- Arguments and results are 8-byte cells. An entity is a 16-byte reference (two cells, `Entity`
  in `types.h`), not an int handle. A `Vector3` is two cells (x and y in one, z in the next).
- Headings are radians. Model keys are 64-bit.
- There is no global array; shared script state lives in module statics.
- There are no script drawing natives (the UI is data-bound), hence ViceHook's own overlay: a
  click-through layered window over the game, drawn with Direct2D. VIctory and larp run
  borderless (larp's full screen is a borderless window too), so it shows; it is hidden while
  nothing is drawn. It covers the window in front (chosen every time, not once at start), in
  physical pixels on any monitor, and `ViceHook.log` says what it covered, where it went and,
  when a menu is drawn but can't be seen, why (`overlay: ...` lines). A file named
  `overlay-legacy-dpi.txt` beside `ViceHook.dll` turns the per-monitor DPI handling off.

Names in `natives.h` come from the GTA VI NativeDB (see [NOTICE.md](NOTICE.md)). Each wrapper
carries the entry's confidence: `verified-*` names are checked in game, `corroborated` ones
match the code layout, `guide` names are unchecked. Argument meanings marked `Any` are unknown.

## Building

Visual Studio 2022 (MSVC, x64) and CMake 3.21+. MinHook is fetched at configure time.

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
cmake --install build --config Release --prefix dist
```

Offline tests, no game needed:

- `build\Release\selftest.exe [path to game_scarlett_master.exe]` tests the console's argument parser and the
  tracer's hook on a stand-in handler. Given the exe, it also checks the native scan against your dump (it
  only maps the file; no game code runs).
- `build\Release\reloadtest.exe build\Release\testplugin.asi` tests plugin loading from copies, the paths
  plugins see, and hot reload.
- `build\Release\overlaytest.exe <image> out.png` renders rectangles, text, images and notifications
  through the overlay's paint code into a PNG.

`python tools/gen_natives.py` regenerates `sdk/inc/natives.h` and `src/native_table.inc` from `data/`.

A file named `ViceMenu.selftest` beside `ViceMenu.asi` makes the menu check itself once you're
in the world: it reads and writes the clock and position back, heals, opens the menu for a
minute and logs PASS/FAIL lines to `ViceHook.log`.

## How it works

1. VIctory loads `ViceHook.dll` from its `mods` folder before the game starts (larp: the loader in its
   `bin` folder does, see *Other layers*).
2. ViceHook waits for the layer to map the game (the largest module whose debug record names
   `game_scarlett_master.pdb`, or that is named `victory-image-*` / `darner-image-*` / `larp-image-*`), then scans its
   exception table for native handlers and reads each one's id. The game's TLS slot (the layer redirects the game's
   `gs:[0x58]` loads to it) is found the same way it is used, not assumed: it differs between runs.
3. It detours the handler of `PLAYER_PED_ID`, which nearly every game script calls every frame
   (about 100,000 call sites in 722 programs), and once per game frame (`GET_FRAME_COUNT`
   changes) ticks the plugin scripts there: on the game's update path, with a game script thread
   current. A tick polls the keyboard, switches to each script fiber whose wait is over, and
   publishes the frame's draw list to the overlay. Ticks always happen inside the same game
   script thread (the one calling on most frames, re-elected if it ends), because many ped and
   entity flags are owned by the script thread that set them: one set under another thread
   could not be cleared.
4. It loads every `.asi` beside it (from copies in `%TEMP%\ViceHook`, for hot reload). Each one
   registers its scripts from `DllMain`.

Every native call is guarded: a fault is caught, logged once per native, and returns zeros.

## Licence

MIT for ViceHook's code ([LICENSE](LICENSE)). The native database and `natives.h` are CC BY
4.0. See [NOTICE.md](NOTICE.md). Not affiliated with Rockstar Games, Take-Two, VIctory or
Script Hook V.
