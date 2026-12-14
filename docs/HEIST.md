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
  with another of the crew for 5 s of the getaway. Who did nothing gets nothing.
- An arrest: an officer on foot within 4 m of a robber who stands (5 m if they sit in a stopped car) for 3 s, or
  within 2.5 m of one who runs for 6 s. What the robber carried is gone, and they cannot rob for 60 s; the officer gets
  half of it, $500 at least. The others keep what they carry.
- Who dies drops what they carried; one of the crew can pick it up within 2 minutes.
- Police see a suspect live within 120 m, and farther off where they were, every 6 s.
- No `/tp` or `/bring` during a robbery or a chase.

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

With `vimp_db`, see [Server economy](ECONOMY.md) for saved stores, budgets, dirty money and ACE permissions.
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

Blobs of kind 11, both ways; see `proto/src/heist.rs`. A client that never says ACT_HELLO gets none.
