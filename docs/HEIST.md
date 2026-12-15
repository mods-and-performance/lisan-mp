# Robberies and the police

You rob a store with your own hands, as in the game itself. Everyone else is told, and can help or respond as police.
The server has the rules (`server/src/heist.rs`); the client says what its player does and shows the rest
(`client/heist.h`). The panel at the top (the money, what to do) is off unless `heist_panel=1` in `vimp.ini`.

## Playing

| What | How |
|---|---|
| Rob a store | go in, hold a gun on someone or empty a register |
| Help in a robbery | D-pad right (hold) or `/join`, or just do something in that store |
| Respond as police | D-pad left (hold) or `/cop` (again: off duty) |
| A patrol car (on duty, outside) | D-pad right (hold) or `/patrol` |
| Leave the robbery, or go off duty | `/quit`; police also D-pad left (hold) |
| Bring another player to you | `/bring` or `/bring <name>`; `/tp <name>` takes you to them |
| Your money | `/cash` |
| Save the place you stand in as a store | `/store <name>` (only gives it a name) |
| Save the car you sit in as the police car | `/copcar` |
| Crews | `/crew` (see [Crews](#crews)); `/c <text>` talks to yours |
| A staged heist | `/heist list`, `/heist start <name>`, `/heist`, `/heist stop` (see [Staged heists](#staged-heists)) |

## Rules

- A robbery starts when someone in a building, on foot, holds a gun on one of the game's people for 0.4 s or takes cash.
  Whoever does the same in that store is in it too. Standing there pays nothing.
- What you take is what the game gave you for it, and you carry it. It goes from everyone's game; its spot pays once.
- A nearby object missing over several samples for at least 1.2 seconds can be reported with zero dollars.
  A wallet that stays at zero or cannot be read gives no estimated payout. A cracked surface whose object stays
  in the world still looks different across games.
- The game's own police are on from the moment you are in a building (they are off otherwise), and come as they do in
  the story. They stay until you have lost them.
- All of the crew out of the store for 4 s: they are on the run. With nothing taken it just ends.
- Got away: no stars and no police player within 100 m for 5 s. Who never had a star has to be 150 m from the store for
  60 s instead, as the star can still come.
- When everyone is clear, the cash is split evenly between all who did something: threatened, took, or rode in a car
  with another of the crew for 5 s of the getaway, and the members of their crew (`/crew`) who are on the job with them
  (who came with `/join`). Who did nothing and is no crew mate of one who did gets nothing.
- An arrest: an officer on foot within 4 m of a robber who stands (5 m if they sit in a stopped car) for 3 s, or
  within 2.5 m of one who runs for 6 s. What the robber carried is gone, and they cannot rob for 60 s; the officer gets
  half of it, $500 at least. The others keep what they carry.
- Who dies drops what they carried; one of the crew can pick it up within 2 minutes.
- Police see a suspect live within 120 m, and farther off where they were, every 6 s.
- No `/tp` or `/bring` during a robbery or a chase.

## Crews

A crew lasts: it is kept in the database (`vimp_db`; table `kv`, script `vimp:crews`, one row per crew) and is there
again after a restart. Without a database it lasts until the server stops. Members are kept by account (the install's
license, else the name), as money is.

| What | Who | How |
|---|---|---|
| Make one (3 to 24 letters, names are unique) | anyone in no crew | `/crew create <name>` |
| Who is in it | members | `/crew` |
| Ask a player in (the invitation stands 2 minutes) | officers, the leader | `/crew invite <player>` |
| Answer | who was asked | `/crew accept`, `/crew decline` |
| Put out a member | officers (members only), the leader (anyone) | `/crew kick <name>` |
| Make an officer, or a member again | the leader | `/crew promote <name>`, `/crew demote <name>` |
| Hand it over (the old leader is an officer then) | the leader | `/crew leader <name>` |
| Go (a leader's crew goes to an officer, else a member; the last one out ends it) | members | `/crew leave` |
| End it | the leader | `/crew disband` |
| Talk to the crew (online ones, any bucket) | members | `/c <text>` |

Names in these commands are crew members' names, whole or the start of one. A crew has at most 33 members.

Crew mates in the same routing bucket are on each other's map, a buddy blip each (MSG_CREW, about once a second while
someone moves). When the game makes no blip, a mate more than 40 m off is a mark on the screen with the distance.

Scripts (`exports.vimp`):

| Export | Gives |
|---|---|
| `GetCrew(source)` | `{ id, name, rank, members, online }`, or nil; rank is `leader`, `officer` or `member` |
| `GetCrewMembers(crewId)` | a list of `{ identifier, name, rank, online, source }` (leader first), or nil |
| `IsInCrew(source[, crewId])` | whether they are in a crew (that one) |

## Staged heists

A crew's robbery in steps, defined in `plans.txt` beside `heist.txt` (read at start; the console says which plans it
left out, and why). An officer or the leader starts one with `/heist start <name>`, when as many of the crew as the plan
says are online in their routing bucket. One at a time per crew; `/heist stop` calls it off. Its members are the crew's
players of that bucket, whoever they are by then. While it is on, they cannot `/tp` or `/bring`.

```
# plans.txt
plan Bank job
crew 2                                                   # online crew members it takes (default 1)
stage prep_car model=0x1234ABCD at=-100,200,10 radius=10 time=600
stage prep_item item=drill time=300
stage hit at=-120,250,11 time=300
stage getaway at=500,600,10 radius=20 hold=10 time=600
stage payout bonus=5000
end
```

Stages go in this order: any prep stages, then one `hit`, one `getaway`, and at most one `payout`. `time` is the seconds
the stage may take from its start (none: no limit); when it runs out, the heist is off. `at=x,y,z` with `radius` (metres,
default 10) is where a stage is done. The server checks each from what it knows itself: positions, the car one sits in,
its own clock.

A ready example is in `testdata/heist/plans.txt`. Its payout adds a bonus on top of what was taken: with `bonus=2000`, a $17 take pays $2,017.

- `prep_car model=<hash or any>`: one of the crew sits in a car of that model, at `at` if given.
- `prep_item item=<name>`: one of the crew has the item in their inventory (`player:<account>`, the inventory's own
  name for the item), at `at` if given. The server asks the inventory every 2 s for those of the crew who are there. It
  needs the database (`vimp_db`); without one, a plan with an item stage does not start.
- `hack at=... hold=<s>`: minigame-free security bypass timer; at least one alive crew member stays within `radius`
  (default 4 m) for `hold` seconds (default 20 s). Leaving resets progress. Dispatches police (`police = true`).
- `hit at=...`: the robbery, as above, at that place (a saved store or not; radius default 15). Only the crew's players
  start it or join it. The take is capped by the place's till, as a store's is. Leaving with nothing ends the heist.
- `getaway at=... hold=<s>`: instead of just losing the police, each of the crew gets to the drop-off and stays `hold`
  seconds (default 10) with no stars and no police player within 100 m. Police near, or a star, starts it over; leaving the
  drop-off takes it back slowly. Arrests, going down and dropped cash are as in any robbery. The panel says where it is.
- `payout bonus=<dollars>`: when all are at the drop-off, what was taken and the bonus (only if something was taken) are
  shared as above, as dirty money through the economy.

Wanted levels and the police are as in any robbery. A heist that times out or is called off during the hit or the getaway
leaves a plain robbery: the crew keeps what they carry if they lose the police, without the bonus.

### For a dispatch (an MDT)

Server events, to `AddEventHandler` (no source):

- `heistStageStarted(info)`: `heist` (its id), `plan`, `stage` (1 on), `stages`, `kind` (`prep_car`, `prep_item`, `hit`,
  `getaway`, `payout`), `label` (in words), `x`, `y`, `z` (nil when the stage has no place), `seconds` (when it has a
  limit), `crew`, `crewId`, `bucket`, `members` (server ids), and `police`: true for the hit and the getaway, which a
  dispatch shows.
- `lisan:heist:robberyStarted` also comes for the hit, as for any robbery, with the plan's name as the store.
- `heistEnded(info)`: `heist`, `plan`, `crew`, `crewId`, `bucket`, `result` (`paid`, `failed`, `stopped`), `reason`,
  `paid` (dollars).

## Wanted together

One of the crew gets stars by their own doing: every other robber within 300 m of them who is not clear yet and has fewer
gets as many (`share_stars=0`: not for you). It happens once for each rise; from then on everyone loses the police by
themselves. Stars that came with another's are never passed on, so two players cannot keep each other wanted
(`client/shared_stars.h`).

## The same police (a test, off)

`shared_police=1`, or Shared police in F2, for every player. The game that runs the streets ([CROWD.md](CROWD.md)) shares up to
16 of its police on foot, as police and armed, and sends some after each wanted player near them. While one of those fights
you, your own game's police leave you alone; they are back 4 s after the last one stops. Nothing is deleted. Not tested in the
game yet: the police the game sends may be its own mission people, which are not shared (`police: ... the story's` in
`vimp.log` counts them), and stars may run out faster while your own police look away. Code: `client/police.h`.

## Clerks and customers

The games still populate stores separately. Each tries to match an interaction to a local person (`client/held.h`).
If nobody matches for 750 ms, the client can make a temporary person in the same interior, on the same floor
and within 20 m. It checks the model first and allows up to four at a time. A temporary person goes away on
release, silence, exit or disconnect. A confirmed death can keep a temporary body for up to 30 seconds.
Other shoppers and outfits can still differ.

## The police car

The server learns it from the first police car that comes after a robber, and keeps it for everyone. Until then
`/patrol` gives a normal car. `/copcar` saves the car you sit in instead.

## What is kept

With `vimp_db`, see [Server economy](ECONOMY.md) for saved stores, budgets, dirty money and ACE permissions. Crews are
kept there too. Staged heists are read from `plans.txt` beside `heist.txt`; the server never writes it.
By default, stores, the police car and players' money are in `heist.txt` where the server runs (`--heist <file>` for another).

## Trying it alone

`vimp-bot --names Rosa --count 1 --heist robber` robs where you started once you walked 60 m. When you rob, it comes and
holds the people there while you take the cash, and gets its part.
`--heist holdup` stays with you and does what you type: `rosa rob` inside a store, facing the clerk (a real robbery:
yours should give up, and stay scared once the gun is down), `rosa hit` on the street (the nearest shared person: they
run or hit back). `/bring` gets it to you.
`--heist helper` stays with you from the start and only helps. `--heist cop` comes after you when you rob. All only walk where you walked.

## The wire

Cash reports without item locations (including the robber bot's) count only for crew members who already
took part and are still inside the store before the getaway. The crew shares the cooldown and budget.
These are the defaults in `server.cfg` syntax. Set the job budget to zero to disable these payouts.

```cfg
set vimp_heist_empty_report 1000
set vimp_heist_empty_cooldown_ms 1000
set vimp_heist_empty_job 3000
```

Blobs of kind 11, both ways; see `proto/src/heist.rs`. A client that never says ACT_HELLO gets none (MSG_CREW goes to
every client that shows chat). A staged heist's view is PHASE_PREP while it gets ready (`title`: what to do), and VF_DROP
marks the place of its getaway as the drop-off; older clients show neither.

## Crew wars

With lisan-crime and the economy database running, use `/war id` to find your crew number. A leader can use `/war declare 2 500` to challenge crew 2 for $500 per side. The other leader has two minutes to use `/war accept` or `/war decline`. Only one challenge or match can be open server-wide. The allowed stake is $1 to $100,000.

Acceptance moves both leaders' bank stakes into escrow. A failed second payment refunds the first. Over the next 15 minutes, a server-credited kill against the opposing crew earns one point and a turf capture earns three. The winning leader's original account receives both stakes, even offline. A draw returns each stake. Restarting resumes a funded war or pending settlement from SQLite. Unaccepted challenges expire on restart.

Both crews receive phone and chat updates. Use `/war status` for the score and remaining time or `/war history` for the last ten results.
