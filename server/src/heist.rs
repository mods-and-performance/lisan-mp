//! Robberies and the police between players, done by hand as in the game itself: a player holds a gun on someone in a
//! store or empties its register, and that is a robbery. The others are asked whether to help or to respond as police.
//! Everyone carries what they took themselves until they have lost the police, the game's and the players'; then the
//! crew's safe cash is split evenly between all who did something. An arrest costs what the suspect carried.
//!
//! What a player did in their game (a threat, what they took, their stars) is their client's word; all the rest is
//! decided here. No socket and no clock of its own: `lib.rs` steps it. The rules in words: docs/HEIST.md.

use std::collections::{BTreeMap, BTreeSet, HashMap};

pub mod plan;

use vimp_proto::heist::*;
use vimp_proto::{Pose, F_VEHICLE};

/// Within this many metres of a saved store (across), and STORE_HEIGHT up or down, one is in it.
pub const STORE_RADIUS: f32 = 15.0;
const STORE_HEIGHT: f32 = 6.0;
/// In a building this near the place robbed: in that store.
const SAME_STORE_M: f32 = 40.0;
/// Nobody of the crew in the store for this long: they are on the run.
const LEFT_MS: u64 = 4_000;
/// Got away: no stars and no police player within COP_NEAR, for CLEAN_MS. Who never had a star may still get one (in
/// the recorded robberies it came 16 and 65 s after the deed): AWAY_M from the store for QUIET_MS then.
const COP_NEAR: f32 = 100.0;
const CLEAN_MS: u64 = 5_000;
const AWAY_M: f32 = 150.0;
const QUIET_MS: u64 = 60_000;
/// On the run this near someone of the crew, both in a car, for RIDE_MS: one drove the other, and has a part.
const RIDE_M: f32 = 4.0;
const RIDE_MS: f32 = 5_000.0;
/// No more than this from one thing taken.
const MAX_TAKE: u32 = 50_000;
/// What was taken stays gone this long: its spot pays nobody again, and who comes later is told.
const GONE_MS: u64 = 600_000;
const SPOT_M: f32 = 0.2;
/// Nobody holds a gun on someone further off than this.
const HOLD_M: f32 = 30.0;
/// Cash of one who went down: it lies there for DROP_MS, for the crew to pick up.
const DROP_MS: u64 = 120_000;
const DROP_M: f32 = 2.5;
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
/// The police who are after one of the crew are after the others too, this near to them.
const SHARE_M: f32 = 300.0;
/// After an arrest: no robbery for this long.
const JAIL_MS: u64 = 60_000;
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
    /// Their routing bucket: robberies, police and what was taken are of one bucket only.
    pub bucket: u32,
    /// Their crew (`crews.rs`), if any: crew mates on a robbery share it, and carry out plans together.
    pub crew: Option<u32>,
    /// The model of the car they sit in, if any.
    pub car: Option<u64>,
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
    stars: u8,
    /// Of those, what their own deeds brought (ACT_WANTED).
    earned: u8,
    cuffed_until: u64,
    jail_until: u64,
    /// The arrest of this player: how far it is, in ms of an officer beside a standing suspect.
    arrest: f32,
    sent: Option<View>,
    sent_at: u64,
    /// Where police last saw them, and when.
    seen: [f32; 3],
    seen_at: u64,
    /// Their routing bucket, as last said.
    bucket: u32,
    /// Their crew, as last said.
    crew: Option<u32>,
}

/// One of the crew.
#[derive(Default, Clone)]
struct Hand {
    /// Did something: threatened someone, took something, or drove.
    part: bool,
    carry: u32,
    stars: u8,
    had_stars: bool,
    /// Their own doing: only these are passed on to the others, or the crew would keep each other wanted for good.
    earned: u8,
    /// The most of another's stars already passed on to them: once for each rise.
    given: u8,
    /// How far they are from being clear, 0..1.
    away: f32,
    safe: bool,
    ride: f32,
}

struct Job {
    /// The routing bucket it happens in: only its players join, chase or hear of it.
    bucket: u32,
    at: [f32; 3],
    name: String,
    crew: BTreeMap<u16, Hand>,
    /// Cash of those who are clear.
    pot: u32,
    running: bool,
    last_empty_take: Option<u64>,
    empty_paid: u32,
    empty_since: Option<u64>,
    /// Cash on the ground: where, how much, until when.
    dropped: Vec<([f32; 3], u32, u64)>,
    /// The plan this is the hit of (`plan::Run::id`), if any.
    run: Option<u32>,
}

impl Job {
    fn total(&self) -> u32 {
        self.crew.values().fold(self.pot, |n, h| n.saturating_add(h.carry))
    }
}

/// A new store robbery the scripting layer may react to (dispatch feed, alerts).
#[derive(Clone, Debug, PartialEq)]
pub struct RobberyStarted {
    pub store: String,
    pub at: [f32; 3],
    pub suspect_id: u16,
    pub suspect_name: String,
    pub bucket: u32,
}

pub struct EmptyLimits {
    pub report: u32,
    pub cooldown_ms: u64,
    pub job: u32,
}

impl Default for EmptyLimits {
    fn default() -> Self {
        Self { report: 1_000, cooldown_ms: 1_000, job: 3_000 }
    }
}

#[derive(Default)]
pub struct Heist {
    pub empty_limits: EmptyLimits,
    all: BTreeMap<u16, One>,
    jobs: Vec<Job>,
    pub stores: Vec<Store>,
    /// What was taken: until when, in which bucket.
    gone: Vec<(Spot, u64, u32)>,
    pub(crate) cash: BTreeMap<String, u32>,
    // Preserve the legacy file when the HUD cache is backed by SQLite.
    pub(crate) legacy: Option<BTreeMap<String,u32>>,
    pub(crate) rewards: Vec<crate::economy::Operation>,
    tills: BTreeMap<[u32;3],(u64,u32)>,
    pub police_model: u64,
    last: u64,
    out: Vec<Mail>,
    /// The saved part changed (stores, money, the police car): the caller writes `to_text`.
    pub dirty: bool,
    pub log: Vec<String>,
    pub script_events: Vec<RobberyStarted>,
    /// The staged heists there are (`plan::Plan::parse_all`).
    pub plans: Vec<plan::Plan>,
    runs: Vec<plan::Run>,
    run_ids: u32,
    started: Vec<u32>,
    stopped: Vec<(u32, String)>,
    /// An inventory answers item checks (the database's): without one, plans with a prep_item stage do not start.
    pub items: bool,
    /// Item checks to make: (plan run, account, item); answered with `item_count`.
    item_checks: Vec<(u32, String, String)>,
    /// Server events for the scripts: name, msgpack arguments (heistStageStarted, heistEnded).
    pub events: Vec<(String, Vec<u8>)>,
}

fn flat(a: [f32; 3], b: [f32; 3]) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2)).sqrt()
}

fn dist(a: [f32; 3], b: [f32; 3]) -> f32 {
    ((a[0] - b[0]).powi(2) + (a[1] - b[1]).powi(2) + (a[2] - b[2]).powi(2)).sqrt()
}

/// The bucket of player `id` among `who`, if there.
fn by_bucket(who: &[Who], id: u16) -> Option<u32> {
    who.iter().find(|w| w.id == id).map(|w| w.bucket)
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

    /// To everyone of `bucket` but `but`.
    fn note_all(&mut self, but: &[u16], bucket: u32, tone: u8, strong: &str, rest: &str) {
        let ids: Vec<u16> = self.all.iter().filter(|(id, o)| !but.contains(id) && o.bucket == bucket).map(|(&id, _)| id).collect();
        for id in ids {
            self.note(id, tone, strong, rest);
        }
    }

    fn bucket(&self, id: u16) -> u32 {
        self.all.get(&id).map_or(0, |o| o.bucket)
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
            ROLE_COP => self.jobs.iter().any(|j| j.bucket == self.bucket(id)),
            _ => self.all.get(&id).is_some_and(|o| o.cuffed_until > self.last) || self.in_run(id),
        }
    }

    pub fn cash_of(&self, account: &str) -> u32 {
        self.cash.get(account).copied().unwrap_or(0)
    }

    fn pay(&mut self, account: &str, n: u32, wallet: crate::economy::Wallet) {
        if self.legacy.is_some() {
            if n > 0 {
                self.rewards.push(crate::economy::Operation {
                    player: account.into(), wallet, action: crate::economy::Action::Reward(n.into()),
                });
            }
            return;
        }
        let c = self.cash.entry(account.to_string()).or_insert(0);
        *c = c.saturating_add(n);
        self.dirty = true;
    }

    /// Whether a player who said they are inside (or is at a saved store) is on foot in the store robbed at `at`.
    fn in_job(&self, id: u16, p: &Pose, at: [f32; 3]) -> bool {
        let inside = self.all.get(&id).is_some_and(|o| o.inside) && flat(p.pos, at) <= SAME_STORE_M;
        p.flags & F_VEHICLE == 0 && (inside || in_store(p.pos, at))
    }

    /// The store saved here, if any: the nearest.
    fn store_at(&self, p: [f32; 3]) -> Option<&Store> {
        self.stores.iter().filter(|s| in_store(p, s.at)).min_by(|a, b| flat(p, a.at).total_cmp(&flat(p, b.at)))
    }

    /// How long until `id` may rob again after an arrest, if any.
    fn jailed(&self, id: u16, now: u64) -> Option<u64> {
        self.all.get(&id).map(|o| o.jail_until.saturating_sub(now)).filter(|&l| l > 0)
    }

    /// The robbery that what `w` did right now belongs to: theirs, the one in this store, or a new one.
    fn deed(&mut self, w: &Who, now: u64) -> Option<usize> {
        let pose = w.pose.filter(|p| !w.dead && p.flags & F_VEHICLE == 0)?;
        if self.role(w.id) == ROLE_COP || self.jailed(w.id, now).is_some() {
            return None;
        }
        // The hit of a plan: its own place, saved store or not.
        let planned = match self.job_of(w.id) {
            Some(j) => self.jobs[j].run.is_some().then_some(j),
            None => self.plan_deed(w, pose.pos),
        };
        let j = match planned {
            Some(j) => j,
            None => self.plain_deed(w, pose)?,
        };
        let (stars, earned) = self.all.get(&w.id).map_or((0, 0), |o| (o.stars, o.earned));
        let hand = self.jobs[j].crew.get_mut(&w.id).unwrap();
        // A new deed is a new reason to be after them.
        *hand = Hand { part: true, stars, earned, had_stars: stars > 0, away: 0.0, safe: false, ..hand.clone() };
        Some(j)
    }

    /// The robbery of a deed that is no plan's: theirs, the one in this store, or a new one.
    fn plain_deed(&mut self, w: &Who, pose: Pose) -> Option<usize> {
        if !self.all.get(&w.id).is_some_and(|o| o.inside) && self.store_at(pose.pos).is_none() {
            return None;
        }
        if self.legacy.is_some() {
            let store = self.store_at(pose.pos)?;
            if self.job_of(w.id).is_some_and(|j| self.jobs[j].at != store.at || self.jobs[j].running) {
                return None;
            }
        }
        let here = self.jobs.iter().position(|j| {
            j.bucket == w.bucket && j.run.is_none() && if self.legacy.is_some() {
                !j.running && self.store_at(pose.pos).is_some_and(|store| store.at == j.at)
            } else {
                flat(j.at, pose.pos) <= SAME_STORE_M
            }
        });
        let j = match (self.job_of(w.id), here) {
            (Some(j), _) => j,
            (None, Some(j)) => {
                self.jobs[j].crew.insert(w.id, Hand::default());
                self.log.push(format!("heist: {} (id {}) joins in at {}", w.name, w.id, self.jobs[j].name));
                j
            }
            (None, None) => self.begin(w, pose.pos),
        };
        Some(j)
    }

    fn begin(&mut self, w: &Who, p: [f32; 3]) -> usize {
        let (at, name) = self.store_at(p).map_or((p, "a store".to_string()), |s| (s.at, s.name.clone()));
        self.log.push(format!("heist: {} (id {}) robs {name} at {:.1} {:.1} {:.1}", w.name, w.id, at[0], at[1], at[2]));
        self.jobs.push(Job {
            bucket: w.bucket,
            at,
            name: name.clone(),
            crew: BTreeMap::from([(w.id, Hand::default())]),
            pot: 0,
            running: false,
            last_empty_take: None,
            empty_paid: 0,
            empty_since: None,
            dropped: Vec::new(),
            run: None,
        });
        self.note_all(&[w.id], w.bucket, TONE_POLICE, &w.name, &format!("is robbing {name}!"));
        self.script_events.push(RobberyStarted {
            store: name,
            at,
            suspect_id: w.id,
            suspect_name: w.name.clone(),
            bucket: w.bucket,
        });
        self.jobs.len() - 1
    }

    // No spots to deduplicate. Check before deed() can start a job or give someone a part.
    fn check_empty(&self, w: &Who, dollars: u32, now: u64) -> Result<(), &'static str> {
        let job = &self.jobs[self.job_of(w.id).ok_or("no job")?];
        if job.running || !job.crew[&w.id].part || !w.pose.is_some_and(|p| !w.dead && self.in_job(w.id, &p, job.at)) {
            return Err("not participating in store");
        }
        let limits = &self.empty_limits;
        if dollars > limits.report.min(MAX_TAKE) {
            return Err("report limit");
        }
        if job.last_empty_take.is_some_and(|last| now.saturating_sub(last) < limits.cooldown_ms) {
            return Err("cooldown");
        }
        if dollars > limits.job.saturating_sub(job.empty_paid) {
            return Err("job limit");
        }
        Ok(())
    }

    /// `w` took something: it goes from everyone's game, and what it was worth into their pocket.
    fn took(&mut self, w: &Who, dollars: u32, spots: &[Spot], now: u64) {
        let known = |s: &Spot| self.gone.iter().any(|(o, _, b)| *b == w.bucket && o.model == s.model && dist(o.at, s.at) < SPOT_M);
        let near = |s: &Spot| w.pose.is_some_and(|p| dist(p.pos, s.at) < 10.0);
        let new: Vec<Spot> = spots.iter().filter(|s| near(s) && !known(s)).copied().collect();
        // All of it taken before by someone else: their game had it still, but it pays only once.
        let again = !spots.is_empty() && new.is_empty();
        if !new.is_empty() {
            self.gone.extend(new.iter().map(|&s| (s, now + GONE_MS, w.bucket)));
            let to: Vec<u16> = self.all.iter().filter(|(id, o)| o.shows && **id != w.id && o.bucket == w.bucket).map(|(&id, _)| id).collect();
            for id in to {
                self.out.push((id, gone(&new)));
            }
        }
        if dollars == 0 || again {
            return;
        }
        if spots.is_empty() {
            if let Err(reason) = self.check_empty(w, dollars, now) {
                self.log.push(format!("heist: rejected empty take {} from id {} ({reason})", money(dollars), w.id));
                return;
            }
        }
        let Some(j) = self.deed(w, now) else {
            self.log.push(format!("heist: rejected take {} from id {} (ineligible)", money(dollars), w.id));
            return;
        };
        // One till per saved location, shared by all crews and both report formats.
        let mut dollars = dollars.min(MAX_TAKE);
        if self.legacy.is_some() {
            let key = self.jobs[j].at.map(f32::to_bits);
            let till = self.tills.entry(key).or_default();
            if now >= till.0 {
                *till = (now.saturating_add(GONE_MS), MAX_TAKE);
            }
            dollars = dollars.min(till.1);
            if dollars == 0 { return; }
            till.1 -= dollars;
        }
        if spots.is_empty() {
            self.jobs[j].last_empty_take = Some(now);
            self.jobs[j].empty_paid += dollars;
        }
        let hand = self.jobs[j].crew.get_mut(&w.id).unwrap();
        hand.carry = hand.carry.saturating_add(dollars);
        self.log.push(format!("heist: {} (id {}) took {}, carries {}", w.name, w.id, money(dollars), money(hand.carry)));
    }

    /// The robbery one would join: the nearest whose crew is still in the store.
    fn offer(&self, w: &Who) -> Option<usize> {
        let at = w.pose.map(|p| p.pos);
        let far = |&i: &usize| at.map_or(0.0, |p| flat(p, self.jobs[i].at));
        (0..self.jobs.len())
            .filter(|&i| !self.jobs[i].running && self.jobs[i].bucket == w.bucket && self.may_join(i, w))
            .min_by(|a, b| far(a).total_cmp(&far(b)))
    }

    /// What a player asked for (the body of its blob).
    pub fn act(&mut self, w: &Who, body: &[u8], now: u64) {
        let Some(&action) = body.first() else { return };
        let one = self.all.entry(w.id).or_default();
        one.bucket = w.bucket;
        one.crew = w.crew;
        match action {
            ACT_HELLO => {
                one.shows = true;
                one.sent = None;
                // What is gone already.
                let all: Vec<Spot> = self.gone.iter().filter(|g| g.2 == w.bucket).map(|(s, ..)| *s).collect();
                for some in all.chunks(MAX_SPOTS) {
                    self.out.push((w.id, gone(some)));
                }
            }
            ACT_INSIDE => one.inside = body.get(1) == Some(&1),
            ACT_THREATEN => {
                self.deed(w, now);
            }
            ACT_TAKE => {
                if let Some((dollars, spots)) = read_take(body) {
                    self.took(w, dollars, &spots, now);
                }
            }
            ACT_WANTED => {
                let stars = body.get(1).copied().unwrap_or(0).min(6);
                let earned = body.get(2).map_or(stars, |&e| e.min(stars));
                (one.stars, one.earned) = (stars, earned);
                if let Some(j) = self.job_of(w.id) {
                    let hand = self.jobs[j].crew.get_mut(&w.id).unwrap();
                    (hand.stars, hand.earned) = (stars, earned);
                    hand.had_stars |= stars > 0;
                }
            }
            ACT_POLICE_CAR => {
                let model = body.get(1..9).map_or(0, |b| u64::from_le_bytes(b.try_into().unwrap()));
                if model != 0 && self.police_model == 0 {
                    self.set_police_model(model);
                }
            }
            ACT_HOLD => {
                // To who is in a building: it is up to their game whether that is the same one.
                let near = |h: &Held| w.pose.is_some_and(|p| dist(p.pos, h.at) < HOLD_M);
                let Some(h) = read_hold(body).filter(|h| h.state == HELD_FREE || near(h)) else { return };
                let to = self.all.iter().filter(|(id, o)| **id != w.id && o.shows && o.inside && o.bucket == w.bucket).map(|(&id, _)| id);
                self.out.extend(to.map(|id| (id, held(w.id, &h))));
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

    fn help(&mut self, w: &Who, now: u64) {
        if self.role(w.id) == ROLE_ROBBER || w.dead {
            return;
        }
        let Some(j) = self.offer(w) else {
            self.note(w.id, TONE_BAD, "", "There is no robbery to help with.");
            return;
        };
        if let Some(left) = self.jailed(w.id, now) {
            self.note(w.id, TONE_BAD, "", &format!("You were just arrested: {}.", secs(left)));
            return;
        }
        self.all.entry(w.id).or_default().cop = false;
        let crew: Vec<u16> = self.jobs[j].crew.keys().copied().collect();
        let (stars, earned) = (self.all[&w.id].stars, self.all[&w.id].earned);
        self.jobs[j].crew.insert(w.id, Hand { stars, earned, had_stars: stars > 0, ..Hand::default() });
        self.log.push(format!("heist: {} (id {}) helps at {}", w.name, w.id, self.jobs[j].name));
        for id in crew {
            self.note(id, TONE_GOOD, &w.name, "is coming to help.");
        }
        self.note(w.id, TONE_INFO, "Robbery", "Hold a gun on someone, take cash or drive: who does nothing gets nothing.");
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
            self.note_all(&[w.id], w.bucket, TONE_POLICE, &w.name, "is police now.");
        } else {
            self.note(w.id, TONE_INFO, "", "Off duty.");
            self.note_all(&[w.id], w.bucket, TONE_INFO, &w.name, "is off duty.");
        }
    }

    /// Takes `id` out of job `j`, and gives what they carried.
    fn leave(&mut self, j: usize, id: u16) -> u32 {
        let had = self.jobs[j].crew.remove(&id).map_or(0, |h| h.carry);
        if let Some(o) = self.all.get_mut(&id) {
            o.arrest = 0.0;
            o.seen_at = 0;
        }
        had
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

    /// A player went to another routing bucket: out of their robbery (what they carried is lost, as when they leave),
    /// and their view is sent again. Police stay police, of the new bucket.
    pub fn moved(&mut self, id: u16, name: &str) {
        if let Some(j) = self.job_of(id) {
            self.leave(j, id);
            let crew: Vec<u16> = self.jobs[j].crew.keys().copied().collect();
            for c in crew {
                self.note(c, TONE_BAD, name, "is out of the robbery.");
            }
            self.note(id, TONE_INFO, "", "You are out of the robbery.");
        }
        if let Some(o) = self.all.get_mut(&id) {
            o.sent = None;
            o.arrest = 0.0;
            o.seen_at = 0;
        }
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
        // A server that stood still does not let anyone go or make an arrest in one go.
        let dt = now.saturating_sub(self.last).min(250) as f32;
        self.last = now;
        for w in who {
            let o = self.all.entry(w.id).or_default();
            o.bucket = w.bucket;
            o.crew = w.crew;
        }
        // Who is in another bucket than their robbery is out of it (set_player_bucket says so at once; this is in case).
        for j in 0..self.jobs.len() {
            let away: Vec<u16> = self.jobs[j].crew.keys().copied().filter(|id| by_bucket(who, *id).is_some_and(|b| b != self.jobs[j].bucket)).collect();
            for id in away {
                self.leave(j, id);
            }
        }
        let by: HashMap<u16, &Who> = who.iter().map(|w| (w.id, w)).collect();
        self.gone.retain(|(_, t, _)| *t > now);
        let cops: Vec<(u16, Pose, u32)> = who
            .iter()
            .filter(|w| !w.dead && self.role(w.id) == ROLE_COP)
            .filter_map(|w| Some((w.id, w.pose?, w.bucket)))
            .collect();
        let cops_of = |bucket: u32| -> Vec<(u16, Pose)> { cops.iter().filter(|c| c.2 == bucket).map(|c| (c.0, c.1)).collect() };
        for j in (0..self.jobs.len()).rev() {
            let jc = cops_of(self.jobs[j].bucket);
            self.fallen(j, &by, now);
            self.pick_up(j, &by, now);
            self.in_or_out(j, &by, now);
            self.share_stars(j, &by);
            self.run_away(j, &by, &jc, dt);
            self.arrests(j, &by, &jc, dt, now);
            self.settle(j, &by, now, who);
            if self.jobs[j].crew.is_empty() {
                let job = self.jobs.remove(j);
                self.log.push(format!("heist: {} is over", job.name));
            }
        }
        self.plans_step(now, who);
        for w in who {
            self.show(w, &by, &cops_of(w.bucket), now);
        }
        std::mem::take(&mut self.out)
    }

    /// Robbers who went down drop what they carried.
    fn fallen(&mut self, j: usize, by: &HashMap<u16, &Who>, now: u64) {
        let down: Vec<u16> = self.jobs[j].crew.keys().copied().filter(|id| by.get(id).is_none_or(|w| w.dead)).collect();
        for id in down {
            let had = self.leave(j, id);
            let Some(w) = by.get(&id) else { continue };
            let crew: Vec<u16> = self.jobs[j].crew.keys().copied().collect();
            match w.pose {
                Some(p) if had > 0 && !crew.is_empty() => {
                    self.jobs[j].dropped.push((p.pos, had, now + DROP_MS));
                    self.note(id, TONE_BAD, "You went down", &format!("and dropped {}.", money(had)));
                    for c in crew {
                        self.note(c, TONE_BAD, &w.name, &format!("went down: {} lies there, get it.", money(had)));
                    }
                }
                _ => self.note(id, TONE_BAD, "You went down", if had > 0 { "and lost the money." } else { "and are out of it." }),
            }
            self.log.push(format!("heist: {} (id {id}) went down with {}", w.name, money(had)));
        }
    }

    fn pick_up(&mut self, j: usize, by: &HashMap<u16, &Who>, now: u64) {
        let mut got = Vec::new();
        let Job { dropped, crew, .. } = &mut self.jobs[j];
        dropped.retain(|&(at, n, until)| {
            let near = |id: &u16| by.get(id).and_then(|w| w.pose).is_some_and(|p| p.flags & F_VEHICLE == 0 && dist(p.pos, at) < DROP_M);
            if let Some((&id, h)) = crew.iter_mut().find(|(id, _)| near(id)) {
                *h = Hand { part: true, carry: h.carry.saturating_add(n), safe: false, away: 0.0, ..h.clone() };
                got.push((id, n));
                return false;
            }
            now < until
        });
        for (id, n) in got {
            self.note(id, TONE_GOOD, &money(n), "picked up.");
        }
    }

    /// The crew is in the store, or has left it: with something, they are on the run; with nothing, it is over.
    fn in_or_out(&mut self, j: usize, by: &HashMap<u16, &Who>, now: u64) {
        let job = &self.jobs[j];
        if job.running {
            return;
        }
        let here = job.crew.keys().any(|id| by.get(id).and_then(|w| w.pose).is_some_and(|p| self.in_job(*id, &p, job.at)));
        let job = &mut self.jobs[j];
        if here {
            job.empty_since = None;
            return;
        }
        if now.saturating_sub(*job.empty_since.get_or_insert(now)) < LEFT_MS {
            return;
        }
        let lying: u32 = job.dropped.iter().map(|d| d.1).sum();
        let (total, name) = (job.total().saturating_add(lying), job.name.clone());
        job.running = true;
        let crew: Vec<u16> = job.crew.keys().copied().collect();
        if total == 0 {
            for id in crew {
                self.leave(j, id);
                self.note(id, TONE_INFO, "", "Out with nothing.");
            }
            return;
        }
        for &id in &crew {
            self.note(id, TONE_GOOD, &money(total), "taken. Lose the police, then it is shared.");
        }
        let bucket = self.jobs[j].bucket;
        self.note_all(&crew, bucket, TONE_POLICE, &name, &format!("was robbed of {}.", money(total)));
        self.log.push(format!("heist: {name}: {} taken, {} on the run", money(total), crew.len()));
    }

    /// Who is wanted brings the police on the crew beside them. Each then loses them in their own game.
    fn share_stars(&mut self, j: usize, by: &HashMap<u16, &Who>) {
        let earned: Vec<(u16, u8, Option<[f32; 3]>)> = self.jobs[j]
            .crew
            .iter()
            .filter(|(_, h)| h.earned > 0)
            .map(|(&id, h)| (id, h.earned, by.get(&id).and_then(|w| w.pose).map(|p| p.pos)))
            .collect();
        for (&id, h) in self.jobs[j].crew.iter_mut() {
            let others = || earned.iter().filter(|(o, ..)| *o != id);
            // All of it is over: the next star is a new one. Going out of reach and back is not.
            h.given = h.given.min(others().map(|e| e.1).max().unwrap_or(0));
            if h.safe {
                continue;
            }
            let Some(p) = by.get(&id).and_then(|w| w.pose) else { continue };
            let most = others().filter(|e| e.2.is_some_and(|o| dist(o, p.pos) <= SHARE_M)).map(|e| e.1).max().unwrap_or(0);
            if most <= h.given {
                continue;
            }
            h.given = most;
            if h.stars < most && self.all.get(&id).is_some_and(|o| o.shows) {
                self.out.push((id, vec![MSG_WANTED, most]));
            }
        }
    }

    fn run_away(&mut self, j: usize, by: &HashMap<u16, &Who>, cops: &[(u16, Pose)], dt: f32) {
        // A plan's getaway ends at its drop-off.
        let drop = self.drop_of(j);
        let job = &mut self.jobs[j];
        if !job.running {
            return;
        }
        let at: Vec<(u16, Pose)> = job.crew.keys().filter_map(|&id| Some((id, by.get(&id)?.pose?))).collect();
        let mut clear = Vec::new();
        for (id, p) in &at {
            let h = job.crew.get_mut(id).unwrap();
            let beside = |(o, q): &(u16, Pose)| o != id && q.flags & F_VEHICLE != 0 && dist(p.pos, q.pos) < RIDE_M;
            if p.flags & F_VEHICLE != 0 && at.iter().any(beside) {
                h.ride += dt;
                h.part |= h.ride >= RIDE_MS;
            }
            if h.safe {
                continue;
            }
            let hunted = cops.iter().any(|(_, c)| dist(c.pos, p.pos) < COP_NEAR);
            if let Some((at, radius, hold)) = drop {
                let rate = dt / hold.max(1) as f32;
                if h.stars > 0 || hunted {
                    h.away = 0.0;
                } else if dist(p.pos, at) <= radius {
                    h.away += rate;
                } else {
                    h.away = (h.away - rate).max(0.0);
                }
            } else if h.stars > 0 {
                h.away = 0.0;
            } else if hunted || (!h.had_stars && flat(p.pos, job.at) < AWAY_M) {
                h.away = (h.away - dt / CLEAN_MS as f32).max(0.0);
            } else {
                h.away += dt / if h.had_stars { CLEAN_MS } else { QUIET_MS } as f32;
            }
            if h.away >= 1.0 {
                h.safe = true;
                let had = std::mem::take(&mut h.carry);
                job.pot = job.pot.saturating_add(had);
                clear.push((*id, had));
            }
        }
        let left = job.crew.values().any(|h| !h.safe);
        for (id, had) in clear {
            let w = by[&id];
            self.log.push(format!("heist: {} (id {id}) is clear with {}", w.name, money(had)));
            if left {
                let head = if drop.is_some() { "You made the drop" } else { "You lost them" };
                self.note(id, TONE_GOOD, head, "The cash is shared once the rest are clear.");
                let others: Vec<u16> = self.jobs[j].crew.keys().copied().filter(|&o| o != id).collect();
                for o in others {
                    self.note(o, TONE_GOOD, &w.name, "lost the police.");
                }
            }
        }
    }

    /// All who are left are clear: the pot, evenly between those who did something, and their crew mates on the job (the
    /// kept crews of `crews.rs`). A plan's adds its payout.
    fn settle(&mut self, j: usize, by: &HashMap<u16, &Who>, now: u64, who: &[Who]) {
        let job = &self.jobs[j];
        if !job.running || job.crew.is_empty() || job.crew.values().any(|h| !h.safe) {
            return;
        }
        let crew_of = |id: &u16| by.get(id).and_then(|w| w.crew);
        let crews: BTreeSet<u32> = job.crew.iter().filter(|(_, h)| h.part).filter_map(|(id, _)| crew_of(id)).collect();
        let shares = |id: &u16| job.crew[id].part || crew_of(id).is_some_and(|c| crews.contains(&c));
        let (part, none): (Vec<u16>, Vec<u16>) = job.crew.keys().copied().partition(shares);
        let name = job.name.clone();
        let pot = job.pot.saturating_add(self.plan_paid(j, job.pot));
        self.plan_payout(j, now, who);
        let share = pot / part.len().max(1) as u32;
        for &id in &none {
            self.leave(j, id);
            self.note(id, TONE_INFO, "No share:", "you took no part in it.");
        }
        for &id in &part {
            self.leave(j, id);
            let w = by[&id];
            self.pay(&w.account, share, crate::economy::Wallet::Dirty);
            let split = if part.len() > 1 { format!(": {} split {} ways", money(pot), part.len()) } else { String::new() };
            self.note(id, TONE_GOOD, "You got away", &format!("with {}{split}.", money(share)));
            self.log.push(format!("heist: {} (id {id}) got away with {} of {}", w.name, money(share), money(pot)));
        }
        if pot > 0 {
            let but = [part, none].concat();
            let bucket = self.jobs[j].bucket;
            self.note_all(&but, bucket, TONE_INFO, &name, &format!("the robbers got away with {}.", money(pot)));
        }
    }

    fn arrests(&mut self, j: usize, by: &HashMap<u16, &Who>, cops: &[(u16, Pose)], dt: f32, now: u64) {
        let crew: Vec<u16> = self.jobs[j].crew.iter().filter(|(_, h)| !h.safe).map(|(&id, _)| id).collect();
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
            // What they carried themselves; the others keep theirs.
            let had = self.leave(j, id);
            let cop = near.unwrap().0;
            let (who, officer) = (by[&id], by[&cop]);
            let pay = (had / 2).max(ARREST_PAY);
            // A minimum bounty must not mint money from an empty till.
            let pay = if self.legacy.is_some() { pay.min(had) } else { pay };
            self.pay(&officer.account, pay, crate::economy::Wallet::Cash);
            self.note(id, TONE_BAD, "Busted", &format!("{} arrested you. {} gone.", officer.name, money(had)));
            self.note(cop, TONE_GOOD, &format!("You arrested {}", who.name), &format!("and earned {}.", money(pay)));
            let bucket = self.jobs[j].bucket;
            self.note_all(&[id, cop], bucket, TONE_POLICE, &officer.name, &format!("arrested {}.", who.name));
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
                let hand = &job.crew[&w.id];
                v.crew = job.crew.len().min(255) as u8;
                v.take = job.total();
                v.carry = hand.carry;
                v.title = job.name.clone();
                v.at = job.at;
                if job.running {
                    v.phase = PHASE_GETAWAY;
                    v.progress = (hand.away * 100.0).min(100.0) as u8;
                    if hand.safe {
                        v.flags |= VF_SAFE;
                        let slow = job.crew.iter().find(|(_, h)| !h.safe).and_then(|(id, _)| by.get(id));
                        v.title = slow.map_or(String::new(), |w| w.name.clone());
                    }
                } else {
                    v.phase = PHASE_ROBBING;
                    v.flags |= VF_PLACE;
                }
                if let Some((at, ..)) = self.drop_of(self.job_of(w.id).unwrap()).filter(|_| job.running && !hand.safe) {
                    v.at = at;
                    v.flags |= VF_PLACE | VF_DROP;
                }
                // Cash on the ground comes before all else.
                if let Some(d) = job.dropped.first() {
                    v.at = d.0;
                    v.flags = (v.flags | VF_PLACE) & !VF_DROP;
                }
                if pos.is_some_and(|p| cops.iter().any(|(_, c)| dist(c.pos, p) < COP_NEAR)) {
                    v.flags |= VF_HEAT;
                }
            }
            ROLE_COP => {
                // The nearest suspect, as police know of them.
                let mut best: Option<(f32, u16, usize)> = None;
                for (j, job) in self.jobs.iter().enumerate().filter(|(_, job)| job.bucket == w.bucket) {
                    for (&id, _) in job.crew.iter().filter(|(_, h)| !h.safe) {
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
                    v.take = job.total();
                    v.carry = job.crew[&id].carry;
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
            _ if role == ROLE_CIV && self.prep_view(w).is_some() => {
                let (title, at) = self.prep_view(w).unwrap();
                v.phase = PHASE_PREP;
                v.title = title;
                if let Some(at) = at {
                    v.at = at;
                    v.flags |= VF_PLACE;
                }
            }
            _ => {
                if let Some(j) = self.offer(w) {
                    let job = &self.jobs[j];
                    v.phase = PHASE_ROBBING;
                    v.flags |= VF_OFFER | VF_PLACE;
                    v.crew = job.crew.len().min(255) as u8;
                    v.take = job.total();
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
        for (who, n) in self.legacy.as_ref().unwrap_or(&self.cash) {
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
                bucket: 0,
                crew: None,
                car: None,
            };
            let mut t = T { h: Heist::default(), who: names.iter().enumerate().map(one).collect(), now: 1000, got: Vec::new() };
            for i in 0..names.len() {
                t.act(i, &[ACT_HELLO]);
            }
            t
        }
        /// In a building, with a gun on someone.
        fn threaten(&mut self, i: usize) {
            self.act(i, &[ACT_INSIDE, 1]);
            self.act(i, &[ACT_THREATEN]);
        }
        /// Takes the cash at `x` (z: which pile).
        fn take(&mut self, i: usize, dollars: u32, x: f32, z: f32) {
            self.act(i, &take(dollars, &[Spot { model: 7, at: [x, 0.0, z] }]));
        }
        fn out(&mut self, i: usize, x: f32) {
            self.act(i, &[ACT_INSIDE, 0]);
            self.put(i, x, 5.0, 0);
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
    fn database_till_is_shared_across_reports_and_jobs() {
        let mut t = T::new(&["A","B"]);
        t.h.legacy = Some(BTreeMap::new());
        t.threaten(0);
        t.take(0, 100, 0.0, 0.0);
        assert!(t.h.jobs.is_empty());
        t.h.save_store(&t.who[0], "Shop");
        t.take(0, MAX_TAKE - 5, 0.0, 1.0);
        t.threaten(1);
        t.act(1, &take(100, &[]));
        assert_eq!(t.h.jobs[0].crew[&2].carry, 5);
        t.h.jobs.clear();
        t.take(1, 100, 0.0, 3.0);
        assert_eq!(t.h.jobs[0].crew[&2].carry, 0);
    }

    #[test]
    fn settlement_queues_dirty_money_instead_of_editing_legacy_cash() {
        let mut t = T::new(&["Ana"]);
        t.h.legacy = Some(BTreeMap::new());
        t.h.save_store(&t.who[0], "Shop");
        t.take(0, 100, 1.0, 0.0);
        t.out(0, 200.0);
        t.run(100_000);
        assert_eq!(t.h.cash_of("Ana"), 0);
        assert!(matches!(t.h.rewards.as_slice(), [crate::economy::Operation {
            player, wallet: crate::economy::Wallet::Dirty, action: crate::economy::Action::Reward(100),
        }] if player == "Ana"));
    }

    #[test]
    fn empty_take_cannot_start_a_job() {
        let mut t = T::new(&["Ana"]);
        t.act(0, &[ACT_INSIDE, 1]);
        t.act(0, &take(150, &[]));
        assert!(t.h.jobs.is_empty());
        assert!(t.h.log.last().unwrap().contains("$150"));
    }

    #[test]
    fn oversized_empty_take_is_rejected_in_full() {
        let mut t = T::new(&["Ana"]);
        t.threaten(0);
        t.act(0, &take(1001, &[]));
        assert_eq!(t.h.jobs[0].total(), 0);
        t.act(0, &take(1000, &[]));
        assert_eq!(t.h.jobs[0].total(), 1000);
    }

    #[test]
    fn empty_take_cooldown_is_shared_by_the_crew() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.threaten(0);
        t.threaten(1);
        t.act(0, &take(150, &[]));
        t.now += 999;
        t.act(0, &take(150, &[]));
        t.act(1, &take(150, &[]));
        assert_eq!(t.h.jobs[0].total(), 150);
        t.now += 1;
        t.act(1, &take(150, &[]));
        assert_eq!(t.h.jobs[0].total(), 300);
    }

    #[test]
    fn empty_take_budget_is_per_job() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.threaten(0);
        t.threaten(1);
        for i in 0..3 {
            t.act(i % 2, &take(1000, &[]));
            t.run(1000);
        }
        t.act(1, &take(1, &[]));
        assert_eq!(t.h.jobs[0].total(), 3000);
    }

    #[test]
    fn bot_can_take_five_times_four_seconds_apart() {
        let mut t = T::new(&["Bot"]);
        t.threaten(0);
        for n in 1..=5 {
            t.act(0, &take(150, &[]));
            assert_eq!(t.h.jobs[0].total(), n * 150);
            t.run(4000);
        }
    }

    #[test]
    fn empty_take_requires_an_active_part_inside_the_store() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.threaten(0);
        t.act(1, &[ACT_INSIDE, 1]);
        t.act(1, &take(150, &[]));
        assert_eq!(t.h.jobs[0].crew.len(), 1);
        t.h.jobs[0].crew.insert(2, Hand::default());
        t.act(1, &take(150, &[]));
        t.out(0, 100.0);
        t.act(0, &take(150, &[]));
        t.put(0, 0.0, 0.0, 0);
        t.act(0, &[ACT_INSIDE, 1]);
        t.h.jobs[0].running = true;
        t.act(0, &take(150, &[]));
        assert_eq!(t.h.jobs[0].total(), 0);
    }

    #[test]
    fn who_one_holds_is_told_to_the_others_in_a_building() {
        let mut t = T::new(&["Ana", "Beto", "Carla"]);
        t.threaten(0);
        t.act(1, &[ACT_INSIDE, 1]);
        t.run(300);
        t.got.clear();
        let h = Held { state: HELD_HELD, token: 1, model: 9, at: [3.0, 1.0, 0.0] };
        t.act(0, &hold(&h));
        t.act(0, &hold(&Held { at: [500.0, 0.0, 0.0], ..h }));
        t.act(0, &hold(&Held { state: HELD_FREE, at: [500.0, 0.0, 0.0], ..h }));
        t.run(100);
        let got: Vec<_> = t.got.iter().filter_map(|(to, b)| read_held(b).map(|(by, h)| (*to, by, h.state))).collect();
        assert_eq!(got, [(2, 1, HELD_HELD), (2, 1, HELD_FREE)], "not to the holder, nor to who is in the street");
    }

    #[test]
    fn beginning_a_robbery_queues_a_script_event() {
        let mut t = T::new(&["Ana"]);
        t.put(0, 1.0, 1.0, 0);
        t.act(0, &[ACT_INSIDE, 1]);
        t.act(0, &[ACT_THREATEN]);
        assert_eq!(t.h.script_events.len(), 1);
        assert_eq!(t.h.script_events[0].suspect_name, "Ana");
        t.act(0, &[ACT_THREATEN]);
        assert_eq!(t.h.script_events.len(), 1, "joining an existing robbery does not re-fire");
    }

    #[test]
    fn a_threat_is_a_robbery_and_the_cash_is_ours_once_the_stars_are_gone() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.put(1, 500.0, 0.0, 0);
        t.act(0, &[ACT_THREATEN]);
        t.run(300);
        assert!(t.h.robbers().is_empty(), "in the street");
        t.threaten(0);
        t.run(300);
        assert_eq!((t.view(0).role, t.view(0).phase), (ROLE_ROBBER, PHASE_ROBBING));
        assert_eq!(t.view(1).flags & VF_OFFER, VF_OFFER);
        assert!(t.notes(1).contains("Ana is robbing a store!"), "{}", t.notes(1));
        t.run(60_000);
        assert_eq!((t.view(0).phase, t.view(0).take), (PHASE_ROBBING, 0), "standing there pays nothing");
        t.take(0, 300, 1.0, 0.0);
        t.take(0, 120, 1.0, 0.5);
        t.run(300);
        assert_eq!((t.view(0).take, t.view(0).carry), (420, 420));
        t.act(0, &[ACT_WANTED, 3]);
        t.out(0, 60.0);
        t.run(5_000);
        assert_eq!(t.view(0).phase, PHASE_GETAWAY);
        assert_eq!(t.view(1).flags & VF_OFFER, 0, "too late to help");
        t.put(0, 2000.0, 5.0, 0);
        t.run(90_000);
        assert_eq!(t.h.cash_of("Ana"), 0, "still wanted");
        t.act(0, &[ACT_WANTED, 0]);
        t.run(4_500);
        assert_eq!(t.h.cash_of("Ana"), 0);
        t.run(1_000);
        assert_eq!(t.h.cash_of("Ana"), 420);
        assert_eq!((t.view(0).role, t.view(0).cash), (ROLE_CIV, 420));
        assert!(t.notes(1).contains("the robbers got away with $420"), "{}", t.notes(1));
    }

    #[test]
    fn who_never_had_a_star_has_to_stay_away_a_while() {
        let mut t = T::new(&["Ana"]);
        t.threaten(0);
        t.take(0, 100, 1.0, 0.0);
        t.out(0, 60.0);
        t.run(100_000);
        assert_eq!(t.h.cash_of("Ana"), 0, "near the store");
        t.put(0, 200.0, 5.0, 0);
        t.run(59_000);
        assert_eq!(t.h.cash_of("Ana"), 0);
        // The star comes late after all.
        t.act(0, &[ACT_WANTED, 1]);
        t.run(1_500);
        assert_eq!((t.h.cash_of("Ana"), t.view(0).progress), (0, 0));
        t.act(0, &[ACT_WANTED, 0]);
        t.run(5_500);
        assert_eq!(t.h.cash_of("Ana"), 100);
    }

    #[test]
    fn one_threatens_one_takes_and_they_split_it_when_both_are_clear() {
        let mut t = T::new(&["Ana", "Beto", "Caro"]);
        t.put(2, 500.0, 0.0, 0);
        t.threaten(0);
        // Beto just empties the register in there: that makes him one of them. Caro says she helps and never does.
        t.act(1, &[ACT_INSIDE, 1]);
        t.take(1, 900, 1.0, 0.0);
        t.act(2, &[ACT_HELP]);
        t.run(300);
        assert_eq!((t.view(0).carry, t.view(0).take, t.view(0).crew), (0, 900, 3));
        for i in 0..2 {
            t.act(i, &[ACT_WANTED, 2]);
            t.out(i, 400.0 + 300.0 * i as f32);
        }
        t.run(6_000);
        t.act(1, &[ACT_WANTED, 0]);
        t.run(70_000);
        let v = t.view(1);
        assert_eq!((v.flags & VF_SAFE, v.title.as_str(), t.h.cash_of("Beto")), (VF_SAFE, "Ana", 0), "waits for Ana");
        t.act(0, &[ACT_WANTED, 0]);
        t.run(6_000);
        assert_eq!((t.h.cash_of("Ana"), t.h.cash_of("Beto"), t.h.cash_of("Caro")), (450, 450, 0));
        assert!(t.notes(2).contains("No share") && t.notes(0).contains("$900 split 2 ways"), "{}", t.notes(0));
        assert!(t.h.robbers().is_empty());
    }

    #[test]
    fn one_wanted_brings_the_police_on_the_others_once() {
        let given = |t: &T, i: u16| {
            t.got.iter().filter(|(id, b)| *id == i && b[0] == MSG_WANTED).map(|(_, b)| b[1]).collect::<Vec<_>>()
        };
        let mut t = T::new(&["Ana", "Beto", "Caro", "Dani"]);
        for i in 0..3 {
            t.threaten(i);
        }
        t.take(0, 900, 1.0, 0.0);
        t.put(2, 900.0, 0.0, 0);
        t.act(0, &[ACT_WANTED, 2, 2]);
        t.run(1_000);
        assert_eq!((given(&t, 1), given(&t, 2), given(&t, 4)), (vec![], vec![2], vec![]), "not who has them, nor who is in no crew");
        assert_eq!(given(&t, 3), [], "far away");
        // Beto's game has them now: not his doing, so it does not go back to Ana.
        t.act(1, &[ACT_WANTED, 2, 0]);
        t.act(0, &[ACT_WANTED, 0, 0]);
        t.run(1_000);
        assert_eq!(given(&t, 1), []);
        // Ana is wanted again, and for more; then Beto loses his while she has hers: no second time.
        t.act(0, &[ACT_WANTED, 3, 3]);
        t.run(500);
        t.act(1, &[ACT_WANTED, 3, 0]);
        t.act(1, &[ACT_WANTED, 0, 0]);
        t.run(1_000);
        assert_eq!(given(&t, 2), [2, 3]);
        // Both at once: each has their own, nothing is sent, and it all ends.
        t.act(1, &[ACT_WANTED, 3, 3]);
        t.run(500);
        assert_eq!((given(&t, 1), given(&t, 2)), (vec![], vec![2, 3]));
        for i in 0..3 {
            t.act(i, &[ACT_WANTED, 0, 0]);
            t.out(i, 2000.0 + 400.0 * i as f32);
        }
        t.run(80_000);
        assert!(t.h.robbers().is_empty(), "everyone got away");
    }

    #[test]
    fn who_drives_the_getaway_has_a_part() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.put(1, 100.0, 0.0, 0);
        t.threaten(0);
        t.take(0, 1000, 1.0, 0.0);
        t.act(1, &[ACT_HELP]);
        t.act(0, &[ACT_WANTED, 1]);
        t.act(0, &[ACT_INSIDE, 0]);
        t.put(0, 300.0, 20.0, F_VEHICLE);
        t.put(1, 301.0, 20.0, F_VEHICLE);
        t.run(12_000);
        t.act(0, &[ACT_WANTED, 0]);
        t.run(70_000);
        assert_eq!((t.h.cash_of("Ana"), t.h.cash_of("Beto")), (500, 500));
    }

    #[test]
    fn what_one_took_is_gone_for_all_and_pays_once() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.threaten(0);
        t.take(0, 300, 1.0, 0.0);
        t.run(100);
        let told = |t: &T, i: u16| t.got.iter().filter(|(id, _)| *id == i).filter_map(|(_, b)| read_gone(b)).flatten().count();
        assert_eq!((told(&t, 1), told(&t, 2)), (0, 1));
        t.threaten(1);
        t.take(1, 300, 1.1, 0.0);
        t.take(1, 100, 2.0, 0.0);
        t.take(1, 50, 90.0, 0.0); // far from where he is: not his to say
        t.run(300);
        assert_eq!((t.view(1).carry, t.view(1).take), (100, 400));
        assert_eq!(told(&t, 1), 1);
        // One who comes later is told all of it.
        t.act(1, &[ACT_HELLO]);
        t.run(100);
        assert_eq!(told(&t, 2), 3);
        // A thing that was no cash goes too, and is no robbery.
        let mut t = T::new(&["Ana", "Beto"]);
        t.act(0, &[ACT_INSIDE, 1]);
        t.take(0, 0, 1.0, 0.0);
        t.run(300);
        assert!(t.h.robbers().is_empty() && told(&t, 2) == 1);
    }

    #[test]
    fn who_goes_down_drops_the_cash_and_the_other_gets_it() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.threaten(0);
        t.threaten(1);
        t.put(1, 20.0, 0.0, 0);
        t.take(0, 700, 1.0, 0.0);
        t.run(300);
        t.who[0].dead = true;
        t.run(300);
        assert_eq!((t.h.robbers().len(), t.view(1).take, t.view(1).carry), (1, 0, 0));
        assert!(t.notes(1).contains("$700 lies there"), "{}", t.notes(1));
        t.put(1, 1.0, 0.0, 0);
        t.run(300);
        assert_eq!(t.view(1).carry, 700);
        t.who[1].dead = true;
        t.run(300);
        assert!(t.h.robbers().is_empty());
        assert_eq!(t.h.cash_of("Ana") + t.h.cash_of("Beto"), 0);
    }

    #[test]
    fn police_arrest_who_stands_and_who_runs_with_them_behind() {
        let mut t = T::new(&["Ana", "Beto", "Caro"]);
        t.act(1, &[ACT_COP]);
        t.put(1, 60.0, 0.0, 0);
        t.threaten(0);
        t.take(0, 2000, 1.0, 0.0);
        t.threaten(2);
        t.take(2, 600, 1.0, 1.0);
        t.run(300);
        let v = t.view(1);
        assert_eq!((v.role, v.suspect, v.title.as_str(), v.carry), (ROLE_COP, 1, "Ana", 2000));
        t.put(2, 20.0, 0.0, 0);
        // In the car beside them: no arrest.
        t.put(1, 2.0, 0.0, F_VEHICLE);
        t.run(5_000);
        assert_eq!(t.h.robbers().len(), 2);
        t.put(1, 2.0, 0.0, 0);
        t.run(2_000);
        assert!(t.view(1).progress > 50);
        t.run(1_500);
        assert_eq!(t.h.robbers().len(), 1);
        assert_eq!(t.view(0).flags & VF_CUFFED, VF_CUFFED);
        assert!(t.h.busy(1), "no /tp with the hands up");
        assert_eq!((t.h.cash_of("Beto"), t.h.cash_of("Ana")), (1000, 0));
        assert!(t.notes(0).contains("Beto arrested you. $2,000 gone"), "{}", t.notes(0));
        assert_eq!((t.view(2).carry, t.view(2).take), (600, 600), "the other keeps theirs");
        t.threaten(0);
        assert_eq!(t.h.robbers().len(), 1, "just arrested");
        t.act(2, &[ACT_QUIT]);
        // Running, with the officer right behind: twice as long.
        t.run(JAIL_MS);
        t.threaten(0);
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
        t.threaten(0);
        t.take(0, 800, 1.0, 0.0);
        t.act(0, &[ACT_WANTED, 1]);
        t.act(0, &[ACT_INSIDE, 0]);
        t.put(0, 400.0, 15.0, F_VEHICLE);
        t.run(5_000);
        t.act(0, &[ACT_WANTED, 0]);
        t.put(1, 401.0, 0.0, 0);
        t.run(30_000);
        assert_eq!(t.h.robbers().len(), 1);
        assert_eq!(t.view(0).flags & VF_HEAT, VF_HEAT);
        t.put(1, 900.0, 0.0, 0);
        t.run(6_000);
        assert_eq!(t.h.cash_of("Ana"), 800);
    }

    #[test]
    fn far_suspects_are_seen_now_and_then() {
        let mut t = T::new(&["Ana", "Beto"]);
        t.act(1, &[ACT_COP]);
        t.put(1, 1000.0, 0.0, 0);
        t.threaten(0);
        t.run(1_000);
        t.put(0, 10.0, 0.0, 0);
        t.run(1_000);
        assert_eq!(t.view(1).at[0], 0.0, "where they were");
        t.run(6_000);
        assert_eq!(t.view(1).at[0], 10.0);
    }

    #[test]
    fn leaving_with_nothing_ends_it_and_police_do_not_rob() {
        let mut t = T::new(&["Ana"]);
        t.threaten(0);
        t.out(0, 60.0);
        t.run(5_000);
        assert!(t.h.robbers().is_empty() && t.notes(0).contains("Out with nothing"), "{}", t.notes(0));
        t.put(0, 0.0, 0.0, 0);
        t.act(0, &[ACT_COP]);
        t.threaten(0);
        t.take(0, 500, 1.0, 0.0);
        assert!(t.h.robbers().is_empty(), "police");
        t.act(0, &[ACT_QUIT]);
        t.put(0, 3.0, 0.0, F_VEHICLE);
        t.act(0, &[ACT_THREATEN]);
        assert!(t.h.robbers().is_empty(), "in a car");
        t.put(0, 3.0, 0.0, 0);
        t.act(0, &[ACT_INSIDE, 0]);
        let w = t.who[0].clone();
        t.h.save_store(&w, "Gas station");
        t.act(0, &[ACT_THREATEN]);
        t.run(300);
        assert_eq!(t.view(0).title, "Gas station");
        for model in [5u64, 6] {
            let mut b = vec![ACT_POLICE_CAR];
            b.extend_from_slice(&model.to_le_bytes());
            t.act(0, &b);
        }
        assert_eq!(t.h.police_model, 5, "the first one seen");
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
        t.h.pay("bot of mine", 1234, crate::economy::Wallet::Cash);
        let text = t.h.to_text();
        let mut h = Heist::default();
        h.load_text(&text);
        h.load_text("nonsense here");
        assert_eq!((h.to_text(), h.stores.clone()), (text, t.h.stores.clone()));
        assert_eq!(h.log, ["heist: not understood: nonsense here"]);
        assert_eq!(money(1_234_567), "$1,234,567");
    }

    #[test]
    fn robberies_police_and_what_is_taken_are_of_one_bucket() {
        let mut t = T::new(&["Ana", "Beto", "Carla", "Dora"]);
        t.who[0].bucket = 1;
        t.who[2].bucket = 1;
        for i in 0..4 {
            t.act(i, &[ACT_INSIDE, 0]);
        }
        t.act(1, &[ACT_COP]);
        t.threaten(0);
        t.take(0, 500, 1.0, 0.0);
        // Dora, bucket 0, in the same store: a robbery of her own, not Ana's.
        t.threaten(3);
        t.run(500);
        assert!(t.notes(2).contains("Ana is robbing") && !t.notes(2).contains("Dora"), "{}", t.notes(2));
        assert!(t.notes(1).contains("Dora is robbing") && !t.notes(1).contains("Ana"), "{}", t.notes(1));
        assert!(!t.notes(0).contains("police now") && !t.notes(0).contains("Dora"), "{}", t.notes(0));
        assert!(t.got.iter().any(|(id, b)| *id == 3 && read_gone(b).is_some()));
        assert!(!t.got.iter().any(|(id, b)| *id == 2 && read_gone(b).is_some()));
        assert_eq!(t.view(1).suspect, 4, "police chase their own bucket's robber");
        assert_eq!(t.view(0).crew, 1);
        // Taken in bucket 1 is still there in bucket 0.
        t.take(3, 300, 1.0, 0.0);
        assert_eq!(t.h.jobs.iter().find(|j| j.bucket == 0).unwrap().total(), 300);
        // Ana to bucket 0: out of hers.
        t.h.moved(1, "Ana");
        t.who[0].bucket = 0;
        t.run(100);
        assert!(!t.h.robbers().contains(&1));
        assert!(t.notes(0).contains("out of the robbery"), "{}", t.notes(0));
    }

    fn kinds(h: &Heist) -> Vec<String> {
        let word = |b: &[u8], k: &str| b.windows(k.len()).any(|w| w == k.as_bytes());
        h.events
            .iter()
            .map(|(n, b)| {
                let k = ["prep_car", "prep_item", "hit", "getaway", "payout", "failed", "stopped", "paid"].into_iter().find(|k| word(b, k));
                format!("{n}:{}", k.unwrap_or("?"))
            })
            .collect()
    }

    const BANK: &str = "plan Bank job
crew 2
stage prep_car model=0x1234 at=100,0,0 radius=10 time=600
stage hit at=0,0,0 time=300
stage getaway at=1000,0,0 radius=20 hold=10
stage payout bonus=5000
end
plan Drill
stage prep_item item=drill time=30
stage hit at=0,0,0
stage getaway at=500,0,0
end";

    fn planned(names: &[&str]) -> T {
        let mut t = T::new(names);
        t.h.plans = plan::Plan::parse_all(BANK).0;
        t
    }

    #[test]
    fn crew_mates_on_the_job_share_and_others_who_did_nothing_do_not() {
        let mut t = T::new(&["Ana", "Beto", "Caro"]);
        t.who[0].crew = Some(7);
        t.who[1].crew = Some(7);
        t.threaten(0);
        t.take(0, 900, 1.0, 0.0);
        // Beto (her crew) and Caro (none) come to help and never do a thing.
        t.act(1, &[ACT_HELP]);
        t.act(2, &[ACT_HELP]);
        t.out(0, 400.0);
        for i in 1..3 {
            t.put(i, 600.0 + 100.0 * i as f32, 0.0, 0);
        }
        t.run(70_000);
        assert_eq!((t.h.cash_of("Ana"), t.h.cash_of("Beto"), t.h.cash_of("Caro")), (450, 450, 0));
        assert!(t.notes(2).contains("No share"), "{}", t.notes(2));
    }

    #[test]
    fn a_staged_heist_goes_stage_by_stage_and_pays_through_the_economy() {
        let mut t = planned(&["Ana", "Beto", "Caro", "Dora"]);
        t.h.legacy = Some(BTreeMap::new());
        for i in 0..2 {
            t.who[i].crew = Some(1);
        }
        t.act(2, &[ACT_COP]);
        t.put(2, 3000.0, 0.0, 0);
        let ana = t.who[0].clone();
        assert!(t.h.plan_start(&ana, "bank", 1, "Dons", 1, t.now).unwrap_err().contains("crew of 2"));
        assert_eq!(t.h.plan_start(&ana, "bank", 1, "Dons", 2, t.now).unwrap(), "Bank job is on.");
        assert!(t.h.plan_start(&ana, "drill", 1, "Dons", 2, t.now).is_err(), "one at a time");
        t.run(300);
        assert!(t.notes(1).contains("Bank job 1/4 Get the car"), "{}", t.notes(1));
        assert_eq!((t.view(0).phase, t.view(0).at), (PHASE_PREP, [100.0, 0.0, 0.0]));
        assert!(t.h.busy(2 - 1), "no /tp on a heist");
        // The wrong car, then the right one somewhere else: not yet.
        t.put(0, 100.0, 0.0, F_VEHICLE);
        t.who[0].car = Some(0x9999);
        t.run(300);
        t.who[0].car = Some(0x1234);
        t.put(0, 300.0, 0.0, F_VEHICLE);
        t.run(300);
        assert_eq!(kinds(&t.h), ["heistStageStarted:prep_car"]);
        t.put(0, 101.0, 0.0, F_VEHICLE);
        t.run(300);
        assert_eq!(kinds(&t.h)[1], "heistStageStarted:hit");
        // The hit: theirs at its place, not a saved store; Dora's deed there is a robbery of her own.
        t.who[0].car = None;
        t.put(0, 0.0, 0.0, 0);
        t.threaten(0);
        t.take(0, 1000, 1.0, 0.0);
        t.threaten(3);
        assert_eq!(t.h.jobs.len(), 1, "no saved store: Dora robs nothing, and does not join theirs");
        t.act(1, &[ACT_HELP]);
        assert_eq!(t.h.jobs[0].crew.len(), 2);
        t.out(0, 60.0);
        t.put(1, 70.0, 0.0, 0);
        t.run(5_000);
        assert_eq!(kinds(&t.h)[2], "heistStageStarted:getaway");
        assert_eq!(t.view(0).flags & (VF_DROP | VF_PLACE), VF_DROP | VF_PLACE);
        assert_eq!(t.view(0).at, [1000.0, 0.0, 0.0]);
        // Far away and clean is not enough: the drop-off it is. With police by, it does not count.
        t.put(0, 5000.0, 0.0, 0);
        t.put(1, 5000.0, 0.0, 0);
        t.run(70_000);
        assert!(t.h.rewards.is_empty());
        t.put(0, 1000.0, 0.0, 0);
        t.put(1, 1005.0, 0.0, 0);
        t.put(2, 1050.0, 0.0, 0);
        t.run(20_000);
        assert!(t.h.rewards.is_empty(), "police near");
        t.put(2, 3000.0, 0.0, 0);
        t.run(10_500);
        let paid: Vec<(String, u32)> = t.h.rewards.iter().map(|o| match o.action {
            crate::economy::Action::Reward(n) if o.wallet == crate::economy::Wallet::Dirty => (o.player.clone(), n as u32),
            _ => panic!("{o:?}"),
        }).collect();
        assert_eq!(paid, [("Ana".to_string(), 3000), ("Beto".to_string(), 3000)], "$1,000 taken and the $5,000 payout, split");
        t.run(100);
        assert_eq!(kinds(&t.h)[3..], ["heistStageStarted:payout", "heistEnded:paid"]);
        assert!(!t.h.busy(1) && t.h.runs.is_empty());
    }

    #[test]
    fn plans_time_out_are_called_off_and_keep_to_their_bucket() {
        let mut t = planned(&["Ana", "Beto"]);
        t.who[0].crew = Some(1);
        t.who[1].crew = Some(1);
        t.who[1].bucket = 5;
        t.run(100);
        let ana = t.who[0].clone();
        assert!(t.h.plan_start(&ana, "Drill", 1, "Dons", 1, t.now).unwrap_err().contains("no inventory"));
        t.h.items = true;
        t.h.plan_start(&ana, "Drill", 1, "Dons", 1, t.now).unwrap();
        t.run(1_000);
        // Only those of the bucket are asked about.
        assert_eq!(t.h.take_item_checks(), [(1, "Ana".to_string(), "drill".to_string())]);
        t.h.item_count(1, "Beto", "drill", 1);
        // Beto has the drill, but in another bucket: it is not theirs.
        assert!(t.notes(0).contains("Get the drill") && !t.notes(1).contains("Drill"), "{}", t.notes(1));
        assert!(!t.h.busy(2));
        t.run(30_000);
        assert_eq!(kinds(&t.h), ["heistStageStarted:prep_item", "heistEnded:failed"]);
        assert!(t.notes(0).contains("time is up"), "{}", t.notes(0));
        // Again, Beto here this time: the drill does it. Then called off, and the hit already on is a plain robbery.
        t.who[1].bucket = 0;
        t.h.take_item_checks();
        t.h.plan_start(&ana, "Drill", 1, "Dons", 2, t.now).unwrap();
        t.run(500);
        let asked = t.h.take_item_checks();
        assert_eq!(asked.len(), 2);
        let run = asked[0].0;
        t.h.item_count(run, "Beto", "rope", 1);
        t.h.item_count(run, "Ana", "drill", 0);
        t.run(500);
        assert_eq!(kinds(&t.h).len(), 3, "no drill yet");
        t.h.item_count(run, "Beto", "drill", 2);
        t.run(500);
        assert_eq!(kinds(&t.h)[3], "heistStageStarted:hit");
        t.threaten(0);
        t.take(0, 300, 1.0, 0.0);
        assert!(t.h.jobs[0].run.is_some());
        t.h.plan_abort(&ana).unwrap();
        t.run(100);
        assert_eq!(kinds(&t.h)[4], "heistEnded:stopped");
        assert!(t.h.jobs[0].run.is_none() && t.h.jobs[0].total() == 300);
    }
}
