# Invites: join with a code or a Discord link

Friends join with `ROSA-4821`, or a click on `https://<lookup>/j/ROSA-4821` in Discord, in place of an IP, a port and
a password. A small service, `vimp-lookup` (`lookup/`), keeps which code is which server. It only finds the server:
the game's own traffic goes straight to the host, never through it.

## How it goes

**Hosting.** The host's window (Host server, "Who can join": other PCs) or `vimp host --lan --invite` starts the
server, then asks the lookup service for a code (`POST /host?port=7788`). The service takes the host's address from
the request itself, so nobody looks up their public IP, and asks the server for its INFO from outside. The answer says
whether the server can be reached:

- reachable: the code and the link are shown, with Copy invite.
- not reachable: the code is still made, and the window says the port is closed (open UDP 7788 on the router, or
  use a tunnel such as playit.gg and give its address, see below).

While the server runs, the host's `vimp.exe` tells the service it is still there every 30 s; a code nobody renews
for 2 minutes is gone. The same host and port get the same code back while it lives.

**Joining.**
- In the window: type the code (or paste the link) where an IP goes, and press Direct connect.
- From Discord: click the link. The page there opens `vimp://join/ROSA-4821`; Windows hands that to `vimp.exe join`,
  which asks the service for the address and starts the game connected, as Connect does.
- From a terminal: `vimp join ROSA-4821`, with any `vimp play` option after it.

**Passwords.** A code only finds the server: a locked one still asks for its password. An invite can carry it after
`#` in the link (`https://<lookup>/j/ROSA-4821#p=secret`, `vimp://join/ROSA-4821?p=secret`). A browser never sends
what is after `#`, so the lookup service never sees the password; whoever has that link gets in, like a Discord
invite. Copy invite puts the password in the link only when the host ticks it.

**Public list.** `public=1` on the code (`vimp host --invite --public`) puts the server in the service's `GET /list`, with its players asked again
at most once a minute. Servers that stop answering drop off. The window's list can read it later; nothing shows
public servers yet.

## The service

```
vimp-lookup --bind 0.0.0.0:8080 --public-url https://vimp.example.net [--trust-proxy]
```

Std only, one binary, state in memory (codes come back on the next heartbeat after a restart). It needs UDP out to
the hosts, so it runs on a small VPS, not a serverless worker. Put it behind a proxy with HTTPS (Caddy, nginx) and
pass `--trust-proxy` so it reads the host's address from `X-Forwarded-For`.

| Request | Answer |
|---|---|
| `POST /host?port=P[&public=1][&addr=host:port]` | `{code, token, addr, reachable, link}`. `addr`: a tunnel's address in place of the caller's |
| `POST /beat?token=T` | 204, or 404 when the code is gone (the host registers again) |
| `POST /close?token=T` | 204 |
| `GET /code/CODE` | `{code, addr, name, players, max, locked}`, or 404 |
| `GET /list` | the public servers, `[{code, name, players, max, locked}]` |
| `GET /j/CODE` | the invite page: a Discord preview card (name, players) and the button that opens `vimp://` |

Limits: 60 lookups a minute and 10 registrations a minute per address; a code is a word and four digits.
At most 10,000 codes and 128 connections at once. A code's token goes only to the address that registered it
(another caller naming the same server gets 409), and a tunnel address (`addr=`) must be on the internet, not
local or private (`--allow-private` lifts that for testing). A server that stops answering INFO leaves the
public list until it answers again; its code keeps working for players who have it.

**Privacy.** Whoever has the code learns the host's IP (as when it is shared by hand). The public list never shows
addresses; `GET /code` gives one only to a launcher that asks for that code. To keep the IP from everyone, host
behind a tunnel and register its address (`addr=`), or wait for the relay.

## Setting it up on a PC

Nothing to set: a release uses `https://join.patrolradar.us`. `vimp config lookup https://vimp.example.net` picks another
service, and `vimp config lookup off` turns invites off (then a host's address is never sent to a service). Behind a tunnel,
`vimp config invite_addr <tunnel host:port>` makes the window register the tunnel's address in place of yours. The installer registers `vimp://`
for the current user (HKCU\Software\Classes\vimp); `vimp.exe register-links` does it again.

## Later

- UPnP: open the port on the router before registering.
- Hole punching through the same service, for hosts whose router cannot be opened.
- A relay for the rest, and to hide the host's IP. Its cost is mostly the shared street traffic (about 140 KB/s
  up from the street owner, 85 KB/s down to each other player), not voice.
- The public list in the window.
