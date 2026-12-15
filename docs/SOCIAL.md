# Social and phone

Start oxmysql and prompts first, then lisan-social and lisan-phone. Use the order in
[testdata/phase-test/server.cfg](../testdata/phase-test/server.cfg) for inventory, garages and homes.
Use a persistent server database for history and balances. The six apps share the phone list controls.
Use Up and Down to select, Enter to activate or leave a field, and Escape to return home.
Refresh reloads a list and clears its draft.

## Calls

Call an online ID or unique name, or pick an online caller from the last 30 entries.
The commands are `/call name`, `/answer`, `/decline` and `/hangup`.
Incoming calls appear in chat even with the phone shut. Set `social_call_ring_seconds`
to change the 30-second timeout (5 to 300 seconds). The caller can cancel during ringing.

Answering assigns a server-controlled voice call ID. Use the usual voice transmit control.
While connected, outgoing frames reach only the other participant, even across routing buckets.
Server mute and rate limits still apply. Incoming proximity audio remains available.
Hanging up or disconnecting clears the route. History records busy, missed, declined,
cancelled, dropped and completed calls. Interrupted calls are marked dropped on restart.

## Bayline and camera roll

Take a map photo, then select it for the next post or message. A snapshot is a coordinate
grid with a heading arrow, timestamp and server position. Heading comes from the client.
There is no framebuffer capture. Messages reference the snapshot with `[photo:ID]`.
Server scripts such as house wall art can use `exports['lisan-social']:GetPhoto(id)`
to obtain `id, x, y, z, heading, at`. IDs are public references. Anyone with the ID
can look up that location, so avoid taking photos at private locations.

Bayline shows the latest 30 posts and replies. Select an author to filter by profile.
Use the draft field for a new post, a reply to a numbered post, or a profile bio.
Likes toggle. Each account can report a post once. Authors can delete their own posts.
Moderators see report counts and can delete other posts with this server.cfg grant.

~~~text
add_ace group.admin social.moderate allow
~~~

## Market

List one inventory item by name or a stored vehicle by permanent ID. Prices are whole
bank dollars from 2 to 100,000,000. Reserving transfers the full amount to the listing's
escrow account. Either party can cancel before handover. Reservations expire after 15 minutes.

Meet within five metres in the same routing bucket and both confirm within 30 seconds.
Inventory moves check availability and capacity at handover. A vehicle must still be owned
and stored. Garages checks the buyer's limit and clears the old bay and policy. Spare keys
and the lock are cleared. A failed handover refunds the buyer. Successful sales pay the
seller less 5 percent rounded down, minimum $1. The fee remains in the listing account.

## Events and races

Schedule an event 1 to 43,200 minutes ahead. Include the meeting place in its title.
The host joins automatically. RSVP toggles attendance. Online attendees get a reminder
in the last minute. The calendar includes current open houses. Homeowners can start a
party inside their home. The server event `housePartyStarted(propertyId, host)` adds
a calendar entry for an hour.

Create a course in the public world. Add 2 to 32 points at your current positions,
at least 20 metres apart, then publish. The first point is the start. Join to pay
the bank entry fee ($0 to $100,000) and get a marker. The host can also enter.
All entrants must gather within eight metres of the start before the five-second countdown.
Pass each marker in order. The server samples positions about every 100 ms and records
elapsed milliseconds. Results appear on refresh. The first finisher takes the pot when
everyone finishes or the 15-minute race limit expires. Without a finisher, entries are
refunded. Unstarted courses expire after 30 minutes. Interrupted running races settle
from saved results at startup.

## Operations and checks

The phone forwards RPCs to `exports['lisan-social']:PhoneCall(player, method, args, callback)`.
The resource stores call history in social_calls and JSON records in social_records.
Economy transfers use account keys and request IDs. Social records, inventory, garage
saves and the ledger are separate writes. A hard stop during a transfer can require
manual reconciliation of the listing or race account against the ledger.

Run `cargo test --workspace --offline` for the built-in resource tour, NUI packaging
and syntax, voice routing and simulated two-player transactions. In-game checks still
needed include microphone playback, controller text entry, heading and marker placement.
