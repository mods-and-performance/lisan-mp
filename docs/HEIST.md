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

## Not shared yet

Each game has its own clerks, customers and police, and only the one who did something in their own game gets stars.
Who one player holds at gunpoint gives up in the others' games too: each picks its own person at that spot
(`client/held.h`). A hold-up stays one: with the gun down they stay scared, they do not go back to normal. One who is
killed goes down everywhere. A customer whom only one of the games has is not shown in the other.

## The police car

The server learns it from the first police car that comes after a robber, and keeps it for everyone. Until then
`/patrol` gives a normal car. `/copcar` saves the car you sit in instead.

## What is kept

Stores, the police car and players' money are in `heist.txt` where the server runs (`--heist <file>` for another).

## Trying it alone

`vimp-bot --names Rosa --count 1 --heist robber` robs where you started once you walked 60 m. When you rob, it comes and
holds the people there while you take the cash, and gets its part.
`--heist holdup` stays with you and does what you type: `rosa rob` inside a store, facing the clerk (a real robbery:
yours should give up, and stay scared once the gun is down), `rosa hit` on the street (the nearest shared person: they
run or hit back). `/bring` gets it to you.
`--heist helper` stays with you from the start and only helps. `--heist cop` comes after you when you rob. All only walk where you walked.

## The wire

Blobs of kind 11, both ways; see `proto/src/heist.rs`. A client that never says ACT_HELLO gets none.
