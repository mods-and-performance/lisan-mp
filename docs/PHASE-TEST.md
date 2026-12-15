# Phase 0 + 1 in-game checklist

Use the [local setup](../testdata/phase-test/README.md). Replace 1 (owner) and 2 (driver) with the actual player IDs.

## Headless client scripts check

Before the in-game walkthrough, you can run the built-in resources against a local server with native stubs (no game):

1. Build `scripts_test` (see `client/CMakeLists.txt` comments).
2. `cargo build --release -p vimp-server`
3. Start the server on a free loopback port, e.g.  
   `target/release/vimp-server --bind 127.0.0.1:7811 --cfg testdata/phase-test/server.cfg`
4. `build/client/Release/scripts_test.exe 127.0.0.1:7811 30` — exit code 0 means resources ran with no script errors.  
   Shorter smoke test: `testdata/clientchecks/server.cfg` and ~12 seconds.

## Survey first

1. Start the local server with the phase config. Run `/survey status` for counts or `/survey` for the full grouped list.
2. Run `/survey next`. Walk to the named point, face the intended direction and stand still on foot. Hold Triangle on the PS5 pad or E on the keyboard. Check for **Saved** and the next instruction.
3. Use `/survey skip` for inaccessible points. Check `/survey status` again, then `/survey stop`. Review the JSON changes and restart the server before testing resource interactions. See the [survey guide](SURVEY.md) for backups, interiors and model verification.

## Phase 0

1. **Record a place.** At a doorway run `/place new test_cafe public`, then `/place door`. Inside, run `/place inside`, then `/place exitdoor` at the threshold. Run `/place save` and `/place goto test_cafe`. Check the marker on both clients.
2. **Harvest props.** Run `/props scan auto`, pause two seconds per room, then `/props stop`. Outside, use `/props next`. For a matching chair, try `/props label seating chair_01a sit`. Finish with `/props stop`.
3. **Trace the game phone.** Run `/gphone`, then `/gphone trace`. Keep the phone closed until ready. Open a list, scroll and close twice. Toggle `/gphone trace` off. Save `ViceTrace.log` and `vimp.log`.
4. **Check interiors.** Run `/interior gas_station_store`, check the floor, then `/interior probe` and `/interior exit`. Verify the exterior return.
5. **Check interaction and sync.** Run `/prompttest` and hold **Triangle** until the bar fills. Run `/testprop`, then `/testprop remove`. Both players should see the change.

## Phase 1

6. **Fund and enter.** Run `/setbalance 1 bank 200000` and `/setbalance 1 cash 5000`. Buy with `/property buy keys-trailer`. Stand in open space and run `/property enter keys-trailer`. The unsurveyed trailer uses this spot for building until restart. Player 2 should disappear.
7. **Furnish and use.** Run `/build`. Use **D-pad** to select a safe, **Cross** to preview and place, **Circle** to exit. Hold **Triangle** at the safe, deposit $100 and check `/property safe`. Have player 2 run `/property ring keys-trailer`. Check the notification and run `/property exit`.
8. **Collect income.** Run `/business buy vb-coffee`. Wait just over a minute, then `/business tick`, `/business info vb-coffee` and `/business collect vb-coffee`. Check `/balance 1 bank` for the payout.
9. **Drive a taxi.** Run `/setjob 2 taxi 0`. Player 2 runs `/duty`. Outdoors, player 1 requests a taxi in `/phone` > Services. Player 2 accepts in Services and holds **Triangle** on foot at pickup. Board together, drive over 50 m for at least 15 seconds and run `/endfare`. Check both balances.
