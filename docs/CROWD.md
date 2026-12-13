# The same people and traffic for everyone

A game only fills the streets around its own player. So players apart each have their own game's people and traffic;
when they meet (100 m), one game runs them for everyone there and the others' go off, until they part (150 m). The server
says who (`server/src/streets.rs`, MSG_STREETS): `crowd=host` in `vimp.ini` goes before the others, then who joined
first. Only the game running the streets claims people and traffic. A follower releases its claims immediately and
allows five seconds for copies to arrive before clearing local traffic outdoors, outside a police response.
Copies are shown up to 180 m away.
`crowd=off`: never ours, only copies. Code: `client/crowd.h`.

With `sync_clock=1` (default), a follower uses the nearby street owner's time of day. The owner publishes every
three seconds. Differences under two game minutes are left alone. When the players part or disconnect, the follower
undoes the corrections while keeping elapsed time. A local jump over five game minutes gives the game control for
one real minute. For a story sequence that controls time, use `sync_clock=0`. Weather stays local.

New player and street copies wait for an outfit check before appearing, up to five seconds (2.5 seconds if no
outfit arrives). Loading can continue after that limit. Check `look:` in the log for late or missing pieces.

| vimp.ini (the host's) | Default | |
|---|---|---|
| `crowd` | `0` | `host`: ours before the others' where players meet; `off`: never ours |
| `crowd_traffic` | 40 | how busy the roads are, percent: how many cars the host's game puts there, and how many are shared (half that number) |
| `crowd_people` | 40 | the same for people on foot (shared: two fifths of it) |
| `crowd_cars` | 50 | never more cars shared at once than this; each brings who is in it |
| `crowd_peds` | 40 | never more people on foot than this |

**How busy.** Anyone can change the traffic while playing: `/cars 60` in the chat (0 to 100), or Traffic in the settings
menu (F2). Everyone is told; the host's game does it and writes it into its `vimp.ini`. More come over the next minute;
fewer as the ones there drive off. People on foot stay as `crowd_people` says. Each copy costs the others' PCs something:
lower it if a friend's game runs badly.

Who hosts the session should have `crowd=host`; with it on two, who joined first goes first.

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

**Taking a car.** Any of them can be taken, by the same button as in the story. The thief's game says when it gets in
(ACT_CAR): the host's game holds the real car still. At the wheel: the host's game puts whoever is in it out (they run,
or hit back) and lets go of it. The thief keeps the copy, now their own car; the host's real car shows it. When the host
takes a shared car, the others' copy becomes the host's car the same way.

**Looks** (`client/clothes.h`, `client/look.h`). Cars go with their paint and parts, people and players with the clothes
they wear: read from the real one once (a player's own every 2 s, a player's car every 3 s) and put on the copies, 3
people at a time. `same_look=0` turns it off. In `vimp.log`: `look:`.

**Testing.** With one PC, `dev=1` and `crowd_twins=1` on the host: the first 4 cars and 5 people shared get a copy beside
them in the host's own game, made, dressed and moved as another player would see it. `vimp-bot --heist holdup`: "rosa
steal" has the bot take one of the host's cars. `vimp-bot --crowd` is a host with no game (4 cars, 8 people, in circles round the first real player).
In `vimp.log`: `crowd: sharing ...` (host) and `crowd: copies: ...` (the others), every 10 s.
