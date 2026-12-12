//! Robberies and the police between players. One player robs a store; the others are asked whether to help or to
//! respond as police. The till fills while someone of the crew stays inside, faster with more of them. Then they
//! have to get away; police who get close enough for long enough arrest them, and the money is gone.
//!
//! The server decides all of it from the poses it has: each player sees the same robbery, and nobody's game has to
//! be trusted or know how the others' are doing. No socket and no clock of its own: `lib.rs` steps it.
//! The rules in words: docs/HEIST.md.

use std::collections::{BTreeMap, BTreeSet, HashMap};

use vimp_proto::heist::*;
use vimp_proto::{Pose, F_VEHICLE};

/// Within this many metres of the place robbed (across), and STORE_HEIGHT up or down, one is "in the store".
pub const STORE_RADIUS: f32 = 15.0;
const STORE_HEIGHT: f32 = 6.0;
/// The till is empty after this long with one robber.
pub const ROB_MS: u64 = 40_000;
/// What a store has for one robber, and how much more for each one who helps.
pub const TAKE: u32 = 2_000;
pub const TAKE_EACH_MORE: u32 = 1_500;
/// Nobody of the crew in the store for this long ends the robbery with what there is.
const LEFT_MS: u64 = 4_000;
/// Got away: this far from the store with no police within COP_NEAR, for AWAY_MS.
const AWAY_M: f32 = 150.0;
const COP_NEAR: f32 = 100.0;
const AWAY_MS: u64 = 15_000;
/// Arrest: an officer on foot this near a suspect who stands (or whose car does), for ARREST_MS; twice as long for
/// one who runs, and then only right behind them.
const ARREST_M: f32 = 4.0;
const ARREST_RUN_M: f32 = 2.5;
const ARREST_SPEED: f32 = 1.5;
const ARREST_MS: u64 = 3_000;
/// A car going faster than this cannot be stopped by standing beside it.
const CAR_SPEED: f32 = 3.0;
/// What an arrest pays at least.
pub const ARREST_PAY: u32 = 500;
const CUFFED_MS: u64 = 8_000;
/// After an arrest: no robbery for this long.
const JAIL_MS: u64 = 60_000;
/// The same store again after this long.
const STORE_REST_MS: u64 = 120_000;
/// Police see a suspect live within this range; farther off they get where they were, every SEEN_MS.
const SEEN_M: f32 = 120.0;
const SEEN_MS: u64 = 6_000;
/// Views go out at most this often (when they changed).
const VIEW_MS: u64 = 200;

/// A player as the rules need it.
#[derive(Debug, Clone)]
pub struct Who {
    pub id: u16,
    pub name: String,
    /// What their money is kept under (the install's license; else their name).
    pub account: String,
    pub pose: Option<Pose>,
    pub dead: bool,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Store {
    pub at: [f32; 3],
    pub name: String,
}

/// What to send: to a player, a body for KIND_HEIST.
pub type Mail = (u16, Vec<u8>);

#[derive(Default)]
struct One {
    /// Said ACT_HELLO.
    shows: bool,
    inside: bool,
    cop: bool,
    cuffed_until: u64,
    jail_until: u64,
    /// The arrest of this player: how far it is, in ms of an officer beside a standing suspect.
    arrest: f32,
    sent: Option<View>,
    sent_at: u64,
    /// Where police last saw them, and when.
    seen: [f32; 3],
    seen_at: u64,
}

struct Job {
    at: [f32; 3],
    name: String,
    /// Who is in it, and whether they have been in the store yet (a helper still on the way has not).
    crew: BTreeMap<u16, bool>,
    /// How much of the till is in the bag, 0..1.
    done: f32,
    take: u32,
    running: bool,
    empty_since: Option<u64>,
    /// Each runner's time out of reach, in ms.
    away: HashMap<u16, f32>,
    /// What each runner carries.
    share: u32,
}

#[derive(Default)]
pub struct Heist {
    all: BTreeMap<u16, One>,
    jobs: Vec<Job>,
    pub stores: Vec<Store>,
    rest: Vec<([f32; 3], u64)>,
    cash: BTreeMap<String, u32>,
    pub police_model: u64,
    last: u64,
    out: Vec<Mail>,
    /// The saved part changed (stores, money, the police car): the caller writes `to_text`.
    pub dirty: bool,
    pub log: Vec<String>,
}

fn flat(a: [f32; 3], b: [f32; 3]) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2)).sqrt()
}

fn dist(a: [f32; 3], b: [f32; 3]) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2) + (a[2] - b[2]).powi(2)).sqrt()
}

fn in_store(p: [f32; 3], store: [f32; 3]) -> bool {
    flat(p, store) <= STORE_RADIUS && (p[2] - store[2]).abs() <= STORE_HEIGHT
}

fn secs(ms: u64) -> String {
    format!("{} s to go", ms.div_ceil(1000))
}

pub fn money(n: u32) -> String {
    let s = n.to_string();
    let mut out = String::from("$");
    for (i, c) in s.chars().enumerate() {
        if i > 0 && (s.len() - i) % 3 == 0 {
            out.push(',');
        }
        out.push(c);
    }
    out
}

impl Heist {
    fn note(&mut self, to: u16, tone: u8, strong: &str, rest: &str) {
        if self.all.get(&to).is_some_and(|o| o.shows) {
            self.out.push((to, note(tone, strong, rest)));
        }
    }

    fn note_all(&mut self, but: &[u16], tone: u8, strong: &str, rest: &str) {
        let ids: Vec<u16> = self.all.keys().filter(|id| !but.contains(id)).copied().collect();
        for id in ids {
            self.note(id, tone, strong, rest);
        }
    }

    fn job_of(&self, id: u16) -> Option<usize> {
        self.jobs.iter().position(|j| j.crew.contains_key(&id))
    }

    pub fn role(&self, id: u16) -> u8 {
        if self.job_of(id).is_some() {
            ROLE_ROBBER
        } else if self.all.get(&id).is_some_and(|o| o.cop) {
            ROLE_COP
        } else {
            ROLE_CIV
        }
    }

    /// In a robbery, police while there is one, or just arrested: no /tp then (out of reach, or onto a suspect).
    pub fn busy(&self, id: u16) -> bool {
        match self.role(id) {
            ROLE_ROBBER => true,
            ROLE_COP => !self.jobs.is_empty(),
            _ => self.all.get(&id).is_some_and(|o| o.cuffed_until > self.last),
        }
    }

    pub fn cash_of(&self, account: &str) -> u32 {
        self.cash.get(account).copied().unwrap_or(0)
    }

    fn pay(&mut self, account: &str, n: u32) {
        let c = self.cash.entry(account.to_string()).or_insert(0);
        *c = c.saturating_add(n);
        self.dirty = true;
    }

    /// The store saved here, if any: the nearest.
    fn store_at(&self, p: [f32; 3]) -> Option<&Store> {
        self.stores.iter().filter(|s| in_store(p, s.at)).min_by(|a, b| flat(p, a.at).total_cmp(&flat(p, b.at)))
    }

    /// How long until `id` may rob again after an arrest, if any.
    fn jailed(&self, id: u16, now: u64) -> Option<u64> {
        self.all.get(&id).map(|o| o.jail_until.saturating_sub(now)).filter(|&l| l > 0)
    }

    fn can_rob(&self, w: &Who, now: u64) -> Result<(), String> {
        let Some(pose) = w.pose else { return Err("the server does not know where you are yet".into()) };
        if w.dead {
            return Err("not now".into());
        }
        if self.role(w.id) == ROLE_COP {
            return Err("you are police: go off duty first (/cop)".into());
        }
        if pose.flags & F_VEHICLE != 0 {
            return Err("get out of the car first".into());
        }
        if let Some(left) = self.jailed(w.id, now) {
            return Err(format!("you were just arrested: {}", secs(left)));
        }
        if !self.all.get(&w.id).is_some_and(|o| o.inside) && self.store_at(pose.pos).is_none() {
            return Err("go into a store first".into());
        }
        let here = |p: [f32; 3]| flat(p, pose.pos) < STORE_RADIUS * 2.0;
        if self.jobs.iter().any(|j| here(j.at)) {
            return Err("this one is being robbed already".into());
        }
        let rest = self.rest.iter().filter(|(p, _)| here(*p)).map(|(_, t)| t.saturating_sub(now)).max();
        if let Some(left) = rest.filter(|&l| l > 0) {
            return Err(format!("the till is still empty: {}", secs(left)));
        }
        Ok(())
    }

    /// The robbery one would join: the nearest whose till is not empty yet.
    fn offer(&self, at: Option<[f32; 3]>) -> Option<usize> {
        let far = |&i: &usize| at.map_or(0.0, |p| flat(p, self.jobs[i].at));
        (0..self.jobs.len()).filter(|&i| !self.jobs[i].running).min_by(|a, b| far(a).total_cmp(&far(b)))
    }

    /// What a player asked for (the body of its blob).
    pub fn act(&mut self, w: &Who, body: &[u8], now: u64) {
        let Some(&action) = body.first() else { return };
        let flag = body.get(1).map(|&f| f == 1);
        let one = self.all.entry(w.id).or_default();
        match action {
            ACT_HELLO => {
                one.shows = true;
                one.sent = None;
            }
            ACT_INSIDE => one.inside = flag == Some(true),
            ACT_ROB => {
                one.inside = flag.unwrap_or(one.inside);
                self.rob(w, now);
            }
            ACT_HELP => self.help(w, now),
            ACT_COP => self.duty(w, true),
            ACT_QUIT => {
                if let Some(j) = self.job_of(w.id) {
                    self.leave(j, w.id);
                    self.note(w.id, TONE_INFO, "", "You are out of the robbery.");
                } else {
                    self.duty(w, false);
                }
            }
            _ => {}
        }
    }

    fn rob(&mut self, w: &Who, now: u64) {
        if self.role(w.id) == ROLE_ROBBER {
            return;
        }
        if let Err(why) = self.can_rob(w, now) {
            self.note(w.id, TONE_BAD, "Rob", &why);
            return;
        }
        let p = w.pose.unwrap().pos;
        let (at, name) = self.store_at(p).map_or((p, "a store".to_string()), |s| (s.at, s.name.clone()));
        self.log.push(format!("heist: {} (id {}) robs {name} at {:.1} {:.1} {:.1}", w.name, w.id, at[0], at[1], at[2]));
        self.jobs.push(Job {
            at,
            name: name.clone(),
            crew: BTreeMap::from([(w.id, true)]),
            done: 0.0,
            take: 0,
            running: false,
            empty_since: None,
            away: HashMap::new(),
            share: 0,
        });
        self.note(w.id, TONE_INFO, "Robbery", "Stay in the store while the bag fills.");
        self.note_all(&[w.id], TONE_POLICE, &w.name, &format!("is robbing {name}!"));
    }

    fn help(&mut self, w: &Who, now: u64) {
        if self.role(w.id) == ROLE_ROBBER || w.dead {
            return;
        }
        let Some(j) = self.offer(w.pose.map(|p| p.pos)) else {
            self.note(w.id, TONE_BAD, "", "There is no robbery to help with.");
            return;
        };
        if let Some(left) = self.jailed(w.id, now) {
            self.note(w.id, TONE_BAD, "", &format!("You were just arrested: {}.", secs(left)));
            return;
        }
        self.all.entry(w.id).or_default().cop = false;
        let crew: Vec<u16> = self.jobs[j].crew.keys().copied().collect();
        self.jobs[j].crew.insert(w.id, false);
        self.log.push(format!("heist: {} (id {}) helps at {}", w.name, w.id, self.jobs[j].name));
        for id in crew {
            self.note(id, TONE_GOOD, &w.name, "is coming to help.");
        }
        self.note(w.id, TONE_INFO, "Robbery", "Get into the store: more hands, more money, and faster.");
    }

    fn duty(&mut self, w: &Who, on: bool) {
        if on && self.role(w.id) == ROLE_ROBBER {
            self.note(w.id, TONE_BAD, "", "Not in the middle of a robbery.");
            return;
        }
        let one = self.all.entry(w.id).or_default();
        if one.cop == on {
            return;
        }
        one.cop = on;
        self.log.push(format!("heist: {} (id {}) is {} duty", w.name, w.id, if on { "on" } else { "off" }));
        if on {
            self.note(w.id, TONE_POLICE, "On duty", "Get close to a suspect on foot and stay there to arrest them.");
            self.note_all(&[w.id], TONE_POLICE, &w.name, "is police now.");
        } else {
            self.note(w.id, TONE_INFO, "", "Off duty.");
            self.note_all(&[w.id], TONE_INFO, &w.name, "is off duty.");
        }
    }

    /// Takes `id` out of job `j`, with nothing.
    fn leave(&mut self, j: usize, id: u16) {
        let job = &mut self.jobs[j];
        job.crew.remove(&id);
        job.away.remove(&id);
        if let Some(o) = self.all.get_mut(&id) {
            o.arrest = 0.0;
            o.seen_at = 0;
        }
    }

    /// A player left the server.
    pub fn gone(&mut self, id: u16, name: &str) {
        if let Some(j) = self.job_of(id) {
            self.leave(j, id);
            let crew: Vec<u16> = self.jobs[j].crew.keys().copied().collect();
            for c in crew {
                self.note(c, TONE_BAD, name, "is out of the robbery.");
            }
        }
        self.all.remove(&id);
    }

    /// A store saved where `w` stands (the chat's /store <name>); what to answer.
    pub fn save_store(&mut self, w: &Who, name: &str) -> String {
        let Some(p) = w.pose else { return "The server does not know where you are yet.".into() };
        let name: String = name.trim().chars().filter(|c| !c.is_control()).take(40).collect();
        let name = if name.is_empty() { format!("Store {}", self.stores.len() + 1) } else { name };
        self.stores.retain(|s| flat(s.at, p.pos) > STORE_RADIUS / 2.0);
        self.stores.push(Store { at: p.pos, name: name.clone() });
        self.dirty = true;
        self.log.push(format!("heist: store \"{name}\" saved at {:.1} {:.1} {:.1}", p.pos[0], p.pos[1], p.pos[2]));
        format!("Saved: {name}. Anyone can rob it now.")
    }

    pub fn set_police_model(&mut self, model: u64) {
        self.police_model = model;
        self.dirty = true;
        self.log.push(format!("heist: the police car is 0x{model:016X}"));
    }

    /// Moves everything on to `now`, and gives what is to be sent.
    pub fn step(&mut self, now: u64, who: &[Who]) -> Vec<Mail> {
        // A server that stood still does not empty a till or make an arrest in one go.
        let dt = now.saturating_sub(self.last).min(250) as f32;
        self.last = now;
        let by: HashMap<u16, &Who> = who.iter().map(|w| (w.id, w)).collect();
        self.rest.retain(|(_, t)| *t > now);
        let cops: Vec<(u16, Pose)> = who
            .iter()
            .filter(|w| !w.dead && self.role(w.id) == ROLE_COP)
            .filter_map(|w| Some((w.id, w.pose?)))
            .collect();
        for j in (0..self.jobs.len()).rev() {
            self.fallen(j, &by);
            if !self.jobs[j].crew.is_empty() {
                if self.jobs[j].running {
                    self.run_away(j, &by, &cops, dt);
                } else {
                    self.fill(j, &by, dt, now);
                }
                self.arrests(j, &by, &cops, dt, now);
            }
            if self.jobs[j].crew.is_empty() {
                let job = self.jobs.remove(j);
                self.rest.push((job.at, now + STORE_REST_MS));
                self.log.push(format!("heist: {} is over", job.name));
            }
        }
        for w in who {
            self.show(w, &by, &cops, now);
        }
        std::mem::take(&mut self.out)
    }

    /// Robbers who went down lose their share.
    fn fallen(&mut self, j: usize, by: &HashMap<u16, &Who>) {
        let down: Vec<u16> = self.jobs[j].crew.keys().copied().filter(|id| by.get(id).is_none_or(|w| w.dead)).collect();
        for id in down {
            self.leave(j, id);
            if let Some(w) = by.get(&id) {
                self.note(id, TONE_BAD, "You went down", "and lost the money.");
                self.note_all(&[id], TONE_INFO, &w.name, "went down and lost the money.");
            }
        }
    }

    fn fill(&mut self, j: usize, by: &HashMap<u16, &Who>, dt: f32, now: u64) {
        let job = &mut self.jobs[j];
        let mut here = 0u32;
        for (id, been) in job.crew.iter_mut() {
            // Not from a car: one parked at the door does not rob.
            if by.get(id).and_then(|w| w.pose).is_some_and(|p| in_store(p.pos, job.at) && p.flags & F_VEHICLE == 0) {
                here += 1;
                *been = true;
            }
        }
        let hands = job.crew.values().filter(|b| **b).count().max(1) as u32;
        if here > 0 {
            job.empty_since = None;
            let speed = 1.0 + 0.5 * (here - 1).min(3) as f32;
            job.done = (job.done + dt * speed / ROB_MS as f32).min(1.0);
        } else {
            job.empty_since.get_or_insert(now);
        }
        // One who leaves the crew takes their hands with them.
        job.take = (job.done * (TAKE + TAKE_EACH_MORE * (hands - 1)) as f32).round() as u32;
        let left = job.empty_since.is_some_and(|t| now.saturating_sub(t) >= LEFT_MS);
        if job.done < 1.0 && !left {
            return;
        }
        // Over: those who were in there run with equal shares; who never arrived has no part in it.
        let late: Vec<u16> = job.crew.iter().filter(|(_, b)| !**b).map(|(&id, _)| id).collect();
        for id in &late {
            job.crew.remove(id);
        }
        job.running = true;
        job.share = job.take / job.crew.len().max(1) as u32;
        let (take, share, name) = (job.take, job.share, job.name.clone());
        let crew: Vec<u16> = job.crew.keys().copied().collect();
        let what = if job.done >= 1.0 { "The till is empty: run!" } else { "Out already: run!" };
        for id in late {
            self.note(id, TONE_INFO, "", "Too late: they are out of the store.");
        }
        for &id in &crew {
            self.note(id, TONE_GOOD, &money(share), &format!("in your bag. {what}"));
        }
        self.note_all(&crew, TONE_POLICE, &name, &format!("was robbed of {}.", money(take)));
        self.log.push(format!("heist: {name}: {} taken by {} player(s), {} each", money(take), crew.len(), money(share)));
    }

    fn run_away(&mut self, j: usize, by: &HashMap<u16, &Who>, cops: &[(u16, Pose)], dt: f32) {
        let job = &mut self.jobs[j];
        let mut free = Vec::new();
        for &id in job.crew.keys() {
            let Some(p) = by.get(&id).and_then(|w| w.pose) else { continue };
            let t = job.away.entry(id).or_insert(0.0);
            let hunted = cops.iter().any(|(_, c)| dist(c.pos, p.pos) < COP_NEAR);
            if flat(p.pos, job.at) >= AWAY_M && !hunted {
                *t += dt;
            } else {
                *t = (*t - dt).max(0.0);
            }
            if *t >= AWAY_MS as f32 {
                free.push(id);
            }
        }
        let share = job.share;
        for id in free {
            self.leave(j, id);
            let w = by[&id];
            self.pay(&w.account, share);
            self.note(id, TONE_GOOD, "You got away", &format!("with {}.", money(share)));
            self.note_all(&[id], TONE_INFO, &w.name, &format!("got away with {}.", money(share)));
            self.log.push(format!("heist: {} (id {id}) got away with {}", w.name, money(share)));
        }
    }

    fn arrests(&mut self, j: usize, by: &HashMap<u16, &Who>, cops: &[(u16, Pose)], dt: f32, now: u64) {
        let crew: Vec<u16> = self.jobs[j].crew.keys().copied().collect();
        for id in crew {
            let Some(p) = by.get(&id).and_then(|w| w.pose) else { continue };
            let speed = (p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1]).sqrt();
            let in_car = p.flags & F_VEHICLE != 0;
            let still = speed < if in_car { CAR_SPEED } else { ARREST_SPEED };
            // How fast the nearest officer on foot gets it done.
            let near = cops
                .iter()
                .filter(|(_, c)| c.flags & F_VEHICLE == 0)
                .map(|(cid, c)| (*cid, dist(c.pos, p.pos)))
                .min_by(|a, b| a.1.total_cmp(&b.1));
            let rate = match near {
                Some((_, d)) if still && d <= ARREST_M + if in_car { 1.0 } else { 0.0 } => 1.0,
                Some((_, d)) if !in_car && d <= ARREST_RUN_M => 0.5,
                _ => -0.5,
            };
            let one = self.all.entry(id).or_default();
            one.arrest = (one.arrest + dt * rate).max(0.0);
            if rate < 0.0 || one.arrest < ARREST_MS as f32 {
                continue;
            }
            one.cuffed_until = now + CUFFED_MS;
            one.jail_until = now + JAIL_MS;
            let job = &self.jobs[j];
            // Arrested in the store: their part of what is in the bag so far.
            let had = if job.running { job.share } else { job.take / job.crew.len().max(1) as u32 };
            self.leave(j, id);
            let cop = near.unwrap().0;
            let (who, officer) = (by[&id], by[&cop]);
            let pay = (had / 2).max(ARREST_PAY);
            self.pay(&officer.account, pay);
            self.note(id, TONE_BAD, "Busted", &format!("{} arrested you. {} gone.", officer.name, money(had)));
            self.note(cop, TONE_GOOD, &format!("You arrested {}", who.name), &format!("and earned {}.", money(pay)));
            self.note_all(&[id, cop], TONE_POLICE, &officer.name, &format!("arrested {}.", who.name));
            self.log.push(format!("heist: {} arrested {} ({} lost, {} earned)", officer.name, who.name, money(had), money(pay)));
        }
    }

    /// Sends `w` its view, if it changed.
    fn show(&mut self, w: &Who, by: &HashMap<u16, &Who>, cops: &[(u16, Pose)], now: u64) {
        let Some(one) = self.all.get(&w.id).filter(|o| o.shows) else { return };
        if one.sent.is_some() && now.saturating_sub(one.sent_at) < VIEW_MS {
            return;
        }
        let role = self.role(w.id);
        let pos = w.pose.map(|p| p.pos);
        let mut v = View {
            role,
            cash: self.cash_of(&w.account),
            police_model: self.police_model,
            cops: cops.len().min(255) as u8,
            ..View::default()
        };
        if one.cuffed_until > now {
            v.flags |= VF_CUFFED;
        }
        match role {
            ROLE_ROBBER => {
                let job = &self.jobs[self.job_of(w.id).unwrap()];
                v.crew = job.crew.len().min(255) as u8;
                v.take = if job.running { job.share } else { job.take };
                v.title = job.name.clone();
                v.at = job.at;
                if job.running {
                    v.phase = PHASE_GETAWAY;
                    v.progress = (job.away.get(&w.id).copied().unwrap_or(0.0) / AWAY_MS as f32 * 100.0) as u8;
                } else {
                    v.phase = PHASE_ROBBING;
                    v.progress = (job.done * 100.0) as u8;
                    v.flags |= VF_PLACE;
                }
                if pos.is_some_and(|p| cops.iter().any(|(_, c)| dist(c.pos, p) < COP_NEAR)) {
                    v.flags |= VF_HEAT;
                }
            }
            ROLE_COP => {
                // The nearest suspect, as police know of them.
                let mut best: Option<(f32, u16, usize)> = None;
                for (j, job) in self.jobs.iter().enumerate() {
                    for &id in job.crew.keys() {
                        let Some(p) = by.get(&id).and_then(|s| s.pose) else { continue };
                        let d = pos.map_or(f32::MAX, |c| dist(c, p.pos));
                        if best.is_none_or(|b| d < b.0) {
                            best = Some((d, id, j));
                        }
                    }
                }
                if let Some((d, id, j)) = best {
                    let live = by[&id].pose.unwrap().pos;
                    let s = self.all.entry(id).or_default();
                    if d < SEEN_M || s.seen_at == 0 || now.saturating_sub(s.seen_at) >= SEEN_MS {
                        s.seen = live;
                        s.seen_at = now.max(1);
                    }
                    let job = &self.jobs[j];
                    v.phase = if job.running { PHASE_GETAWAY } else { PHASE_ROBBING };
                    v.crew = job.crew.len().min(255) as u8;
                    v.take = job.take;
                    v.suspect = id;
                    v.title = by[&id].name.clone();
                    v.flags |= VF_PLACE;
                    v.at = s.seen;
                    v.progress = (s.arrest / ARREST_MS as f32 * 100.0).min(100.0) as u8;
                    if s.arrest > 0.0 {
                        v.flags |= VF_HEAT;
                    }
                }
            }
            _ => {
                if self.can_rob(w, now).is_ok() {
                    v.flags |= VF_CAN_ROB;
                }
                if let Some(j) = self.offer(pos) {
                    let job = &self.jobs[j];
                    v.phase = PHASE_ROBBING;
                    v.flags |= VF_OFFER | VF_PLACE;
                    v.progress = (job.done * 100.0) as u8;
                    v.crew = job.crew.len().min(255) as u8;
                    v.take = job.take;
                    v.title = job.name.clone();
                    v.at = job.at;
                }
            }
        }
        let one = self.all.get_mut(&w.id).unwrap();
        if one.sent.as_ref() != Some(&v) {
            self.out.push((w.id, view(&v)));
            one.sent = Some(v);
            one.sent_at = now;
        }
    }

    // ---- kept between runs ------------------------------------------------------------------------------------

    pub fn to_text(&self) -> String {
        let mut s = String::from("# VI:MP robberies: the police car, the stores and players' money. Written by the server.\n");
        if self.police_model != 0 {
            s += &format!("police 0x{:016X}\n", self.police_model);
        }
        for st in &self.stores {
            s += &format!("store {:.2} {:.2} {:.2} {}\n", st.at[0], st.at[1], st.at[2], st.name);
        }
        for (who, n) in &self.cash {
            s += &format!("cash {n} {who}\n");
        }
        s
    }

    /// Reads what `to_text` wrote; a line it cannot read is left out (and said).
    pub fn load_text(&mut self, text: &str) {
        for line in text.lines().map(str::trim).filter(|l| !l.is_empty() && !l.starts_with('#')) {
            let (kind, rest) = line.split_once(' ').unwrap_or((line, ""));
            let ok = match kind {
                "police" => u64::from_str_radix(rest.trim_start_matches("0x"), 16).map(|m| self.police_model = m).is_ok(),
                "store" => {
                    let p: Vec<&str> = rest.splitn(4, ' ').collect();
                    let f: Vec<f32> = p.iter().take(3).filter_map(|x| x.parse().ok()).filter(|x: &f32| x.is_finite()).collect();
                    if p.len() == 4 && f.len() == 3 {
                        self.stores.push(Store { at: [f[0], f[1], f[2]], name: p[3].to_string() });
                    }
                    p.len() == 4 && f.len() == 3
                }
                "cash" => rest
                    .split_once(' ')
                    .and_then(|(n, who)| Some((n.parse().ok()?, who)))
                    .map(|(n, who)| self.cash.insert(who.to_string(), n))
                    .is_some(),
                _ => false,
            };
            if !ok {
                self.log.push(format!("heist: not understood: {line}"));
            }
        }
    }

    /// Everyone in a robbery.
    pub fn robbers(&self) -> BTreeSet<u16> {
        self.jobs.iter().flat_map(|j| j.crew.keys().copied()).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct T {
        h: Heist,
        who: Vec<Who>,
        now: u64,
        got: Vec<Mail>,
    }

    impl T {
        fn new(names: &[&str]) -> T {
            let one = |(i, n): (usize, &&str)| Who {
                id: i as u16 + 1,
                name: n.to_string(),
                account: n.to_string(),
                pose: Some(Pose::default()),
                dead: false,
            };
            let mut t = T { h: Heist::default(), who: names.iter().enumerate().map(one).collect(), now: 1000, got: Vec::new() };
            for i in 0..names.len() {
                t.act(i, &[ACT_HELLO]);
            }
            t
        }
        fn act(&mut self, i: usize, b: &[u8]) {
            let w = self.who[i].clone();
            self.h.act(&w, b, self.now);
        }
        fn put(&mut self, i: usize, x: f32, speed: f32, flags: u8) {
            self.who[i].pose = Some(Pose { pos: [x, 0.0, 0.0], vel: [speed, 0.0, 0.0], flags, ..Pose::default() });
        }
        fn run(&mut self, ms: u64) {
            for _ in 0..ms / 50 {
                self.now += 50;
                let who = self.who.clone();
                self.got.extend(self.h.step(self.now, &who));
            }
        }
        fn view(&self, i: usize) -> View {
            self.got.iter().rev().filter(|(id, _)| *id == i as u16 + 1).find_map(|(_, b)| read_view(b)).expect("a view")
        }
        fn notes(&self, i: usize) -> String {
            let mine = self.got.iter().filter(|(id, _)| *id == i as u16 + 1);
            mine.filter_map(|(_, b)| read_note(b)).map(|(_, a, b)| format!("{a} {b}")).collect::<Vec<_>>().join(" | ")
        }
    }

    #[test]
    fn alone_the_till_takes_40_s_and_the_money_comes_after_the_getaway() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.put(1, 500.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.run(1000);
        assert_eq!((t.view(0).role, t.view(0).phase), (ROLE_ROBBER, PHASE_ROBBING));
        assert_eq!(t.view(1).flags & VF_OFFER, VF_OFFER);
        assert!(t.notes(1).contains("Ana is robbing a store!"), "{}", t.notes(1));
        t.run(38_000);
        assert_eq!(t.view(0).phase, PHASE_ROBBING);
        t.run(1_500);
        assert_eq!((t.view(0).phase, t.view(0).take), (PHASE_GETAWAY, TAKE));
        assert_eq!(t.view(1).flags & VF_OFFER, 0, "too late to help");
        assert_eq!(t.h.cash_of("Ana"), 0);
        t.put(0, 200.0, 5.0, 0);
        t.run(14_000);
        assert_eq!(t.h.cash_of("Ana"), 0, "still running");
        t.run(2_000);
        assert_eq!(t.h.cash_of("Ana"), TAKE);
        assert_eq!((t.view(0).role, t.view(0).cash), (ROLE_CIV, TAKE));
        // The same store rests.
        t.put(0, 0.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.run(100);
        assert!(t.h.robbers().is_empty() && t.notes(0).contains("still empty"), "{}", t.notes(0));
        t.run(STORE_REST_MS);
        t.act(0, &[ACT_ROB, 1]);
        assert_eq!(t.h.robbers().len(), 1);
    }

    #[test]
    fn two_are_faster_and_take_more_and_each_gets_a_share() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.put(1, 100.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.act(1, &[ACT_HELP]);
        t.run(1_000);
        assert_eq!(t.view(1).role, ROLE_ROBBER);
        t.put(1, 3.0, 0.0, 0);
        t.run(27_000);
        let total = TAKE + TAKE_EACH_MORE;
        assert_eq!((t.view(0).phase, t.view(0).take), (PHASE_GETAWAY, total / 2));
        t.put(0, 300.0, 5.0, 0);
        t.put(1, -300.0, 5.0, 0);
        t.run(16_000);
        assert_eq!((t.h.cash_of("Ana"), t.h.cash_of("Beto")), (total / 2, total / 2));
    }

    #[test]
    fn a_helper_who_never_arrives_gets_nothing() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.put(1, 900.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.act(1, &[ACT_HELP]);
        t.run(41_000);
        assert_eq!((t.view(0).phase, t.view(0).take), (PHASE_GETAWAY, TAKE));
        assert_eq!(t.view(1).role, ROLE_CIV);
    }

    #[test]
    fn police_arrest_who_stands_and_who_runs_with_them_behind() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.act(1, &[ACT_COP]);
        t.put(1, 60.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.run(20_000);
        let v = t.view(1);
        assert_eq!((v.role, v.suspect, v.title.as_str()), (ROLE_COP, 1, "Ana"));
        // In the car beside them: no arrest.
        t.put(1, 2.0, 0.0, F_VEHICLE);
        t.run(5_000);
        assert_eq!(t.h.robbers().len(), 1);
        t.put(1, 2.0, 0.0, 0);
        t.run(2_000);
        assert!(t.view(1).progress > 50);
        t.run(1_500);
        assert!(t.h.robbers().is_empty());
        assert_eq!(t.view(0).flags & VF_CUFFED, VF_CUFFED);
        assert!(t.h.busy(1), "no /tp with the hands up");
        assert!(t.h.cash_of("Beto") >= ARREST_PAY && t.h.cash_of("Ana") == 0);
        assert!(t.notes(0).contains("Beto arrested you"), "{}", t.notes(0));
        t.act(0, &[ACT_ROB, 1]);
        assert!(t.h.robbers().is_empty(), "just arrested");
        // Running, with the officer right behind: twice as long.
        t.run(STORE_REST_MS);
        t.act(0, &[ACT_ROB, 1]);
        t.put(0, 0.0, 6.0, 0);
        t.run(4_000);
        assert_eq!(t.h.robbers().len(), 1);
        t.run(2_500);
        assert!(t.h.robbers().is_empty());
    }

    #[test]
    fn police_near_keep_a_robber_from_getting_away_and_a_moving_car_is_safe() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.act(1, &[ACT_COP]);
        t.put(1, 900.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.run(41_000);
        t.put(0, 400.0, 15.0, F_VEHICLE);
        t.put(1, 401.0, 0.0, 0);
        t.run(30_000);
        assert_eq!(t.h.robbers().len(), 1);
        assert_eq!(t.view(0).flags & VF_HEAT, VF_HEAT);
        t.put(1, 900.0, 0.0, 0);
        t.run(16_000);
        assert_eq!(t.h.cash_of("Ana"), TAKE);
    }

    #[test]
    fn far_suspects_are_seen_now_and_then() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.act(1, &[ACT_COP]);
        t.put(1, 1000.0, 0.0, 0);
        t.act(0, &[ACT_ROB, 1]);
        t.run(1_000);
        t.put(0, 10.0, 0.0, 0);
        t.run(1_000);
        assert_eq!(t.view(1).at[0], 0.0, "where they were");
        t.run(6_000);
        assert_eq!(t.view(1).at[0], 10.0);
    }

    #[test]
    fn leaving_early_keeps_what_is_in_the_bag_and_dying_loses_it() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.act(0, &[ACT_ROB, 1]);
        t.run(20_000);
        t.put(0, 50.0, 5.0, 0);
        t.run(5_000);
        let v = t.view(0);
        assert_eq!(v.phase, PHASE_GETAWAY);
        assert!((900..=1100).contains(&v.take), "{}", v.take);
        t.who[0].dead = true;
        t.run(500);
        assert!(t.h.robbers().is_empty());
        assert_eq!(t.h.cash_of("Ana"), 0);
    }

    #[test]
    fn only_in_a_store_on_foot_and_off_duty() {
        let mut t = T::new(&["Ana"]);
        t.act(0, &[ACT_ROB, 0]);
        assert!(t.h.robbers().is_empty(), "in the street");
        let w = t.who[0].clone();
        t.h.save_store(&w, "Gas station");
        t.act(0, &[ACT_COP]);
        t.act(0, &[ACT_ROB, 0]);
        assert!(t.h.robbers().is_empty(), "police");
        t.act(0, &[ACT_QUIT]);
        t.put(0, 3.0, 0.0, F_VEHICLE);
        t.act(0, &[ACT_ROB, 0]);
        assert!(t.h.robbers().is_empty(), "in a car");
        t.put(0, 3.0, 0.0, 0);
        t.run(300);
        assert_eq!(t.view(0).flags & VF_CAN_ROB, VF_CAN_ROB);
        t.act(0, &[ACT_ROB, 0]);
        t.run(300);
        assert_eq!(t.view(0).title, "Gas station");
        t.h.gone(1, "Ana");
        t.who.clear();
        t.run(100);
        assert!(t.h.robbers().is_empty());
    }

    #[test]
    fn what_is_kept_reads_back() {
        let mut t = T::new(&["Ana"]);
        let w = t.who[0].clone();
        t.h.save_store(&w, "Corner shop on 5th");
        t.h.set_police_model(0x1234_5678_9ABC_DEF0);
        t.h.pay("bot of mine", 1234);
        let text = t.h.to_text();
        let mut h = Heist::default();
        h.load_text(&text);
        h.load_text("nonsense here");
        assert_eq!((h.to_text(), h.stores.clone()), (text, t.h.stores.clone()));
        assert_eq!(h.log, ["heist: not understood: nonsense here"]);
        assert_eq!(money(1_234_567), "$1,234,567");
    }
}
