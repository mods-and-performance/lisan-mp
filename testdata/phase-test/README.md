# Local phase test

From the repo root, run `cargo run --offline -p vimp-server -- --cfg testdata/phase-test/server.cfg --heist testdata/phase-test/heist.txt`. Connect to `127.0.0.1:7799` with distinct player names. Use a windowed or borderless client with NUI enabled and `dev=1` in `vimp.ini`.

**Keep this on loopback.** Every player has admin command access. The server uses proxy furniture and one-minute business days. SQLite and recorded places live beside the config. Back up the place recordings before resetting the test world.

Follow the [owner checklist](../../docs/PHASE-TEST.md). For the automated checks, run `cargo test --offline -p vimp-server --lib all_resources_tests`. The page check uses V8 offline. Set `NODE` to a Node.js 18+ executable if it is outside PATH.
