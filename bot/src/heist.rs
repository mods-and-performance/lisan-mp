//! `--heist helper|robber|cop`: someone to rob with, chase, or be chased by, for trying robberies with one game.
//!
//! The bot only goes where the player has been (their trail), so it needs no map: no walls in the way.
//! robber: robs where the player started, 60 m of trail later (a threat, then $150 at a time), and runs along the
//! trail; when the player robs, it comes to help: it holds the people there while the player takes the cash.
//! helper: the same help, but it never robs by itself and stays close to the player all the time, the getaway too.
//! Its wanted level is made up: a star from what it does until it has run for a while.
//! holdup: stays with the player and does what they type, after its name ("rosa rob"):
//!   rob: draws a pistol and holds whoever is in front of the player for HOLDUP_MS: a robbery. After that they stay
//!        scared while the player is there.
//!   hit: goes to the nearest of the player's people (crowd=host) and hits them: they run, or hit back.
//!   steal: goes to the nearest of the player's cars (crowd=host), takes it, sits in it for a while and gets out. It does
//!          not drive it: it has no map.
//!   drive: takes the wheel of the player's car once they are out of it (ride.rs); stop; out. Unasked, it gets into their
//!          car beside them, and out with them.
//! With --center x,y,z it waits there (outside a store: /tp <its name>) until the player comes; /bring works anywhere.
//! cop: goes on duty when the player robs, and runs after them.

use vimp_proto::blob;
use vimp_proto::client::Client;
use vimp_proto::heist::*;
use vimp_proto::{
    appearance, read_appearance, read_vehicle, vehicle, Pose, ENTITY_PED, ENTITY_PLAYER, ENTITY_VEHICLE, F_VEHICLE, NODE_APPEARANCE, NODE_IDENTITY, NODE_MOOD,
    NODE_VEHICLE, NODE_WEAPON,
};

use crate::ride::{Now, Ride, WHEEL};
use crate::{gait, heading_of, shot, weapon, PISTOL, SEND_HZ};

const POINT_M: f32 = 0.5;
const KEEP: usize = 4000;
/// Slower than a player's sprint: someone who runs after the bot catches it.
const RUN: f32 = 4.5;
/// What it takes from a register, each TAKE_MS, so many times.
const EACH: u32 = 150;
const TAKE_MS: u64 = 4_000;
const TAKES: u32 = 5;
/// It loses its star after running this long.
const HUNTED_MS: u64 = 15_000;

/// The helper catches up this fast when it is far behind (the player drives).
const CATCH_UP: f32 = 30.0;

const HOLDUP_MS: u64 = 15_000;
/// Who was held stays scared until the player is this far from there, or this long.
const SCARED_M: f32 = 25.0;
const SCARED_MS: u64 = 180_000;
/// holdup: the player this far from the store's spot has left it, and we go with them.
const LEFT_M: f32 = 8.0;
/// The nearest person is looked for this near; from this near it hits them, so often, so many times.
const HIT_FIND_M: f32 = 30.0;
const HIT_M: f32 = 1.1;
const HIT_EACH_MS: u64 = 1_200;
const HITS: u32 = 3;

/// Someone it goes to hit, off the trail: who, where it is itself, how often it has hit them, when next, until when.
struct Hitting {
    net: u16,
    pos: [f32; 3],
    hits: u32,
    next: u64,
    until: u64,
    /// Done: on its way back to the trail.
    back: bool,
    mood: u8,
}

/// steal: the car is asked to stand still from this near, taken from this near after STEAL_OPEN_MS at its door.
const STEAL_FIND_M: f32 = 45.0;
const STEAL_HOLD_M: f32 = 12.0;
const STEAL_M: f32 = 2.4;
const STEAL_OPEN_MS: u64 = 1_200;
const STEAL_SIT_MS: u64 = 15_000;
/// Our number for the car we took; NODE_PAINT (client/look.h) goes with it.
const STOLEN: u16 = 700;
const NODE_PAINT: u8 = 8;

/// A car it goes to take, off the trail.
struct Stealing {
    net: u16,
    pos: [f32; 3],
    until: u64,
    said: u64,
    /// At its door since.
    door: Option<u64>,
    /// Its model and height, its paint.
    model: (u64, u64),
    paint: Option<Vec<u8>>,
    /// Taken then, and how it stands.
    took: Option<(u64, Pose)>,
    out: bool,
}

#[derive(Default)]
pub struct Heister {
    cop: bool,
    helper: bool,
    holdup: bool,
    /// holdup: who we hold or held, since when and when that was last said; what the player asked for.
    held: Option<(Held, u64, u64)>,
    asked: Option<String>,
    hitting: Option<Hitting>,
    stealing: Option<Stealing>,
    /// The car we took and left there: its pose goes on.
    left_car: Option<Pose>,
    ride: Ride,
    /// What we last said of our seat.
    sat: Option<(u16, i8)>,
    escape_until: u64,
    ride_node: Vec<u8>,
    tokens: u16,
    /// holdup: where it waits for the player; None once they came.
    post: Option<[f32; 3]>,
    hello: bool,
    /// The player out of range: /tp to them (seek.rs).
    seek: crate::seek::Seek,
    told: bool,
    trail: Vec<[f32; 3]>,
    /// Where along the trail the bot is: a point's number and a part.
    at: f32,
    back: bool,
    view: View,
    offered_at: Option<u64>,
    quiet_since: Option<u64>,
    /// No robbery of our own before this.
    next: u64,
    /// The robbery is our own idea, not the player's.
    mine: bool,
    /// We have left the store.
    out: bool,
    takes: u32,
    deed_at: u64,
    star: bool,
    ran_at: u64,
}

fn gap(a: [f32; 3], b: [f32; 3]) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2)).sqrt()
}

// NODE_VEHICLE keeps its three-byte prefix. Only a fleeing driver appends
// flags (1 fleeing, 2 hunted) and, when available, the staged drop-off as three little-endian floats.
fn ride_node(seat: Option<(u16, i8)>, view: &View, recent: bool, star: bool) -> Vec<u8> {
    let (net, at) = seat.unwrap_or((0, 0));
    let mut data = vehicle(net, at);
    let active = view.role == ROLE_ROBBER && (matches!(view.phase, PHASE_ROBBING | PHASE_GETAWAY) || view.flags & VF_HEAT != 0);
    let hunted = star || (active && view.flags & VF_HEAT != 0);
    if at == WHEEL && (recent || active || hunted) {
        data.push(if hunted { 3 } else { 1 });
        if active && view.phase == PHASE_GETAWAY && view.flags & VF_DROP != 0 {
            data.extend(view.at.into_iter().flat_map(f32::to_le_bytes));
        }
    }
    data
}

#[test]
fn getaway_seat_updates() {
    let wheel = Some((6, WHEEL));
    let mut v = View::default();
    assert_eq!(ride_node(wheel, &v, false, false), vehicle(6, WHEEL));
    assert_eq!(ride_node(wheel, &v, true, false), [6, 0, 255, 1]);
    assert_eq!(ride_node(wheel, &v, false, true)[3], 3);
    v.role = ROLE_ROBBER;
    v.phase = PHASE_ROBBING;
    assert_eq!(ride_node(wheel, &v, false, false).len(), 4);
    v.phase = PHASE_GETAWAY;
    v.flags = VF_DROP | VF_PLACE;
    v.at = [10., 20., 30.];
    let data = ride_node(wheel, &v, false, false);
    assert_eq!(read_vehicle(&data), wheel);
    assert_eq!(&data[4..], v.at.into_iter().flat_map(f32::to_le_bytes).collect::<Vec<_>>());
    assert_eq!(ride_node(Some((6, 0)), &v, true, false), vehicle(6, 0));
}

impl Heister {
    /// `what`: "helper", "robber", "cop" or "holdup" (a helper that also holds people up by itself).
    pub fn new(what: &str, center: Option<[f32; 3]>) -> Heister {
        let post = center.filter(|_| what == "holdup");
        Heister { post, trail: post.into_iter().collect(), cop: what == "cop", helper: what == "helper" || what == "holdup", holdup: what == "holdup", ..Default::default() }
    }

    /// A chat line: "rosa rob" is for us.
    pub fn on_chat(&mut self, name: &str, line: &str) {
        let mut words = line.trim_start_matches('/').split([' ', ',']).filter(|w| !w.is_empty());
        if self.holdup && words.next().is_some_and(|w| w.eq_ignore_ascii_case(name)) {
            self.asked = Some(words.next().unwrap_or("").to_lowercase());
        }
    }

    /// Brought to a player (/bring).
    pub fn on_goto(&mut self, pos: [f32; 3], now: u64) {
        println!("{:7.1} brought to {:.1} {:.1} {:.1}", now as f32 / 1000.0, pos[0], pos[1], pos[2]);
        self.trail = vec![pos];
        self.at = 0.0;
        self.post = None;
        self.hitting = None;
        self.stealing = None;
        self.ride.out();
    }

    pub fn dismount(&mut self) {
        self.ride.out();
        self.sat = None;
    }

    fn say(&self, cl: &mut Client, line: &str) {
        cl.send_blob(blob::KIND_CHAT, line.as_bytes());
    }

    /// holdup: the player's word, done or answered.
    fn obey(&mut self, cl: &mut Client, player: Option<Pose>, now: u64) {
        let Some(word) = self.asked.take() else { return };
        let s = now as f32 / 1000.0;
        println!("{s:7.1} holdup: asked to \"{word}\"");
        let me = self.here();
        match word.as_str() {
            "drive" if self.ride.seat.is_some_and(|s| s.1 == WHEEL) => return self.say(cl, "Get in beside me. Set a marker on the map, or I just drive around."),
            "drive" if self.ride.last.is_none() || self.post.is_some() => return self.say(cl, "Get a car first, with me near you. /bring gets me to you."),
            "drive" => {
                self.ride.drive = true;
                return self.say(cl, if player.is_some_and(|p| p.flags & F_VEHICLE != 0) { "Stop and get out, I take the wheel." } else { "I take the wheel. Get in beside me." });
            }
            "stop" => return self.say(cl, if self.ride.seat.is_some_and(|s| s.1 == WHEEL) { "Stopping." } else { "I am not driving." }),
            "out" => return self.ride.out(),
            _ => {}
        }
        let Some(p) = player.filter(|p| self.post.is_none() && gap(me, p.pos) < 25.0) else {
            return self.say(cl, "I am not with you. Type: /bring");
        };
        if p.flags & F_VEHICLE != 0 {
            return self.say(cl, "Get out of the car first.");
        }
        match word.as_str() {
            "rob" if self.view.role == ROLE_ROBBER && self.held.is_some() => self.say(cl, "This is a robbery already."),
            "rob" => {
                self.tokens += 1;
                let at = [p.pos[0] - 2.5 * p.heading.sin(), p.pos[1] + 2.5 * p.heading.cos(), p.pos[2]];
                let h = Held { state: HELD_HELD, token: self.tokens, model: 0, at };
                println!("{s:7.1} holdup: holds whoever is near {:.1} {:.1} {:.1} (person {})", at[0], at[1], at[2], h.token);
                cl.send_blob(blob::KIND_HEIST, &hold(&h));
                cl.send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 1]);
                cl.send_blob(blob::KIND_HEIST, &[ACT_THREATEN]);
                self.say(cl, "This is a robbery! Hold D-pad right to help, then take the cash.");
                self.held = Some((h, now, now));
                self.escape_until = now + 120_000;
            }
            "hit" => {
                let near = cl.remotes.iter().filter(|(_, r)| r.kind == ENTITY_PED).filter_map(|(&n, r)| {
                    let q = r.timeline.last_t().and_then(|t| r.timeline.at(t))?;
                    let calm = r.nodes.get(&NODE_MOOD).is_none_or(|m| m.1.first() == Some(&HELD_FREE));
                    (calm && q.flags & F_VEHICLE == 0 && (q.pos[2] - me[2]).abs() < 2.0 && gap(q.pos, me) < HIT_FIND_M).then_some((n, gap(q.pos, me)))
                });
                match near.min_by(|a, b| a.1.total_cmp(&b.1)) {
                    Some((net, d)) => {
                        println!("{s:7.1} holdup: goes to hit person {net}, {d:.1} m off");
                        self.say(cl, "Watch this.");
                        self.hitting = Some(Hitting { net, pos: me, hits: 0, next: now, until: now + 20_000, back: false, mood: HELD_FREE });
                    }
                    None => self.say(cl, "Nobody here to hit. Go where people walk by."),
                }
            }
            "steal" => {
                let near = cl.remotes.iter().filter(|(_, r)| r.kind == ENTITY_VEHICLE).filter_map(|(&n, r)| {
                    let q = r.timeline.last_t().and_then(|t| r.timeline.at(t))?;
                    let model = r.nodes.get(&NODE_APPEARANCE).and_then(|m| read_appearance(&m.1))?;
                    let slow = q.vel[0].hypot(q.vel[1]) < 6.0;
                    // The low byte 1: the crowd's, not the player's own.
                    (model.1 & 0xFF == 1 && slow && (q.pos[2] - me[2]).abs() < 2.5 && gap(q.pos, me) < STEAL_FIND_M).then_some((n, gap(q.pos, me), model))
                });
                match near.min_by(|a, b| a.1.total_cmp(&b.1)) {
                    Some((net, d, model)) => {
                        println!("{s:7.1} holdup: goes to take car {net}, {d:.1} m off");
                        self.say(cl, "I want that car.");
                        let paint = cl.remotes.get(&net).and_then(|r| r.nodes.get(&NODE_PAINT)).map(|n| n.1.clone());
                        self.stealing = Some(Stealing { net, pos: me, until: now + 25_000, said: 0, door: None, model, paint, took: None, out: false });
                    }
                    None => self.say(cl, "No car near here that I can take. Wait for one to stop."),
                }
            }
            _ => self.say(cl, "I know: rosa rob (inside a store), rosa hit and rosa steal (on the street), rosa drive and rosa stop (your car). /bring gets me to you."),
        }
    }

    /// holdup: in and out of the player's car (ride.rs). The pose of the car we are in.
    fn ride_step(&mut self, cl: &mut Client, id: u16, player: Option<Pose>, theirs: Option<(u16, i8)>, now: u64) -> Option<Pose> {
        self.ride.player(theirs, now);
        let pose = |cl: &Client, net: u16| cl.remotes.get(&net).and_then(|r| r.timeline.last_t().and_then(|t| r.timeline.at(t)));
        if self.post.is_none() && !self.trail.is_empty() {
            let net = self.ride.car();
            let car = net.and_then(|n| pose(cl, n));
            let taken = |s: i8| {
                cl.remotes.values().any(|r| {
                    matches!(r.kind, ENTITY_PLAYER | ENTITY_PED) && r.nodes.get(&NODE_VEHICLE).and_then(|x| read_vehicle(&x.1)) == net.map(|n| (n, s))
                })
            };
            let here = self.here();
            let far = |p: Option<[f32; 3]>| p.zip(car).map_or(f32::MAX, |(p, c)| gap(p, c.pos));
            let busy = self.hitting.is_some() || self.stealing.is_some() || self.held.as_ref().is_some_and(|h| h.0.state == HELD_HELD);
            let n = Now {
                ms: now,
                theirs,
                free: (0..3).find(|&s| !taken(s)),
                there: car.is_some(),
                ours_m: far(Some(here)),
                theirs_m: far(player.map(|p| p.pos)),
                busy,
            };
            self.ride.step(&n);
        }
        let seat = self.ride.seat;
        let node = ride_node(seat, &self.view, now < self.escape_until, self.star);
        if seat != self.sat || (seat.is_some() && node != self.ride_node) {
            cl.set_node(id, NODE_VEHICLE, node.clone());
            self.ride_node = node;
        }
        if seat != self.sat {
            let s = now as f32 / 1000.0;
            match seat {
                Some((net, WHEEL)) => println!("{s:7.1} ride: at the wheel of car {net}"),
                Some((net, at)) => println!("{s:7.1} ride: into car {net}, seat {at}"),
                None => println!("{s:7.1} ride: out of the car"),
            }
            if let (None, Some((net, at))) = (seat, self.sat) {
                // Beside our door: the way there was by car.
                if let Some(c) = pose(cl, net).filter(|c| gap(c.pos, self.here()) < 60.0) {
                    let side = if at == WHEEL { -1.8 } else { 1.8 };
                    self.trail = vec![[c.pos[0] + side * c.heading.cos(), c.pos[1] + side * c.heading.sin(), c.pos[2]]];
                    self.at = 0.0;
                }
            }
            self.sat = seat;
        }
        let car = pose(cl, seat?.0)?;
        self.trail = vec![car.pos];
        self.at = 0.0;
        Some(car)
    }

    /// One step of taking a car: where it is now, and whether it sits in it. None: not on it.
    fn steal_step(&mut self, cl: &mut Client, id: u16, now: u64) -> Option<([f32; 3], bool)> {
        let home = self.here();
        let h = self.stealing.as_mut()?;
        let s = now as f32 / 1000.0;
        let m = (RUN + 1.5) / SEND_HZ as f32;
        let walk = |from: [f32; 3], to: [f32; 3], stop: f32| {
            let d = gap(from, to);
            let f = if d > stop { (m / d).min(1.0) } else { 0.0 };
            [from[0] + (to[0] - from[0]) * f, from[1] + (to[1] - from[1]) * f, from[2] + (to[2] - from[2]) * f.max(0.1)]
        };
        if let Some((at, car)) = h.took {
            if h.out {
                h.pos = walk(h.pos, home, 0.2);
                let pos = h.pos;
                if gap(pos, home) <= 0.3 || gap(pos, home) > 60.0 {
                    self.stealing = None;
                }
                return Some((pos, false));
            }
            if let Some(&net) = cl.mine.get(&STOLEN) {
                cl.set_node(net, NODE_APPEARANCE, appearance(h.model.0, h.model.1 & !0xFF));
                if let Some(p) = h.paint.take() {
                    cl.set_node(net, NODE_PAINT, p);
                }
                cl.set_node(id, NODE_VEHICLE, vehicle(net, -1));
            }
            if now - at > STEAL_SIT_MS {
                println!("{s:7.1} holdup: gets out of the car it took");
                cl.set_node(id, NODE_VEHICLE, vehicle(0, 0));
                h.out = true;
                h.pos = [car.pos[0] - 1.8 * car.heading.cos(), car.pos[1] - 1.8 * car.heading.sin(), car.pos[2]];
                return Some((h.pos, false));
            }
            return Some((car.pos, true));
        }
        let there = cl.remotes.get(&h.net).and_then(|r| r.timeline.last_t().and_then(|t| r.timeline.at(t)));
        let Some(car) = there.filter(|_| now < h.until) else {
            println!("{s:7.1} holdup: the car got away");
            cl.send_blob(blob::KIND_CHAT, b"It got away.");
            self.stealing = None;
            return None;
        };
        h.pos = walk(h.pos, car.pos, STEAL_M * 0.8);
        let pos = h.pos;
        let d = gap(pos, car.pos);
        if d < STEAL_HOLD_M && now - h.said >= 1000 {
            h.said = now;
            cl.send_blob(blob::KIND_HEIST, &vimp_proto::heist::car(h.net, CAR_REACH));
        }
        if d < STEAL_M && now - *h.door.get_or_insert(now) >= STEAL_OPEN_MS {
            println!("{s:7.1} holdup: takes car {}", h.net);
            cl.send_blob(blob::KIND_HEIST, &vimp_proto::heist::car(h.net, CAR_TAKEN));
            cl.send_blob(blob::KIND_CHAT, b"Mine now.");
            cl.release(STOLEN);
            cl.claim(STOLEN, ENTITY_VEHICLE);
            let still = Pose { vel: [0.0; 3], flags: F_VEHICLE | 1, ..car };
            h.took = Some((now, still));
            self.left_car = Some(still);
        }
        Some((pos, false))
    }

    /// One step of going to hit someone: where it is now. None: not on it.
    fn hit_step(&mut self, cl: &mut Client, now: u64) -> Option<[f32; 3]> {
        let home = self.here();
        let h = self.hitting.as_mut()?;
        let s = now as f32 / 1000.0;
        let m = (RUN + 1.0) / SEND_HZ as f32;
        let walk = |from: [f32; 3], to: [f32; 3], stop: f32| {
            let d = gap(from, to);
            let f = if d > stop { (m / d).min(1.0) } else { 0.0 };
            [from[0] + (to[0] - from[0]) * f, from[1] + (to[1] - from[1]) * f, from[2] + (to[2] - from[2]) * f.max(0.1)]
        };
        let there = cl.remotes.get(&h.net).and_then(|r| r.timeline.last_t().and_then(|t| r.timeline.at(t)).map(|p| p.pos));
        let mood = cl.remotes.get(&h.net).and_then(|r| r.nodes.get(&NODE_MOOD)).and_then(|m| m.1.first().copied()).unwrap_or(HELD_FREE);
        if mood != h.mood {
            h.mood = mood;
            let (what, line) = match mood {
                HELD_FIGHTS => ("fights back", "They hit back!"),
                HELD_FLEES => ("runs", "They run away from me."),
                HELD_DEAD => ("is down", "They are down."),
                _ => ("calmed down or gave up", ""),
            };
            println!("{s:7.1} holdup: person {} {what}", h.net);
            if !line.is_empty() {
                cl.send_blob(blob::KIND_CHAT, line.as_bytes());
            }
        }
        if !h.back && (there.is_none() || now > h.until || h.hits >= HITS || matches!(mood, HELD_FLEES | HELD_DEAD)) && now >= h.next {
            h.back = true;
        }
        if h.back {
            h.pos = walk(h.pos, home, 0.2);
            if gap(h.pos, home) <= 0.3 || gap(h.pos, home) > 60.0 {
                self.hitting = None;
                return Some(home);
            }
            return Some(h.pos);
        }
        if let Some(to) = there {
            h.pos = walk(h.pos, to, HIT_M * 0.8);
            if gap(h.pos, to) < HIT_M && now >= h.next {
                h.hits += 1;
                // Time to see what they do before it goes.
                h.next = now + HIT_EACH_MS;
                println!("{s:7.1} holdup: hits person {} ({})", h.net, h.hits);
                cl.send_blob(blob::KIND_HEIST, &hurt(&Hurt { net: h.net, how: HURT_BLOW, damage: 10 }));
            }
        }
        Some(h.pos)
    }

    pub fn on_blob(&mut self, name: &str, body: &[u8], now: u64) {
        let s = now as f32 / 1000.0;
        if let Some((_, strong, rest)) = read_note(body) {
            println!("{s:7.1} {name}: note: {strong} {rest}");
        } else if let Some(v) = read_view(body) {
            if (v.role, v.phase) != (self.view.role, self.view.phase) {
                let role = ["civilian", "robber", "police"][v.role.min(2) as usize];
                let phase = ["nothing on", "robbing", "getaway"][v.phase.min(2) as usize];
                println!("{s:7.1} {name}: now {role}, {phase} (${} taken, it carries ${}, ${} of its own)", v.take, v.carry, v.cash);
            }
            self.view = v;
        } else if let Some((by, h)) = read_held(body) {
            let what = ["let go", "at gunpoint", "dead", "scared", "running", "fighting back"][h.state as usize];
            println!("{s:7.1} {name}: player {by}'s person {} (0x{:X}) at {:.1} {:.1} {:.1}: {what}", h.token, h.model, h.at[0], h.at[1], h.at[2]);
        }
    }

    /// holdup, one step: the person held now, to aim at.
    fn hold_up(&mut self, cl: &mut Client, player: Option<Pose>, now: u64) -> Option<[f32; 3]> {
        let s = now as f32 / 1000.0;
        let (mut h, since, said) = self.held?;
        let mut tell = now - said >= 2000;
        if h.state == HELD_HELD && now - since >= HOLDUP_MS {
            h.state = HELD_COWERS;
            tell = true;
            println!("{s:7.1} holdup: the gun goes down, person {} stays scared", h.token);
            self.say(cl, "I put the gun down. They stay scared.");
        }
        let gone = player.is_none_or(|p| gap(p.pos, h.at) > SCARED_M);
        if h.state == HELD_COWERS && (gone || now - since > SCARED_MS) {
            h.state = HELD_FREE;
            println!("{s:7.1} holdup: done with person {}", h.token);
            cl.send_blob(blob::KIND_HEIST, &hold(&h));
            self.held = None;
            return None;
        }
        if tell {
            cl.send_blob(blob::KIND_HEIST, &hold(&h));
        }
        self.held = Some((h, since, if tell { now } else { said }));
        (h.state == HELD_HELD).then_some(h.at)
    }

    fn here(&self) -> [f32; 3] {
        let i = (self.at as usize).min(self.trail.len() - 1);
        let j = (i + 1).min(self.trail.len() - 1);
        let f = self.at - i as f32;
        let (a, b) = (self.trail[i], self.trail[j]);
        [a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f]
    }

    /// The trail's point nearest `p`.
    fn nearest(&self, p: [f32; 3]) -> f32 {
        let best = self.trail.iter().enumerate().min_by(|a, b| gap(*a.1, p).total_cmp(&gap(*b.1, p)));
        best.map_or(0.0, |(i, _)| i as f32)
    }

    /// Along the trail towards `want` (a point's number), at most `m` metres.
    fn go(&mut self, want: f32, mut m: f32) {
        while m > 0.0 && self.at != want {
            let up = want > self.at;
            let to = if up { (self.at.floor() + 1.0).min(want) } else { (self.at.ceil() - 1.0).max(want) };
            let i = if up { self.at.floor() } else { to.floor() } as usize;
            let seg = gap(self.trail[i], self.trail[(i + 1).min(self.trail.len() - 1)]).max(0.01);
            let part = (to - self.at).abs();
            if seg * part <= m {
                m -= seg * part;
                self.at = to;
            } else {
                self.at += if up { m / seg } else { -m / seg };
                m = 0.0;
            }
        }
    }

    fn follow(&mut self, p: [f32; 3]) {
        match self.trail.last() {
            Some(&q) if super::displaced(p, q, 40.0) || super::displaced(p, self.here(), 150.0) => {
                // The player was moved (a respawn, /tp): the old way leads nowhere.
                self.trail = vec![p];
                self.at = 0.0;
                self.told &= self.holdup;
            }
            Some(&q) if gap(p, q) < POINT_M => {}
            _ => self.trail.push(p),
        }
        if self.trail.len() > KEEP {
            self.trail.drain(..KEEP / 4);
            self.at = (self.at - (KEEP / 4) as f32).max(0.0);
        }
    }

    pub fn step(&mut self, cl: &mut Client, id: u16, human: &dyn Fn(&str) -> bool, now: u64) {
        if !self.hello {
            self.hello = true;
            cl.send_blob(blob::KIND_HEIST, &[ACT_HELLO]);
            cl.send_blob(blob::KIND_HELLO_CHAT, &[]);
            cl.send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 1]);
        }
        let found = cl.remotes.values().find_map(|r| {
            let name = String::from_utf8_lossy(&r.nodes.get(&NODE_IDENTITY)?.1).into_owned();
            let human = r.kind == ENTITY_PLAYER && human(&name);
            let pose = human.then(|| r.timeline.last_t().and_then(|t| r.timeline.at(t))).flatten()?;
            Some((pose, r.nodes.get(&NODE_VEHICLE).and_then(|x| read_vehicle(&x.1)).filter(|v| v.0 != 0), name))
        });
        // The player out of range (its game loaded far from its first pose, a respawn): asked for, unless we wait at
        // our post, are in a robbery, or (the robber) have a place of our own to rob.
        let want = self.post.is_none()
            && self.view.phase == PHASE_NONE
            && (self.helper || self.cop || (self.trail.len() as f32) * POINT_M < 60.0);
        self.seek.step(cl, found.as_ref().map(|f| f.2.as_str()), want, now);
        let found = found.map(|f| (f.0, f.1));
        let player = found.map(|f| f.0);
        if let (Some(post), Some(p)) = (self.post, player) {
            if gap(post, p.pos) < 15.0 {
                println!("{:7.1} holdup: the player is here", now as f32 / 1000.0);
                self.post = None;
            }
        }
        let car = if self.holdup { self.ride_step(cl, id, player, found.and_then(|f| f.1), now) } else { None };
        if let Some(p) = player.filter(|_| self.post.is_none() && car.is_none()) {
            self.follow(p.pos);
        }
        if self.trail.is_empty() {
            return;
        }
        if !self.told && self.post.is_none() {
            self.told = true;
            let line = if self.holdup {
                "In a store, face the clerk and type: rosa rob. On the street: rosa hit, rosa steal. To get me to you: /bring"
            } else if self.helper {
                "I am with you. Rob a store: I hold the people there, you take the cash."
            } else if self.cop {
                "I am police today. Rob a store and I come after you."
            } else {
                "Walk 60 m away from here. Then I rob the place where you started: help me, or catch me."
            };
            cl.send_blob(blob::KIND_CHAT, line.as_bytes());
        }
        let end = (self.trail.len() - 1) as f32;
        let (was, v) = (self.here(), self.view.clone());
        let offer = v.flags & VF_OFFER != 0;
        if !offer {
            self.offered_at = None;
        } else if now - *self.offered_at.get_or_insert(now) > 4000 {
            self.offered_at = Some(now); // asked again in 4 s if the server did not take it
            cl.send_blob(blob::KIND_HEIST, &[if self.cop { ACT_COP } else { ACT_HELP }]);
        }
        let dt = 1.0 / SEND_HZ as f32;
        if v.role != ROLE_ROBBER && (self.out || self.star) {
            // Over, one way or another: as at the start.
            (self.out, self.star, self.mine, self.takes) = (false, false, false, 0);
            cl.send_blob(blob::KIND_HEIST, &[ACT_WANTED, 0]);
            cl.send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 1]);
        }
        // Behind the player, up to 2 m, at a run or faster when far off.
        let away = player.map_or(0.0, |q| gap(was, q.pos));
        if self.holdup && away > 25.0 && self.post.is_none() && player.is_some_and(|q| q.flags & F_VEHICLE == 0) {
            self.at = (end - 4.0).max(0.0); // put there, not gliding after a car at 100 km/h
        }
        let chase = if self.holdup { RUN + 1.0 } else { CATCH_UP };
        let follow = if away > 2.0 { if away > 25.0 { chase } else { RUN + 1.0 } } else { 0.0 };
        match (v.role, v.phase) {
            _ if v.flags & VF_CUFFED != 0 => self.next = now + 130_000,
            (ROLE_COP, p) => {
                if p != PHASE_NONE {
                    self.quiet_since = None;
                    // Up to the player's back, and no further.
                    if player.is_some_and(|q| gap(was, q.pos) > 1.2) {
                        self.go(end, if player.is_some_and(|q| gap(was, q.pos) > 40.0) { 8.0 } else { RUN + 1.0 } * dt);
                    }
                } else if now - *self.quiet_since.get_or_insert(now) > 8000 {
                    cl.send_blob(blob::KIND_HEIST, &[ACT_QUIT]);
                    self.quiet_since = None;
                }
            }
            (ROLE_ROBBER, PHASE_ROBBING) if !self.out => {
                let store = self.nearest(v.at);
                self.go(store, follow.max(RUN) * dt);
                self.back = false;
                let there = gap(self.here(), v.at) < 6.0;
                if there && now >= self.deed_at + TAKE_MS {
                    self.deed_at = now;
                    if self.mine && self.takes < TAKES {
                        self.takes += 1;
                        cl.send_blob(blob::KIND_HEIST, &take(EACH, &[]));
                    } else {
                        cl.send_blob(blob::KIND_HEIST, &[ACT_THREATEN]);
                    }
                    if !self.star {
                        self.star = true;
                        cl.send_blob(blob::KIND_HEIST, &[ACT_WANTED, 1]);
                    }
                }
                // Out when the registers are empty; as a helper, when the player has left.
                let left = player.is_some_and(|q| gap(q.pos, v.at) > if self.holdup { LEFT_M } else { 20.0 });
                if self.holdup {
                    // Not with the gun still up. No part of it for us then: in it we could not be brought along, and
                    // the robbery would never end.
                    let gun_up = self.held.as_ref().is_some_and(|(h, ..)| h.state == HELD_HELD);
                    if left && !gun_up && now >= self.ran_at + 1000 {
                        self.ran_at = now;
                        println!("{:7.1} holdup: the player leaves, so do we", now as f32 / 1000.0);
                        cl.send_blob(blob::KIND_HEIST, &[ACT_QUIT]);
                    }
                } else if if self.mine { self.takes >= TAKES } else { there && left } {
                    self.out = true;
                    self.ran_at = now;
                    cl.send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 0]);
                }
            }
            (ROLE_ROBBER, _) => {
                if !self.out {
                    self.out = true;
                    self.ran_at = now;
                    cl.send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 0]);
                }
                if self.star && now > self.ran_at + HUNTED_MS {
                    self.star = false;
                    cl.send_blob(blob::KIND_HEIST, &[ACT_WANTED, 0]);
                }
                if self.helper {
                    self.go(end, follow * dt);
                } else {
                    // Away along the trail; at its end (the player), the other way.
                    if self.at >= end || player.is_some_and(|q| !self.back && gap(was, q.pos) < 6.0) {
                        self.back = true;
                    } else if self.at <= 0.0 {
                        self.back = false;
                    }
                    let to = if self.back { 0.0 } else { end };
                    self.go(to, RUN * dt);
                    self.next = now + 130_000;
                }
            }
            _ if self.helper => self.go(end, follow * dt),
            _ if !self.cop && !offer && now >= self.next && self.trail.len() as f32 * POINT_M >= 60.0 => {
                // Back to where the player started, then rob it.
                if self.at > 0.0 {
                    self.go(0.0, RUN * dt);
                } else {
                    self.next = now + 5000;
                    self.mine = true;
                    cl.send_blob(blob::KIND_HEIST, &[ACT_THREATEN]);
                }
            }
            _ => {}
        }
        if self.holdup {
            self.obey(cl, player, now);
        }
        if let Some(car) = car {
            self.hold_up(cl, player, now);
            cl.set_node(id, NODE_WEAPON, weapon(0, false));
            return cl.send_move(id, Pose { flags: F_VEHICLE, ..car }, now);
        }
        let was = self.hitting.as_ref().map_or(was, |h| h.pos);
        let was = self.stealing.as_ref().map_or(was, |h| h.pos);
        let stolen = self.steal_step(cl, id, now);
        let in_car = stolen.is_some_and(|x| x.1);
        if let (Some(&net), Some(car)) = (cl.mine.get(&STOLEN), self.left_car) {
            cl.send_move(net, car, now);
        }
        let p = match stolen {
            Some((p, _)) => p,
            None => self.hit_step(cl, now).unwrap_or_else(|| self.here()),
        };
        let vel = if gap(p, was) > 12.0 * dt { [0.0; 3] }
            else { [(p[0] - was[0]) / dt, (p[1] - was[1]) / dt, 0.0] };
        let look = player.map_or([0.0, 1.0], |q| [q.pos[0] - p[0], q.pos[1] - p[1]]);
        let aim = if self.holdup { self.hold_up(cl, player, now) } else { None };
        if self.holdup {
            let mut w = weapon(if aim.is_some() { PISTOL } else { 0 }, aim.is_some());
            if let Some(a) = aim {
                // Said again as a player's game does (a hand's sway makes each a change).
                w.extend(shot([a[0] + if (now / 200) % 2 == 0 { 0.0 } else { 0.02 }, a[1], a[2] + 0.4]));
            }
            cl.set_node(id, NODE_WEAPON, w);
        }
        let look = aim.map_or(look, |a| [a[0] - p[0], a[1] - p[1]]);
        let moving = vel[0].abs() + vel[1].abs() > 0.05;
        let look = self.hitting.as_ref().and_then(|h| cl.remotes.get(&h.net)).and_then(|r| r.timeline.last_t().and_then(|t| r.timeline.at(t))).map_or(look, |q| [q.pos[0] - p[0], q.pos[1] - p[1]]);
        let heading = if moving { heading_of(vel[0], vel[1]) } else { heading_of(look[0], look[1]) };
        cl.send_move(id, Pose { pos: p, heading, vel, flags: if in_car { F_VEHICLE } else { gait(vel) }, rot: [0.0; 2] }, now);
    }
}

#[test]
fn reanchor_after_loading_and_when_left_behind() {
    let mut h = Heister::new("holdup", None);
    h.follow([0.; 3]);
    h.follow([600., 0., 5.]);
    assert_eq!(h.here(), [600., 0., 5.]);
    for i in 1..=151 { h.follow([600., i as f32, 5.]); }
    assert_eq!(h.here(), [600., 151., 5.]);
}
