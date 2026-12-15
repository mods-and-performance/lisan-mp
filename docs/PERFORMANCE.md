# Keeping frame cost predictable

## Measure first

Use `/resmon` or the developer HUD menu's Resource monitor. The overlay refreshes twice a second and ranks five resources by average milliseconds per client frame. Every ten seconds look for `resmon:` beside `perf:` in the client log. The window resets after logging. Zero-work frames count. Several calls in a frame add together before the maximum is recorded.

These are elapsed times around Lua dispatch, including synchronous native calls. Nested events and cross-resource exports charge the callee while the caller's clock is paused. Resource startup, asynchronous rendering, WebView2, DWM and GPU work fall outside this measure. Compare frame gaps (especially p95 and p99), total client time, and individual resource times on the same route and graphics settings. Repeat with no UI, a toast, an open page, and after closing it. Verify the helper window hides after the last visible page closes and still wakes on focus.

Use these starting budgets per resource. Revisit them against representative hardware and player counts.

* Aim for at most 0.05 ms average per client frame while idle and 0.20 ms while active. Investigate peaks above 1 ms. Watch the sum as resources accumulate.
* Server Lua ticks have a 0.5 ms average and 5 ms peak budget. Either overrun produces one warning per resource per ten-second sample window. Tick measurements include synchronous work triggered within that tick. Separately dispatched network events are outside this budget.

## Keep idle work bounded

* Prefer event handlers. Use `Wait(visible and 0 or 750)` for continuous drawing or active input. Sleep 500–1000 ms when distant or idle. The builtin test flags literal `Wait(0)` in client scripts, including Citizen.Wait. Keep frame-rate waits conditional at the call site.
* Filter by routing bucket first. Objects already stream the nearest 64 within 100 m. Empty spawn scans back off for 500 ms and new data wakes them. Interior door maintenance runs once a second within 40 m.
* Prompt snapshots refresh on edits, bucket changes and movement of 20 m or more sampled every 500 ms. The server sends points within 120 m or interaction radius plus 60 m, whichever is larger. World-map blips stay available across the bucket. Without a pose only blips are sent. Unchanged movement snapshots cost no network traffic.
* Clients cache nearby candidates with a 20 m margin and draw markers within 60 m. Dense clusters use the nearest 64 and refresh every 100 ms. Avoid stacking more interactions than that in one spot. Keep server-side interaction validation independent of rendering.
* NUI pages should hide all direct body UI roots with `hidden` or `display:none` while closed. Remove or hide toast roots on timeout and release focus when closing. An empty visible wrapper keeps the overlay awake. The shim reports visibility changes without waiting for an animation frame. The helper aggregates all pages and honors focus independently.

## Offline checks

Run `cargo test --workspace`, build with `python -m cmake --build build/client --config Release`, and run the Release test executables. The accumulator test is `resmon_test.exe`. Use `scripts_test.exe --math` for standalone targeting checks. Full scripts, wire and voice checks need a local test server. The phone capture test needs a paired audio source playing music.
