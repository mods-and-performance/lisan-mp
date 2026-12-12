# lisan-mp

A private working copy of VI:MP, a multiplayer mode for GTA VI under larp. It is set up to run on
the lisan al gaib layer (an AMD 7000-series larp build). It bundles ViceHook and carries fixes
found while testing in game.

## What is here

- **VI:MP:** everything outside `vicehook/` and `lisan/`, from
  [bcortezf/VI-MP](https://github.com/bcortezf/VI-MP) v0.2.3 (MIT, see `LICENSE`), with history.
- **`vicehook/`:** ViceHook from [ACDevkit/vicehook](https://github.com/ACDevkit/vicehook), branch
  `larp-support` (MIT, see `vicehook/LICENSE`), added with `git subtree` so its history is kept.
- **`lisan/`:** test scripts for one PC, the client settings used in the tests (`vimp.ini`), and a
  recorded walk into a building (`vimp-rec-building.csv`, for `vimp-bot --replay`).

## Fixes on top of upstream

1. **Remote players were invisible: only name tags showed.** ViceHook's `spawnPed` passed cell 4 = 1,
   a value copied from a cutscene's create call that keeps the ped hidden for good. Calling
   `SET_ENTITY_VISIBLE` afterwards showed nothing. With 0, the game shows the ped as soon as it is
   made. In the ped lab, 0 of 6 peds showed with 1 and 3 of 3 with 0. In game, both bots are now
   visible (`vicehook/src/spawn.cpp`).
2. **Floor guard (`floor_guard=1`, the default).** Sometimes our game has no floor loaded under a
   remote player who is on foot. The client then pins the interior at the remote's pose. If the ped
   sinks 0.8 m below its pose, the client turns its gravity off and holds it at the pose's height
   until the floor is back. Test bots inside the solid store by the gas station were put back every
   1.2 s before this; now they never are. A replayed walk into a real building fell 0 times even
   without the guard, and the guard fired 0 times on that walk (`client/vimp.cpp`).
3. **Crew bots (`vimp-bot --crew`).** The bots follow the first player who is not a bot, walking that
   player's own path 2, 3.5 and 5 m back, so they stay on the ground on slopes and stairs. They draw
   a gun when the player does and take the passenger seats of the player's car. A car with players
   in it gets one tag above it, "N passengers", in place of their name tags (`bot/src/main.rs`,
   `client/ui.h`).
4. **Guns for remote players.** This build has no `GIVE_WEAPON_TO_PED`. `VI_GIVE_ITEM_TO_PED_ASYNC`
   does the job with the item hash in cell 4 and 100 in cell 6 (found with `weapon_lab=1`: 5 of 5 lab
   peds got the pistol). The gun goes in hand 2 s later, once it has arrived; doing it in the same
   frame as the give crashed the game. Only guns listed in `give_ok` are given (the pistol
   `362C337E` by default), and any other gun gets the pistol instead: the give of a gun from a car
   trunk (`5DD5E66D`) crashed the game.
5. **Catching up (`far_slide=2.5`).** A ped more than 2 m behind its pose is pushed toward it with
   `SET_ENTITY_VELOCITY` instead of jumping half-way 5 times a second; `teleport_m` went from 8 to 10.
   On long sprints the bots are still put back about once every 10 s.
6. **Test tools:**
   - `ped_lab=1` tries the creation cells and logs whether each ped ends up visible.
   - `spawnPedCells` in ViceHook takes all 13 cells.
   - `weapon_lab=1` tries give-item cells on lab peds and logs which ones end up armed.
   - `remote_model`, `collision_fix` and `split_test` are diagnostic settings.

7. **Robberies and police between players.** One player robs a store; the others can help, or respond in a patrol
   car and arrest them. The server has the rules (`server/src/heist.rs`). How to play: `docs/HEIST.md`.

## Running it with lisan

The game needs lisan's `mods\` loader, which leaves the `.asi` files beside `ViceHook.dll` to
ViceHook. That is in lisan al gaib's main branch since 7e02c9b (commit b06b7b4).

The scripts in `lisan/` assume this PC's paths, as they are now:
- `mp-test.sh` is a play test: local server, two bots, and your game; everything is put back when
  you quit.
- `crew-play.sh` is the same with the crew bots.
- `wlab-test.sh` runs the weapon lab unattended.
- `lab-test.sh`, `mplab-test.sh` and `rplab-test.sh` run unattended. The game loads the save by
  itself (`LARP_INPUT_SCRIPT`) with frame generation off.
- `rec-test.sh` makes a recording run (needs `dev=1`: change it in `vimp.ini`, since the first
  `dev=` line wins).

## Credits

- VI:MP by bcortezf and its contributors (MIT).
- ViceHook by Ethan Aldrich, `larp-support` branch by ACDevkit (MIT).
- larp, and the CNF / larp-amd builds that lisan al gaib grew from.
