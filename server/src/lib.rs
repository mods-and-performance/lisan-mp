//! The VI:MP server's logic, with no socket: datagrams in, datagrams out. main.rs puts it on a
//! UDP socket; the tests put it on a simulated network.
//!
//! It knows the entities (players and what they claim), keeps the latest pose and the latest
//! version of every node of each, and gives each player what is in range: SNAPSHOTs of poses
//! tick_hz times a second (20 by default), and, reliably, the entities coming into range with all their nodes, the
//! nodes that change and the events that happen. It simulates nothing.

#[cfg(test)]
mod all_resources_tests;
#[cfg(test)]
mod perf_tests;
#[cfg(test)]
mod phone_e2e_tests;

pub mod ace;
pub mod carry;
pub mod combat;
pub mod crews;
pub mod downed;
pub mod db;
pub mod economy;
mod outfits;
mod emotes;
pub mod places;
mod prompts;
pub mod menu;
mod survey;
pub mod autoplace;
#[cfg(test)]
mod autoplace_tests;
#[cfg(test)]
mod survey_tests;
#[cfg(test)]
mod heading_tests;
#[cfg(test)]
mod crewwar_tests;
mod vehicles;
mod objects;
#[cfg(test)]
mod build_tests;
#[cfg(test)]
mod social_tests;
#[cfg(test)]
mod house_custom_tests;
#[cfg(test)]
mod property_transfer_tests;
mod furniture;
pub mod inventory;
pub mod oxmysql;
pub mod heist;
pub mod http;
pub mod ident;
pub mod luaval;
pub mod pvp;
pub mod resources;
pub mod routing;
pub mod script;
#[cfg(test)]
mod menu_tests;
#[cfg(test)]
mod garages_tests;
#[cfg(test)]
mod sea_air_tests;
#[cfg(test)]
mod phone_apps_tests;
#[cfg(test)]
mod client_lua_syntax_tests;
#[cfg(test)]
mod menu_pick_tests;
#[cfg(test)]
mod menu_delivery_tests;
pub mod streets;

use std::collections::{BTreeMap, HashMap, HashSet, VecDeque};
use std::net::SocketAddr;
use std::sync::Arc;

use vimp_proto::blob;
use vimp_proto::{
    newer16, read_appearance, read_health, read_info_request, read_vehicle, Item, Moved, Msg, Pose, RelRecv, RelSend, ServerInfo, DEFAULT_RANGE, DEFAULT_TICK_HZ,
    ENTITY_PED, ENTITY_VEHICLE, ENTITY_PLAYER, MAX_RANGE, MAX_TICK_HZ, MIN_RANGE, MIN_TICK_HZ, NODE_APPEARANCE, NODE_HEALTH, NODE_IDENTITY,
    NODE_VEHICLE, RANGE_HYSTERESIS, VA_MUTED, VERSION, VF_PROXIMITY, EVENT_SHOOT, read_shot,
};

pub const TICK_HZ: u16 = DEFAULT_TICK_HZ;
/// Long enough for a game that stalls while it loads or makes a ped (the client pings from its own thread).
pub const TIMEOUT_MS: u64 = 20_000;
/// Entries per snapshot datagram (43 bytes each: under 1200 bytes).
pub const PER_PACKET: usize = 27;
/// Entities a player may claim besides its own.
pub const MAX_CLAIMS: usize = 250;
/// Chat: at most this many lines from one player in `CHAT_WINDOW_MS`.
pub const CHAT_BURST: usize = 5;
pub const CHAT_WINDOW_MS: u64 = 5_000;
/// Nobody does anything to one of the crowd's people further off than this (a rifle shot).
const HURT_M: f32 = 120.0;
/// A car is taken from this near (it may be a moment ahead of who gets in).
const TAKE_M: f32 = 40.0;
/// Voice: the farthest a VF_PROXIMITY frame reaches, whatever the speaker asks (metres).
pub const MAX_VOICE_RANGE: f32 = 100.0;
/// Voice: frames a player may send in one second (50 is 20 ms frames; the rest is slack).
pub const MAX_VOICE_PER_S: u32 = 75;
/// Voice: how often a speaker is told what became of its frames (VOICE_ACK), in milliseconds.
pub const VOICE_ACK_MS: u64 = 250;
/// Phone music: how far from the car it is still sent (metres); the listener's game fades it out before that.
pub const MUSIC_RANGE: f32 = 45.0;
/// Markers a player may set in one second (its client sends two at most).
pub const MAX_MARKS_PER_S: u32 = 6;

#[derive(Debug, Clone)]
pub struct Config {
    pub max: usize,
    /// Ticks (snapshots) per second, MIN_TICK_HZ to MAX_TICK_HZ (`Config::set_tick_hz`).
    pub tick_hz: u16,
    /// Seen within range_in metres, until beyond range_out (`Config::set_range`).
    pub range_in: f32,
    pub range_out: f32,
    /// The name the server list shows.
    pub name: String,
    /// Where freeroam players start (x, y, z, heading); None: where their game puts them.
    pub spawn: Option<[f32; 4]>,
    /// sv_password: players must send it in their HELLO to join. None or empty: anyone joins.
    pub password: Option<String>,
    /// vimp_pvp: who may hurt whom (`pvp`).
    pub pvp: pvp::Rule,
    /// vimp_death_messages: a chat line to everyone when a player dies (who killed them or that they died).
    pub death_messages: bool,
    /// vimp_resend_ms: a pose a player was already sent goes again only after this long (0: every tick, as before).
    /// A car parked for a minute was sent 20 times a second to everyone near it; its owner sends it once a second.
    /// Well under the clients' 5 s, after which what they hear nothing of goes.
    pub resend_ms: u64,
}

/// vimp_resend_ms by default.
pub const DEFAULT_RESEND_MS: u64 = 1000;

/// A death is put down to the last player who hurt the victim this long before it, at most.
pub const KILL_CREDIT_MS: u64 = 10_000;

impl Default for Config {
    fn default() -> Self {
        Config {
            max: 32,
            tick_hz: DEFAULT_TICK_HZ,
            range_in: DEFAULT_RANGE,
            range_out: DEFAULT_RANGE + RANGE_HYSTERESIS,
            name: "VI:MP".into(),
            spawn: None,
            password: None,
            pvp: pvp::Rule::default(),
            death_messages: true,
            resend_ms: DEFAULT_RESEND_MS,
        }
    }
}

impl Config {
    /// Sets the tick rate within MIN_TICK_HZ..=MAX_TICK_HZ; returns what it set.
    pub fn set_tick_hz(&mut self, hz: u16) -> u16 {
        self.tick_hz = hz.clamp(MIN_TICK_HZ, MAX_TICK_HZ);
        self.tick_hz
    }

    /// Sets the range within MIN_RANGE..=MAX_RANGE (and the leaving range above it); returns what it set.
    pub fn set_range(&mut self, metres: f32) -> f32 {
        let r = if metres.is_finite() { metres.clamp(MIN_RANGE, MAX_RANGE) } else { DEFAULT_RANGE };
        self.range_in = r;
        self.range_out = r + RANGE_HYSTERESIS;
        r
    }

    fn locked(&self) -> bool {
        self.password.as_deref().is_some_and(|p| !p.is_empty())
    }
}

struct Player {
    addr: SocketAddr,
    name: String,
    last_seen: u64,
    tx: RelSend,
    rx: RelRecv,
    /// The entities this player has been told about and still sees.
    sees: HashSet<u16>,
    /// Of those, the pose last sent (its time) and when (`Config::resend_ms`).
    sent: HashMap<u16, (u32, u64)>,
    /// Pieces of the blob this player is sending.
    asm: blob::Asm,
    /// It said it runs scripts (HELLO_SCRIPTS): it may be sent blobs.
    scripts: bool,
    /// It said it understands KIND_PLACE (27) sync & enter/exit messages.
    places: bool,
    /// It said it shows the server-driven action menu (KIND_MENU 28).
    menu: bool,
    emote: Option<u8>,
    /// It said it shows chat (HELLO_CHAT): it is sent chat lines.
    chat: bool,
    /// When its last chat lines arrived (for the rate limit).
    said: VecDeque<u64>,
    /// Voice: the channel this player is in (0: none), the ones they listen to, and the rate limit
    /// (the second it counts, frames in it).
    voice_channel: i32,
    voice_listens: HashSet<i32>,
    voice_window: (u64, u32),
    music_window: (u64, u32),
    /// Muted by a server script (MumbleSetPlayerMuted): their voice goes to no one.
    voice_muted: bool,
    /// A phone call a server script put this player in (0: none): its members hear each other whatever the
    /// distance or routing bucket (SetPlayerVoiceCall, docs/SOCIAL.md).
    voice_call: u32,
    /// When this player was last told what became of its voice (VOICE_ACK).
    voice_ack_at: u64,
    /// What goes after `license:` in its identifiers, if its HELLO had an install's key.
    license: Option<String>,
    /// It said it reports hits and takes hurts (HELLO_COMBAT): its hits are taken and it is sent KIND_HURT.
    combat: bool,
    /// Its HITs, rate limited (`combat`).
    hits: combat::Bucket,
    /// Its SHOOT events, rate limited (`combat`).
    shots: combat::Bucket,
    /// Dead, as its HEALTH node last said (`death_messages`).
    dead: bool,
    /// The last player whose hit reached it: who, when, with what (0: their car).
    last_hurt: Option<(u16, u64, u64)>,
    /// It can run the streets around it (ACT_STREETS), and whether before the others; whose it is in; what it was told.
    streets: Option<bool>,
    streets_under: Option<u16>,
    streets_told: Option<bool>,
    /// Its marker on the map (ACT_MARK), and the rate limit: the second it counts, how many in it.
    mark: Option<[f32; 3]>,
    mark_window: (u64, u32),
    /// Its routing bucket (`routing`): it meets only what is in the same one.
    bucket: u32,
}

/// What happened, for the script runtime to take (`Core::take_script_in`).
#[derive(Debug, Clone, PartialEq)]
pub enum ScriptIn {
    /// A player joined (FiveM: playerJoining).
    Joined { id: u16, name: String },
    /// A player left (FiveM: playerDropped).
    Dropped { id: u16, reason: String },
    /// A player's vimp.asi runs scripts: send it the replicated convars and state, then
    /// `Core::send_resources`.
    ScriptsReady { id: u16 },
    /// TriggerServerEvent from a player's scripts: name and msgpack arguments.
    Event { from: u16, name: String, args: Vec<u8> },
    /// A player set a state bag key (LocalPlayer.state:set(k, v, true)).
    State { from: u16, bag: String, key: String, value: Vec<u8> },
    /// A hit that passed the checks, for the scripts' weaponDamageEvent (`Core::hit_hook`): deliver it with
    /// `Core::deliver_hit` unless a handler cancelled it.
    Hit { from: u16, target: u16, damage: u16, weapon: u64 },
    /// A server event of the server's own (heistStageStarted...): name and msgpack arguments, no source.
    Server { name: String, args: Vec<u8> },
}

/// One file each client gets: (resource, path, bytes).
pub type ClientFile = (String, String, Vec<u8>);

/// The client side of a started resource: its files, and which of them are scripts, in order.
#[derive(Debug, Clone, Default)]
pub struct ClientResource {
    pub name: String,
    pub files: Vec<ClientFile>,
    pub scripts: Vec<String>,
    /// The resource's `ui_page` (one of `files`), shown over the game by clients that can.
    pub ui_page: Option<String>,
}

struct Entity {
    owner: u16,
    kind: u8,
    pose: Option<(u32, Pose)>,
    seq: u32,
    nodes: BTreeMap<u8, (u16, Vec<u8>)>,
    /// Its routing bucket: its owner's when it was made.
    bucket: u32,
}

pub struct Core {
    objects: objects::Shared,
    pub object_dev: bool,
    garage: vehicles::Shared,
    pub crews: crews::Shared,
    outfits: outfits::Outfits,
    pub downed: downed::Downed,
    pub carry: carry::Carry,
    pub cfg: Config,
    players: BTreeMap<u16, Player>,
    by_addr: HashMap<SocketAddr, u16>,
    entities: BTreeMap<u16, Entity>,
    next_id: u16,
    tick: u32,
    out: Vec<(SocketAddr, Vec<u8>)>,
    /// Lines for the console, for the caller to take.
    pub log: Vec<String>,
    /// The client side of the started resources, in start order: their files, then they start.
    client_resources: Vec<ClientResource>,
    script_in: Vec<ScriptIn>,
    /// The time of the datagram or tick being handled.
    now: u64,
    /// Robberies and the police between players.
    pub heist: heist::Heist,
    economy_commands: Vec<(u16, String, String)>,
    /// How busy the shared streets were last set to be (CROWD_CARS, CROWD_PEOPLE), percent, per routing bucket.
    crowd: HashMap<u32, [Option<u8>; 2]>,
    /// The routing buckets' settings (population, entity lockdown).
    pub buckets: routing::Buckets,
    /// PvP rules and passive mode per player (`pvp`).
    pub pvp: pvp::Pvp,
    /// Combat counters (hits delivered, dropped, capped).
    pub combat: combat::CombatStats,
    pub prompts: prompts::Shared,
    pub menu: menu::Shared,
    prompt_scope: HashMap<u16, (Option<[f32; 3]>, u32, Vec<u8>)>,
    next_prompt_scope: u64,
    pub places: places::Shared,
    pub place_dev: bool,
    pub survey_root: std::path::PathBuf,
    survey: survey::Session,
    place_cmds: Vec<places::PendingPlaceCmd>,
    place_triggers: Vec<places::PendingDoorTrigger>,
    /// Poses put in snapshots, and repeats held back (`Config::resend_ms`), since the start.
    pub poses_sent: u64,
    pub poses_held: u64,
    /// Scripts are running: hits go to their weaponDamageEvent first (`ScriptIn::Hit`), not straight to the target.
    pub hit_hook: bool,
    /// Menu row picks from clients, drained by main with the script runtime.
    menu_picks: Vec<(u16, String)>,
    menu_last_sync_ms: u64,
}

impl Core {
    pub fn new(cfg: Config) -> Core {
        let cfg_pvp = cfg.pvp;
        let mut prompts_inner = prompts::Prompts::default();
        let mut places_inner = places::PlaceManager::new(places::PlaceStore::from_seed());
        places_inner.rebuild_door_prompts(&mut prompts_inner);
        Core {
            cfg,
            players: BTreeMap::new(),
            by_addr: HashMap::new(),
            entities: BTreeMap::new(),
            objects: Default::default(),
            object_dev: false,
            garage: Default::default(),
            crews: Default::default(),
            outfits: Default::default(),
            next_id: 0,
            tick: 0,
            out: Vec::new(),
            log: Vec::new(),
            client_resources: Vec::new(),
            script_in: Vec::new(),
            now: 0,
            heist: heist::Heist::default(),
            economy_commands: Vec::new(),
            crowd: HashMap::new(),
            buckets: routing::Buckets::default(),
            pvp: pvp::Pvp::new(cfg_pvp),
            combat: combat::CombatStats::default(),
            downed: Default::default(),
            carry: Default::default(),
            poses_sent: 0,
            poses_held: 0,
            hit_hook: false,
            prompt_scope: HashMap::new(),
            next_prompt_scope: 0,
            prompts: Arc::new(std::sync::Mutex::new(prompts_inner)),
            menu: Arc::new(std::sync::Mutex::new(menu::Menus::default())),
            places: Arc::new(std::sync::Mutex::new(places_inner)),
            place_dev: false,
            survey_root: Default::default(),
            survey: Default::default(),
            place_cmds: Vec::new(),
            place_triggers: Vec::new(),
            menu_picks: Vec::new(),
            menu_last_sync_ms: 0,
        }
    }

    /// Pending server menu executions (`Runtime::drain_menu_picks`).
    pub fn take_menu_picks(&mut self) -> Vec<(u16, String)> {
        std::mem::take(&mut self.menu_picks)
    }

    pub fn menu_dev(&self) -> bool {
        self.place_dev || self.object_dev
    }

    pub fn menu_sync_to(&mut self, id: u16, body: Vec<u8>, count: usize) {
        if self.players.get(&id).is_some_and(|p| p.menu) {
            self.blob_to(id, blob::KIND_MENU, &body);
            self.log.push(format!("menu: sent {count} rows to {id}"));
        }
    }

    pub fn menu_tick_due(&mut self, now: u64) -> bool {
        if now.saturating_sub(self.menu_last_sync_ms) < 1000 {
            return false;
        }
        self.menu_last_sync_ms = now;
        true
    }

    fn send(&mut self, to: SocketAddr, m: &Msg) {
        self.out.push((to, m.encode()));
    }

    /// The datagrams to send, for the caller to take.
    pub fn take_out(&mut self) -> Vec<(SocketAddr, Vec<u8>)> {
        std::mem::take(&mut self.out)
    }

    pub fn player_names(&self) -> Vec<String> {
        self.players.iter().map(|(id, p)| format!("{}#{id}", p.name)).collect()
    }

    /// The client side of every started resource: (resource, its files). Players that run scripts
    /// get them when they say so, and those already in get them now.
    pub fn set_client_resources(&mut self, res: Vec<ClientResource>) {
        self.client_resources = res;
        let ids: Vec<u16> = self.players.iter().filter(|(_, p)| p.scripts).map(|(&id, _)| id).collect();
        for id in ids {
            self.send_resources(id);
        }
    }

    /// Every client file of the started resources, each resource followed by its START.
    pub fn send_resources(&mut self, id: u16) {
        let Some(p) = self.players.get_mut(&id) else { return };
        for cr in &self.client_resources {
            for (r, path, bytes) in &cr.files {
                for it in blob::split(blob::KIND_FILE, &blob::file(r, path, bytes)) {
                    p.tx.push(it);
                }
            }
            if let Some(page) = &cr.ui_page {
                for it in blob::split(blob::KIND_NUI_PAGE, &blob::nui_page(&cr.name, page)) {
                    p.tx.push(it);
                }
            }
            for it in blob::split(blob::KIND_START, &blob::start(&cr.name, &cr.scripts)) {
                p.tx.push(it);
            }
        }
    }

    /// Push the player's server-owned interaction points (KIND_PROMPT).
    pub fn prompt_sync_all(&mut self) {
        let ids: Vec<u16> = self.players.iter().filter(|(_, p)| p.scripts).map(|(&id, _)| id).collect();
        for id in ids {
            self.prompt_sync_to(id);
        }
    }

    pub fn prompt_sync_to(&mut self, id: u16) {
        self.refresh_prompt_scope(id, true);
    }

    fn refresh_prompt_scope(&mut self, id: u16, force: bool) {
        let Some(p) = self.players.get(&id) else { return };
        if !p.scripts {
            return;
        }
        let bucket = p.bucket;
        let here = self.player_pos(id);
        if !force {
            if let Some((old, previous_bucket, _)) = self.prompt_scope.get(&id) {
                let moved = match (*old, here) {
                    (Some(a), Some(b)) => a.iter().zip(b).map(|(x, y)| (x - y).powi(2)).sum::<f32>() >= 400.,
                    _ => *old != here,
                };
                if !moved && bucket == *previous_bucket {
                    return;
                }
            }
        }
        let body = self.prompts.lock().unwrap().scoped_body(id, bucket, here);
        if force || self.prompt_scope.get(&id).is_none_or(|(_, _, old)| *old != body) {
            self.blob_to(id, blob::KIND_PROMPT, &body);
        }
        self.prompt_scope.insert(id, (here, bucket, body));
    }

    pub(crate) fn prompt_message(&mut self, id: u16, data: &[u8]) {
        let Some(pid) = blob::read_prompt_complete(data) else { return };
        let (event, pos, radius) = {
            let prompts = self.prompts.lock().unwrap();
            let Some(def) = prompts.def(pid) else { return };
            if def.event.is_empty() {
                return;
            }
            (def.event.clone(), def.pos, def.radius)
        };
        let Some(here) = self.player_pos(id) else { return };
        let dx = here[0] - pos[0];
        let dy = here[1] - pos[1];
        let dz = here[2] - pos[2];
        let r2 = (radius * radius).max(0.25);
        if dx * dx + dy * dy + dz * dz > r2 {
            return;
        }
        if event == "survey:confirm" {
            if self.survey.prompt == Some((id, pid)) {
                self.survey.prompt = None;
                self.prompts.lock().unwrap().remove(pid);
                self.place_cmds.push(places::PendingPlaceCmd {from:id,line:"/survey confirm".into(),probe:None});
            }
            return;
        }
        // Check if this prompt is a server-managed place door/exit prompt.
        let place_hit = {
            let mgr = self.places.lock().unwrap();
            mgr.door_prompts.get(&pid).and_then(|kind| {
                let (place_id, exit) = match kind {
                    places::DoorPromptKind::Enter(id) => (id.as_str(), false),
                    places::DoorPromptKind::Exit(id) => (id.as_str(), true),
                };
                let name = mgr.store.find(place_id).map(|p| p.name.clone()).unwrap_or_else(|| place_id.to_string());
                Some(places::PendingDoorTrigger {
                    player: id,
                    place_id: place_id.to_string(),
                    place_name: name,
                    exit,
                })
            })
        };
        if let Some(trig) = place_hit {
            self.place_triggers.push(trig);
            return;
        }
        let mut args = vec![0xce];
        args.extend_from_slice(&pid.to_le_bytes());
        self.script_in.push(ScriptIn::Event { from: id, name: event, args });
    }

    // ---- Data-defined places & in-game editor (KIND_PLACE 27) ----------------------------------------------

    /// Loads `places.json` from `path`, seeding it from `data/interiors.json` if missing.
    /// Rebuilds door prompts and broadcasts sync to connected clients. Returns `Ok(seeded)`.
    pub fn load_places(&mut self, path: std::path::PathBuf) -> Result<bool, String> {
        let (store, seeded) = places::PlaceStore::load_or_seed(path)?;
        {
            let mut mgr = self.places.lock().unwrap();
            let mut prompts = self.prompts.lock().unwrap();
            mgr.store = store;
            mgr.rebuild_door_prompts(&mut prompts);
        }
        self.place_sync_all();
        self.prompt_sync_all();
        Ok(seeded)
    }

    /// Rebuilds world door prompts from the current place store and resyncs both places and prompts.
    pub fn rebuild_place_prompts(&mut self) {
        {
            let mut mgr = self.places.lock().unwrap();
            let mut prompts = self.prompts.lock().unwrap();
            mgr.rebuild_door_prompts(&mut prompts);
        }
        self.place_sync_all();
        self.prompt_sync_all();
    }

    /// Sends the full `places.json` catalogue over `KIND_PLACE` (27) to player `id`.
    pub fn place_sync_to(&mut self, id: u16) {
        if !self.players.get(&id).is_some_and(|p| p.places) {
            return;
        }
        let json = self.places.lock().unwrap().store.to_json();
        self.blob_to(id, blob::KIND_PLACE, &blob::place_sync(&json));
    }

    /// Broadcasts the current `places.json` catalogue over `KIND_PLACE` (27) to all capable clients.
    pub fn place_sync_all(&mut self) {
        let ids: Vec<u16> = self.players.iter().filter(|(_, p)| p.places).map(|(&id, _)| id).collect();
        if ids.is_empty() {
            return;
        }
        let body = blob::place_sync(&self.places.lock().unwrap().store.to_json());
        for id in ids {
            self.blob_to(id, blob::KIND_PLACE, &body);
        }
    }

    /// Instructs player `id` to enter `place_id` (uses `KIND_PLACE` `PLACE_MSG_ENTER` when supported, else `KIND_GOTO`).
    pub fn enter_place(&mut self, id: u16, place_id: &str) -> bool {
        let Some(p) = self.players.get(&id) else { return false };
        let supports_place = p.places;
        let resolved = self.places.lock().unwrap().store.resolve(place_id);
        let Some(place) = resolved else { return false };
        if !place.can_enter() {
            return false;
        }
        if supports_place {
            self.blob_to(id, blob::KIND_PLACE, &blob::place_enter(&place.id));
        } else if let Some(pos) = place.interior_spawn.pos {
            self.blob_to(id, blob::KIND_GOTO, &blob::goto(pos, place.interior_spawn.heading, &place.name));
        }
        true
    }

    /// Instructs player `id` to exit their current interior.
    pub fn exit_place(&mut self, id: u16, place_id: Option<&str>) -> bool {
        let Some(p) = self.players.get(&id) else { return false };
        if p.places {
            self.blob_to(id, blob::KIND_PLACE, &blob::place_exit());
            return true;
        }
        if let Some(pid) = place_id {
            let place = self.places.lock().unwrap().store.find(pid).cloned();
            if let Some(place) = place {
                if let Some(pos) = place.door.pos {
                    self.blob_to(id, blob::KIND_GOTO, &blob::goto(pos, place.door.heading, &place.name));
                    return true;
                }
            }
        }
        false
    }

    /// Last known `(pos, heading)` of player `id`.
    pub fn player_pose(&self, id: u16) -> Option<([f32; 3], f32)> {
        self.entities.get(&id).and_then(|e| e.pose).map(|(_, p)| (p.pos, p.heading))
    }

    /// Handles queued `/place` admin commands (enforcing ACE `command.place` or `dev=1`) and door prompt triggers.
    pub fn process_places(&mut self, mut rt: Option<&mut script::Runtime>) {
        let cmds = std::mem::take(&mut self.place_cmds);
        for cmd in cmds {
            if let Some(rest) = command(&cmd.line, &["/survey"]) {
                let allowed = self.place_dev || rt.as_deref().is_some_and(|r| r.allowed(cmd.from, "command.survey"));
                self.run_survey(cmd.from, rest.trim(), allowed);
                continue;
            }
            let allowed = self.place_dev || rt.as_deref().is_some_and(|r| r.allowed(cmd.from, "command.place"));
            if !allowed {
                self.log.push(format!("places: denied '{}' for player #{} (no ACE command.place and dev!=1)", cmd.line, cmd.from));
                self.chat_to(cmd.from, 0, "", "Permission denied: requires ACE command.place or dev=1.");
                continue;
            }
            let bucket = self.bucket_of(cmd.from);
            let server_pose = self.player_pose(cmd.from);
            let res = {
                let mut mgr = self.places.lock().unwrap();
                let mut prompts = self.prompts.lock().unwrap();
                mgr.exec_command(cmd.from, bucket, server_pose, &cmd.line, cmd.probe.as_ref(), &mut prompts)
            };
            self.log.extend(res.log);
            for line in res.replies {
                self.chat_to(cmd.from, 0, "", &line);
            }
            if let Some((pos, heading, label)) = res.goto {
                self.blob_to(cmd.from, blob::KIND_GOTO, &blob::goto(pos, heading, &label));
            }
            if res.sync_places {
                self.place_sync_all();
            }
            if res.sync_prompts_all {
                self.prompt_sync_all();
            } else if let Some(target) = res.sync_prompts_to {
                self.prompt_sync_to(target);
            }
            if let Some((ev_name, place_id)) = res.server_event {
                if let Some(r) = rt.as_deref_mut() {
                    let args = places::enter_event_args(&place_id, cmd.from, &place_id);
                    r.dispatch_counted(&ev_name, &args, Some(cmd.from));
                }
            }
        }

        self.refresh_survey();
        let triggers = std::mem::take(&mut self.place_triggers);
        for trig in triggers {
            let ev_name = if trig.exit { "place:exitRequested" } else { "place:enterRequested" };
            let args = places::enter_event_args(&trig.place_id, trig.player, &trig.place_name);
            let (handlers, _canceled) = match rt.as_deref_mut() {
                Some(r) => r.dispatch_counted(ev_name, &args, Some(trig.player)),
                None => (0, false),
            };
            if handlers > 0 {
                // A Lua resource (e.g. lisan-property) owns this request.
                continue;
            }
            if trig.exit {
                self.exit_place(trig.player, Some(&trig.place_id));
            } else {
                let resolved = self.places.lock().unwrap().store.resolve(&trig.place_id);
                if let Some(place) = resolved {
                    if place.kind.eq_ignore_ascii_case("public") {
                        if !self.enter_place(trig.player, &place.id) {
                            self.chat_to(trig.player, 0, "", &format!("{} has no interior spawn configured yet.", place.name));
                        }
                    } else {
                        self.chat_to(trig.player, 0, "", &format!("{} is private ({}).", place.name, place.kind));
                    }
                }
            }
        }
    }

    fn place_message(&mut self, id: u16, body: &[u8]) {
        if body.is_empty() {
            if let Some(p) = self.players.get_mut(&id) {
                p.places = true;
            }
            self.place_sync_to(id);
            return;
        }
        if let Some((line, probe)) = blob::read_place_cmd(body) {
            self.place_cmds.push(places::PendingPlaceCmd {
                from: id,
                line,
                probe: Some(probe),
            });
        }
    }

    fn menu_message(&mut self, id: u16, body: &[u8]) {
        if body.is_empty() {
            if let Some(p) = self.players.get_mut(&id) {
                p.menu = true;
                self.log.push(format!("menu: hello {id}"));
            }
            self.menu.lock().unwrap().invalidate_player(id);
            return;
        }
        if let Some(row_id) = blob::read_menu_pick(body) {
            self.menu_picks.push((id, row_id));
        }
    }

    /// TriggerClientEvent: to player `target`, or to every player that runs scripts with -1.
    pub fn trigger_client(&mut self, target: i32, name: &str, args: &[u8]) {
        self.send_blob(target, blob::KIND_EVENT, &blob::event(name, args));
    }

    /// A blob to player `target` (-1: every player that runs scripts), if it runs scripts.
    pub fn send_blob(&mut self, target: i32, kind: u8, body: &[u8]) {
        for (&id, p) in self.players.iter_mut() {
            if p.scripts && (target < 0 || target == id as i32) {
                for it in blob::split(kind, body) {
                    p.tx.push(it);
                }
            }
        }
    }

    pub fn player_addr(&self, id: u16) -> Option<SocketAddr> {
        self.players.get(&id).map(|p| p.addr)
    }

    /// What players did that scripts listen to, for the caller to take.
    pub fn take_script_in(&mut self) -> Vec<ScriptIn> {
        std::mem::take(&mut self.script_in)
    }

    pub fn player_name(&self, id: u16) -> Option<&str> {
        self.players.get(&id).map(|p| p.name.as_str())
    }

    /// What goes after `license:` in a player's identifiers (None: its client sent no key).
    pub fn player_license(&self, id: u16) -> Option<&str> {
        self.players.get(&id).and_then(|p| p.license.as_deref())
    }

    pub fn player_ids(&self) -> Vec<u16> {
        self.players.keys().copied().collect()
    }

    /// A player's last known position (GetEntityCoords(GetPlayerPed(id)) on the server).
    pub fn player_pos(&self, id: u16) -> Option<[f32; 3]> {
        self.entities.get(&id).and_then(|e| e.pose).map(|(_, p)| p.pos)
    }

    pub fn entity_count(&self) -> usize {
        self.entities.len()
    }

    /// Network ids are shared by players and entities: a player's entity has its id.
    fn free_id(&mut self) -> u16 {
        loop {
            self.next_id = self.next_id.wrapping_add(1).max(1);
            if !self.entities.contains_key(&self.next_id) && !self.players.contains_key(&self.next_id) {
                return self.next_id;
            }
        }
    }

    /// `now`: the server's clock, in milliseconds (the shared clock).
    pub fn on_datagram(&mut self, from: SocketAddr, b: &[u8], now: u64) {
        self.now = now;
        // The server list and freeroam ask what we are, outside any session.
        if let Some(t) = read_info_request(b) {
            let info = ServerInfo {
                t,
                version: VERSION,
                name: self.cfg.name.clone(),
                players: self.players.len().min(255) as u8,
                max: self.cfg.max.min(255) as u8,
                spawn: self.cfg.spawn,
                locked: self.cfg.locked(),
            };
            self.out.push((from, info.encode()));
            return;
        }
        if let Some(v) = Msg::hello_version(b) {
            if v != VERSION && !self.by_addr.contains_key(&from) {
                let reason = format!("protocol {v}, server speaks {VERSION}: update vimp.asi");
                self.send(from, &Msg::Refuse { reason });
                return;
            }
        }
        let Some(m) = Msg::decode(b) else { return };
        let key = Msg::hello_key(b);
        let id = self.by_addr.get(&from).copied();
        if let Some(p) = id.and_then(|id| self.players.get_mut(&id)) {
            p.last_seen = now;
        }
        match (m, id) {
            (Msg::Hello { name, .. }, None) => {
                if self.cfg.locked() && Msg::hello_password(b).as_deref() != self.cfg.password.as_deref() {
                    let why = if Msg::hello_password(b).is_some() { "wrong password" } else { "this server needs a password" };
                    self.log.push(format!("refused {from} ({name}): {why}"));
                    self.send(from, &Msg::Refuse { reason: why.into() });
                    return;
                }
                self.join(from, name, key, now)
            }
            // A HELLO from a player we have: our welcome was lost, or its game gave up on us (8 s of silence; we wait
            // 20) and starts over from the same socket. Either way it holds no session: both reliable lanes start at 1
            // again, and what it sees is told again (its copies are gone). Kept as it was, the lanes never met again.
            (Msg::Hello { .. }, Some(id)) => {
                if let Some(p) = self.players.get_mut(&id) {
                    p.tx = RelSend::default();
                    p.rx = RelRecv::default();
                    p.sees.clear();
                    p.sent.clear();
                    p.asm = blob::Asm::default();
                }
                self.send(from, &Msg::Welcome { id, tick_hz: self.cfg.tick_hz, server_ms: now })
            }
            (Msg::Ping { t }, _) => self.send(from, &Msg::Pong { t, server_ms: now }),
            (Msg::Move { net, seq, t, pose }, Some(id)) => {
                let Some(e) = self.entities.get_mut(&net) else { return };
                if e.owner != id {
                    return;
                }
                if self.downed.active(id) && (net == id && pose.flags & vimp_proto::F_VEHICLE != 0 || e.kind == ENTITY_VEHICLE) {
                    return;
                }
                // Late or repeated datagrams are older than what we hold.
                if e.pose.is_some() && seq.wrapping_sub(e.seq) as i32 <= 0 {
                    return;
                }
                if e.pose.is_none() && net == id {
                    let name = self.players[&id].name.clone();
                    self.log.push(format!("{name} (id {id}) first pose {:.1} {:.1} {:.1}", pose.pos[0], pose.pos[1], pose.pos[2]));
                }
                let e = self.entities.get_mut(&net).unwrap();
                e.seq = seq;
                e.pose = Some((t, pose));
            }
            (Msg::Rel { seq, item }, Some(id)) => {
                let items = self.players.get_mut(&id).unwrap().rx.on_rel(seq, item);
                for it in items {
                    self.on_item(id, it);
                }
            }
            (Msg::Ack { upto, mask }, Some(id)) => self.players.get_mut(&id).unwrap().tx.on_ack(upto, mask),
            (Msg::Bye, Some(id)) => self.drop_player(id, "left"),
            (Msg::VoiceState { channel, listens }, Some(id)) => {
                let p = self.players.get_mut(&id).unwrap();
                p.voice_channel = channel;
                p.voice_listens = listens.into_iter().filter(|&c| c != 0).collect();
            }
            (Msg::Voice { seq, flags, range, channels, players, data }, Some(id)) => {
                self.voice(id, now, seq, flags, range, &channels, &players, data)
            }
            (Msg::Music { seq, data }, Some(id)) => self.music(id, now, seq, data),
            _ => {}
        }
    }

    /// A frame of `id`'s voice, to the members of `channels` and those listening to them, to
    /// `players`, and with VF_PROXIMITY to everyone within `range` metres.
    #[allow(clippy::too_many_arguments)]
    fn voice(&mut self, id: u16, now: u64, seq: u16, flags: u8, range: f32, channels: &[i32], players: &[u16], data: Vec<u8>) {
        let p = self.players.get_mut(&id).unwrap();
        let second = now / 1000;
        if p.voice_window.0 != second {
            p.voice_window = (second, 0);
        }
        p.voice_window.1 += 1;
        if p.voice_window.1 > MAX_VOICE_PER_S || data.is_empty() {
            return;
        }
        if p.voice_muted {
            self.voice_ack(id, now, seq, 0, VA_MUTED);
            return;
        }
        let call = p.voice_call;
        let range = range.clamp(0.0, MAX_VOICE_RANGE);
        let here = self.player_pos(id);
        let bucket = self.bucket_of(id);
        let mut to = Vec::new();
        for (&rid, r) in &self.players {
            if rid == id {
                continue;
            }
            // A phone call: the other end hears us wherever they are (another bucket included).
            if call != 0 {
                if r.voice_call == call {
                    to.push(r.addr);
                }
                continue;
            }
            if r.bucket != bucket {
                continue;
            }
            let by_channel = channels.iter().any(|&c| c != 0 && (r.voice_channel == c || r.voice_listens.contains(&c)));
            let near = flags & VF_PROXIMITY != 0
                && match (here, self.player_pos(rid)) {
                    (Some(a), Some(b)) => {
                        let d = [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
                        d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= range * range
                    }
                    _ => false,
                };
            if by_channel || players.contains(&rid) || near {
                to.push(r.addr);
            }
        }
        let heard_by = to.len().min(u16::MAX as usize) as u16;
        let m = Msg::VoiceFrom { from: id, seq, range, data }.encode();
        for addr in to {
            self.out.push((addr, m.clone()));
        }
        self.voice_ack(id, now, seq, heard_by, 0);
    }

    /// A frame of the music in the car `id` sits in, to everyone near it. Out of a car there is none.
    fn music(&mut self, id: u16, now: u64, seq: u16, data: Vec<u8>) {
        let p = self.players.get_mut(&id).unwrap();
        let second = now / 1000;
        if p.music_window.0 != second {
            p.music_window = (second, 0);
        }
        p.music_window.1 += 1;
        if p.music_window.1 > MAX_VOICE_PER_S || data.is_empty() || p.voice_muted {
            return;
        }
        let Some((_, pose)) = self.entities.get(&id).and_then(|e| e.pose) else { return };
        if pose.flags & vimp_proto::F_VEHICLE == 0 {
            return;
        }
        let near = |rid: u16| {
            self.player_pos(rid).is_some_and(|b| {
                let d = [pose.pos[0] - b[0], pose.pos[1] - b[1], pose.pos[2] - b[2]];
                d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= MUSIC_RANGE * MUSIC_RANGE
            })
        };
        let bucket = self.bucket_of(id);
        let to: Vec<SocketAddr> = self.players.iter().filter(|(&r, p)| r != id && p.bucket == bucket && near(r)).map(|(_, r)| r.addr).collect();
        let m = Msg::MusicFrom { from: id, seq, data }.encode();
        self.out.extend(to.into_iter().map(|a| (a, m.clone())));
    }

    /// Tells a speaker that its voice arrives and how many players it went to, four times a second
    /// while it talks: its client shows it, so the speaker knows they are heard.
    fn voice_ack(&mut self, id: u16, now: u64, seq: u16, heard_by: u16, flags: u8) {
        let Some(p) = self.players.get_mut(&id) else { return };
        if now.saturating_sub(p.voice_ack_at) < VOICE_ACK_MS && p.voice_ack_at != 0 {
            return;
        }
        p.voice_ack_at = now;
        let addr = p.addr;
        self.out.push((addr, Msg::VoiceAck { seq, heard_by, flags }.encode()));
    }

    /// Server scripts mute a player's voice for everyone (MumbleSetPlayerMuted).
    pub fn set_voice_muted(&mut self, id: u16, muted: bool) {
        if let Some(p) = self.players.get_mut(&id) {
            p.voice_muted = muted;
        }
    }

    /// Server scripts put a player in a phone call (0: out of it). Members of one call hear each other at any
    /// distance and across routing buckets. Only members receive call audio.
    pub fn set_voice_call(&mut self, id: u16, call: u32) {
        if let Some(p) = self.players.get_mut(&id) {
            p.voice_call = call;
        }
    }

    fn join(&mut self, from: SocketAddr, name: String, key: Option<String>, now: u64) {
        if self.players.len() >= self.cfg.max {
            self.send(from, &Msg::Refuse { reason: "server full".into() });
            return;
        }
        let name = if name.trim().is_empty() { "player".to_string() } else { name.trim().to_string() };
        // The same install again, from a new address: its game was restarted (a crash, a lost connection) before
        // the old session timed out. The old one goes now, or everyone sees two of it for up to 20 s.
        if let Some(lic) = key.as_deref().map(ident::license) {
            let old: Vec<u16> =
                self.players.iter().filter(|(_, p)| p.license.as_deref() == Some(lic.as_str())).map(|(&id, _)| id).collect();
            for id in old {
                self.drop_player(id, "rejoined");
            }
        }
        let id = self.free_id();
        self.log.push(format!("join: {name} (id {id}) from {from}"));
        let mut nodes = BTreeMap::new();
        // The name, as a node of the player's entity: whoever sees it gets it with the rest.
        nodes.insert(NODE_IDENTITY, (1, name.as_bytes().to_vec()));
        self.entities.insert(id, Entity { owner: id, kind: ENTITY_PLAYER, pose: None, seq: 0, nodes, bucket: routing::DEFAULT_BUCKET });
        self.players.insert(
            id,
            Player {
                addr: from,
                name: name.clone(),
                last_seen: now,
                tx: RelSend::default(),
                rx: RelRecv::default(),
                sees: HashSet::new(),
                sent: HashMap::new(),
                asm: blob::Asm::default(),
                scripts: false,
                places: false,
                menu: false,
                emote: None,
                chat: false,
                said: VecDeque::new(),
                voice_channel: 0,
                voice_listens: HashSet::new(),
                voice_window: (0, 0),
                music_window: (0, 0),
                voice_muted: false,
                voice_call: 0,
                voice_ack_at: 0,
                license: key.map(|k| ident::license(&k)),
                combat: false,
                hits: combat::Bucket::new(combat::HIT_BURST),
                shots: combat::Bucket::new(combat::SHOT_BURST),
                dead: false,
                last_hurt: None,
                streets: None,
                streets_under: None,
                streets_told: None,
                mark: None,
                mark_window: (0, 0),
                bucket: routing::DEFAULT_BUCKET,
            },
        );
        self.garage_join(id);
        self.crew_join(id);
        let key = self.pvp_key(id);
        self.pvp.join(&key, now);
        self.say(&format!("{name} joined"));
        self.script_in.push(ScriptIn::Joined { id, name });
        self.by_addr.insert(from, id);
        self.send(from, &Msg::Welcome { id, tick_hz: self.cfg.tick_hz, server_ms: now });
    }

    /// Something to every player who sees entity `net`, but its owner.
    fn to_seers(&mut self, net: u16, item: Item) {
        for p in self.players.values_mut() {
            if p.sees.contains(&net) {
                p.tx.push(item.clone());
            }
        }
    }

    fn on_item(&mut self, id: u16, it: Item) {
        match it {
            Item::Node { net, node, version, data } => {
                let Some(e) = self.entities.get_mut(&net) else { return };
                // A player's name is the server's: it is what HELLO said.
                if node == vehicles::PROPERTIES || e.owner != id || (node == NODE_IDENTITY && e.kind == ENTITY_PLAYER) {
                    return;
                }
                if e.nodes.get(&node).is_some_and(|(v, _)| !newer16(version, *v)) {
                    return;
                }
                let player_health = node == NODE_HEALTH && net == id && e.kind == ENTITY_PLAYER;
                e.nodes.insert(node, (version, data.clone()));
                if player_health && data.len() >= 3 {
                    if self.down_health(id, &data) { return; }
                    self.on_health_node(id, data[2] != 0);
                }
                self.to_seers(net, Item::Node { net, node, version, data });
            }
            Item::Event { net, t, event, data } => {
                let Some(e) = self.entities.get(&net).filter(|e| e.owner == id) else { return };
                // Shots: a usable target, near the shooter, no faster than SHOT_RATE (combat.rs).
                if event == EVENT_SHOOT {
                    if self.downed.active(id) { return; }
                    let shooter = e.pose.map(|(_, p)| p.pos);
                    let ok = read_shot(&data).is_some_and(|t| combat::shot_ok(t, shooter))
                        && self.players.get_mut(&id).is_some_and(|p| p.shots.take(self.now, combat::SHOT_RATE, combat::SHOT_BURST));
                    if !ok {
                        self.combat.shots_dropped += 1;
                        return;
                    }
                    self.combat.shots_relayed += 1;
                }
                self.to_seers(net, Item::Event { net, t, event, data });
            }
            Item::Claim { local, kind } => {
                let claimed = self.entities.values().filter(|e| e.owner == id).count() - 1;
                let bucket = self.bucket_of(id);
                if kind == ENTITY_PLAYER || claimed >= MAX_CLAIMS || self.buckets.lockdown(bucket) == routing::Lockdown::Strict {
                    return;
                }
                let net = self.free_id();
                self.entities.insert(net, Entity { owner: id, kind, pose: None, seq: 0, nodes: BTreeMap::new(), bucket });
                self.players.get_mut(&id).unwrap().tx.push(Item::Entity { net, owner: id, kind, local });
            }
            Item::Gone { net } => {
                if net != id && self.entities.get(&net).is_some_and(|e| e.owner == id) {
                    self.remove_entity(net);
                }
            }
            Item::Blob { kind, more, data } => {
                let Some(p) = self.players.get_mut(&id) else { return };
                let Some((kind, body)) = p.asm.push(kind, more, &data) else { return };
                match kind {
                    blob::KIND_HELLO_SCRIPTS if !p.scripts => {
                        p.scripts = true;
                        // The caller sends the replicated convars and state, then the resources
                        // (send_resources): scripts start with them in place.
                        self.script_in.push(ScriptIn::ScriptsReady { id });
                    }
                    blob::KIND_EVENT => {
                        if let Some((name, args)) = blob::read_event(&body) {
                            self.script_in.push(ScriptIn::Event { from: id, name, args });
                        }
                    }
                    blob::KIND_HELLO_CHAT if !p.chat => {
                        p.chat = true;
                        let hi = format!("Welcome to {}. T to chat.", self.cfg.name);
                        self.chat_to(id, 0, "", &hi);
                        self.tell_crowd(id);
                        self.tell_marks(id, true);
                    }
                    blob::KIND_EMOTE => self.emote_message(id, &body),
                    blob::KIND_OBJECT if self.object_dev => self.object_command(id, &body),
                    blob::KIND_GARAGE => self.garage_message(id, &body),
                    blob::KIND_OUTFIT => self.outfit_message(id, body),
                    blob::KIND_CHAT => self.on_chat(id, &body),
                    blob::KIND_HEIST if body.first() == Some(&vimp_proto::heist::ACT_HURT) => self.hurt(id, &body),
                    blob::KIND_HEIST if body.first() == Some(&vimp_proto::heist::ACT_CAR) => self.take_car(id, &body),
                    blob::KIND_HEIST if body.first() == Some(&vimp_proto::heist::ACT_CROWD) => {
                        if let Some((what, percent, say)) = vimp_proto::heist::read_crowd(&body) {
                            self.set_crowd(id, what, percent, say);
                        }
                    }
                    blob::KIND_HEIST if body.first() == Some(&vimp_proto::heist::ACT_STREETS) => {
                        p.streets = Some(body.get(1) == Some(&1));
                        p.streets_told = None;
                    }
                    blob::KIND_HEIST if body.first() == Some(&vimp_proto::heist::ACT_MARK) => self.set_mark(id, &body),
                    blob::KIND_HEIST => {
                        if let Some(w) = self.who(id) {
                            let now = self.now;
                            self.heist.act(&w, &body, now);
                        }
                    }
                    blob::KIND_HELLO_COMBAT if !p.combat => {
                        p.combat = true;
                        let rule = self.pvp.rule.byte();
                        self.blob_to(id, blob::KIND_HELLO_COMBAT, &[rule]);
                    }
                    blob::KIND_DOWNED => self.down_request(id, &body),
                    blob::KIND_CARRY => self.carry_request(id, &body),
                    blob::KIND_PROMPT => self.prompt_message(id, &body),
                    blob::KIND_PLACE => self.place_message(id, &body),
                    blob::KIND_MENU => self.menu_message(id, &body),
                    blob::KIND_HIT if p.combat => self.on_hit(id, &body),
                    blob::KIND_STATE => {
                        if let Some((bag, key, value)) = blob::read_state(&body) {
                            self.script_in.push(ScriptIn::State { from: id, bag, key, value });
                        }
                    }
                    _ => {}
                }
            }
            Item::Entity { .. } => {}
        }
    }

    /// A chat line from player id: cleaned, rate limited, then to every player that shows chat (the
    /// sender too: that is how it sees its line went through).
    fn on_chat(&mut self, id: u16, body: &[u8]) {
        let Some(line) = blob::clean_chat(body) else { return };
        let now = self.now;
        let Some(p) = self.players.get_mut(&id) else { return };
        while p.said.front().is_some_and(|&t| now.saturating_sub(t) >= CHAT_WINDOW_MS) {
            p.said.pop_front();
        }
        if p.said.len() >= CHAT_BURST {
            self.chat_to(id, 0, "", "Slow down: wait a moment before the next line.");
            return;
        }
        p.said.push_back(now);
        let name = p.name.clone();
        if self.server_command(id, &line) {
            return;
        }
        self.log.push(format!("chat: {name}: {line}"));
        let body = blob::chat(id, &name, &line);
        let to: Vec<u16> = self.players.iter().filter(|(_, p)| p.chat).map(|(&i, _)| i).collect();
        for i in to {
            self.blob_to(i, blob::KIND_CHAT, &body);
        }
    }

    /// The server's own chat commands (/tp, /bring, /place, /survey, heist, crowd, crew, economy, pvp) for player
    /// `id`, as if typed in chat. True when the line was one of them (the F2 menu runs picks through this first).
    pub fn server_command(&mut self, id: u16, line: &str) -> bool {
        let line = line.trim().to_string();
        let now = self.now;
        let Some(name) = self.players.get(&id).map(|p| p.name.clone()) else { return false };
        if let Some(rest) = command(&line, &["/tp", "/goto"]) {
            if self.heist.busy(id) {
                self.chat_to(id, 0, "", "No /tp during a robbery or a chase.");
                return true;
            }
            self.teleport_to(id, &name, rest);
            return true;
        }
        if let Some(rest) = command(&line, &["/bring"]) {
            self.bring(id, &name, rest);
            return true;
        }
        if places::is_place_command(&line) || command(&line, &["/survey"]).is_some() {
            self.place_cmds.push(places::PendingPlaceCmd {
                from: id,
                line,
                probe: None,
            });
            return true;
        }
        if self.heist_command(id, &line) || self.crowd_command(id, &line) || self.crew_command(id, &line) {
            return true;
        }
        let key = self.pvp_key(id);
        if let Some(r) = self.pvp.command(&key, &name, &line, now) {
            self.log.push(format!("pvp: {name}: {line} -> {}", r.to_sender));
            self.chat_to(id, 0, "", &r.to_sender);
            if let Some(other) = r.to_others {
                let to: Vec<u16> = self.players.iter().filter(|(&i, p)| i != id && p.chat).map(|(&i, _)| i).collect();
                for i in to {
                    self.chat_to(i, 0, "", &other);
                }
            }
            return true;
        }
        false
    }

    /// The other player `id` means by `who`: the exact name first (any case), else the one name that starts so. None:
    /// `id` was told why not, with `usage` when no name was given.
    fn other(&mut self, id: u16, who: &str, usage: &str) -> Option<(u16, String)> {
        let bucket = self.bucket_of(id);
        let others: Vec<(u16, String)> =
            self.players.iter().filter(|(&i, p)| i != id && p.bucket == bucket).map(|(&i, p)| (i, p.name.clone())).collect();
        if who.is_empty() {
            let list = others.iter().map(|(_, n)| n.as_str()).collect::<Vec<_>>().join(", ");
            let line = if list.is_empty() { "No one else is here yet.".to_string() } else { format!("{usage}: {list}") };
            self.chat_to(id, 0, "", &line);
            return None;
        }
        let low = who.to_lowercase();
        let exact: Vec<_> = others.iter().filter(|(_, n)| n.to_lowercase() == low).collect();
        let start: Vec<_> = others.iter().filter(|(_, n)| n.to_lowercase().starts_with(&low)).collect();
        let found = if exact.len() == 1 { Some(exact[0]) } else if start.len() == 1 { Some(start[0]) } else { None };
        let found = found.cloned();
        if found.is_none() {
            let line = if start.len() > 1 { format!("More than one name starts with \"{who}\".") } else { format!("No player called \"{who}\".") };
            self.chat_to(id, 0, "", &line);
        }
        found
    }

    /// Next to a player: 2 m behind them, facing the way they face (a game's heading is in radians:
    /// GET_ENTITY_HEADING in this build).
    fn behind(pose: &Pose) -> [f32; 3] {
        let h = pose.heading;
        [pose.pos[0] + h.sin() * 2.0, pose.pos[1] - h.cos() * 2.0, pose.pos[2]]
    }

    /// /bring [name]: the other way round, that player sent next to us. No name needed with only one other here.
    fn bring(&mut self, id: u16, name: &str, who: &str) {
        let bucket = self.bucket_of(id);
        let only = self.players.iter().filter(|(&i, p)| i != id && p.bucket == bucket).map(|(_, p)| p.name.clone()).collect::<Vec<_>>();
        let who = if who.is_empty() && only.len() == 1 { only[0].clone() } else { who.to_string() };
        let Some((tid, tname)) = self.other(id, &who, "/bring <name>") else { return };
        if self.heist.busy(id) || self.heist.busy(tid) {
            self.chat_to(id, 0, "", "No /bring during a robbery or a chase.");
            return;
        }
        let Some((_, pose)) = self.entities.get(&id).and_then(|e| e.pose) else {
            self.chat_to(id, 0, "", "The server does not know where you are yet.");
            return;
        };
        let at = Self::behind(&pose);
        self.log.push(format!("bring: {tname} -> {name} at {:.1} {:.1} {:.1}", at[0], at[1], at[2]));
        self.blob_to(tid, blob::KIND_GOTO, &blob::goto(at, pose.heading, name));
        self.chat_to(id, 0, "", &format!("Bringing {tname} to you."));
        self.chat_to(tid, 0, "", &format!("{name} brings you to them."));
    }

    /// A player did something to one of the crowd's people: the game they live in is told, and shows what they do.
    fn hurt(&mut self, id: u16, body: &[u8]) {
        use vimp_proto::heist::{hurt_by, read_hurt};
        let Some(h) = read_hurt(body) else { return };
        let bucket = self.bucket_of(id);
        let Some(e) = self.entities.get(&h.net).filter(|e| e.kind == ENTITY_PED && e.owner != id && e.bucket == bucket) else { return };
        let (Some(a), Some((_, b))) = (self.player_pos(id), e.pose) else { return };
        let d = [a[0] - b.pos[0], a[1] - b.pos[1], a[2] - b.pos[2]];
        if d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > HURT_M * HURT_M {
            return;
        }
        let owner = e.owner;
        self.blob_to(owner, blob::KIND_HEIST, &hurt_by(id, &h));
    }

    /// A player marked a place on the map, or took the marker away: everyone's map has it.
    fn set_mark(&mut self, id: u16, body: &[u8]) {
        let Some(at) = vimp_proto::heist::read_mark(body) else { return };
        let second = self.now / 1000;
        let Some(p) = self.players.get_mut(&id) else { return };
        if p.mark_window.0 != second {
            p.mark_window = (second, 0);
        }
        p.mark_window.1 += 1;
        if p.mark_window.1 > MAX_MARKS_PER_S || p.mark == at {
            return;
        }
        p.mark = at;
        self.tell_mark(id, at);
    }

    /// `by`'s marker, to the players of `by`'s bucket.
    fn tell_mark(&mut self, by: u16, at: Option<[f32; 3]>) {
        let bucket = self.bucket_of(by);
        let to: Vec<u16> = self.players.iter().filter(|(&i, p)| i != by && p.chat && p.bucket == bucket).map(|(&i, _)| i).collect();
        for i in to {
            self.blob_to(i, blob::KIND_HEIST, &vimp_proto::heist::mark_by(by, at));
        }
    }

    /// A player takes one of the crowd's cars: the game it lives in is told (it holds it, then gives it up).
    fn take_car(&mut self, id: u16, body: &[u8]) {
        use vimp_proto::heist::{car_by, read_car};
        let Some((net, what)) = read_car(body) else { return };
        let bucket = self.bucket_of(id);
        let Some(e) = self.entities.get(&net).filter(|e| e.kind == ENTITY_VEHICLE && e.owner != id && e.bucket == bucket) else { return };
        let (Some(a), Some((_, b))) = (self.player_pos(id), e.pose) else { return };
        if (a[0] - b.pos[0]).hypot(a[1] - b.pos[1]) > TAKE_M {
            return;
        }
        let owner = e.owner;
        self.blob_to(owner, blob::KIND_HEIST, &car_by(id, net, what));
    }

    /// How busy the shared streets are to be (the chat's /cars, or the game's menu): everyone is told,
    /// the one who shares theirs does it. Kept for who joins later.
    fn set_crowd(&mut self, id: u16, what: u8, percent: u8, say: bool) {
        use vimp_proto::heist::{CROWD_CARS, MSG_CROWD};
        let bucket = self.bucket_of(id);
        self.crowd.entry(bucket).or_default()[what as usize] = Some(percent);
        let to: Vec<u16> = self.players.iter().filter(|(_, p)| p.chat && p.bucket == bucket).map(|(&i, _)| i).collect();
        let name = self.players.get(&id).map(|p| p.name.clone()).unwrap_or_default();
        let what_is = if what == CROWD_CARS { "Traffic" } else { "People" };
        for i in to {
            self.blob_to(i, blob::KIND_HEIST, &[MSG_CROWD, what, percent]);
            if say {
                self.chat_to(i, 0, "", &format!("{what_is}: {percent}% (set by {name})."));
            }
        }
    }

    /// The chat's /cars. Whether `line` was one.
    fn crowd_command(&mut self, id: u16, line: &str) -> bool {
        use vimp_proto::heist::CROWD_CARS;
        let Some(rest) = command(line, &["/cars", "/traffic"]) else { return false };
        match rest.trim().trim_end_matches('%').parse::<u8>() {
            Ok(n) if n <= 100 => self.set_crowd(id, CROWD_CARS, n, true),
            _ => {
                let now = self.crowd.get(&self.bucket_of(id)).and_then(|c| c[CROWD_CARS as usize]);
                let now = now.map_or(String::new(), |n| format!(" It is {n} now."));
                self.chat_to(id, 0, "", &format!("/cars <0 to 100>: how many there are.{now}"));
            }
        }
        true
    }

    /// /tp <name>: the player sent next to that one, wherever it is (the server knows everyone's pose; a client
    /// knows only those within range).
    fn teleport_to(&mut self, id: u16, name: &str, who: &str) {
        let Some((tid, tname)) = self.other(id, who, "/tp <name>") else { return };
        let Some((_, pose)) = self.entities.get(&tid).and_then(|e| e.pose) else {
            self.chat_to(id, 0, "", &format!("{tname} has no position yet."));
            return;
        };
        let at = Self::behind(&pose);
        self.log.push(format!("tp: {name} -> {tname} at {:.1} {:.1} {:.1}", at[0], at[1], at[2]));
        self.blob_to(id, blob::KIND_GOTO, &blob::goto(at, pose.heading, &tname));
        self.chat_to(id, 0, "", &format!("Taking you to {tname}."));
        self.chat_to(tid, 0, "", &format!("{name} is coming to you."));
    }

    /// A script's teleport (SetEntityCoords on a player, TeleportPlayer): the same blob as /tp's answer.
    pub fn goto_player(&mut self, id: u16, pos: [f32; 3], heading: f32, label: &str) {
        self.log.push(format!("goto: {id} to {:.1} {:.1} {:.1} ({label})", pos[0], pos[1], pos[2]));
        self.blob_to(id, blob::KIND_GOTO, &blob::goto(pos, heading, label));
    }

    /// A player as the robbery rules need it.
    fn who(&self, id: u16) -> Option<heist::Who> {
        let p = self.players.get(&id)?;
        let e = self.entities.get(&id)?;
        Some(heist::Who {
            id,
            name: p.name.clone(),
            account: p.license.clone().unwrap_or_else(|| format!("name:{}", p.name)),
            pose: e.pose.map(|(_, p)| p),
            dead: e.nodes.get(&NODE_HEALTH).and_then(|(_, d)| read_health(d)).is_some_and(|(_, dead)| dead),
            bucket: p.bucket,
            crew: self.crew_id(id),
            car: self.car_model(id),
        })
    }

    /// The model of the car player `id` sits in, if the server knows it.
    fn car_model(&self, id: u16) -> Option<u64> {
        let car = self.entities.get(&id).and_then(|e| e.nodes.get(&NODE_VEHICLE)).and_then(|(_, d)| read_vehicle(d));
        car.filter(|(net, _)| *net != 0)
            .and_then(|(net, _)| self.entities.get(&net))
            .and_then(|e| e.nodes.get(&NODE_APPEARANCE))
            .and_then(|(_, d)| read_appearance(d))
            .map(|(m, _)| m)
            .filter(|&m| m != 0)
    }

    /// The robbery commands of the chat (the pad does the same: client/heist.h). Whether `line` was one.
    fn heist_command(&mut self, id: u16, line: &str) -> bool {
        use vimp_proto::heist::{ACT_COP, ACT_HELP, ACT_QUIT, ROLE_COP};
        let Some(w) = self.who(id) else { return false };
        let now = self.now;
        if self.heist.legacy.is_some() && command(line, &["/balance", "/setbalance", "/store"]).is_some() {
            self.economy_commands.push((id, w.account, line.into()));
        } else if command(line, &["/rob"]).is_some() {
            self.chat_to(id, 0, "", "Rob a store by hand: go in, hold your gun on someone, and empty the registers.");
        } else if command(line, &["/join"]).is_some() {
            self.heist.act(&w, &[ACT_HELP], now);
        } else if command(line, &["/cop", "/police"]).is_some() {
            let on = self.heist.role(id) != ROLE_COP;
            self.heist.act(&w, &[if on { ACT_COP } else { ACT_QUIT }], now);
        } else if command(line, &["/quit"]).is_some() {
            self.heist.act(&w, &[ACT_QUIT], now);
        } else if command(line, &["/cash"]).is_some() {
            let said = format!("You have {}.", heist::money(self.heist.cash_of(&w.account)));
            self.chat_to(id, 0, "", &said);
        } else if let Some(name) = command(line, &["/store"]) {
            let said = self.heist.save_store(&w, name);
            self.chat_to(id, 0, "", &said);
        } else if command(line, &["/copcar"]).is_some() {
            // The car they sit in becomes the one police get.
            let model = self.car_model(id);
            let said = match model {
                Some(m) => {
                    self.heist.set_police_model(m);
                    "Saved: police get this car from now on."
                }
                None => "Sit in a police car first, then type /copcar.",
            };
            self.chat_to(id, 0, "", said);
        } else {
            return false;
        }
        true
    }

    /// Robberies, one tick: what each player sees of them, reliably.
    fn heist_step(&mut self, now: u64) {
        let who: Vec<heist::Who> = self.players.keys().filter_map(|&id| self.who(id)).collect();
        for (to, body) in self.heist.step(now, &who) {
            self.blob_to(to, blob::KIND_HEIST, &body);
        }
        for (name, args) in std::mem::take(&mut self.heist.events) {
            self.script_in.push(ScriptIn::Server { name, args });
        }
        self.log.append(&mut self.heist.log);
    }

    /// Robbery-start notifications for Lua (`lisan:heist:robberyStarted`), queued since the last take.
    pub fn take_heist_script_events(&mut self) -> Vec<heist::RobberyStarted> {
        std::mem::take(&mut self.heist.script_events)
    }

    /// A line from the server itself (joins, leaves, the console) to every player that shows chat.
    pub fn say(&mut self, line: &str) {
        let Some(line) = blob::clean_chat(line.as_bytes()) else { return };
        let body = blob::chat(0, "", &line);
        let to: Vec<u16> = self.players.iter().filter(|(_, p)| p.chat).map(|(&i, _)| i).collect();
        for i in to {
            self.blob_to(i, blob::KIND_CHAT, &body);
        }
    }

    fn chat_to(&mut self, id: u16, from: u16, name: &str, line: &str) {
        if self.players.get(&id).is_some_and(|p| p.chat) {
            self.blob_to(id, blob::KIND_CHAT, &blob::chat(from, name, line));
        }
    }

    fn blob_to(&mut self, id: u16, kind: u8, body: &[u8]) {
        if let Some(p) = self.players.get_mut(&id) {
            for it in blob::split(kind, body) {
                p.tx.push(it);
            }
        }
    }

    fn remove_entity(&mut self, net: u16) {
        self.garage_removed(net);
        self.entities.remove(&net);
        for p in self.players.values_mut() {
            if p.sees.remove(&net) {
                p.tx.push(Item::Gone { net });
            }
        }
    }

    fn pvp_key(&self, id: u16) -> String {
        let Some(p) = self.players.get(&id) else { return format!("id:{id}") };
        match &p.license {
            Some(lic) => format!("license:{lic}"),
            None => format!("name:{}", p.name),
        }
    }

    fn on_hit(&mut self, from: u16, body: &[u8]) {
        let now = self.now;
        let Some((target, raw_damage, weapon)) = blob::read_hit(body) else {
            self.combat.hits_dropped += 1;
            return;
        };
        if self.downed.active(from) || target == from || raw_damage == 0 || !self.players.get(&target).is_some_and(|p| p.combat) || !self.same_bucket(from, target) {
            self.combat.hits_dropped += 1;
            return;
        }
        if !self.players.get_mut(&from).is_some_and(|p| p.hits.take(now, combat::HIT_RATE, combat::HIT_BURST)) {
            self.combat.hits_dropped += 1;
            return;
        }
        let pos_of = |i: u16| self.entities.get(&i).and_then(|e| e.pose).map(|(_, p)| p.pos);
        if !combat::hit_in_range(pos_of(from), pos_of(target)) {
            self.combat.hits_dropped += 1;
            return;
        }
        let (a, b) = (self.pvp_key(from), self.pvp_key(target));
        if self.pvp.may_damage(&a, &b, now).is_err() {
            self.combat.hits_dropped += 1;
            return;
        }
        let damage = if raw_damage > combat::DAMAGE_CAP {
            self.combat.damage_capped += 1;
            combat::DAMAGE_CAP
        } else {
            raw_damage
        };
        if self.hit_hook {
            self.script_in.push(ScriptIn::Hit { from, target, damage, weapon });
        } else {
            self.deliver_hit(from, target, damage, weapon);
        }
    }

    /// Hands a checked hit to its target as a HURT (after the scripts' weaponDamageEvent, when there are scripts).
    pub fn deliver_hit(&mut self, from: u16, target: u16, damage: u16, weapon: u64) {
        let now = self.now;
        // Either may have left while the scripts looked at it.
        if !self.players.contains_key(&from) || !self.players.get(&target).is_some_and(|p| p.combat) || !self.same_bucket(from, target) {
            self.combat.hits_dropped += 1;
            return;
        }
        if self.downed.active(from) || self.downed.active(target) {
            self.down_followup(from, target);
            return;
        }
        let a = self.pvp_key(from);
        self.pvp.hurt_someone(&a, now);
        self.combat.hits_delivered += 1;
        if let Some(p) = self.players.get_mut(&target) {
            p.last_hurt = Some((from, now, weapon));
        }
        if self.down_hit(target, damage) { return; }
        self.blob_to(target, blob::KIND_HURT, &blob::hurt(from, damage, weapon));
    }

    /// A weaponDamageEvent handler cancelled a hit (CancelEvent): it never reaches its target.
    pub fn hit_canceled(&mut self) {
        self.combat.hits_canceled += 1;
    }

    /// A player's HEALTH node: when it says they died, announce in chat (`death_messages`) and log.
    fn on_health_node(&mut self, id: u16, dead: bool) {
        let now = self.now;
        let Some(p) = self.players.get_mut(&id) else { return };
        let was = std::mem::replace(&mut p.dead, dead);
        if !dead {
            if was {
                p.last_hurt = None;
            }
            return;
        }
        if was {
            return;
        }
        let victim = p.name.clone();
        let by = p.last_hurt.take().filter(|&(k, at, _)| k != id && now.saturating_sub(at) <= KILL_CREDIT_MS);
        if let Some((attacker, _, _)) = by {
            if self.players.contains_key(&attacker) && self.bucket_of(attacker) == self.bucket_of(id) {
                // MessagePack [attacker, victim] on the server-only event path.
                let mut args = vec![0x92, 0xcd];
                args.extend_from_slice(&attacker.to_be_bytes());
                args.push(0xcd);
                args.extend_from_slice(&id.to_be_bytes());
                self.script_in.push(ScriptIn::Server { name: "crime:creditedKill".into(), args });
            }
        }
        let line = match by.and_then(|(k, _, w)| self.players.get(&k).map(|kp| (kp.name.clone(), w))) {
            Some((killer, 0)) => format!("{killer} ran over {victim}"),
            Some((killer, _)) => format!("{killer} killed {victim}"),
            None => format!("{victim} died"),
        };
        self.log.push(format!("death: {line}"));
        if self.cfg.death_messages {
            self.say(&line);
        }
    }

    /// Whose game runs the people and traffic where (`streets`), bucket by bucket: who it changes for is told. In a
    /// bucket without population (or with its entities locked down) nobody runs any.
    fn streets_step(&mut self) {
        let at = |id: u16| self.entities.get(&id).and_then(|e| e.pose).map(|(_, p)| p.pos);
        let mut by_bucket: BTreeMap<u32, Vec<streets::Player>> = BTreeMap::new();
        for (&id, p) in &self.players {
            if let Some(first) = p.streets {
                by_bucket.entry(p.bucket).or_default().push(streets::Player { id, first, at: at(id), under: p.streets_under });
            }
        }
        let mut assigned: Vec<(u16, Option<u16>, bool)> = Vec::new();
        for (bucket, who) in by_bucket {
            if self.buckets.crowd(bucket) {
                assigned.extend(streets::assign(&who).into_iter().map(|(id, under)| (id, under, under.is_none())));
            } else {
                assigned.extend(who.iter().map(|w| (w.id, None, false)));
            }
        }
        for (id, under, own) in assigned {
            let p = self.players.get_mut(&id).unwrap();
            p.streets_under = under;
            if p.streets_told == Some(own) {
                continue;
            }
            p.streets_told = Some(own);
            let line = match under.and_then(|u| self.player_name(u)) {
                Some(of) => format!("streets: {} (id {id}) is in {of}'s", self.player_name(id).unwrap_or_default()),
                None if own => format!("streets: {} (id {id}) runs their own", self.player_name(id).unwrap_or_default()),
                None => format!("streets: {} (id {id}) has none (bucket without population)", self.player_name(id).unwrap_or_default()),
            };
            self.log.push(line);
            self.blob_to(id, blob::KIND_HEIST, &[vimp_proto::heist::MSG_STREETS, own as u8]);
        }
    }

    // ---- routing buckets -------------------------------------------------------------------------------------

    /// A player's routing bucket (0 for one we do not know).
    pub fn bucket_of(&self, id: u16) -> u32 {
        self.players.get(&id).map_or(routing::DEFAULT_BUCKET, |p| p.bucket)
    }

    /// An entity's routing bucket, if it exists.
    pub fn entity_bucket(&self, net: u16) -> Option<u32> {
        self.entities.get(&net).map(|e| e.bucket)
    }

    /// The buckets that are not 0, of players and entities: (net id, bucket). For the scripts' getters.
    pub fn routing_view(&self) -> Vec<(u16, u32)> {
        self.entities.iter().filter(|(_, e)| e.bucket != routing::DEFAULT_BUCKET).map(|(&n, e)| (n, e.bucket)).collect()
    }

    fn same_bucket(&self, a: u16, b: u16) -> bool {
        match (self.players.get(&a), self.players.get(&b)) {
            (Some(a), Some(b)) => a.bucket == b.bucket,
            _ => false,
        }
    }

    /// What a script asked of the buckets.
    pub fn routing(&mut self, r: routing::Routing) {
        use routing::Routing;
        match r {
            Routing::Player { id, bucket } => self.set_player_bucket(id, bucket),
            Routing::Entity { net, bucket } => self.set_entity_bucket(net, bucket),
            Routing::Population { bucket, enabled } => {
                self.buckets.set_population(bucket, enabled);
                self.log.push(format!("bucket {bucket}: population {}", if enabled { "on" } else { "off" }));
            }
            Routing::Lockdown { bucket, mode } => {
                self.buckets.set_lockdown(bucket, mode);
                self.log.push(format!("bucket {bucket}: entity lockdown {}", mode.name()));
            }
        }
    }

    /// SetPlayerRoutingBucket: the player, and what it owns, go to `bucket`. Everything of the old one goes from its
    /// game and it from theirs (GONE, markers taken away, out of a robbery, its streets its own again); the new one's
    /// comes on the next tick.
    pub fn set_player_bucket(&mut self, id: u16, bucket: u32) {
        let Some(p) = self.players.get(&id) else { return };
        let old = p.bucket;
        if old == bucket {
            return;
        }
        let (name, mark) = (p.name.clone(), p.mark);
        self.sync_emotes(id, true);
        self.leave_outfits(id);
        // The old bucket: its markers off our map, ours off theirs.
        self.down_visibility(id, false);
        self.carry_visibility(id, false);
        self.carry_end_for(id, None);
        self.tell_marks(id, false);
        if mark.is_some() {
            self.tell_mark(id, None);
        }
        let p = self.players.get_mut(&id).unwrap();
        p.bucket = bucket;
        p.streets_under = None;
        p.streets_told = None;
        p.last_hurt = None;
        self.down_visibility(id, true);
        self.carry_visibility(id, true);
        for e in self.entities.values_mut().filter(|e| e.owner == id) {
            e.bucket = bucket;
        }
        self.heist.moved(id, &name);
        self.drop_foreign();
        // The new one: its markers, ours to them, how busy its streets are.
        self.tell_marks(id, true);
        if mark.is_some() {
            self.tell_mark(id, mark);
        }
        self.tell_crowd(id);
        self.sync_outfits(id, false);
        self.sync_emotes(id, false);
        self.prompt_sync_to(id);
        self.log.push(format!("bucket: {name} (id {id}) {old} -> {bucket}"));
    }

    /// SetEntityRoutingBucket. A player's own entity is the player (`set_player_bucket`).
    pub fn set_entity_bucket(&mut self, net: u16, bucket: u32) {
        if self.players.contains_key(&net) {
            return self.set_player_bucket(net, bucket);
        }
        let Some(e) = self.entities.get_mut(&net) else { return };
        if e.bucket != bucket {
            e.bucket = bucket;
            self.drop_foreign();
        }
    }

    /// Whoever sees something of another bucket is told it is gone.
    fn drop_foreign(&mut self) {
        for p in self.players.values_mut() {
            let foreign: Vec<u16> =
                p.sees.iter().copied().filter(|n| self.entities.get(n).is_none_or(|e| e.bucket != p.bucket)).collect();
            for net in foreign {
                p.sees.remove(&net);
                p.sent.remove(&net);
                p.tx.push(Item::Gone { net });
            }
        }
    }

    /// The markers of the others in `id`'s bucket, to `id`: as they are, or taken away (`show` false).
    fn tell_marks(&mut self, id: u16, show: bool) {
        if !self.players.get(&id).is_some_and(|p| p.chat) {
            return;
        }
        let bucket = self.bucket_of(id);
        let marks: Vec<_> =
            self.players.iter().filter(|(&i, p)| i != id && p.bucket == bucket && p.mark.is_some()).map(|(&i, p)| (i, p.mark)).collect();
        for (by, at) in marks {
            self.blob_to(id, blob::KIND_HEIST, &vimp_proto::heist::mark_by(by, if show { at } else { None }));
        }
    }

    /// How busy the streets of `id`'s bucket were set to be, to `id`.
    fn tell_crowd(&mut self, id: u16) {
        if !self.players.get(&id).is_some_and(|p| p.chat) {
            return;
        }
        let crowd = self.crowd.get(&self.bucket_of(id)).copied().unwrap_or_default();
        for (what, percent) in crowd.into_iter().enumerate().filter_map(|(i, c)| Some((i as u8, c?))) {
            self.blob_to(id, blob::KIND_HEIST, &[vimp_proto::heist::MSG_CROWD, what, percent]);
        }
    }

    pub fn drop_player(&mut self, id: u16, why: &str) {
        self.sync_emotes(id, true);
        self.leave_outfits(id);
        self.outfits.ready.remove(&id);
        self.garage_leave(id);
        self.objects.lock().unwrap().leave(id);
        {
            let mut mgr = self.places.lock().unwrap();
            let mut prompts = self.prompts.lock().unwrap();
            mgr.clear_draft(id, &mut prompts);
            self.survey.clear(id, &mut prompts);
        }
        let key = self.pvp_key(id);
        // Its marker off the maps of its bucket, while it is still known which.
        if self.players.get(&id).is_some_and(|p| p.mark.is_some()) {
            self.tell_mark(id, None);
        }
        self.down_leave(id);
        self.carry_leave(id);
        self.crew_leave(id);
        self.prompt_scope.remove(&id);
        let Some(p) = self.players.remove(&id) else { return };
        self.pvp.leave(&key, self.now);
        self.by_addr.remove(&p.addr);
        self.heist.gone(id, &p.name);
        self.log.push(format!("leave: {} (id {id}): {why}", p.name));
        self.say(&format!("{} {}", p.name, if why == "timed out" { "lost connection" } else { "left" }));
        self.script_in.push(ScriptIn::Dropped { id, reason: why.to_string() });
        let owned: Vec<u16> = self.entities.iter().filter(|(_, e)| e.owner == id).map(|(&n, _)| n).collect();
        for net in owned {
            self.remove_entity(net);
        }
    }

    /// One tick (`Config::tick_hz`, 20 a second by default): timeouts, who sees what, snapshots, reliable items due, acks.
    pub fn step(&mut self, now: u64) {
        self.now = now;
        self.garage_step();
        self.object_step();
        if now >= self.next_prompt_scope {
            self.next_prompt_scope = now + 500;
            for id in self.prompt_scope.keys().copied().collect::<Vec<_>>() {
                self.refresh_prompt_scope(id, false);
            }
        }
        self.down_step();
        self.carry_step();
        self.tick = self.tick.wrapping_add(1);
        let gone: Vec<u16> =
            self.players.iter().filter(|(_, p)| now.saturating_sub(p.last_seen) > TIMEOUT_MS).map(|(&id, _)| id).collect();
        for id in gone {
            self.drop_player(id, "timed out");
        }
        self.heist_step(now);
        self.crews_step();
        self.streets_step();

        let (rin, rout) = (self.cfg.range_in * self.cfg.range_in, self.cfg.range_out * self.cfg.range_out);
        let resend = self.cfg.resend_ms;
        let ids: Vec<u16> = self.players.keys().copied().collect();
        for id in ids {
            let me = self.entities.get(&id).and_then(|e| e.pose).map(|p| p.1);
            let p = self.players.get_mut(&id).unwrap();
            let mut moved = Vec::new();
            let mut sees = HashSet::new();
            for (&net, e) in &self.entities {
                let Some((t, pose)) = e.pose else { continue };
                // Only what is in its own bucket, whether it has a pose yet or not.
                if e.owner == id || e.bucket != p.bucket {
                    continue;
                }
                // A player with no pose yet sees everyone (of its bucket); then within range, with hysteresis.
                let keep = me.is_none_or(|me| me.dist2(&pose) <= if p.sees.contains(&net) { rout } else { rin });
                if !keep {
                    continue;
                }
                sees.insert(net);
                // A pose only once, then again now and then: new ones go at once, a repeat after resend_ms.
                let new = !p.sees.contains(&net);
                let due = resend == 0
                    || new
                    || p.sent.get(&net).is_none_or(|&(st, at)| st != t || now.saturating_sub(at) >= resend);
                if due {
                    moved.push(Moved { net, t, pose });
                    p.sent.insert(net, (t, now));
                    self.poses_sent += 1;
                } else {
                    self.poses_held += 1;
                }
                if new {
                    // Coming into range: the entity and everything known of it, in that order.
                    p.tx.push(Item::Entity { net, owner: e.owner, kind: e.kind, local: 0 });
                    for (&node, (version, data)) in &e.nodes {
                        p.tx.push(Item::Node { net, node, version: *version, data: data.clone() });
                    }
                }
            }
            for &net in p.sees.difference(&sees) {
                p.tx.push(Item::Gone { net });
            }
            p.sent.retain(|n, _| sees.contains(n));
            p.sees = sees;
            let addr = p.addr;
            let mut out: Vec<Msg> = Vec::new();
            if moved.is_empty() {
                out.push(Msg::Snapshot { tick: self.tick, moved: vec![] });
            }
            for chunk in moved.chunks(PER_PACKET) {
                out.push(Msg::Snapshot { tick: self.tick, moved: chunk.to_vec() });
            }
            out.extend(p.tx.due(now, 64));
            out.extend(p.rx.take_ack());
            for m in out {
                self.send(addr, &m);
            }
        }
    }
}

/// A chat command: what follows one of `names` (any case) and a space, or nothing; None if the line is no such command.
fn command<'a>(line: &'a str, names: &[&str]) -> Option<&'a str> {
    let (head, rest) = line.split_once(' ').unwrap_or((line, ""));
    names.iter().any(|n| head.eq_ignore_ascii_case(n)).then(|| rest.trim())
}
