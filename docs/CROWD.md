# The same people and traffic for everyone

One player's game is the host (`crowd=host` in its `vimp.ini`). It keeps its own people and traffic and shares the
nearest of them; everyone else keeps `players_only=1` and sees copies. Code: `client/crowd.h`.

| vimp.ini (the host's) | Default | |
|---|---|---|
| `crowd` | `0` | `host`: share ours (then `players_only` does nothing here) |
| `crowd_cars` | 12 | cars shared at once, at most 40; each brings its driver |
| `crowd_peds` | 15 | people on foot shared at once, at most 40 |
| `crowd_density` | 0.5 | how busy the host's own streets are (0 to 1): what is past the limits only the host sees |

Only one player should be the host: two would each show the other their own traffic, on the same streets.

**How.** The host claims each as an entity (`ENTITY_VEHICLE`, `ENTITY_PED`; numbers from 1000), with APPEARANCE (its
second word 1: the crowd's), VEHICLE for drivers, and 20 poses a second. Shared from 110 m of any player, let go past
150 m. Left out: the dead, people indoors, birds in the air, and what the game or a script keeps for itself (clerks,
a story's people, players' cars). A car a player gets into becomes that player's. A server takes 128 claims a player.
A car's height over the ground on its wheels is measured by the game that has it and sent with its model (APPEARANCE,
bytes 10-11, cm); pose flag bit 0 says it is on them. Copies, players' cars too, sit that high on the viewer's own floor.
Copies are made by a script of their own, one at a time, nearest first, so the main one never waits for them.

**Hit or held up** (`client/people.h`, `client/mood.h`). A player who hits a copy, shoots it or points a gun at it: their
game tells the person's own game (heist blob HURT), which does it to the real one. That one runs or hits back, by the
game itself or on our order after 0.7 s, and how they take it comes back (MOOD) for every copy to show. The dead stay
shared for a minute.

**Engines** (`client/pedals.h`). A car's driver sends their pedals (PEDALS), which are written into its copies; without
them, and for traffic, a guess from how the car moves. `car_pedals=0` turns it off. In `vimp.log`: `engine while moving`. The
driver's revs go with them and into a player's car copy's sound, by the variables the game has for it; `car_loud` (on)
gives that copy a tuned exhaust's level besides. In `vimp.log`: `loud:`, the copy beside the nearest car of the game's.

**Standing still** (`client/parking.h`). A copy parks on its spot, not near it, and is held there by its brakes every
frame until its owner moves.

**Not yet.** Copies' cars cannot be stolen (their doors are locked). Passengers, clothes and paint are not
sent. The host's people are only there where the host's game has them: a player far away sees empty streets.

**Testing.** `vimp-bot --crowd` is a host with no game (4 cars, 8 people, in circles round the first real player).
In `vimp.log`: `crowd: sharing ...` (host) and `crowd: copies: ...` (the others), every 10 s.
