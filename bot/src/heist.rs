//! `--heist helper|robber|cop`: someone to rob with, chase, or be chased by, for trying robberies with one game.
//!
//! The bot only goes where the player has been (their trail), so it needs no map: no walls in the way.
//! robber: robs where the player started, 60 m of trail later (a threat, then $150 at a time), and runs along the
//! trail; when the player robs, it comes to help: it holds the people there while the player takes the cash.
//! helper: the same help, but it never robs by itself and stays close to the player all the time, the getaway too.
//! Its wanted level is made up: a star from what it does until it has run for a while.
//! holdup: stays with the player; where they stand still for HOLDUP_WAIT_MS it draws a pistol and holds whoever is in
//! front of them for HOLDUP_MS, then lets go. With --center x,y,z it waits there (outside a store: /tp <its name>)
//! until the player comes, and it holds nobody up near there. No robbery: it shows that their clerk gives up for someone else.
//! cop: goes on duty when the player robs, and runs after them.

use vimp_proto::blob;
use vimp_proto::client::Client;
use vimp_proto::heist::*;
use vimp_proto::{Pose, ENTITY_PLAYER, F_VEHICLE, NODE_IDENTITY, NODE_WEAPON};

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

const HOLDUP_WAIT_MS: u64 = 6_000;
const HOLDUP_MS: u64 = 15_000;

#[derive(Default)]
pub struct Heister {
    cop: bool,
    helper: bool,
    holdup: bool,
    /// holdup: where the player stands still and since when; what we hold there and when that was last said.
    still: ([f32; 3], u64),
    held: Option<(Held, u64, u64)>,
    tokens: u16,
    /// holdup: where it waits for the player; None once they came.
    post: Option<[f32; 3]>,
    posted: Option<[f32; 3]>,
    hello: bool,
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

impl Heister {
    /// `what`: "helper", "robber", "cop" or "holdup" (a helper that also holds people up by itself).
    pub fn new(what: &str, center: Option<[f32; 3]>) -> Heister {
        let post = center.filter(|_| what == "holdup");
        Heister { post, posted: post, trail: post.into_iter().collect(), cop: what == "cop", helper: what == "helper" || what == "holdup", holdup: what == "holdup", ..Default::default() }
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
            let what = ["let go", "at gunpoint", "dead"][h.state as usize];
            println!("{s:7.1} {name}: player {by}'s person {} (0x{:X}) at {:.1} {:.1} {:.1}: {what}", h.token, h.model, h.at[0], h.at[1], h.at[2]);
        }
    }

    /// holdup, one step: the person held now, to aim at.
    fn hold_up(&mut self, cl: &mut Client, player: Option<Pose>, now: u64) -> Option<[f32; 3]> {
        let s = now as f32 / 1000.0;
        if let Some((h, since, said)) = self.held {
            if now - since >= HOLDUP_MS {
                cl.send_blob(blob::KIND_HEIST, &hold(&Held { state: HELD_FREE, ..h }));
                println!("{s:7.1} holdup: lets go of person {}", h.token);
                cl.send_blob(blob::KIND_CHAT, b"I let them go now. Again in about 25 s if you stay.");
                self.held = None;
                self.still = (h.at, now + 20_000);
                return None;
            }
            if now - said >= 2000 {
                cl.send_blob(blob::KIND_HEIST, &hold(&h));
                self.held = Some((h, since, now));
            }
            return Some(h.at);
        }
        let p = player?;
        if gap(p.pos, self.still.0) > 1.0 && now >= self.still.1 {
            self.still = (p.pos, now);
        }
        let outside = self.post.is_some() || self.posted.is_some_and(|q| gap(p.pos, q) < 6.0);
        if outside || p.flags & F_VEHICLE != 0 || now < self.still.1 + HOLDUP_WAIT_MS {
            return None;
        }
        self.tokens += 1;
        let at = [p.pos[0] - 2.5 * p.heading.sin(), p.pos[1] + 2.5 * p.heading.cos(), p.pos[2]];
        let h = Held { state: HELD_HELD, token: self.tokens, model: 0, at };
        println!("{s:7.1} holdup: holds whoever is near {:.1} {:.1} {:.1} (person {})", at[0], at[1], at[2], h.token);
        cl.send_blob(blob::KIND_HEIST, &hold(&h));
        cl.send_blob(blob::KIND_CHAT, b"I hold them up now, for 15 s: watch the clerk.");
        self.held = Some((h, now, now));
        Some(at)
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
            Some(&q) if gap(p, q) > 40.0 => {
                // The player was moved (a respawn, /tp): the old way leads nowhere.
                self.trail = vec![p];
                self.at = 0.0;
                self.told = false;
            }
            Some(&q) if gap(p, q) < POINT_M => {}
            _ => self.trail.push(p),
        }
        if self.trail.len() > KEEP {
            self.trail.drain(..KEEP / 4);
            self.at = (self.at - (KEEP / 4) as f32).max(0.0);
        }
    }

    pub fn step(&mut self, cl: &mut Client, id: u16, names: &[String], prefix: &str, now: u64) {
        if !self.hello {
            self.hello = true;
            cl.send_blob(blob::KIND_HEIST, &[ACT_HELLO]);
            cl.send_blob(blob::KIND_HEIST, &[ACT_INSIDE, 1]);
        }
        let player = cl.remotes.values().find_map(|r| {
            let name = String::from_utf8_lossy(&r.nodes.get(&NODE_IDENTITY)?.1).into_owned();
            let human = r.kind == ENTITY_PLAYER && !name.starts_with(prefix) && !names.contains(&name);
            human.then(|| r.timeline.last_t().and_then(|t| r.timeline.at(t))).flatten()
        });
        if let (Some(post), Some(p)) = (self.post, player) {
            if gap(post, p.pos) < 15.0 {
                println!("{:7.1} holdup: the player is here", now as f32 / 1000.0);
                self.post = None;
            }
        }
        if let Some(p) = player.filter(|_| self.post.is_none()) {
            self.follow(p.pos);
        }
        if self.trail.is_empty() {
            return;
        }
        if !self.told && self.post.is_none() {
            self.told = true;
            let line = if self.holdup {
                "Go in and stand still in front of the clerk, gun away. After 6 s I hold them up: they should give up."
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
                let left = player.is_some_and(|q| gap(q.pos, v.at) > 20.0);
                if if self.mine { self.takes >= TAKES } else { there && left } {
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
        let p = self.here();
        let vel = [(p[0] - was[0]) / dt, (p[1] - was[1]) / dt, 0.0];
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
        let heading = if moving { heading_of(vel[0], vel[1]) } else { heading_of(look[0], look[1]) };
        cl.send_move(id, Pose { pos: p, heading, vel, flags: gait(vel), rot: [0.0; 2] }, now);
    }
}
