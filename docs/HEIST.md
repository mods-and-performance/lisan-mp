# Robberies and the police

One player robs a store. Everyone else is told, and can help or respond as police. The server has all the rules
(`server/src/heist.rs`); the client shows them (`client/heist.h`).

## Playing

| What | Pad (hold) | Chat |
|---|---|---|
| Rob the place you are in | D-pad right | `/rob` |
| Help in a robbery | D-pad right | `/join` |
| Respond as police | D-pad left | `/cop` (again: off duty) |
| A patrol car (on duty, outside) | D-pad right | `/patrol` |
| Leave the robbery, or go off duty | D-pad left (police) | `/quit` |
| Your money | | `/cash` |
| Save the place you stand in as a store | | `/store <name>` |
| Save the car you sit in as the police car | | `/copcar` |

## Rules

- A place can be robbed when the game says you are inside a building, or within 15 m of a saved store. On foot only.
- Alone the till takes 40 s and holds $2,000. Each helper adds $1,500 and half as much speed again. The money is
  split equally among those who were in the store.
- All of the crew out of the store for 4 s: the robbery ends with what is in the bag.
- Got away: 150 m from the store with no police within 100 m, for 15 s. Only then is the money yours.
- An arrest: an officer on foot within 4 m of a robber who stands (5 m if they sit in a stopped car) for 3 s, or
  within 2.5 m of one who runs for 6 s. The robber loses the money and cannot rob for 60 s; the officer gets half of
  it, $500 at least.
- A robber who dies loses the money. The same store can be robbed again after 2 minutes.
- Police see a suspect live within 120 m, and farther off where they were, every 6 s.
- No `/tp` during a robbery or a chase.

## The police car

No police model key is known yet, so `/patrol` gives a normal car until one is saved. With `players_only=0` and
`freeroam_wanted=1` in vimp.ini the game has its own police: sit in one of their cars and type `/copcar`. The server
keeps it for everyone.

## What is kept

Stores, the police car and players' money are in `heist.txt` where the server runs (`--heist <file>` for another).

## Trying it alone

`vimp-bot --names Rosa --count 1 --heist robber` robs where you started once you walked 60 m, and helps when you rob.
`--heist cop` comes after you when you rob. Both only walk where you walked.

## The wire

Blobs of kind 11, both ways; see `proto/src/heist.rs`. A client that never says ACT_HELLO gets none.
