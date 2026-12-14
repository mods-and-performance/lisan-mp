//! vimp-bot: fake players for testing VI:MP on one PC.
//!
//! Each bot is a client with its own UDP socket that speaks the real
//! protocol. By default the bots wait for the first player whose name does
//! not start with the bot prefix, then walk in circles around where that
//! player stood when found (`--center x,y,z` sets the place instead).
//! `--wander` makes them walk a figure eight and stop now and then, so
//! walking, stopping and turning are all seen.

mod heist;
mod ride;
mod seek;

use vimp_proto::blob;
use std::collections::BTreeMap;
use std::net::{SocketAddr, ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant};

use vimp_proto::client::Client;
use vimp_proto::{
    appearance, health, read_appearance, read_health, read_shot, read_vehicle, read_weapon, rec, shot, vehicle, weapon, Pose,
    DEFAULT_PORT, ENTITY_PED, ENTITY_PLAYER, ENTITY_VEHICLE, EVENT_ENTER_VEHICLE, EVENT_JUMP, EVENT_LEAVE_VEHICLE, EVENT_SHOOT, F_JUMP,
    F_VEHICLE, NODE_APPEARANCE, NODE_HEALTH, NODE_IDENTITY, NODE_VEHICLE, NODE_WEAPON,
};

/// a_m_m_aa_bigshot_beachpop_mixed_high_00 (gta6-coop's default; Jason and
/// Lucia can't have a second copy).
const DEFAULT_MODEL: u64 = 0x32ED_CFD0_1740_03E8;
const SEND_HZ: u64 = 20;
/// --hurtable: full health (a player's, as the clients send it).
const HURTABLE_HP: i16 = 164;

struct Cfg {
    server: SocketAddr,
    count: usize,
    prefix: String,
    radius: f32,
    speed: f32,
    center: Option<[f32; 3]>,
    model: u64,
    wander: bool,
    seconds: Option<u64>,
    /// Ghost mode: replay this player's poses `delay` seconds later.
    ghost: Option<String>,
    delay: f32,
    offset: [f32; 2],
    /// Replay mode: one bot that plays a client's recording (record=1, vimp-rec-<name>.csv), in a loop.
    replay: Option<String>,
    /// --names Ana,Mateo: the bots' names (the rest get prefix + number).
    names: Vec<String>,
    /// --showcase: the bots show what the name tags can show (health going down and up, a pistol, aiming), and chat.
    showcase: bool,
    /// --scripts: say HELLO_SCRIPTS and print what scripts send; --event name:hex sends a script
    /// event (msgpack arguments in hex, e.g. 9105 for (5)) once in.
    scripts: bool,
    events: Vec<(String, Vec<u8>)>,
    /// --crew: the bots stay with the first player who is not a bot, draw a weapon (lowered) when that player
    /// has one out, and take the passenger seats of the car that player is in.
    crew: bool,
    /// --tour: a second player that does everything a real one does, in a loop: walks and jumps, draws a pistol,
    /// aims and shoots, gets hurt, dies and respawns, takes a car of its own and drives it, gets out and leaves the
    /// car, chats, then leaves (a goodbye, or every other time no word at all: a lost connection) and comes back.
    tour: bool,
    /// --chauffeur: the car test. Records the first real player's drive (in a car of their own, 15 s or more, until
    /// they get out), brings a car to where that drive started, waits for them to sit beside it, then drives
    /// their route: real roads, so no walls in the way.
    chauffeur: bool,
    /// --heist helper|robber|cop|holdup: robs, helps and runs, or comes as the police (heist.rs).
    heist: Option<String>,
    /// --crowd: the host's part of docs/CROWD.md with no game: 4 cars with drivers and 8 people on foot, going in
    /// circles round the first real player (or --center). To see the copies alone, with one PC.
    crowd: bool,
    /// --streets: as --crowd, with nobody: the streets near where the player first stood are ours, and empty.
    streets: bool,
    /// --say "5:rosa hit;20:/bring": chat lines at these seconds (to try the commands with no game).
    say: Vec<(u64, String)>,
    /// --watch: print what this bot sees of the others (who appears and goes, every node change, every event).
    watch: bool,
    /// --lag ms [--loss percent]: what this bot sends goes that much later (give or take a third), some of it lost.
    lag: u64,
    loss: u32,
    /// --hurtable: the bots take the players' hits (HELLO_COMBAT, then each KIND_HURT): their health goes down,
    /// at 0 they are dead for 6 s, then back at full health. Not with --tour or --showcase (they set health themselves).
    hurtable: bool,
    /// --leader <name>: the real player is this one only (else any player whose name is not a bot's: with bots
    /// in several processes, a bot not named with --prefix, Rosa or Jensen Huang, was taken for the player).
    leader: Option<String>,
}

impl Cfg {
    /// Is this player the real one the bots follow?
    fn human(&self, name: &str) -> bool {
        match &self.leader {
            Some(l) => name == l,
            None => !name.starts_with(&self.prefix) && !self.names.iter().any(|n| n == name),
        }
    }
}

/// The pistol (the one gun a give is known safe for) and a car seen in play (vimp-ingame.log).
const PISTOL: u64 = 0x362C_337E;
const CAR_MODEL: u64 = 0xFC18_BB00_1EEE_AB2F;

fn usage() -> ! {
    eprintln!(
        "vimp-bot [--server 127.0.0.1:{DEFAULT_PORT}] [--count 3] [--prefix bot] [--leader <player name>] [--radius 5] [--speed 1.4]\n\
         \x20        [--center x,y,z] [--model 0x32EDCFD0174003E8] [--wander] [--seconds N] [--names Ana,Mateo] [--showcase] [--crew]\n\
         \x20        [--tour] [--hurtable] [--heist helper|robber|cop|holdup] [--watch] [--crowd|--streets] [--say \"5:a line;9:another\"] [--lag ms [--loss percent]]\n\
         \x20        [--ghost <player name> [--delay 3] [--offset 1.5,0]]   (one bot that repeats that player)
\n                  [--replay vimp-rec-<name>.csv [--offset 1.5,0]]   (one bot that plays a recording, in a loop)"
    );
    std::process::exit(2)
}

fn cfg() -> Cfg {
    let mut c = Cfg {
        server: format!("127.0.0.1:{DEFAULT_PORT}").parse().unwrap(),
        count: 3,
        prefix: "bot".into(),
        radius: 5.0,
        speed: 1.4,
        center: None,
        model: DEFAULT_MODEL,
        wander: false,
        seconds: None,
        ghost: None,
        delay: 3.0,
        offset: [1.5, 0.0],
        replay: None,
        names: Vec::new(),
        showcase: false,
        scripts: false,
        events: Vec::new(),
        crew: false,
        tour: false,
        chauffeur: false,
        heist: None,
        watch: false,
        crowd: false,
        streets: false,
        say: Vec::new(),
        lag: 0,
        loss: 0,
        hurtable: false,
        leader: None,
    };
    let mut a = std::env::args().skip(1);
    while let Some(k) = a.next() {
        if k == "--tour" {
            c.tour = true;
            continue;
        }
        if k == "--chauffeur" {
            c.chauffeur = true;
            continue;
        }
        if k == "--crowd" || k == "--streets" {
            c.crowd = true;
            c.streets = k == "--streets";
            c.count = 1;
            continue;
        }
        if k == "--watch" {
            c.watch = true;
            continue;
        }
        if k == "--showcase" {
            c.showcase = true;
            continue;
        }
        if k == "--wander" {
            c.wander = true;
            continue;
        }
        if k == "--hurtable" {
            c.hurtable = true;
            continue;
        }
        if k == "--crew" {
            c.crew = true;
            continue;
        }
        if k == "--scripts" {
            c.scripts = true;
            continue;
        }
        let v = a.next().unwrap_or_else(|| usage());
        match k.as_str() {
            "--server" => {
                c.server = v.to_socket_addrs().ok().and_then(|mut i| i.next()).unwrap_or_else(|| usage())
            }
            "--count" => c.count = v.parse().unwrap_or_else(|_| usage()),
            "--prefix" => c.prefix = v,
            "--leader" => c.leader = Some(v),
            "--names" => c.names = v.split(',').map(|s| s.trim().to_string()).filter(|s| !s.is_empty()).collect(),
            "--radius" => c.radius = v.parse().unwrap_or_else(|_| usage()),
            "--speed" => c.speed = v.parse().unwrap_or_else(|_| usage()),
            "--replay" => {
                c.replay = Some(v);
                c.count = 1;
            }
            "--ghost" => {
                c.ghost = Some(v);
                c.count = 1;
            }
            "--delay" => c.delay = v.parse().unwrap_or_else(|_| usage()),
            "--offset" => {
                let p: Vec<f32> = v.split(',').filter_map(|s| s.trim().parse().ok()).collect();
                if p.len() != 2 {
                    usage()
                }
                c.offset = [p[0], p[1]];
            }
            "--event" => {
                let (name, hex) = v.rsplit_once(':').unwrap_or((v.as_str(), ""));
                let bytes: Option<Vec<u8>> =
                    (0..hex.len() / 2).map(|i| u8::from_str_radix(&hex[i * 2..i * 2 + 2], 16).ok()).collect();
                c.events.push((name.to_string(), bytes.unwrap_or_else(|| usage())));
                c.scripts = true;
            }
            "--heist" => {
                if !["helper", "robber", "cop", "holdup"].contains(&v.as_str()) {
                    usage();
                }
                c.heist = Some(v);
            }
            "--seconds" => c.seconds = Some(v.parse().unwrap_or_else(|_| usage())),
            "--lag" => c.lag = v.parse().unwrap_or_else(|_| usage()),
            "--loss" => c.loss = v.parse::<u32>().unwrap_or_else(|_| usage()).min(100),
            "--model" => {
                c.model = u64::from_str_radix(v.trim_start_matches("0x"), 16).unwrap_or_else(|_| usage())
            }
            "--say" => {
                c.say = v.split(';').filter_map(|x| x.split_once(':')).filter_map(|(s, l)| Some((s.trim().parse().ok()?, l.to_string()))).collect();
            }
            "--center" => {
                let p: Vec<f32> = v.split(',').filter_map(|s| s.trim().parse().ok()).collect();
                if p.len() != 3 {
                    usage()
                }
                c.center = Some([p[0], p[1], p[2]]);
            }
            _ => usage(),
        }
    }
    c
}

/// Where a bot is `t` seconds into its walk around `c`.
fn place(c: [f32; 3], radius: f32, speed: f32, phase: f32, t: f32, wander: bool) -> [f32; 3] {
    let w = speed / radius.max(0.5);
    let a = phase + w * t;
    if wander {
        // Figure eight; stands still 3 s out of every 15.
        let cycle = t % 15.0;
        let a = if cycle > 12.0 { phase + w * (t - cycle + 12.0) } else { a };
        [c[0] + radius * a.sin(), c[1] + radius * a.sin() * a.cos(), c[2]]
    } else {
        [c[0] + radius * a.cos(), c[1] + radius * a.sin(), c[2]]
    }
}

struct Bot {
    sock: UdpSocket,
    cl: Client,
    phase: f32,
    prev: Option<[f32; 3]>,
    model_set: bool,
    shown: (i16, bool, u64, bool),
    last_show: u64,
    /// The showcase turn this bot last chatted in.
    said: usize,
    /// Crew mode: where this bot is, and the car (net, seat) it last said it sits in.
    trail: Vec<[f32; 3]>,
    crew_pos: Option<[f32; 3]>,
    crew_seat: (u16, i8),
    /// --crew: asks the server where the leader is when it is out of range.
    seek: seek::Seek,
    tour: Tour,
    ch: Chauffeur,
    hs: heist::Heister,
    /// --watch: what this bot has seen of each entity (its kind, node -> version), and when it last listed them.
    seen: BTreeMap<u16, (u8, BTreeMap<u8, u16>)>,
    watch_listed: u64,
    /// --crowd: since when.
    crowd_at: Option<u64>,
    /// --crowd: a car someone gets into stands still where it was, until then.
    crowd_held: Option<(u16, u64, Option<Pose>)>,
    /// --say: how many are said.
    lines: usize,
    /// --lag: datagrams waiting to go (when, what).
    queue: Vec<(u64, Vec<u8>)>,
    /// --hurtable: health now, and until when it is dead (0: alive).
    hp: i16,
    dead_until: u64,
    downed_enabled: bool,
}

/// --tour: where a bot is in its round.
#[derive(Default)]
struct Tour {
    start: Option<u64>,
    /// Rounds end in a goodbye on even ones, a lost connection (no word, 25 s of nothing) on odd ones.
    round: u64,
    phase: &'static str,
    prev: Option<[f32; 3]>,
    jumps: u32,
    last_shot: u64,
    car_claimed: bool,
    car_net: Option<u16>,
    in_car: bool,
    car_at: Option<Pose>,
    car_released: bool,
    said: bool,
    /// Away until then (ms): back with a new socket and a new hello, as a restarted game would be.
    away_until: Option<u64>,
}

/// --chauffeur: where the car test is.
#[derive(Default)]
struct Chauffeur {
    /// 0 records the player's drive, 1 takes a car, 2 waits for the player in it, 3 drives the route, 4 parked.
    state: u8,
    human: Option<u16>,
    stand: Option<[f32; 3]>,
    route: Vec<(u64, Pose)>,
    rec_from: Option<u64>,
    car_net: Option<u16>,
    claimed: bool,
    in_since: Option<u64>,
    out_since: Option<u64>,
    drive_from: u64,
    told: u8,
    /// The model of the car the player drove (Rosa takes the same, so the two can be held side by side).
    model: Option<u64>,
}

/// --crowd, a step: see `Cfg::crowd`. Cars claim 1000.., their drivers 2000.., people on foot 3000...
fn crowd_step(b: &mut Bot, id: u16, c: &Cfg, ctr: [f32; 3], now: u64) {
    const CARS: u16 = 4;
    const FEET: u16 = 8;
    if b.crowd_at.is_none() {
        b.crowd_at = Some(now);
        b.cl.send_blob(blob::KIND_HEIST, &[vimp_proto::heist::ACT_STREETS, 1]); // the streets near us are ours
    }
    if c.streets {
        return b.cl.send_move(id, Pose { pos: [ctr[0] + 4.0, ctr[1], ctr[2]], ..Pose::default() }, now);
    }
    if b.cl.mine.is_empty() && b.crowd_at == Some(now) {
        for l in 0..CARS {
            b.cl.claim(1000 + l, ENTITY_VEHICLE);
            b.cl.claim(2000 + l, ENTITY_PED);
        }
        for l in 0..FEET {
            b.cl.claim(3000 + l, ENTITY_PED);
        }
    }
    let t = (now - b.crowd_at.unwrap()) as f32 / 1000.0;
    // Round and round: where, which way and how fast at `r` metres and `v` m/s.
    let round = |r: f32, v: f32, phase: f32, flags: u8| {
        let a = phase + v / r * t;
        let vel = [-v * a.sin(), v * a.cos(), 0.0];
        Pose { pos: [ctr[0] + r * a.cos(), ctr[1] + r * a.sin(), ctr[2]], heading: heading_of(vel[0], vel[1]), vel, flags, rot: [0.0; 2] }
    };
    b.cl.send_move(id, Pose { pos: [ctr[0] + 4.0, ctr[1], ctr[2]], ..Pose::default() }, now);
    let tau = std::f32::consts::TAU;
    for l in 0..CARS {
        // The first one is parked, the others drive round.
        let mut p = round(if l == 0 { 14.0 } else { 25.0 }, if l == 0 { 0.0 } else { 8.0 }, tau * l as f32 / CARS as f32, F_VEHICLE);
        if let Some((net, until, at)) = b.crowd_held.as_mut().filter(|h| now < h.1) {
            if b.cl.mine.get(&(1000 + l)) == Some(net) {
                let _ = until;
                p = Pose { vel: [0.0; 3], ..*at.get_or_insert(p) };
            }
        }
        let (car, driver) = (b.cl.mine.get(&(1000 + l)).copied(), b.cl.mine.get(&(2000 + l)).copied());
        if let Some(car) = car {
            b.cl.set_node(car, NODE_APPEARANCE, appearance(CAR_MODEL, 1 | 47 << 16)); // 0.47 m, measured in the game
            // Bit 0: on its wheels, as high as its ground (a player's middle is about 1 m up).
            let mut q = Pose { flags: F_VEHICLE | 1, ..p };
            q.pos[2] -= 0.5;
            b.cl.send_move(car, q, now);
        }
        if let (Some(car), Some(driver)) = (car, driver) {
            b.cl.set_node(driver, NODE_APPEARANCE, appearance(c.model, 1));
            b.cl.set_node(driver, NODE_VEHICLE, vehicle(car, -1));
            b.cl.send_move(driver, p, now);
        }
    }
    for l in 0..FEET {
        if let Some(net) = b.cl.mine.get(&(3000 + l)).copied() {
            b.cl.set_node(net, NODE_APPEARANCE, appearance(c.model, 1));
            b.cl.send_move(net, round(6.0 + l as f32, 1.4, tau * l as f32 / FEET as f32, 1), now);
        }
    }
}

/// The car test, a step: see `Cfg::chauffeur`. Rosa's and the car's poses go out every step.
fn chauffeur_step(b: &mut Bot, id: u16, c: &Cfg, now: u64) {
    let s = now as f32 / 1000.0;
    let name_of = |cl: &Client, n: u16| cl.remotes.get(&n).and_then(|r| r.nodes.get(&NODE_IDENTITY)).map(|x| String::from_utf8_lossy(&x.1).into_owned());
    if b.ch.human.is_none() {
        let human = b.cl.remotes.iter().find(|(&n, r)| {
            r.kind == ENTITY_PLAYER
                && !r.timeline.is_empty()
                && name_of(&b.cl, n).is_some_and(|x| c.human(&x))
        });
        if let Some((&n, r)) = human {
            let p = r.timeline.at(r.timeline.last_t().unwrap()).unwrap();
            b.ch.human = Some(n);
            b.ch.stand = Some([p.pos[0] + 3.0, p.pos[1], p.pos[2]]);
            println!("{s:7.1} chauffeur: {} (net {n}); drive a loop of 15 s or more in a car of your own, then get out", name_of(&b.cl, n).unwrap());
            b.cl.send_blob(blob::KIND_CHAT, b"Car test: drive a loop in a car of your own (15 s or more), stop and get out. Then my car comes to where you started.");
        }
    }
    let Some(h) = b.ch.human else {
        return;
    };
    let latest = b.cl.remotes.get(&h).and_then(|r| r.timeline.last_t().and_then(|t| r.timeline.at(t)));
    // Which car, which seat the player says they sit in.
    let seat = b.cl.remotes.get(&h).and_then(|r| r.nodes.get(&NODE_VEHICLE)).and_then(|x| read_vehicle(&x.1));
    let still = |p: [f32; 3], heading: f32, flags: u8| Pose { pos: p, heading, vel: [0.0; 3], flags, rot: [0.0; 2] };
    match b.ch.state {
        0 => {
            if let Some(p) = latest {
                if p.flags & F_VEHICLE != 0 {
                    if b.ch.model.is_none() {
                        let m = seat
                            .and_then(|(n, _)| b.cl.remotes.get(&n))
                            .and_then(|r| r.nodes.get(&NODE_APPEARANCE))
                            .and_then(|x| read_appearance(&x.1))
                            .map(|a| a.0);
                        if let Some(m) = m {
                            println!("{s:7.1} chauffeur: the player's car is 0x{m:016X}");
                            b.ch.model = Some(m);
                        }
                    }
                    let from = *b.ch.rec_from.get_or_insert_with(|| {
                        println!("{s:7.1} chauffeur: recording the drive");
                        now
                    });
                    // The car's own pose when we have it (the seated player's sat 0.2 m below the car's: Rosa's
                    // copy was put that low).
                    let car = seat
                        .filter(|(n, _)| *n != 0)
                        .and_then(|(n, _)| b.cl.remotes.get(&n))
                        .and_then(|r| r.timeline.last_t().and_then(|t| r.timeline.at(t)));
                    let p = car.unwrap_or(p);
                    if b.ch.route.last().map_or(true, |(t, _)| now - from - t >= 50) {
                        b.ch.route.push((now - from, p));
                    }
                } else if b.ch.rec_from.is_some() {
                    let len = b.ch.route.last().map_or(0, |(t, _)| *t);
                    if len >= 15_000 {
                        println!("{s:7.1} chauffeur: route of {:.0} s, {} poses: taking a car", len as f32 / 1000.0, b.ch.route.len());
                        b.ch.state = 1;
                    } else {
                        println!("{s:7.1} chauffeur: that drive was {:.0} s, too short: again", len as f32 / 1000.0);
                        b.cl.send_blob(blob::KIND_CHAT, b"That drive was too short (15 s or more, please): drive again.");
                        b.ch.route.clear();
                    }
                    b.ch.rec_from = None;
                }
            }
            let st = b.ch.stand.unwrap();
            b.cl.send_move(id, still(st, 0.0, 0), now);
        }
        1 | 2 | 3 | 4 => {
            let (_, p0) = b.ch.route[0];
            if !b.ch.claimed {
                b.ch.claimed = true;
                b.cl.claim(1, ENTITY_VEHICLE);
            }
            let Some(net) = b.cl.mine.get(&1).copied() else {
                b.cl.send_move(id, still(b.ch.stand.unwrap(), 0.0, 0), now);
                return;
            };
            if b.ch.car_net.is_none() {
                b.ch.car_net = Some(net);
                b.cl.set_node(net, NODE_APPEARANCE, appearance(b.ch.model.unwrap_or(CAR_MODEL), 0));
                b.cl.set_node(id, NODE_VEHICLE, vehicle(net, -1));
                b.cl.event(id, EVENT_ENTER_VEHICLE, vehicle(net, -1), now);
                println!("{s:7.1} chauffeur: car {net} at the start of the route; waiting for the player in it");
                b.cl.send_blob(blob::KIND_CHAT, b"My car is where your drive started. Stand next to it and type /ride to sit beside me.");
                b.ch.state = 2;
            }
            let beside = seat.is_some_and(|(n, st)| n == net && st >= 0);
            let pose = match b.ch.state {
                2 => {
                    if beside {
                        let since = *b.ch.in_since.get_or_insert(now);
                        if now - since >= 3000 {
                            println!("{s:7.1} chauffeur: the player sits beside us: driving the route");
                            b.cl.send_blob(blob::KIND_CHAT, b"Off we go: your route.");
                            b.ch.state = 3;
                            b.ch.drive_from = now;
                            b.ch.out_since = None;
                        }
                    } else {
                        b.ch.in_since = None;
                    }
                    still(p0.pos, p0.heading, F_VEHICLE)
                }
                3 => {
                    let t = now - b.ch.drive_from;
                    let len = b.ch.route.last().unwrap().0;
                    let i = b.ch.route.partition_point(|(rt, _)| *rt <= t).saturating_sub(1);
                    let mut q = b.ch.route[i].1;
                    q.flags = F_VEHICLE;
                    if !beside {
                        let out = *b.ch.out_since.get_or_insert(now);
                        if now - out >= 2000 {
                            println!("{s:7.1} chauffeur: the player got out: parked");
                            b.ch.state = 4;
                        }
                    } else {
                        b.ch.out_since = None;
                    }
                    if t > len {
                        println!("{s:7.1} chauffeur: end of the route: parked");
                        b.cl.send_blob(blob::KIND_CHAT, b"End of your route. That was the car test.");
                        b.ch.state = 4;
                    }
                    b.ch.told = 0;
                    q
                }
                _ => {
                    let t = (now - b.ch.drive_from).min(b.ch.route.last().unwrap().0);
                    let i = b.ch.route.partition_point(|(rt, _)| *rt <= t).saturating_sub(1);
                    let q = b.ch.route[i].1;
                    still(q.pos, q.heading, F_VEHICLE)
                }
            };
            b.cl.send_move(net, pose, now);
            b.cl.send_move(id, pose, now);
        }
        _ => {}
    }
}

fn new_sock() -> UdpSocket {
    let sock = UdpSocket::bind("0.0.0.0:0").expect("socket");
    sock.set_nonblocking(true).expect("nonblocking");
    sock
}

fn new_client(name: &str) -> Client {
    let mut cl = Client::new(name);
    // A bot's install key is of its name: the same bot is the same `license:` every run.
    cl.key = Some(format!("bot{}", name.bytes().map(|b| format!("{b:02x}")).collect::<String>()).chars().chain("0".repeat(16).chars()).take(64).collect());
    cl
}

/// The game's heading: radians in this build (GET_ENTITY_HEADING; degrees spun Rosa's car round and round,
/// 2026-12-11), 0 = north (+y), counter-clockwise.
fn heading_of(vx: f32, vy: f32) -> f32 {
    (-vx).atan2(vy).rem_euclid(std::f32::consts::TAU)
}

fn xorshift(s: &mut u64) -> u64 {
    *s ^= *s << 13;
    *s ^= *s >> 7;
    *s ^= *s << 17;
    *s
}

/// What a bot has to send: now, or (--lag, --loss) later and not all of it.
fn flush(b: &mut Bot, c: &Cfg, now: u64, rng: &mut u64) {
    for d in b.cl.tick(now) {
        if c.lag == 0 && c.loss == 0 {
            let _ = b.sock.send_to(&d, c.server);
            continue;
        }
        let r = xorshift(rng);
        if r % 100 < c.loss as u64 {
            continue;
        }
        let jitter = (r >> 8) % (c.lag * 2 / 3 + 1);
        b.queue.push((now + c.lag - c.lag / 3 + jitter, d));
    }
    let mut i = 0;
    while i < b.queue.len() {
        if b.queue[i].0 <= now {
            let (_, d) = b.queue.swap_remove(i);
            let _ = b.sock.send_to(&d, c.server);
        } else {
            i += 1;
        }
    }
}

fn describe_node(node: u8, d: &[u8]) -> String {
    let bad = || format!("node {node}: {} bytes, unreadable", d.len());
    match node {
        NODE_IDENTITY => format!("name {}", String::from_utf8_lossy(d)),
        NODE_APPEARANCE => read_appearance(d).map_or_else(bad, |(m, _)| format!("model 0x{m:016X}")),
        NODE_WEAPON => read_weapon(d).map_or_else(bad, |(w, a)| {
            if w == 0 { "unarmed".into() } else { format!("weapon 0x{w:X}{}", if a { ", aiming" } else { "" }) }
        }),
        NODE_VEHICLE => read_vehicle(d).map_or_else(bad, |(n, s)| if n == 0 { "on foot".into() } else { format!("in car {n}, seat {s}") }),
        NODE_HEALTH => read_health(d).map_or_else(bad, |(h, dead)| format!("health {h}{}", if dead { ", DEAD" } else { "" })),
        k => format!("node {k}: {} bytes", d.len()),
    }
}

/// --watch: print who appeared and went, node changes, events, and every 5 s where each one is.
fn watch(b: &mut Bot, now: u64) {
    let name = b.cl.name.clone();
    let s = now as f32 / 1000.0;
    for (&net, r) in &b.cl.remotes {
        let e = b.seen.entry(net).or_insert_with(|| {
            let kind = match r.kind {
                ENTITY_PLAYER => "player",
                ENTITY_VEHICLE => "car",
                _ => "entity",
            };
            println!("{s:7.1} {name}: sees {kind} {net} (owner {})", r.owner);
            (r.kind, BTreeMap::new())
        });
        for (&k, (v, d)) in &r.nodes {
            if e.1.get(&k) != Some(v) {
                e.1.insert(k, *v);
                println!("{s:7.1} {name}: {net} {}", describe_node(k, d));
            }
        }
    }
    let gone: Vec<u16> = b.seen.keys().filter(|n| !b.cl.remotes.contains_key(n)).copied().collect();
    for n in gone {
        b.seen.remove(&n);
        println!("{s:7.1} {name}: {n} is gone");
    }
    for (net, _, ev, d) in &b.cl.events {
        let what = match *ev {
            EVENT_JUMP => "jumps".to_string(),
            EVENT_ENTER_VEHICLE => read_vehicle(d).map_or("gets into a car".into(), |(n, st)| format!("gets into car {n}, seat {st}")),
            EVENT_LEAVE_VEHICLE => "gets out of its car".to_string(),
            EVENT_SHOOT => read_shot(d).map_or("shoots".into(), |p| format!("shoots at {:.1} {:.1} {:.1}", p[0], p[1], p[2])),
            k => format!("event {k}"),
        };
        println!("{s:7.1} {name}: {net} {what}");
    }
    if now - b.watch_listed >= 5000 {
        b.watch_listed = now;
        for (&net, r) in &b.cl.remotes {
            if let Some(p) = r.timeline.last_t().and_then(|t| r.timeline.at(t)) {
                let v = (p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]).sqrt();
                println!(
                    "{s:7.1} {name}: {net} at {:.1} {:.1} {:.1}, {v:.1} m/s{}",
                    p.pos[0],
                    p.pos[1],
                    p.pos[2],
                    if p.flags & F_VEHICLE != 0 { ", driving" } else { "" }
                );
            }
        }
    }
}

fn enter(b: &mut Bot, phase: &'static str, what: &str, now: u64) {
    if b.tour.phase != phase {
        b.tour.phase = phase;
        println!("{:7.1} {}: {phase}: {what}", now as f32 / 1000.0, b.cl.name);
    }
}

/// --tour, one step. Some(goodbye) when it is time to go: a goodbye (true) or no word (false).
fn tour_step(b: &mut Bot, id: u16, ctr: [f32; 3], now: u64) -> Option<bool> {
    let dt = 1.0 / SEND_HZ as f32;
    let start = *b.tour.start.get_or_insert(now);
    let t = (now - start) as f32 / 1000.0;
    let ph0 = b.phase;
    // Running (4.5 m/s), as a player mostly jumps: a running copy jumps with the game's own animation.
    let at = |tt: f32| place(ctr, 6.0, 4.5, ph0, tt, false);
    let stand = at(12.0);
    let still = |p: [f32; 3]| Pose { pos: p, heading: 0.0, vel: [0.0; 3], flags: 0, rot: [0.0; 2] };
    let mut hp = (164i16, false);
    let mut weap = weapon(0, false);
    let mut pose;
    if t < 12.0 {
        enter(b, "walk", "runs in circles, jumps at 4 s and 9 s", now);
        let p = at(t);
        let vel = b.tour.prev.map_or([0.0; 3], |q| [(p[0] - q[0]) / dt, (p[1] - q[1]) / dt, 0.0]);
        b.tour.prev = Some(p);
        let mut flags = gait(vel);
        let k = if t >= 9.0 { 2 } else if t >= 4.0 { 1 } else { 0 };
        if k > b.tour.jumps {
            b.tour.jumps = k;
            b.cl.event(id, EVENT_JUMP, vec![], now);
        }
        // A jump as a player's game sends it: up 0.6 m and down again in 0.8 s (the copy follows the height; a
        // flat "jump" was a glide, 2026-12-11).
        let mut p = p;
        for jt in [4.0f32, 9.0] {
            if (jt..jt + 0.8).contains(&t) {
                flags |= F_JUMP;
                p[2] += 0.6 * (std::f32::consts::PI * (t - jt) / 0.8).sin();
            }
        }
        pose = Pose { pos: p, heading: heading_of(vel[0], vel[1]), vel, flags, rot: [0.0; 2] };
    } else if t < 24.0 {
        enter(b, "shoot", "pistol out, aims 12 m north, a shot every 0.6 s, walks to the side and back", now);
        // The aim point again every 200 ms, as a player's game sends it (the copy lets go of an aim 1 s old); a
        // hand's sway of 2 cm makes each a change (set_node sends only changes).
        let sway = if (now / 200) % 2 == 0 { 0.0 } else { 0.02 };
        let target = [stand[0] + sway, stand[1] + 12.0, stand[2] + 0.5];
        weap = weapon(PISTOL, true);
        weap.extend(shot(target));
        if t >= 13.0 && now - b.tour.last_shot >= 600 {
            b.tour.last_shot = now;
            b.cl.event(id, EVENT_SHOOT, shot(target), now);
        }
        // Standing for 7 s, then 2.5 s of walking to the side and back, the gun still up.
        pose = still(stand);
        if t >= 19.0 {
            let out = t < 21.5;
            pose.pos[0] += 1.4 * if out { t - 19.0 } else { 24.0 - t };
            pose.vel = [if out { 1.4 } else { -1.4 }, 0.0, 0.0];
        }
    } else if t < 36.0 {
        enter(b, "hurt", "health 164 down to 64, dead for 4 s, back at 164", now);
        hp = if t < 30.0 {
            (164 - ((t - 24.0) / 6.0 * 10.0) as i16 * 10, false)
        } else if t < 34.0 {
            (0, true)
        } else {
            (164, false)
        };
        pose = still(stand);
    } else if t < 66.0 {
        if !b.tour.car_claimed {
            b.tour.car_claimed = true;
            b.cl.claim(1, ENTITY_VEHICLE);
            enter(b, "drive", "takes a car of its own, drives circles 12 m east for ~28 s", now);
        }
        match b.cl.mine.get(&1).copied() {
            None => pose = still(stand),
            Some(net) => {
                if b.tour.car_net.is_none() {
                    b.tour.car_net = Some(net);
                    b.cl.set_node(net, NODE_APPEARANCE, appearance(CAR_MODEL, 0));
                    println!("{:7.1} {}: its car is {net}", now as f32 / 1000.0, b.cl.name);
                }
                if !b.tour.in_car {
                    b.tour.in_car = true;
                    b.cl.set_node(id, NODE_VEHICLE, vehicle(net, -1));
                    b.cl.event(id, EVENT_ENTER_VEHICLE, vehicle(net, -1), now);
                }
                // Parked where it stood for the first 2 s (west side of a 12 m circle), then 8 m/s around it.
                let (r, v) = (12.0f32, 8.0f32);
                let tt = (t - 38.0).max(0.0);
                let a = std::f32::consts::PI + v / r * tt;
                let cc = [stand[0] + r, stand[1], stand[2]];
                let pos = [cc[0] + r * a.cos(), cc[1] + r * a.sin(), cc[2]];
                let vel = if tt > 0.0 { [-v * a.sin(), v * a.cos(), 0.0] } else { [0.0; 3] };
                let hd = if tt > 0.0 { heading_of(vel[0], vel[1]) } else { 0.0 };
                let car = Pose { pos, heading: hd, vel, flags: F_VEHICLE, rot: [0.0; 2] };
                b.cl.send_move(net, car, now);
                b.tour.car_at = Some(car);
                pose = car;
            }
        }
    } else if t < 76.0 {
        let car = b.tour.car_at;
        if b.tour.in_car {
            b.tour.in_car = false;
            enter(b, "out", "gets out; the car stays parked 6 s, then it is let go", now);
            b.cl.set_node(id, NODE_VEHICLE, vehicle(0, 0));
            if let Some(net) = b.tour.car_net {
                b.cl.event(id, EVENT_LEAVE_VEHICLE, net.to_le_bytes().to_vec(), now);
            }
        }
        let beside = car.map_or(stand, |c| [c.pos[0] + 2.5, c.pos[1], c.pos[2]]);
        if let (Some(net), Some(c)) = (b.tour.car_net, car) {
            if t < 72.0 {
                b.cl.send_move(net, Pose { vel: [0.0; 3], flags: 0, ..c }, now);
            } else if !b.tour.car_released {
                b.tour.car_released = true;
                b.cl.release(1);
                println!("{:7.1} {}: lets its car {net} go", now as f32 / 1000.0, b.cl.name);
            }
        }
        if t >= 72.0 && !b.tour.said {
            b.tour.said = true;
            let line = if b.tour.round % 2 == 0 { "brb, leaving and coming back" } else { "my game is about to drop, back soon" };
            b.cl.send_blob(blob::KIND_CHAT, line.as_bytes());
        }
        pose = still(beside);
    } else {
        return Some(b.tour.round % 2 == 0);
    }
    b.cl.set_node(id, NODE_HEALTH, health(hp.0, hp.1));
    b.cl.set_node(id, NODE_WEAPON, weap);
    b.cl.send_move(id, pose, now);
    None
}

/// The gait flags a client sends (bits 0-1: 1 walk, 2 run, 3 sprint).
fn gait(vel: [f32; 3]) -> u8 {
    let speed = (vel[0] * vel[0] + vel[1] * vel[1]).sqrt();
    if speed < 0.3 { 0 } else if speed < 2.2 { 1 } else if speed < 4.5 { 2 } else { 3 }
}

// Player coordinates are standing origins. Lower the resting origin once,
// leaving terrain contact and the actual knocked-out task to the game.
fn down_pose(mut p: Pose) -> Pose {
    if p.flags & vimp_proto::F_FALL == 0 {
        p.pos[2] -= 0.75;
    }
    p.flags = vimp_proto::F_FALL;
    p.vel = [0.0; 3];
    p
}

fn displaced(a: [f32; 3], b: [f32; 3], limit: f32) -> bool {
    (0..3).map(|i| (a[i] - b[i]).powi(2)).sum::<f32>() > limit * limit
}

fn reset_crew_anchor(trail: &mut Vec<[f32; 3]>, pos: &mut Option<[f32; 3]>, leader: [f32; 3]) {
    if trail.last().is_some_and(|&q| displaced(q, leader, 20.0))
        || pos.is_some_and(|q| displaced(q, leader, 150.0)) {
        *pos = None;
        trail.clear();
    }
}

#[test]
fn crew_discards_both_path_and_fallback_after_load() {
    let mut trail = vec![[0.; 3]];
    let mut pos = Some([2., 0., 0.]);
    reset_crew_anchor(&mut trail, &mut pos, [1., 0., 0.]);
    assert!(pos.is_some());
    reset_crew_anchor(&mut trail, &mut pos, [600., 0., 0.]);
    assert!(trail.is_empty() && pos.is_none());
    pos = Some([0.; 3]);
    reset_crew_anchor(&mut trail, &mut pos, [600., 0., 0.]);
    assert!(pos.is_none());
}

#[test]
fn down_pose_stays_put_and_dismounts() {
    let p = down_pose(Pose { pos: [2., 3., 4.], vel: [12., 1., 2.], flags: F_VEHICLE, ..Pose::default() });
    assert_eq!(p.flags, vimp_proto::F_FALL);
    assert_eq!(p.vel, [0.; 3]);
    assert_eq!(down_pose(p).pos, [2., 3., 3.25]);
}

fn main() {
    let mut c = cfg();
    let recording = c.replay.as_deref().map(|path| {
        let text = std::fs::read_to_string(path).unwrap_or_else(|e| {
            eprintln!("cannot read {path}: {e}");
            std::process::exit(1)
        });
        let (rows, model) = rec::parse(&text);
        if rows.is_empty() {
            eprintln!("{path}: no rows");
            std::process::exit(1)
        }
        if let Some(m) = model {
            c.model = m;
        }
        println!("replay: {} rows, {:.1} s, model 0x{:016X}", rows.len(), rows.last().unwrap().0 as f32 / 1000.0, c.model);
        rows
    });
    let mut bots: Vec<Bot> = (0..c.count)
        .map(|i| {
            let phase = i as f32 * std::f32::consts::TAU / c.count.max(1) as f32;
            let name = c.names.get(i).cloned().unwrap_or_else(|| format!("{}{}", c.prefix, i + 1));
            Bot {
                sock: new_sock(),
                cl: new_client(&name),
                phase,
                prev: None,
                model_set: false,
                shown: (i16::MIN, false, u64::MAX, false),
                last_show: 0,
                said: usize::MAX,
                trail: Vec::new(),
                crew_pos: None,
                crew_seat: (0, 0),
                seek: seek::Seek::default(),
                tour: Tour::default(),
                ch: Chauffeur::default(),
                hs: heist::Heister::new(c.heist.as_deref().unwrap_or(""), c.center),
                seen: BTreeMap::new(),
                watch_listed: 0,
                crowd_at: None,
                crowd_held: None,
                lines: 0,
                queue: Vec::new(),
                hp: HURTABLE_HP,
                dead_until: 0,
                downed_enabled: false,
            }
        })
        .collect();
    let mut rng: u64 = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(1, |d| d.as_nanos() as u64) | 1;
    let start = Instant::now();
    let ms = || start.elapsed().as_millis() as u64;
    let mut center = c.center;
    let mut walk_start: Option<u64> = None;
    let mut replay_start: Option<u64> = None;
    let mut last_flags = 0u8;
    let mut ghost_net: Option<u16> = None;

    let period = Duration::from_millis(1000 / SEND_HZ);
    let mut buf = [0u8; 1500];
    println!("{} bot(s) -> {}", c.count, c.server);
    loop {
        let now = ms();
        if c.seconds.is_some_and(|s| now / 1000 >= s) {
            for b in bots.iter_mut() {
                let _ = b.sock.send_to(&b.cl.bye(), c.server);
            }
            println!("done: bye sent");
            return;
        }
        for b in bots.iter_mut() {
            if let Some(until) = b.tour.away_until {
                // Away: nothing sent, nothing heard. Back with a new socket and a new hello, like a restarted game.
                while b.sock.recv_from(&mut buf).is_ok() {}
                if now < until {
                    continue;
                }
                let name = b.cl.name.clone();
                b.sock = new_sock();
                b.cl = new_client(&name);
                b.model_set = false;
                b.queue.clear();
                b.seen.clear();
                let round = b.tour.round + 1;
                println!("{:7.1} {name}: back (round {round})", now as f32 / 1000.0);
                b.tour = Tour { round, ..Default::default() };
            }
            while let Ok((n, _)) = b.sock.recv_from(&mut buf) {
                let had = b.cl.id;
                b.cl.on_datagram(&buf[..n], now);
                if had.is_none() {
                    if let Some(id) = b.cl.id {
                        println!("{}: welcome, id {id}", b.cl.name);
                    }
                }
            }
            if let Some(r) = &b.cl.refused {
                eprintln!("{}: refused: {r}", b.cl.name);
                std::process::exit(1)
            }
            if c.watch {
                watch(b, now);
            }
            b.cl.events.clear();
            let Some(id) = b.cl.id else {
                flush(b, &c, now, &mut rng);
                continue;
            };
            if !b.model_set {
                b.cl.set_node(id, NODE_APPEARANCE, appearance(c.model, 0));
                b.model_set = true;
                if c.hurtable && !c.tour && !c.showcase {
                    b.cl.send_blob(blob::KIND_HELLO_COMBAT, &[]);
                    b.cl.send_blob(blob::KIND_DOWNED, &[]);
                    b.hp = HURTABLE_HP;
                    b.dead_until = 0;
                    b.downed_enabled = false;
                    b.cl.set_node(id, NODE_HEALTH, health(b.hp, false));
                }
                if c.scripts {
                    b.cl.send_blob(blob::KIND_HELLO_SCRIPTS, &[]);
                    for (name, args) in &c.events {
                        b.cl.send_blob(blob::KIND_EVENT, &blob::event(name, args));
                    }
                }
            }
            for (kind, body) in std::mem::take(&mut b.cl.blobs) {
                let hex = |x: &[u8]| x.iter().take(48).map(|v| format!("{v:02x}")).collect::<String>();
                match kind {
                    blob::KIND_EVENT => {
                        if let Some((n, a)) = blob::read_event(&body) {
                            println!("{}: event {n} {}", b.cl.name, hex(&a));
                        }
                    }
                    blob::KIND_FILE => {
                        if let Some((r, p, x)) = blob::read_file(&body) {
                            println!("{}: file {r}/{p} ({} bytes)", b.cl.name, x.len());
                        }
                    }
                    blob::KIND_START => {
                        if let Some((r, s)) = blob::read_start(&body) {
                            println!("{}: start {r}: {}", b.cl.name, s.join(", "));
                        }
                    }
                    blob::KIND_STATE => {
                        if let Some((bag, k, v)) = blob::read_state(&body) {
                            println!("{}: state {bag}.{k} = {}", b.cl.name, hex(&v));
                        }
                    }
                    blob::KIND_CONVAR => {
                        if let Some((n, v)) = blob::read_convar(&body) {
                            println!("{}: convar {n} = {v}", b.cl.name);
                        }
                    }
                    // --crowd: who is hit runs, or hits back (every third).
                    blob::KIND_HEIST if c.crowd => {
                        if let Some((by, h)) = vimp_proto::heist::read_hurt_by(&body) {
                            use vimp_proto::heist::{HELD_FIGHTS, HELD_FLEES};
                            println!("{:7.1} {}: player {by} did {} to person {}", now as f32 / 1000.0, b.cl.name, h.how, h.net);
                            let m = if h.net % 3 == 0 { HELD_FIGHTS } else { HELD_FLEES };
                            b.cl.set_node(h.net, vimp_proto::NODE_MOOD, vec![m, by as u8, (by >> 8) as u8]);
                        }
                        // Who takes a car has it: it stands still, then it is not ours any more.
                        if let Some((by, net, what)) = vimp_proto::heist::read_car_by(&body) {
                            let local = b.cl.mine.iter().find(|(_, &n)| n == net).map(|(&l, _)| l);
                            if what == vimp_proto::heist::CAR_REACH {
                                let was = b.crowd_held.filter(|h| h.0 == net && now < h.1).and_then(|h| h.2);
                                b.crowd_held = Some((net, now + 4000, was));
                            } else if let Some(l) = local {
                                println!("{:7.1} {}: player {by} takes car {net}", now as f32 / 1000.0, b.cl.name);
                                b.cl.release(l);
                                b.cl.release(l + 1000);
                            }
                        }
                    }
                    blob::KIND_HEIST => {
                        let name = b.cl.name.clone();
                        b.hs.on_blob(&name, &body, now);
                    }
                    blob::KIND_CHAT if c.heist.is_some() => {
                        if let Some((from, _, line)) = blob::read_chat(&body).filter(|x| x.0 != id) {
                            println!("{:7.1} {}: chat from {from}: {line}", now as f32 / 1000.0, b.cl.name);
                            let name = b.cl.name.clone();
                            b.hs.on_chat(&name, &line);
                        }
                    }
                    // The answer to our /tp (seek.rs): there at once, the old path left behind; the leader is in
                    // range again from there.
                    blob::KIND_GOTO if c.crew => {
                        if let Some((pos, _, to)) = blob::read_goto(&body) {
                            println!("{:7.1} {}: to {to} at {:.1} {:.1} {:.1}", now as f32 / 1000.0, b.cl.name, pos[0], pos[1], pos[2]);
                            b.trail.clear();
                            b.crew_pos = Some(pos);
                            b.crew_seat = (0, 0);
                            b.cl.set_node(id, NODE_VEHICLE, vehicle(0, 0));
                            b.cl.send_move(id, Pose { pos, ..Pose::default() }, now);
                        }
                    }
                    blob::KIND_GOTO if c.heist.is_some() => {
                        if let Some((pos, _, _)) = blob::read_goto(&body) {
                            b.hs.on_goto(pos, now);
                        }
                    }
                    blob::KIND_HELLO_COMBAT => println!("{}: combat on, pvp rule {:?}", b.cl.name, body.first()),
                    blob::KIND_DOWNED if body.len() == 1 => b.downed_enabled = body[0] != 0,
                    blob::KIND_DOWNED => {
                        if body.len() == 7 && u16::from_le_bytes([body[0], body[1]]) == id {
                            (b.hp, b.dead_until) = match body[2] {
                                1 => (1, u64::MAX), // Only the server ends a downed hold.
                                2 => (HURTABLE_HP, 0),
                                3 => (0, now + 6000),
                                _ => continue,
                            };
                            b.cl.set_node(id, NODE_HEALTH, health(b.hp, body[2] == 3));
                        }
                    }
                    blob::KIND_HURT if c.hurtable && !c.tour && !c.showcase => {
                        if let Some((from, dmg, _)) = blob::read_hurt(&body) {
                            if b.dead_until == 0 {
                                b.hp = (b.hp - dmg.min(i16::MAX as u16) as i16).max(0);
                                let dead = b.hp == 0 && !b.downed_enabled;
                                if dead {
                                    b.dead_until = now + 6000;
                                }
                                b.cl.set_node(id, NODE_HEALTH, health(b.hp, dead));
                                println!("{:7.1} {}: hurt {dmg} by player {from}: health {}{}", now as f32 / 1000.0, b.cl.name, b.hp, if dead { ", dead for 6 s" } else { "" });
                            }
                        }
                    }
                    k => println!("{}: blob kind {k}, {} bytes", b.cl.name, body.len()),
                }
            }
            if b.dead_until != 0 && now >= b.dead_until {
                b.dead_until = 0;
                b.hp = HURTABLE_HP;
                b.cl.set_node(id, NODE_HEALTH, health(b.hp, false));
                println!("{:7.1} {}: alive again, health {}", now as f32 / 1000.0, b.cl.name, b.hp);
            }
            while let Some((_, line)) = c.say.get(b.lines).filter(|(s, _)| now >= s * 1000) {
                b.cl.send_blob(blob::KIND_CHAT, line.as_bytes());
                b.lines += 1;
            }
            if c.showcase && now - b.last_show >= 250 {
                b.last_show = now;
                let k = (b.phase / std::f32::consts::TAU * c.count.max(1) as f32).round() as usize % 3;
                let t = now / 1000;
                // 0: health goes down to 20 and back up, then down for good for 4 s; 1: a pistol, aiming half the
                // time; 2: unhurt.
                let want: (i16, bool, u64, bool) = match k {
                    0 => {
                        let s = (t % 30) as i16;
                        if s >= 26 {
                            (0, true, 0, false)
                        } else {
                            (164 - (if s < 13 { s } else { 26 - s }) * 11, false, 0, false)
                        }
                    }
                    1 => (120, false, 0x362C_337E, t % 8 >= 4),
                    _ => (164, false, 0, false),
                };
                if want.0 != b.shown.0 || want.1 != b.shown.1 {
                    b.cl.set_node(id, NODE_HEALTH, health(want.0, want.1));
                }
                if want.2 != b.shown.2 || want.3 != b.shown.3 {
                    b.cl.set_node(id, NODE_WEAPON, weapon(want.2, want.3));
                }
                b.shown = want;
                // And a chat line now and then, the bots taking turns (one every 6 s).
                const LINES: [&str; 6] = [
                    "anyone up for a race at the port?",
                    "on my way, two minutes",
                    "¿alguien me lleva? estoy sin auto",
                    "careful, Mateo has a pistol",
                    "meet at the beach, near the pier",
                    "gg, that was close",
                ];
                let turn = (t / 6) as usize;
                if t % 6 == 3 && turn % c.count.max(1) == k % c.count.max(1) && b.said != turn {
                    b.said = turn;
                    b.cl.send_blob(blob::KIND_CHAT, LINES[turn % LINES.len()].as_bytes());
                }
            }
            if b.dead_until == u64::MAX {
                b.crew_seat = (0, 0);
                b.hs.dismount();
                b.cl.set_node(id, NODE_VEHICLE, vehicle(0, 0));
                if let Some(p) = b.cl.last_pose {
                    b.cl.send_move(id, down_pose(p), now);
                }
                flush(b, &c, now, &mut rng);
                continue;
            }
            let name_of = |cl: &Client, net: u16| {
                cl.remotes.get(&net).and_then(|r| r.nodes.get(&NODE_IDENTITY)).map(|n| String::from_utf8_lossy(&n.1).into_owned())
            };
            if let Some(rows) = &recording {
                let rs = *replay_start.get_or_insert(now);
                let len = rows.last().unwrap().0.max(1);
                // A loop, with a 1 s pause on the last pose.
                let at = (now - rs) % (len + 1000);
                let i = rows.partition_point(|(t, _)| *t <= at).saturating_sub(1);
                let mut q = rows[i].1;
                q.pos[0] += c.offset[0];
                q.pos[1] += c.offset[1];
                if q.flags & F_JUMP != 0 && last_flags & F_JUMP == 0 {
                    b.cl.event(id, EVENT_JUMP, vec![], now);
                }
                last_flags = q.flags;
                b.cl.send_move(id, q, now);
            } else if let Some(want) = &c.ghost {
                if ghost_net.is_none() {
                    ghost_net = b.cl.remotes.keys().copied().find(|&n| name_of(&b.cl, n).as_deref() == Some(want.as_str()));
                    if let Some(n) = ghost_net {
                        println!("ghost of {want} (net {n}), {:.1} s behind", c.delay);
                    }
                }
                let show = b.cl.server_now(now).map(|t| t.wrapping_sub((c.delay * 1000.0) as u32));
                let p = ghost_net.and_then(|n| b.cl.remotes.get(&n)).zip(show).and_then(|(r, t)| r.timeline.at(t));
                if let Some(mut q) = p {
                    q.pos[0] += c.offset[0];
                    q.pos[1] += c.offset[1];
                    b.cl.send_move(id, q, now);
                }
            } else if c.crowd {
                if center.is_none() {
                    let human = b.cl.remotes.iter().find(|(&n, r)| {
                        r.kind == ENTITY_PLAYER
                            && !r.timeline.is_empty()
                            && name_of(&b.cl, n).is_some_and(|s| c.human(&s))
                    });
                    if let Some((&n, r)) = human {
                        center = r.timeline.last_t().and_then(|t| r.timeline.at(t)).map(|p| p.pos);
                        println!("crowd round {} (net {n}) at {:?}", name_of(&b.cl, n).unwrap_or_default(), center);
                    }
                }
                if let Some(ctr) = center {
                    crowd_step(b, id, &c, ctr, now);
                }
            } else if c.chauffeur {
                chauffeur_step(b, id, &c, now);
            } else if c.heist.is_some() {
                b.hs.step(&mut b.cl, id, &|s: &str| c.human(s), now);
            } else if c.tour {
                if center.is_none() {
                    // 3 m east of the first player who is not a bot.
                    let human = b.cl.remotes.iter().find(|(&n, r)| {
                        !r.timeline.is_empty() && name_of(&b.cl, n).is_some_and(|s| c.human(&s))
                    });
                    if let Some((&n, r)) = human {
                        let p = r.timeline.at(r.timeline.last_t().unwrap()).unwrap();
                        println!("tour beside {} (net {n}) at {:.1} {:.1} {:.1}", name_of(&b.cl, n).unwrap(), p.pos[0], p.pos[1], p.pos[2]);
                        center = Some([p.pos[0] + 3.0, p.pos[1], p.pos[2]]);
                    }
                }
                if let Some(ctr) = center {
                    if let Some(goodbye) = tour_step(b, id, ctr, now) {
                        flush(b, &c, now, &mut rng);
                        let s = now as f32 / 1000.0;
                        if goodbye {
                            let _ = b.sock.send_to(&b.cl.bye(), c.server);
                            println!("{s:7.1} {}: leaves (goodbye), back in 6 s", b.cl.name);
                            b.tour.away_until = Some(now + 6000);
                        } else {
                            println!("{s:7.1} {}: drops (no goodbye: a lost connection), back in 25 s", b.cl.name);
                            b.tour.away_until = Some(now + 25_000);
                        }
                        continue;
                    }
                }
            } else if c.crew {
                // The leader: the first player who is not a bot.
                let leader = b.cl.remotes.iter().find(|(&n, r)| {
                    !r.timeline.is_empty() && name_of(&b.cl, n).is_some_and(|s| c.human(&s))
                });
                // Out of range (seek.rs): the leader's name, while it is in sight.
                let seen = leader.and_then(|(&ln, _)| name_of(&b.cl, ln));
                if let Some((&ln, r)) = leader {
                    let lp = r.timeline.at(r.timeline.last_t().unwrap()).unwrap();
                    let lveh = r.nodes.get(&NODE_VEHICLE).and_then(|n| read_vehicle(&n.1)).unwrap_or((0, -1));
                    let lweap = r.nodes.get(&NODE_WEAPON).and_then(|n| read_weapon(&n.1)).unwrap_or((0, false));
                    if b.crew_pos.is_none() {
                        println!("{}: crew of {} (net {ln})", b.cl.name, name_of(&b.cl, ln).unwrap_or_default());
                    }
                    let k = (b.phase / std::f32::consts::TAU * c.count.max(1) as f32).round() as usize;
                    // A weapon out while the leader has one out, lowered: the bots aim only at threats, which
                    // the game client picks. Unarmed otherwise.
                    b.cl.set_node(id, NODE_WEAPON, weapon(lweap.0, false));
                    let trail = &mut b.trail;
                    if lveh.0 != 0 {
                        trail.clear();
                        // In the leader's car: passenger seats 0, 1, 2 in turn, skipping the leader's own.
                        let seat = (0i8..3).filter(|&s| s != lveh.1).nth(k % 3).unwrap_or(0);
                        if b.crew_seat != (lveh.0, seat) {
                            println!("{}: into car {} seat {seat}", b.cl.name, lveh.0);
                            b.crew_seat = (lveh.0, seat);
                        }
                        b.cl.set_node(id, NODE_VEHICLE, vehicle(lveh.0, seat));
                        b.crew_pos = Some(lp.pos);
                        b.cl.send_move(id, Pose { pos: lp.pos, heading: lp.heading, vel: lp.vel, flags: F_VEHICLE, rot: [0.0; 2] }, now);
                    } else {
                        if b.crew_seat.0 != 0 {
                            println!("{}: out of car {}", b.cl.name, b.crew_seat.0);
                            b.crew_seat = (0, 0);
                            b.crew_pos = None;
                        }
                        b.cl.set_node(id, NODE_VEHICLE, vehicle(0, 0));
                        // On foot: on the leader's own path, 2 m, 3.5 m or 5 m back along it (bots take turns), so
                        // the height is the ground's where the leader walked (a spot beside it at the leader's
                        // height floated 2 m up on slopes, 21:19) and the way is one the leader could walk.
                        let lv = (lp.vel[0] * lp.vel[0] + lp.vel[1] * lp.vel[1]).sqrt();
                        reset_crew_anchor(trail, &mut b.crew_pos, lp.pos);
                        if trail.last().is_none_or(|q| ((q[0] - lp.pos[0]).powi(2) + (q[1] - lp.pos[1]).powi(2)).sqrt() > 0.3) {
                            trail.push(lp.pos);
                            if trail.len() > 400 {
                                trail.drain(..100);
                            }
                        }
                        let back = [2.0f32, 3.5, 5.0][k % 3];
                        // Until the path is that long, it stays where it is (first: beside the leader, 2 m east or
                        // west). Aiming at the leader's own spot put both bots on its head, 2 m up (21:22).
                        let start = b.crew_pos.unwrap_or_else(|| {
                            let side = if k % 2 == 0 { 2.0 } else { -2.0 };
                            [lp.pos[0] + side, lp.pos[1] + 0.5 * (k / 2) as f32, lp.pos[2]]
                        });
                        let mut want = start;
                        let mut prev = lp.pos;
                        let mut gone = 0.0f32;
                        for q in trail.iter().rev() {
                            let seg = ((q[0] - prev[0]).powi(2) + (q[1] - prev[1]).powi(2)).sqrt();
                            if gone + seg >= back && seg > 0.0 {
                                let f = (back - gone) / seg;
                                want = [prev[0] + (q[0] - prev[0]) * f, prev[1] + (q[1] - prev[1]) * f, prev[2] + (q[2] - prev[2]) * f];
                                break;
                            }
                            gone += seg;
                            prev = *q;
                        }
                        let (fx, fy) = (lp.pos[0] - want[0], lp.pos[1] - want[1]);
                        let dt = 1.0 / SEND_HZ as f32;
                        let cur = b.crew_pos.unwrap_or(want);
                        let (dx, dy) = (want[0] - cur[0], want[1] - cur[1]);
                        let d = (dx * dx + dy * dy).sqrt();
                        // The leader's speed plus more the further behind, up to a sprint; put there outright
                        // beyond 30 m (the leader got out of a car far from where the bot was).
                        let far = d > 30.0;
                        let speed = if far { d / dt } else { (lv + d * 0.8).min(7.5) };
                        let step = (speed * dt).min(d);
                        let p = if d > 0.05 { [cur[0] + dx / d * step, cur[1] + dy / d * step, want[2]] } else { want };
                        let vel = if far { [0.0; 3] } else { [(p[0] - cur[0]) / dt, (p[1] - cur[1]) / dt, 0.0] };
                        b.crew_pos = Some(p);
                        let heading = if vel[0].abs() + vel[1].abs() > 0.05 {
                            (-vel[0]).atan2(vel[1]).rem_euclid(std::f32::consts::TAU)
                        } else {
                            (-fx).atan2(fy).rem_euclid(std::f32::consts::TAU)
                        };
                        b.cl.send_move(id, Pose { pos: p, heading, vel, flags: gait(vel), rot: [0.0; 2] }, now);
                    }
                }
                b.seek.step(&mut b.cl, seen.as_deref(), true, now);
            } else {
                if center.is_none() {
                    // Beside the first player who is not a bot.
                    let human = b.cl.remotes.iter().find(|(&n, r)| {
                        !r.timeline.is_empty() && name_of(&b.cl, n).is_some_and(|s| c.human(&s))
                    });
                    if let Some((&n, r)) = human {
                        let p = r.timeline.at(r.timeline.last_t().unwrap()).unwrap();
                        println!("following {} (net {n}): circles around {:.1} {:.1} {:.1}", name_of(&b.cl, n).unwrap(), p.pos[0], p.pos[1], p.pos[2]);
                        center = Some([p.pos[0] + c.radius + 2.0, p.pos[1], p.pos[2]]);
                    }
                }
                if let Some(ctr) = center {
                    let ws = *walk_start.get_or_insert(now);
                    let t = (now - ws) as f32 / 1000.0;
                    let p = place(ctr, c.radius, c.speed, b.phase, t, c.wander);
                    let dt = 1.0 / SEND_HZ as f32;
                    let vel = b.prev.map_or([0.0; 3], |q| [(p[0] - q[0]) / dt, (p[1] - q[1]) / dt, 0.0]);
                    b.prev = Some(p);
                    // The game's heading: radians, 0 = north (+y), counter-clockwise (heading_of).
                    let heading = if vel[0].abs() + vel[1].abs() > 0.01 {
                        (-vel[0]).atan2(vel[1]).rem_euclid(std::f32::consts::TAU)
                    } else {
                        0.0
                    };
                    b.cl.send_move(id, Pose { pos: p, heading, vel, flags: gait(vel), rot: [0.0; 2] }, now);
                }
            }
            flush(b, &c, now, &mut rng);
        }
        std::thread::sleep(period);
    }
}
