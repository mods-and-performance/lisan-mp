# Unattended game test

Run from a Windows checkout with the perf-test layer installed under
`%LOCALAPPDATA%\Programs\CNF-Larp-rx7700xt-perf-test`, a working saved game,
WebView2, NUI enabled, and the usual F1 and F2 bindings. Keep the game in front during the phone test. Leave the game closed
and TCP and UDP port 7799 free. The layer must load mods. With SDL-only input
leave the controller connected so larp polls it. No button presses are needed.

## Build first

The launcher never builds. Refresh the binaries after merging, including
ViceHook. The Opus path below is the existing checkout on this PC.

```powershell
cargo build --release -p vimp -p vimp-server
python -m cmake -S vicehook -B build/vicehook -A x64
python -m cmake --build build/vicehook --config Release --target ViceHook ViceHookLoader
python -m cmake -S client -B build/client -A x64 "-DVICEHOOK_DIR=$PWD/vicehook" "-DVICEHOOK_LIB=$PWD/build/vicehook/Release/ViceHook.lib" -DOPUS_DIR=C:/Users/jorda/source/repos/lisan-mp-release/third_party/opus
python -m cmake --build build/client --config Release
.\build\client\Release\selftest_test.exe
```

## Run

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\selftest.ps1
```

The script stages the two release executables, ViceHook.dll, vimp.asi and
the sample ini under `build\test4`. Normal `vimp play` installation applies.
Remove any explicit launcher config overrides for `asi` or `vicehook` that
would select an older build. Each run gets a new folder with a copy of
`testdata\phase-test\server.cfg`, fresh SQLite state and launcher/server
logs. This keeps repeat purchases independent. The server uses this checkout's
built-in resources and binds to 127.0.0.1 only. The phase config grants everyone
admin access. Keep it on loopback.

The launcher watches `%LOCALAPPDATA%\Programs\CNF-Larp-rx7700xt-perf-test\mods\vimp-selftest.log`
for up to ten minutes. Success requires 29 PASS lines, matching totals, no FAIL
and no script errors. It exits nonzero on missing or incomplete results. It
tracks the two started processes and the launcher's own layer child by PID,
gives the game time to close, then cleans up those processes only.

## What the log means

* ViceHook reads the launch environment before the first client tick.
  With `--vimp dev=1` and either `--vimp selftest=1` or `--vimp autoplace=1`
  it pulses A through SDL3 and XInput and Return through the keyboard hook.
  Pulses stop when the player is present after fade-in or after four minutes.
  Look for `selftest: in world` after spawn placement. Autoplace runs its own
  sweep. Selftest takes precedence if both are set.
* The minimap check reads CMinimap and checks the radar visibility guard.
  It cannot confirm the final pixels. The deck test sends F2, shoulder,
  trigger, D-pad and select events through the settings handler. It checks
  the exact server bank reply, moves from the requested spawn to the surveyed
  bungalow door, buys through Home, then checks ownership, inside state and
  the change and restoration of the server routing bucket.
* F1 goes through the Lua key mapping. After two seconds of continuous focus,
  each phone button must open its view, complete a successful data request and
  render a visible list row. Valid empty lists can show an empty-state row.
  The page reports through its Lua NUI callback.
* Circle goes through the pad hooks and the deck key handler. For the phone,
  the runner waits for the page window to take the foreground and sends Escape
  through SendInput, releasing it across the focus change. This build has no named pause-menu native. The
  runner checks UI release, gameplay camera and advancing game time over at
  least 1.8 seconds. A pause that stops script ticks entirely leaves a
  `selftest: checking` line and causes a launcher timeout.
* The chat handler submits `/e cower` and checks for a new cower task
  (46 and 130 together, as recorded in EMOTES.md).
  The runner checks Lua errors, flushes `selftest: done N pass M fail` and
  requests window close only with `--vimp selftest_quit=1`.

For offline checks run `cargo test --workspace` and the Release
`selftest_test.exe`. The latter exercises step ordering, timeout boundaries,
response matching and totals without starting the game.
