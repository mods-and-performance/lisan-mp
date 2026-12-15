//! Blobs: messages larger than one item (script events, resource files), cut into BLOB items
//! of at most `MAX_DATA` bytes. The reliable lane hands items over in order, so a receiver just
//! appends pieces until one says there are no more.
//!
//! A client that has not sent a blob is never sent one: an older vimp.asi does not know the item,
//! and an item it cannot read would hold its lane. A client that runs scripts says so with HELLO_SCRIPTS.

use crate::{Item, MAX_DATA};

/// Client to server, first thing: "I run scripts" (body: nothing).
pub const KIND_HELLO_SCRIPTS: u8 = 1;
/// A script event, both ways: string name, then the arguments (msgpack, as FiveM packs them).
pub const KIND_EVENT: u8 = 2;
/// Server to client: a file of a resource. string resource, string path, then the bytes.
pub const KIND_FILE: u8 = 3;
/// Server to client: start a resource whose files were sent: string resource, then its client scripts
/// in the order they run (strings). KIND_STOP: string resource.
pub const KIND_START: u8 = 4;
pub const KIND_STOP: u8 = 5;
/// Both ways: a state bag key. string bag ("player:3", "global", "entity:12"), string key, msgpack
/// value (nil: removed). A client may only set keys of its own player bag.
pub const KIND_STATE: u8 = 6;
/// Server to client: a replicated convar. string name, string value.
pub const KIND_CONVAR: u8 = 7;
/// Server to client, before a resource's START: its `ui_page` (NUI), one of the files sent. string resource,
/// string path. A client that shows pages puts it over the game (client/nui.cpp); an older one ignores it.
pub const KIND_NUI_PAGE: u8 = 12;
/// Text chat. Client to server: the line (UTF-8). Server to client: u16 sender's player id (0: the
/// server itself), string name, string line (see `chat`).
pub const KIND_CHAT: u8 = 8;
/// Client to server, after WELCOME: "I show chat" (body: nothing). Only such clients are sent KIND_CHAT.
pub const KIND_HELLO_CHAT: u8 = 9;
/// Server to client: go there (a chat command, /tp <name>). f32 x, y, z, heading (as the game gives it), string to whom.
pub const KIND_GOTO: u8 = 10;
/// Both ways: robberies and the police between players (see `crate::heist`).
pub const KIND_HEIST: u8 = 11;
/// Both ways, after WELCOME. Client (body: nothing): "I report hits on the others' copies and take hurts".
/// Server, in answer: one byte, its PvP rule (`PVP_*`). Only such clients are sent KIND_HURT, and only their
/// hits are taken; a client sends KIND_HIT only to a server that answered (an older one ignores all three).
pub const KIND_HELLO_COMBAT: u8 = 16;
/// Client to server: our shot or blow took health from another player's copy here (see `hit`).
pub const KIND_HIT: u8 = 17;
/// Server to client: another player's shot or blow took health from us (see `hurt`).
pub const KIND_HURT: u8 = 18;
/// Empty client hello or 1..72 little-endian (u32 item, u32 variant) pairs.
/// Server prefixes player id (u16 LE). Id alone clears cache or acknowledges no save.
pub const KIND_OUTFIT: u8 = 19;
/// Empty client hello, or u16 LE target heartbeat while holding revive.
/// Server sends a one-byte mode flag or u16 LE player, state (0 clear, 1 down, 2 revived, 3 died), u32 LE remaining ms.
pub const KIND_DOWNED: u8 = 20;
/// Owned vehicle lifecycle and owner property updates.
pub const KIND_GARAGE: u8 = 21;
/// Both ways: a player carrying another player's body (see `crate::carry` / client carry sync).
pub const KIND_CARRY: u8 = 22;

/// Client to server: first thing after WELCOME (body: nothing).
pub const CARRY_HELLO: u8 = 0;
/// Client to server: picked up `target` (u16 LE follows).
pub const CARRY_PICKUP: u8 = 1;
/// Client to server: threw or dropped `target`; u16 LE, then f32 x, y, z, heading.
pub const CARRY_DROP: u8 = 2;
/// Server to client: `carrier` carries `carried` (u16 LE each, then this byte).
pub const CARRY_ON: u8 = 1;
/// Server to client: carry ended; optional f32 x, y, z, heading when 21 bytes.
pub const CARRY_OFF: u8 = 0;
/// Empty client hello or one emote byte (0 cancels, 1..=8 as in client/emotes.h names). Server prefixes player id (u16 LE).
pub const KIND_EMOTE: u8 = 23;
pub const KIND_OBJECT: u8 = 24;
/// Interaction points: sync to clients and hold-to-use completion (`docs/PROMPTS.md`).
pub const KIND_PROMPT: u8 = 25;
/// Data-defined places and interiors: catalogue sync, enter/exit, and `/place` admin commands (`docs/PLACES.md`).
/// Reserved blob kind 27 (`docs/ROADMAP.md`).
pub const KIND_PLACE: u8 = 27;
/// Server-driven F2 action menu: JSON catalogue sync and pick-by-id (`docs/MENU.md`).
pub const KIND_MENU: u8 = 28;

/// Server to client: full `places.json` UTF-8 payload.
pub const PLACE_MSG_SYNC: u8 = 0;
/// Server to client: enter place by id (`put_str(id)`).
pub const PLACE_MSG_ENTER: u8 = 1;
/// Server to client: exit current interior.
pub const PLACE_MSG_EXIT: u8 = 2;

/// Client to server: empty body is hello ("send me places"); leading `1` is `/place` command + probe snapshot.
pub const PLACE_MSG_CMD: u8 = 1;

pub const PLACE_PROBE_POSE: u8 = 1 << 0;
pub const PLACE_PROBE_INTERIOR_ID: u8 = 1 << 1;
pub const PLACE_PROBE_INTERIOR_HASH: u8 = 1 << 2;
pub const PLACE_PROBE_INTERIOR_ORIGIN: u8 = 1 << 3;

/// Server to client: full prompt list for this session (see `prompt_sync`).
pub const PROMPT_MSG_SYNC: u8 = 0;
/// Client to server: hold completed on `id` (u32 LE follows).
pub const PROMPT_MSG_COMPLETE: u8 = 1;

/// Prompt flags in sync records.
pub const PROMPT_FLAG_MARKER: u8 = 1;
pub const PROMPT_FLAG_BLIP: u8 = 2;
pub const PROMPT_FLAG_SERVER: u8 = 4;

/// The PvP rule in the KIND_HELLO_COMBAT answer.
pub const PVP_OFF: u8 = 0;
pub const PVP_OPT_IN: u8 = 1;
pub const PVP_ON: u8 = 2;
pub const PVP_TEAMS: u8 = 3;

/// The longest chat line, in characters; longer ones are cut.
pub const MAX_CHAT_CHARS: usize = 150;

/// The largest blob a receiver accepts (a resource file, a big event).
pub const MAX_BLOB: usize = 4 << 20;

/// The items that carry `body` as a blob of `kind`. An empty body is one empty item.
pub fn split(kind: u8, body: &[u8]) -> Vec<Item> {
    if body.is_empty() {
        return vec![Item::Blob { kind, more: false, data: vec![] }];
    }
    let n = body.len().div_ceil(MAX_DATA);
    body.chunks(MAX_DATA)
        .enumerate()
        .map(|(i, c)| Item::Blob { kind, more: i + 1 < n, data: c.to_vec() })
        .collect()
}

/// Puts the pieces back together (one per direction and peer).
#[derive(Debug, Default)]
pub struct Asm {
    kind: Option<u8>,
    buf: Vec<u8>,
    /// Too big: the rest of this blob is dropped.
    skip: bool,
}

impl Asm {
    /// A BLOB item's fields; the whole blob once its last piece is in.
    pub fn push(&mut self, kind: u8, more: bool, data: &[u8]) -> Option<(u8, Vec<u8>)> {
        if self.kind != Some(kind) {
            // A new blob (a piece of another kind cannot belong to the one being built).
            self.buf.clear();
            self.skip = false;
            self.kind = Some(kind);
        }
        if !self.skip {
            if self.buf.len() + data.len() > MAX_BLOB {
                self.skip = true;
                self.buf = Vec::new();
            } else {
                self.buf.extend_from_slice(data);
            }
        }
        if more {
            return None;
        }
        self.kind = None;
        let skipped = std::mem::replace(&mut self.skip, false);
        let body = std::mem::take(&mut self.buf);
        (!skipped).then_some((kind, body))
    }
}

/// Strings inside a blob body: u16 length and UTF-8 (names can be longer than a protocol string).
pub fn put_str(out: &mut Vec<u8>, s: &str) {
    let b = &s.as_bytes()[..s.len().min(u16::MAX as usize)];
    out.extend_from_slice(&(b.len() as u16).to_le_bytes());
    out.extend_from_slice(b);
}

/// Reads a string written by `put_str` off the front of `b`.
pub fn take_str<'a>(b: &mut &'a [u8]) -> Option<&'a str> {
    if b.len() < 2 {
        return None;
    }
    let n = u16::from_le_bytes([b[0], b[1]]) as usize;
    if b.len() < 2 + n {
        return None;
    }
    let s = std::str::from_utf8(&b[2..2 + n]).ok()?;
    *b = &b[2 + n..];
    Some(s)
}

/// A script event's body: its name and its packed arguments.
pub fn event(name: &str, args: &[u8]) -> Vec<u8> {
    let mut v = Vec::with_capacity(2 + name.len() + args.len());
    put_str(&mut v, name);
    v.extend_from_slice(args);
    v
}

pub fn read_event(mut b: &[u8]) -> Option<(String, Vec<u8>)> {
    let name = take_str(&mut b)?.to_string();
    Some((name, b.to_vec()))
}

/// A resource file's body.
pub fn file(resource: &str, path: &str, bytes: &[u8]) -> Vec<u8> {
    let mut v = Vec::with_capacity(4 + resource.len() + path.len() + bytes.len());
    put_str(&mut v, resource);
    put_str(&mut v, path);
    v.extend_from_slice(bytes);
    v
}

pub fn state(bag: &str, key: &str, value: &[u8]) -> Vec<u8> {
    let mut v = Vec::new();
    put_str(&mut v, bag);
    put_str(&mut v, key);
    v.extend_from_slice(value);
    v
}

pub fn read_state(b: &[u8]) -> Option<(String, String, Vec<u8>)> {
    read_file(b)
}

pub fn convar(name: &str, value: &str) -> Vec<u8> {
    let mut v = Vec::new();
    put_str(&mut v, name);
    put_str(&mut v, value);
    v
}

pub fn read_convar(mut b: &[u8]) -> Option<(String, String)> {
    Some((take_str(&mut b)?.to_string(), take_str(&mut b)?.to_string()))
}

pub fn nui_page(resource: &str, path: &str) -> Vec<u8> {
    let mut v = Vec::new();
    put_str(&mut v, resource);
    put_str(&mut v, path);
    v
}

pub fn read_nui_page(mut b: &[u8]) -> Option<(String, String)> {
    let r = (take_str(&mut b)?.to_string(), take_str(&mut b)?.to_string());
    b.is_empty().then_some(r)
}

pub fn start(resource: &str, scripts: &[String]) -> Vec<u8> {
    let mut v = Vec::new();
    put_str(&mut v, resource);
    for s in scripts {
        put_str(&mut v, s);
    }
    v
}

pub fn read_start(mut b: &[u8]) -> Option<(String, Vec<String>)> {
    let r = take_str(&mut b)?.to_string();
    let mut s = Vec::new();
    while !b.is_empty() {
        s.push(take_str(&mut b)?.to_string());
    }
    Some((r, s))
}

pub fn read_file(mut b: &[u8]) -> Option<(String, String, Vec<u8>)> {
    let r = take_str(&mut b)?.to_string();
    let p = take_str(&mut b)?.to_string();
    Some((r, p, b.to_vec()))
}

/// A chat line as the server hands it out: who said it (0 and "" for the server) and what.
pub fn chat(from: u16, name: &str, line: &str) -> Vec<u8> {
    let mut v = Vec::with_capacity(6 + name.len() + line.len());
    v.extend_from_slice(&from.to_le_bytes());
    put_str(&mut v, name);
    put_str(&mut v, line);
    v
}

pub fn read_chat(b: &[u8]) -> Option<(u16, String, String)> {
    if b.len() < 2 {
        return None;
    }
    let from = u16::from_le_bytes([b[0], b[1]]);
    let mut rest = &b[2..];
    Some((from, take_str(&mut rest)?.to_string(), take_str(&mut rest)?.to_string()))
}

pub fn goto(pos: [f32; 3], heading: f32, to: &str) -> Vec<u8> {
    let mut v: Vec<u8> = pos.iter().chain(std::iter::once(&heading)).flat_map(|f| f.to_le_bytes()).collect();
    put_str(&mut v, to);
    v
}

pub fn read_goto(b: &[u8]) -> Option<([f32; 3], f32, String)> {
    let f = |i: usize| -> Option<f32> { Some(f32::from_le_bytes(b.get(i * 4..i * 4 + 4)?.try_into().ok()?)) };
    let (pos, heading) = ([f(0)?, f(1)?, f(2)?], f(3)?);
    let mut rest = b.get(16..)?;
    Some((pos, heading, take_str(&mut rest)?.to_string()))
}

/// What a player typed, made fit to show: invalid UTF-8 replaced, control characters (new lines,
/// colour codes' escapes) turned into spaces, runs of spaces folded, cut to `MAX_CHAT_CHARS`.
/// None when nothing is left.
pub fn clean_chat(body: &[u8]) -> Option<String> {
    let text = String::from_utf8_lossy(body);
    let mut out = String::with_capacity(text.len().min(4 * MAX_CHAT_CHARS));
    let mut chars = 0;
    let mut space = false;
    for c in text.chars() {
        let c = if c.is_control() || c.is_whitespace() { ' ' } else { c };
        if c == ' ' {
            space = !out.is_empty();
            continue;
        }
        if space {
            if chars + 1 >= MAX_CHAT_CHARS {
                break;
            }
            out.push(' ');
            chars += 1;
            space = false;
        }
        if chars >= MAX_CHAT_CHARS {
            break;
        }
        out.push(c);
        chars += 1;
    }
    (!out.is_empty()).then_some(out)
}

/// KIND_HIT: u16 the player hit, u16 damage (the game's health points), u64 the weapon in hand (0: vehicle/unknown).
pub fn hit(target: u16, damage: u16, weapon: u64) -> Vec<u8> {
    let mut v = Vec::with_capacity(12);
    v.extend_from_slice(&target.to_le_bytes());
    v.extend_from_slice(&damage.to_le_bytes());
    v.extend_from_slice(&weapon.to_le_bytes());
    v
}

pub fn read_hit(b: &[u8]) -> Option<(u16, u16, u64)> {
    if b.len() < 12 {
        return None;
    }
    Some((
        u16::from_le_bytes([b[0], b[1]]),
        u16::from_le_bytes([b[2], b[3]]),
        u64::from_le_bytes(b[4..12].try_into().ok()?),
    ))
}

/// KIND_HURT: u16 the player who did it, u16 damage, u64 the weapon (as in KIND_HIT).
pub fn hurt(from: u16, damage: u16, weapon: u64) -> Vec<u8> {
    hit(from, damage, weapon)
}

/// One interaction point in a `PROMPT_MSG_SYNC` body.
#[derive(Debug, Clone, PartialEq)]
pub struct PromptRecord {
    pub id: u32,
    pub pos: [f32; 3],
    pub radius: f32,
    pub bucket: u32,
    pub hold_ms: u16,
    pub flags: u8,
    pub label: String,
    /// Server event name when `PROMPT_FLAG_SERVER` is set.
    pub event: String,
}

/// Server to client: replace the player's server-owned prompts. Leading byte is `PROMPT_MSG_SYNC`.
pub fn prompt_sync(player_bucket: u32, rows: &[PromptRecord]) -> Vec<u8> {
    let mut v = Vec::new();
    v.push(PROMPT_MSG_SYNC);
    v.extend_from_slice(&player_bucket.to_le_bytes());
    v.extend_from_slice(&(rows.len().min(u16::MAX as usize) as u16).to_le_bytes());
    for r in rows.iter().take(u16::MAX as usize) {
        v.extend_from_slice(&r.id.to_le_bytes());
        for c in r.pos {
            v.extend_from_slice(&c.to_le_bytes());
        }
        v.extend_from_slice(&r.radius.to_le_bytes());
        v.extend_from_slice(&r.bucket.to_le_bytes());
        v.extend_from_slice(&r.hold_ms.to_le_bytes());
        v.push(r.flags);
        put_str(&mut v, &r.label);
        put_str(&mut v, &r.event);
    }
    v
}

pub fn read_prompt_sync(mut b: &[u8]) -> Option<(u32, Vec<PromptRecord>)> {
    if b.first() != Some(&PROMPT_MSG_SYNC) {
        return None;
    }
    b = &b[1..];
    if b.len() < 6 {
        return None;
    }
    let bucket = u32::from_le_bytes(b[0..4].try_into().ok()?);
    let n = u16::from_le_bytes([b[4], b[5]]) as usize;
    b = &b[6..];
    let mut rows = Vec::with_capacity(n);
    for _ in 0..n {
        if b.len() < 27 {
            return None;
        }
        let id = u32::from_le_bytes(b[0..4].try_into().ok()?);
        let pos = [
            f32::from_le_bytes(b[4..8].try_into().ok()?),
            f32::from_le_bytes(b[8..12].try_into().ok()?),
            f32::from_le_bytes(b[12..16].try_into().ok()?),
        ];
        let radius = f32::from_le_bytes(b[16..20].try_into().ok()?);
        let row_bucket = u32::from_le_bytes(b[20..24].try_into().ok()?);
        let hold_ms = u16::from_le_bytes([b[24], b[25]]);
        let flags = b[26];
        b = &b[27..];
        let label = take_str(&mut b)?.to_string();
        let event = take_str(&mut b)?.to_string();
        rows.push(PromptRecord {
            id,
            pos,
            radius,
            bucket: row_bucket,
            hold_ms,
            flags,
            label,
            event,
        });
    }
    Some((bucket, rows))
}

pub fn prompt_complete(id: u32) -> Vec<u8> {
    let mut v = Vec::with_capacity(5);
    v.push(PROMPT_MSG_COMPLETE);
    v.extend_from_slice(&id.to_le_bytes());
    v
}

pub fn read_prompt_complete(b: &[u8]) -> Option<u32> {
    if b.len() < 5 || b[0] != PROMPT_MSG_COMPLETE {
        return None;
    }
    Some(u32::from_le_bytes(b[1..5].try_into().ok()?))
}

/// Client-side pose + interior native probe attached to a `/place` admin command.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct PlaceProbe {
    pub pos: Option<[f32; 3]>,
    pub heading: f32,
    pub interior_id: Option<i32>,
    pub interior_hash: Option<u32>,
    pub interior_origin: Option<[f32; 3]>,
}

/// Server to client: replace the client's place catalogue with `json` (UTF-8).
pub fn place_sync(json: &str) -> Vec<u8> {
    let mut v = Vec::with_capacity(1 + json.len());
    v.push(PLACE_MSG_SYNC);
    v.extend_from_slice(json.as_bytes());
    v
}

pub fn read_place_sync(b: &[u8]) -> Option<&str> {
    if b.first() != Some(&PLACE_MSG_SYNC) {
        return None;
    }
    std::str::from_utf8(&b[1..]).ok()
}

/// Server to client: enter a place by id/name via the client's interior loader.
pub fn place_enter(id: &str) -> Vec<u8> {
    let mut v = Vec::with_capacity(3 + id.len());
    v.push(PLACE_MSG_ENTER);
    put_str(&mut v, id);
    v
}

/// Server to client: full menu JSON catalogue (UTF-8). Leading byte `MENU_MSG_SYNC`.
pub const MENU_MSG_SYNC: u8 = 0;
/// Client to server: run a row by id (`put_str(id)`).
pub const MENU_MSG_PICK: u8 = 1;

/// Server to client: replace the action menu rows with `json` (UTF-8).
pub fn menu_sync(json: &str) -> Vec<u8> {
    let mut v = Vec::with_capacity(1 + json.len());
    v.push(MENU_MSG_SYNC);
    v.extend_from_slice(json.as_bytes());
    v
}

pub fn read_menu_sync(b: &[u8]) -> Option<&str> {
    if b.first() != Some(&MENU_MSG_SYNC) {
        return None;
    }
    std::str::from_utf8(&b[1..]).ok()
}

pub fn menu_pick(id: &str) -> Vec<u8> {
    let mut v = Vec::new();
    v.push(MENU_MSG_PICK);
    put_str(&mut v, id);
    v
}

pub fn read_menu_pick(b: &[u8]) -> Option<String> {
    if b.first() != Some(&MENU_MSG_PICK) {
        return None;
    }
    let mut rest = &b[1..];
    Some(take_str(&mut rest)?.to_string())
}

pub fn read_place_enter(b: &[u8]) -> Option<String> {
    if b.first() != Some(&PLACE_MSG_ENTER) {
        return None;
    }
    let mut rest = &b[1..];
    Some(take_str(&mut rest)?.to_string())
}

/// Server to client: exit the current interior.
pub fn place_exit() -> Vec<u8> {
    vec![PLACE_MSG_EXIT]
}

pub fn is_place_exit(b: &[u8]) -> bool {
    b.first() == Some(&PLACE_MSG_EXIT)
}

/// Client to server: `/place ...` command line plus local probe readings.
pub fn place_cmd(line: &str, probe: &PlaceProbe) -> Vec<u8> {
    let mut flags = 0u8;
    let pos = match probe.pos {
        Some(p) if p.iter().all(|v| v.is_finite()) && probe.heading.is_finite() => {
            flags |= PLACE_PROBE_POSE;
            p
        }
        _ => [0.0; 3],
    };
    let iid = match probe.interior_id {
        Some(i) if i != 0 => {
            flags |= PLACE_PROBE_INTERIOR_ID;
            i
        }
        _ => 0,
    };
    let ihash = match probe.interior_hash {
        Some(h) if h != 0 => {
            flags |= PLACE_PROBE_INTERIOR_HASH;
            h
        }
        _ => 0,
    };
    let origin = match probe.interior_origin {
        Some(o) if o.iter().all(|v| v.is_finite()) => {
            flags |= PLACE_PROBE_INTERIOR_ORIGIN;
            o
        }
        _ => [0.0; 3],
    };
    let mut v = Vec::with_capacity(40 + line.len());
    v.push(PLACE_MSG_CMD);
    v.push(flags);
    for c in pos {
        v.extend_from_slice(&c.to_le_bytes());
    }
    v.extend_from_slice(&probe.heading.to_le_bytes());
    v.extend_from_slice(&iid.to_le_bytes());
    v.extend_from_slice(&ihash.to_le_bytes());
    for c in origin {
        v.extend_from_slice(&c.to_le_bytes());
    }
    put_str(&mut v, line);
    v
}

pub fn read_place_cmd(b: &[u8]) -> Option<(String, PlaceProbe)> {
    if b.len() < 40 || b[0] != PLACE_MSG_CMD {
        return None;
    }
    let flags = b[1];
    let f = |off: usize| -> Option<f32> {
        let v = f32::from_le_bytes(b.get(off..off + 4)?.try_into().ok()?);
        v.is_finite().then_some(v)
    };
    let pos = if flags & PLACE_PROBE_POSE != 0 {
        Some([f(2)?, f(6)?, f(10)?])
    } else {
        None
    };
    let heading = if pos.is_some() { f(14)? } else { 0.0 };
    let interior_id = if flags & PLACE_PROBE_INTERIOR_ID != 0 {
        Some(i32::from_le_bytes(b[18..22].try_into().ok()?))
    } else {
        None
    };
    let interior_hash = if flags & PLACE_PROBE_INTERIOR_HASH != 0 {
        Some(u32::from_le_bytes(b[22..26].try_into().ok()?))
    } else {
        None
    };
    let interior_origin = if flags & PLACE_PROBE_INTERIOR_ORIGIN != 0 {
        Some([f(26)?, f(30)?, f(34)?])
    } else {
        None
    };
    let mut rest = &b[38..];
    let line = take_str(&mut rest)?.to_string();
    Some((
        line,
        PlaceProbe {
            pos,
            heading,
            interior_id,
            interior_hash,
            interior_origin,
        },
    ))
}

pub fn read_hurt(b: &[u8]) -> Option<(u16, u16, u64)> {
    read_hit(b)
}

/// Server CARRY_ON/OFF: carrier, carried, state, then landing on OFF.
pub fn carry_sync(carrier: u16, carried: u16, on: bool, land: Option<([f32; 3], f32)>) -> Vec<u8> {
    let mut v = Vec::with_capacity(if on { 5 } else { 21 });
    v.extend_from_slice(&carrier.to_le_bytes());
    v.extend_from_slice(&carried.to_le_bytes());
    v.push(if on { CARRY_ON } else { CARRY_OFF });
    if let Some((pos, heading)) = land {
        v.extend(pos.iter().flat_map(|f| f.to_le_bytes()));
        v.extend_from_slice(&heading.to_le_bytes());
    }
    v
}

pub fn read_carry_sync(b: &[u8]) -> Option<(u16, u16, u8, Option<([f32; 3], f32)>)> {
    if b.len() < 5 {
        return None;
    }
    let carrier = u16::from_le_bytes([b[0], b[1]]);
    let carried = u16::from_le_bytes([b[2], b[3]]);
    let state = b[4];
    if state == CARRY_OFF && b.len() >= 21 {
        let f = |i: usize| -> Option<f32> {
            Some(f32::from_le_bytes(b.get(5 + i * 4..9 + i * 4)?.try_into().ok()?))
        };
        Some((carrier, carried, state, Some(([f(0)?, f(1)?, f(2)?], f(3)?))))
    } else if state == CARRY_ON && b.len() == 5 {
        Some((carrier, carried, state, None))
    } else if state == CARRY_OFF && b.len() == 5 {
        Some((carrier, carried, state, None))
    } else {
        None
    }
}

pub fn read_carry_pickup(b: &[u8]) -> Option<u16> {
    if b.first() != Some(&CARRY_PICKUP) || b.len() < 3 {
        return None;
    }
    Some(u16::from_le_bytes([b[1], b[2]]))
}

pub fn read_carry_drop(b: &[u8]) -> Option<(u16, [f32; 3], f32)> {
    if b.first() != Some(&CARRY_DROP) || b.len() < 19 {
        return None;
    }
    let target = u16::from_le_bytes([b[1], b[2]]);
    let f = |i: usize| -> Option<f32> { Some(f32::from_le_bytes(b.get(3 + i * 4..7 + i * 4)?.try_into().ok()?)) };
    Some((target, [f(0)?, f(1)?, f(2)?], f(3)?))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nui_page_round_trip() {
        let b = nui_page("hud", "html/index.html");
        assert_eq!(read_nui_page(&b), Some(("hud".into(), "html/index.html".into())));
        assert_eq!(read_nui_page(&b[..b.len() - 1]), None);
    }

    #[test]
    fn hit_and_hurt_round_trip() {
        let b = hit(7, 34, 0x1B06_D571_0000_0001);
        assert_eq!(b.len(), 12);
        assert_eq!(read_hit(&b), Some((7, 34, 0x1B06_D571_0000_0001)));
        assert_eq!(read_hurt(&hurt(3, 250, 0)), Some((3, 250, 0)));
        assert_eq!(read_hit(&b[..11]), None);
    }

    #[test]
    fn carry_round_trip() {
        let on = carry_sync(3, 9, true, None);
        assert_eq!(read_carry_sync(&on), Some((3, 9, CARRY_ON, None)));
        let off = carry_sync(3, 9, false, Some(([1.0, 2.0, 3.0], 90.0)));
        assert_eq!(
            read_carry_sync(&off),
            Some((3, 9, CARRY_OFF, Some(([1.0, 2.0, 3.0], 90.0))))
        );
        assert_eq!(read_carry_pickup(&[CARRY_PICKUP, 2, 0]), Some(2));
        let drop = [CARRY_DROP, 4, 0, 0, 0, 0x80, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
        assert_eq!(read_carry_drop(&drop), Some((4, [1.0, 0.0, 0.0], 0.0)));
    }

    fn feed(a: &mut Asm, items: Vec<Item>) -> Vec<(u8, Vec<u8>)> {
        items
            .into_iter()
            .filter_map(|it| match it {
                Item::Blob { kind, more, data } => a.push(kind, more, &data),
                _ => None,
            })
            .collect()
    }

    #[test]
    fn blobs_of_every_size_come_back_whole() {
        let mut a = Asm::default();
        for n in [0, 1, MAX_DATA - 1, MAX_DATA, MAX_DATA + 1, 5 * MAX_DATA, 12_345] {
            let body: Vec<u8> = (0..n).map(|i| (i * 7) as u8).collect();
            let items = split(KIND_FILE, &body);
            assert_eq!(items.len(), n.div_ceil(MAX_DATA).max(1));
            assert_eq!(feed(&mut a, items), vec![(KIND_FILE, body)]);
        }
    }

    #[test]
    fn back_to_back_blobs_stay_apart() {
        let mut a = Asm::default();
        let mut items = split(KIND_EVENT, &event("pma-voice:setTalkingMode", &[0x91, 0x02]));
        items.extend(split(KIND_FILE, &file("pma-voice", "client/main.lua", &[b'x'; 500])));
        items.extend(split(KIND_START, &start("pma-voice", &["shared.lua".into(), "client/main.lua".into()])));
        let got = feed(&mut a, items);
        assert_eq!(got.len(), 3);
        assert_eq!(read_event(&got[0].1), Some(("pma-voice:setTalkingMode".into(), vec![0x91, 0x02])));
        let (r, p, b) = read_file(&got[1].1).unwrap();
        assert_eq!((r.as_str(), p.as_str(), b.len()), ("pma-voice", "client/main.lua", 500));
        assert_eq!(read_start(&got[2].1), Some(("pma-voice".into(), vec!["shared.lua".into(), "client/main.lua".into()])));
    }

    #[test]
    fn chat_round_trip_and_cleaning() {
        let body = chat(7, "Lucía", "¿vamos al puerto?");
        assert_eq!(read_chat(&body), Some((7, "Lucía".into(), "¿vamos al puerto?".into())));
        assert_eq!(read_chat(&[1]), None);
        assert_eq!(clean_chat(b"  hola \n\t mundo  "), Some("hola mundo".into()));
        assert_eq!(clean_chat(b" \r\n "), None);
        assert_eq!(clean_chat(&[0x68, 0xFF, 0x69]), Some("h\u{FFFD}i".into()));
        let long = "ñ".repeat(400);
        assert_eq!(clean_chat(long.as_bytes()).unwrap().chars().count(), MAX_CHAT_CHARS);
    }

    #[test]
    fn too_big_is_dropped_and_the_next_one_still_arrives() {
        let mut a = Asm::default();
        let mut items = split(KIND_FILE, &vec![0u8; MAX_BLOB + 1]);
        items.extend(split(KIND_FILE, b"ok"));
        assert_eq!(feed(&mut a, items), vec![(KIND_FILE, b"ok".to_vec())]);
    }

    #[test]
    fn prompt_sync_and_complete() {
        use super::{prompt_complete, prompt_sync, read_prompt_complete, read_prompt_sync, PromptRecord, PROMPT_FLAG_MARKER};
        let rows = [PromptRecord {
            id: 42,
            pos: [1.0, 2.0, 3.0],
            radius: 2.0,
            bucket: 0,
            hold_ms: 600,
            flags: PROMPT_FLAG_MARKER,
            label: "Door".into(),
            event: "doors:enter".into(),
        }];
        let body = prompt_sync(0, &rows);
        let (bucket, back) = read_prompt_sync(&body).unwrap();
        assert_eq!(bucket, 0);
        assert_eq!(back, rows);
        assert_eq!(read_prompt_complete(&prompt_complete(42)), Some(42));
    }

    #[test]
    fn menu_blob_round_trips() {
        let sync = menu_sync(r#"{"v":1,"rows":[]}"#);
        assert_eq!(read_menu_sync(&sync), Some(r#"{"v":1,"rows":[]}"#));
        assert_eq!(read_menu_sync(&[1, 2, 3]), None);
        let pick = menu_pick("home.enter");
        assert_eq!(read_menu_pick(&pick).as_deref(), Some("home.enter"));
        assert_eq!(read_menu_pick(&[0]), None);
    }

    #[test]
    fn place_blob_round_trips() {
        let sync = place_sync(r#"{"places":[]}"#);
        assert_eq!(read_place_sync(&sync), Some(r#"{"places":[]}"#));
        assert_eq!(read_place_sync(&[9]), None);

        let enter = place_enter("gas_station_store");
        assert_eq!(read_place_enter(&enter).as_deref(), Some("gas_station_store"));
        assert!(is_place_exit(&place_exit()));
        assert!(!is_place_exit(&enter));

        let probe = PlaceProbe {
            pos: Some([1.5, -2.5, 3.25]),
            heading: 1.57,
            interior_id: Some(77),
            interior_hash: Some(0xCAFE_BABE),
            interior_origin: Some([10.0, 20.0, 3.0]),
        };
        let cmd = place_cmd("/place inside", &probe);
        let (line, back) = read_place_cmd(&cmd).unwrap();
        assert_eq!(line, "/place inside");
        assert_eq!(back, probe);
        assert_eq!(read_place_cmd(&cmd[..20]), None);
    }
}
