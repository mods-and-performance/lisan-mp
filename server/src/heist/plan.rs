//! Staged heists: a crew's robbery in steps, defined in a data file (`plans.txt`, docs/HEIST.md): preparation (bring a
//! car, have an item), the hit (the robbery itself, at a set place), the getaway (reach a drop-off with no police near,
//! and stay), then the payout. The server checks every stage from what it knows itself: positions, what car one sits
//! in, its own clock. The hit and the chase are the robbery rules of `heist.rs`, unchanged; the money goes out only as
//! the economy's dirty-money rewards (`Heist::pay`).
//!
//! Scripts hear of each stage as a server event (`heistStageStarted`, `heistEnded`), for a police MDT to post.

use super::*;

/// How often the crew's items are asked about, during a prep_item stage.
const ASK_MS: u64 = 2_000;

#[derive(Clone, Debug, PartialEq)]
pub enum Kind {
    /// Someone of the crew sits in a car of this model (None: any car), at the stage's place if it has one.
    PrepCar { model: Option<u64> },
    /// Someone of the crew has this item in their inventory (`player:<account>`), at the stage's place if it has one.
    PrepItem { item: String },
    /// Minigame-free timer stage: at least one alive crew member holds position at `at` for `hold_ms`.
    Hack { hold_ms: u64 },
    /// The robbery, at the stage's place: done once the crew is out of it with something.
    Hit,
    /// Everyone of the crew at the drop-off, no stars and no police player near, for this long.
    Getaway { hold_ms: u64 },
    /// What the plan pays on top of what was taken (shared as the take is).
    Payout { bonus: u32 },
}

impl Kind {
    pub fn word(&self) -> &'static str {
        match self {
            Kind::PrepCar { .. } => "prep_car",
            Kind::PrepItem { .. } => "prep_item",
            Kind::Hack { .. } => "hack",
            Kind::Hit => "hit",
            Kind::Getaway { .. } => "getaway",
            Kind::Payout { .. } => "payout",
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Stage {
    pub kind: Kind,
    pub at: Option<[f32; 3]>,
    pub radius: f32,
    /// To get it done, from its start; 0: no limit.
    pub time_ms: u64,
}

impl Stage {
    fn near(&self, p: [f32; 3]) -> bool {
        self.at.is_none_or(|at| flat(p, at) <= self.radius && (p[2] - at[2]).abs() <= self.radius.max(STORE_HEIGHT))
    }

    /// What to do, in words.
    fn says(&self) -> String {
        match &self.kind {
            Kind::PrepCar { model: Some(m) } => format!("Get the car (0x{m:08X}){}", if self.at.is_some() { " and bring it here" } else { "" }),
            Kind::PrepCar { model: None } => "Get a car and bring it here".into(),
            Kind::PrepItem { item } => format!("Get the {item}{}", if self.at.is_some() { " and bring it here" } else { "" }),
            Kind::Hack { hold_ms } => format!("Hack the security panel ({})", secs(*hold_ms)),
            Kind::Hit => "The hit: rob the place".into(),
            Kind::Getaway { .. } => "Get to the drop-off with no police near".into(),
            Kind::Payout { .. } => "The payout".into(),
        }
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Plan {
    pub name: String,
    /// Online crew members (of the bucket) it takes to start.
    pub crew_min: usize,
    pub stages: Vec<Stage>,
}

impl Plan {
    fn hit(&self) -> &Stage {
        self.stages.iter().find(|s| s.kind == Kind::Hit).unwrap()
    }
    fn bonus(&self) -> u32 {
        self.stages.iter().find_map(|s| if let Kind::Payout { bonus } = s.kind { Some(bonus) } else { None }).unwrap_or(0)
    }
    fn needs_items(&self) -> bool {
        self.stages.iter().any(|s| matches!(s.kind, Kind::PrepItem { .. }))
    }

    /// Prep stages, then one hit, one getaway, and at most one payout, last.
    fn check(&self) -> Result<(), String> {
        let order: Vec<u8> = self.stages.iter().map(|s| match s.kind {
            Kind::PrepCar { .. } | Kind::PrepItem { .. } | Kind::Hack { .. } => 0,
            Kind::Hit => 1,
            Kind::Getaway { .. } => 2,
            Kind::Payout { .. } => 3,
        }).collect();
        let count = |k| order.iter().filter(|&&o| o == k).count();
        if !order.windows(2).all(|w| w[0] <= w[1]) || count(1) != 1 || count(2) != 1 || count(3) > 1 {
            return Err("stages: prep ones first, then one hit, one getaway, and at most one payout".into());
        }
        for s in &self.stages {
            if matches!(s.kind, Kind::Hit | Kind::Getaway { .. }) && s.at.is_none() {
                return Err(format!("{} needs at=x,y,z", s.kind.word()));
            }
        }
        if self.name.is_empty() || self.crew_min == 0 {
            return Err("a plan needs a name, and a crew of at least 1".into());
        }
        Ok(())
    }

    /// Reads the plans of a data file. The lines it could not take, with why.
    pub fn parse_all(text: &str) -> (Vec<Plan>, Vec<String>) {
        let (mut plans, mut bad) = (Vec::new(), Vec::new());
        let mut cur: Option<(Plan, bool)> = None;
        for (n, raw) in text.lines().enumerate() {
            let line = raw.split('#').next().unwrap_or("").trim();
            if line.is_empty() {
                continue;
            }
            let (head, rest) = line.split_once(char::is_whitespace).map_or((line, ""), |(h, r)| (h, r.trim()));
            let err = |e: String| format!("plans: line {}: {e}: {raw}", n + 1);
            match (head, cur.as_mut()) {
                ("plan", None) => cur = Some((Plan { name: rest.to_string(), crew_min: 1, stages: Vec::new() }, true)),
                ("plan", Some(_)) => bad.push(err("plan inside a plan (no end)".into())),
                ("crew", Some((p, _))) => match rest.parse() {
                    Ok(c) => p.crew_min = c,
                    Err(_) => bad.push(err("crew <number>".into())),
                },
                ("stage", Some((p, ok))) => match Stage::parse(rest) {
                    Ok(s) => p.stages.push(s),
                    Err(e) => {
                        *ok = false;
                        bad.push(err(e));
                    }
                },
                ("end", Some(_)) => {
                    let (p, ok) = cur.take().unwrap();
                    match p.check() {
                        Ok(()) if ok && !plans.iter().any(|q: &Plan| q.name.eq_ignore_ascii_case(&p.name)) => plans.push(p),
                        Ok(()) if ok => bad.push(err(format!("a second plan called {}", p.name))),
                        Ok(()) => bad.push(err(format!("plan {} left out: a stage was not understood", p.name))),
                        Err(e) => bad.push(err(format!("plan {} left out: {e}", p.name))),
                    }
                }
                _ => bad.push(err("not understood here".into())),
            }
        }
        if let Some((p, _)) = cur {
            bad.push(format!("plans: plan {} has no end, left out", p.name));
        }
        (plans, bad)
    }
}

impl Stage {
    /// `<kind> key=value ...`: at=x,y,z radius=m time=s, model=0x.. (or any), item=name, hold=s, bonus=dollars.
    fn parse(s: &str) -> Result<Stage, String> {
        let mut words = s.split_whitespace();
        let kind = words.next().unwrap_or("");
        let mut kv = BTreeMap::new();
        for w in words {
            let (k, v) = w.split_once('=').ok_or_else(|| format!("{w}: key=value"))?;
            kv.insert(k, v);
        }
        let num = |k: &str, d: f32| -> Result<f32, String> {
            kv.get(k).map_or(Ok(d), |v| v.parse::<f32>().ok().filter(|f| f.is_finite() && *f >= 0.0).ok_or(format!("{k}={v}")))
        };
        let at = match kv.get("at") {
            None => None,
            Some(v) => {
                let f: Vec<f32> = v.split(',').filter_map(|x| x.parse().ok()).filter(|x: &f32| x.is_finite()).collect();
                Some(<[f32; 3]>::try_from(f).map_err(|_| format!("at={v}: x,y,z"))?)
            }
        };
        let time_ms = (num("time", 0.0)? * 1000.0) as u64;
        let kind = match kind {
            "prep_car" => {
                let model = match kv.get("model") {
                    None | Some(&"any") => None,
                    Some(v) => Some(
                        v.strip_prefix("0x")
                            .map_or_else(|| v.parse().ok(), |h| u64::from_str_radix(h, 16).ok())
                            .ok_or(format!("model={v}"))?,
                    ),
                };
                Kind::PrepCar { model }
            }
            "prep_item" => Kind::PrepItem { item: kv.get("item").ok_or("prep_item needs item=")?.to_string() },
            "hack" => Kind::Hack { hold_ms: (num("hold", 20.0)? * 1000.0) as u64 },
            "hit" => Kind::Hit,
            "getaway" => Kind::Getaway { hold_ms: (num("hold", 10.0)? * 1000.0) as u64 },
            "payout" => Kind::Payout { bonus: num("bonus", 0.0)? as u32 },
            k => return Err(format!("no stage kind {k:?}")),
        };
        let default_radius = match kind {
            Kind::Hit => STORE_RADIUS,
            Kind::Hack { .. } => 4.0,
            _ => 10.0,
        };
        let radius = num("radius", default_radius)?;
        Ok(Stage { kind, at, radius, time_ms })
    }
}

/// A plan a crew is carrying out.
pub(super) struct Run {
    pub id: u32,
    pub plan: usize,
    pub crew: u32,
    pub crew_name: String,
    pub bucket: u32,
    pub stage: usize,
    pub stage_at: u64,
    /// Its robbery was started (the hit).
    pub job_seen: bool,
    /// What it paid, once it did.
    pub paid: Option<u32>,
    /// Accounts of the crew the inventory last said have the item of the stage, and when it was last asked.
    pub holders: BTreeSet<String>,
    pub asked_at: Option<u64>,
    /// Accumulated hold time during a `Kind::Hack` stage, and the previous step timestamp.
    pub hack_ms: u64,
    pub hack_at: Option<u64>,
}

// ---- msgpack, for the server events ----------------------------------------------------------------------------------

pub(super) enum Mp {
    Int(i64),
    F(f32),
    S(String),
    B(bool),
    A(Vec<Mp>),
    M(Vec<(&'static str, Mp)>),
    Nil,
}

impl Mp {
    fn str_to(s: &str, out: &mut Vec<u8>) {
        let b = s.as_bytes();
        match b.len() {
            n if n < 32 => out.push(0xa0 | n as u8),
            n if n < 256 => out.extend([0xd9, n as u8]),
            n => {
                out.push(0xda);
                out.extend((n.min(u16::MAX as usize) as u16).to_be_bytes());
            }
        }
        out.extend(&b[..b.len().min(u16::MAX as usize)]);
    }
    fn len_to(n: usize, fix: u8, wide: u8, out: &mut Vec<u8>) {
        if n < 16 {
            out.push(fix | n as u8);
        } else {
            out.push(wide);
            out.extend((n as u16).to_be_bytes());
        }
    }
    pub fn pack(&self, out: &mut Vec<u8>) {
        match self {
            Mp::Int(n) => {
                out.push(0xd3);
                out.extend(n.to_be_bytes());
            }
            Mp::F(f) => {
                out.push(0xcb);
                out.extend((*f as f64).to_be_bytes());
            }
            Mp::S(s) => Self::str_to(s, out),
            Mp::B(b) => out.push(if *b { 0xc3 } else { 0xc2 }),
            Mp::Nil => out.push(0xc0),
            Mp::A(a) => {
                Self::len_to(a.len(), 0x90, 0xdc, out);
                a.iter().for_each(|m| m.pack(out));
            }
            Mp::M(m) => {
                Self::len_to(m.len(), 0x80, 0xde, out);
                for (k, v) in m {
                    Self::str_to(k, out);
                    v.pack(out);
                }
            }
        }
    }
    /// An event's arguments: this one value.
    pub fn args(self) -> Vec<u8> {
        let mut out = vec![0x91];
        self.pack(&mut out);
        out
    }
}

// ---- the rules ------------------------------------------------------------------------------------------------------

impl Heist {
    fn run_of_crew(&self, crew: Option<u32>, bucket: u32) -> Option<usize> {
        let crew = crew?;
        self.runs.iter().position(|r| r.crew == crew && r.bucket == bucket)
    }

    /// Whether player `id` is in a crew that carries out a plan (no /tp then).
    pub(super) fn in_run(&self, id: u16) -> bool {
        self.all.get(&id).is_some_and(|o| self.run_of_crew(o.crew, o.bucket).is_some())
    }

    fn run_members<'a>(&self, r: usize, who: &'a [Who]) -> Vec<&'a Who> {
        let run = &self.runs[r];
        who.iter().filter(|w| w.crew == Some(run.crew) && w.bucket == run.bucket).collect()
    }

    fn run_note(&mut self, r: usize, who: &[Who], tone: u8, strong: &str, rest: &str) {
        let ids: Vec<u16> = self.run_members(r, who).iter().map(|w| w.id).collect();
        for id in ids {
            self.note(id, tone, strong, rest);
        }
    }

    /// The server event for a stage that starts, and what its crew is told.
    fn stage_started(&mut self, r: usize, who: &[Who]) {
        let run = &self.runs[r];
        let plan = &self.plans[run.plan];
        let s = &plan.stages[run.stage];
        let mut info = vec![
            ("heist", Mp::Int(run.id.into())),
            ("plan", Mp::S(plan.name.clone())),
            ("stage", Mp::Int(run.stage as i64 + 1)),
            ("stages", Mp::Int(plan.stages.len() as i64)),
            ("kind", Mp::S(s.kind.word().into())),
            ("label", Mp::S(s.says())),
            ("crew", Mp::S(run.crew_name.clone())),
            ("crewId", Mp::Int(run.crew.into())),
            ("bucket", Mp::Int(run.bucket.into())),
            // The police know of it from the hack/hit on: a dispatch shows these.
            ("police", Mp::B(matches!(s.kind, Kind::Hack { .. } | Kind::Hit | Kind::Getaway { .. }))),
            ("members", Mp::A(self.run_members(r, who).iter().map(|w| Mp::Int(w.id.into())).collect())),
        ];
        match s.at {
            Some(at) => info.extend([("x", Mp::F(at[0])), ("y", Mp::F(at[1])), ("z", Mp::F(at[2]))]),
            None => info.push(("x", Mp::Nil)),
        }
        if s.time_ms > 0 {
            info.push(("seconds", Mp::Int((s.time_ms / 1000) as i64)));
        }
        self.events.push(("heistStageStarted".into(), Mp::M(info).args()));
        let (head, says) = (format!("{} {}/{}", plan.name, run.stage + 1, plan.stages.len()), s.says());
        let limit = if s.time_ms > 0 { format!(" ({})", secs(s.time_ms)) } else { String::new() };
        self.log.push(format!("heist: plan {} of {}: stage {} {}", plan.name, run.crew_name, run.stage + 1, s.kind.word()));
        self.run_note(r, who, TONE_INFO, &head, &format!("{says}{limit}."));
    }

    fn advance(&mut self, r: usize, now: u64, who: &[Who]) {
        self.runs[r].stage += 1;
        self.runs[r].stage_at = now;
        self.runs[r].holders.clear();
        self.runs[r].asked_at = None;
        self.runs[r].hack_ms = 0;
        self.runs[r].hack_at = None;
        self.stage_started(r, who);
    }

    /// The plan is over: paid, or not. A robbery of it that goes on is a plain one from now.
    fn end_run(&mut self, r: usize, who: &[Who], result: &str, why: &str) {
        let run = self.runs.remove(r);
        let plan = self.plans[run.plan].name.clone();
        for j in self.jobs.iter_mut().filter(|j| j.run == Some(run.id)) {
            j.run = None;
        }
        self.events.push((
            "heistEnded".into(),
            Mp::M(vec![
                ("heist", Mp::Int(run.id.into())),
                ("plan", Mp::S(plan.clone())),
                ("crew", Mp::S(run.crew_name.clone())),
                ("crewId", Mp::Int(run.crew.into())),
                ("bucket", Mp::Int(run.bucket.into())),
                ("result", Mp::S(result.into())),
                ("reason", Mp::S(why.into())),
                ("paid", Mp::Int(run.paid.unwrap_or(0).into())),
            ])
            .args(),
        ));
        self.log.push(format!("heist: plan {plan} of {}: {result} ({why})", run.crew_name));
        if result != "paid" {
            let ids: Vec<u16> = who.iter().filter(|w| w.crew == Some(run.crew) && w.bucket == run.bucket).map(|w| w.id).collect();
            for id in ids {
                self.note(id, TONE_BAD, &plan, &format!("is off: {why}."));
            }
        }
    }

    /// The plan whose name is `name` (any case), else the one that starts so.
    fn plan_named(&self, name: &str) -> Result<usize, String> {
        let low = name.trim().to_lowercase();
        if low.is_empty() {
            return Err("/heist start <name>; /heist list says which there are.".into());
        }
        let exact = self.plans.iter().position(|p| p.name.to_lowercase() == low);
        let start: Vec<usize> = (0..self.plans.len()).filter(|&i| self.plans[i].name.to_lowercase().starts_with(&low)).collect();
        match (exact, start.as_slice()) {
            (Some(i), _) | (None, &[i]) => Ok(i),
            (None, []) => Err(format!("No heist called \"{}\". /heist list", name.trim())),
            _ => Err(format!("More than one heist starts with \"{}\".", name.trim())),
        }
    }

    pub fn plan_list(&self) -> Result<String, String> {
        if self.plans.is_empty() {
            return Err("No staged heists on this server.".into());
        }
        let list: Vec<String> = self
            .plans
            .iter()
            .map(|p| format!("{} (crew of {}, {} stages)", p.name, p.crew_min, p.stages.len()))
            .collect();
        Ok(format!("Heists: {}. /heist start <name>", list.join("; ")))
    }

    /// A crew officer starts plan `name` for crew `crew`, with `here` of them online in the bucket.
    pub fn plan_start(&mut self, w: &Who, name: &str, crew: u32, crew_name: &str, here: usize, now: u64) -> Result<String, String> {
        let p = self.plan_named(name)?;
        let plan = &self.plans[p];
        if self.run_of_crew(Some(crew), w.bucket).is_some() || self.runs.iter().any(|r| r.crew == crew) {
            return Err("Your crew is on a heist already: /heist stop calls it off.".into());
        }
        if here < plan.crew_min {
            return Err(format!("{} takes a crew of {} here; {here} of yours are.", plan.name, plan.crew_min));
        }
        if plan.needs_items() && !self.items {
            return Err(format!("{} needs an item, and this server has no inventory to check it.", plan.name));
        }
        if self.role(w.id) != ROLE_CIV || self.jailed(w.id, now).is_some() {
            return Err("Not now: you are in a robbery, on duty, or just arrested.".into());
        }
        let id = self.runs.iter().map(|r| r.id).max().unwrap_or(self.run_ids).max(self.run_ids) + 1;
        self.run_ids = id;
        self.runs.push(Run {
            id,
            plan: p,
            crew,
            crew_name: crew_name.into(),
            bucket: w.bucket,
            stage: 0,
            stage_at: now,
            job_seen: false,
            paid: None,
            holders: BTreeSet::new(),
            asked_at: None,
            hack_ms: 0,
            hack_at: None,
        });
        let name = self.plans[p].name.clone();
        self.log.push(format!("heist: {} (id {}) starts plan {name} for {crew_name}", w.name, w.id));
        // Its crew is told in the next step, which knows who they are.
        self.started.push(id);
        Ok(format!("{name} is on."))
    }

    pub fn plan_abort(&mut self, w: &Who) -> Result<String, String> {
        let r = self.run_of_crew(w.crew, w.bucket).ok_or("Your crew is on no heist.")?;
        self.stopped.push((self.runs[r].id, format!("{} called it off", w.name)));
        Ok("Called off.".into())
    }

    pub fn plan_status(&self, w: &Who) -> Result<String, String> {
        let Some(r) = self.run_of_crew(w.crew, w.bucket) else {
            return self.plan_list().map(|l| format!("Your crew is on no heist. {l}"));
        };
        let run = &self.runs[r];
        let plan = &self.plans[run.plan];
        let s = &plan.stages[run.stage];
        let left = if s.time_ms > 0 { format!(", {}", secs(s.time_ms.saturating_sub(self.last.saturating_sub(run.stage_at)))) } else { String::new() };
        Ok(format!("{}: stage {} of {}: {}{left}.", plan.name, run.stage + 1, plan.stages.len(), s.says()))
    }

    /// Where the getaway of robbery `j` ends, if it is a plan's: (place, radius, how long to stay).
    pub(super) fn drop_of(&self, j: usize) -> Option<([f32; 3], f32, u64)> {
        let run = self.runs.iter().find(|r| Some(r.id) == self.jobs[j].run)?;
        self.plans[run.plan].stages.iter().find_map(|s| match s.kind {
            Kind::Getaway { hold_ms } => Some((s.at?, s.radius, hold_ms)),
            _ => None,
        })
    }

    /// What plan robbery `j` pays on top, and it is noted as paid (`total`: what the crew gets in all).
    pub(super) fn plan_paid(&mut self, j: usize, pot: u32) -> u32 {
        let Some(r) = self.runs.iter().position(|r| Some(r.id) == self.jobs[j].run) else { return 0 };
        let bonus = if pot > 0 { self.plans[self.runs[r].plan].bonus() } else { 0 };
        self.runs[r].paid = Some(pot.saturating_add(bonus));
        bonus
    }

    /// A deed of `w` at the place of their crew's hit: the robbery of the plan (started now, or theirs already).
    pub(super) fn plan_deed(&mut self, w: &Who, p: [f32; 3]) -> Option<usize> {
        let r = self.run_of_crew(w.crew, w.bucket)?;
        let run = &self.runs[r];
        let plan = &self.plans[run.plan];
        if plan.stages[run.stage].kind != Kind::Hit || !plan.hit().near(p) {
            return None;
        }
        let run_id = run.id;
        if let Some(j) = self.jobs.iter().position(|j| j.run == Some(run_id)) {
            if self.jobs[j].running {
                return None;
            }
            self.jobs[j].crew.entry(w.id).or_default();
            return Some(j);
        }
        let (at, name) = (plan.hit().at.unwrap(), plan.name.clone());
        self.runs[r].job_seen = true;
        self.log.push(format!("heist: {} (id {}) starts the hit of {name}", w.name, w.id));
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
            run: Some(run_id),
        });
        self.note_all(&[w.id], w.bucket, TONE_POLICE, &w.name, &format!("is robbing {name}!"));
        self.script_events.push(RobberyStarted { store: name, at, suspect_id: w.id, suspect_name: w.name.clone(), bucket: w.bucket });
        Some(self.jobs.len() - 1)
    }

    /// Only those of its crew join a plan's robbery.
    pub(super) fn may_join(&self, j: usize, w: &Who) -> bool {
        self.jobs[j].run.is_none_or(|id| self.runs.iter().any(|r| r.id == id && Some(r.crew) == w.crew))
    }

    /// Each plan on, one step: the stage done, the time up, the crew gone.
    pub(super) fn plans_step(&mut self, now: u64, who: &[Who]) {
        for id in std::mem::take(&mut self.started) {
            if let Some(r) = self.runs.iter().position(|r| r.id == id) {
                self.stage_started(r, who);
            }
        }
        for (id, why) in std::mem::take(&mut self.stopped) {
            if let Some(r) = self.runs.iter().position(|r| r.id == id) {
                self.end_run(r, who, "stopped", &why);
            }
        }
        enum Then {
            Wait,
            Next,
            End(&'static str, String),
        }
        for r in (0..self.runs.len()).rev() {
            let run = &self.runs[r];
            let stage = &self.plans[run.plan].stages[run.stage];
            // Whether its robbery is on, and running.
            let job = self.jobs.iter().find(|j| j.run == Some(run.id)).map(|j| j.running);
            let members = self.run_members(r, who);
            let then = if let Some(paid) = run.paid.filter(|_| job.is_none()) {
                Then::End("paid", format!("{} paid out", money(paid)))
            } else if members.is_empty() && job.is_none() {
                Then::End("failed", "no one of the crew is left".into())
            } else if stage.time_ms > 0 && now.saturating_sub(run.stage_at) > stage.time_ms {
                Then::End("failed", "time is up".into())
            } else {
                match &stage.kind {
                    Kind::PrepCar { model } => {
                        let ok = members.iter().any(|w| {
                            !w.dead && w.car.is_some_and(|c| model.is_none_or(|m| m == c)) && w.pose.is_some_and(|p| stage.near(p.pos))
                        });
                        if ok { Then::Next } else { Then::Wait }
                    }
                    Kind::PrepItem { item } => {
                        let here: Vec<&Who> = members.iter().copied().filter(|w| !w.dead && w.pose.is_some_and(|p| stage.near(p.pos))).collect();
                        if here.iter().any(|w| run.holders.contains(&w.account)) {
                            Then::Next
                        } else {
                            if run.asked_at.is_none_or(|t| now.saturating_sub(t) >= ASK_MS) {
                                let asks: Vec<(u32, String, String)> = here.iter().map(|w| (run.id, w.account.clone(), item.clone())).collect();
                                self.runs[r].asked_at = Some(now);
                                self.item_checks.extend(asks);
                            }
                            Then::Wait
                        }
                    }
                    Kind::Hack { hold_ms } => {
                        let holding = members.iter().any(|w| !w.dead && w.pose.is_some_and(|p| stage.near(p.pos)));
                        let dt = run.hack_at.map_or(0, |t| now.saturating_sub(t));
                        self.runs[r].hack_at = Some(now);
                        if holding {
                            self.runs[r].hack_ms = self.runs[r].hack_ms.saturating_add(dt);
                            if self.runs[r].hack_ms >= *hold_ms {
                                Then::Next
                            } else {
                                Then::Wait
                            }
                        } else {
                            self.runs[r].hack_ms = 0;
                            Then::Wait
                        }
                    }
                    Kind::Hit => match job {
                        Some(true) => Then::Next,
                        None if run.job_seen => Then::End("failed", "the hit came to nothing".into()),
                        _ => Then::Wait,
                    },
                    // The robbery's own step settles it (`settle`), then `paid` ends it above.
                    Kind::Getaway { .. } | Kind::Payout { .. } if job.is_none() => {
                        Then::End("failed", "the crew was caught or went down".into())
                    }
                    Kind::Getaway { .. } | Kind::Payout { .. } => Then::Wait,
                }
            };
            match then {
                Then::Wait => {}
                Then::Next => self.advance(r, now, who),
                Then::End(result, why) => self.end_run(r, who, result, &why),
            }
        }
    }

    /// The item checks to make (the inventory's `count` of `player:<account>`): (run, account, item).
    pub fn take_item_checks(&mut self) -> Vec<(u32, String, String)> {
        std::mem::take(&mut self.item_checks)
    }

    /// What the inventory said: `account` has `n` of `item`. Counts only for the stage that asked.
    pub fn item_count(&mut self, run: u32, account: &str, item: &str, n: i64) {
        let Some(r) = self.runs.iter_mut().find(|r| r.id == run) else { return };
        let asked = matches!(&self.plans[r.plan].stages[r.stage].kind, Kind::PrepItem { item: i } if i == item);
        if !asked {
            return;
        }
        if n > 0 {
            r.holders.insert(account.to_string());
        } else {
            r.holders.remove(account);
        }
    }

    /// The stage its crew sees while it gets ready (no robbery yet): what to do, and where.
    pub(super) fn prep_view(&self, w: &Who) -> Option<(String, Option<[f32; 3]>)> {
        let run = &self.runs[self.run_of_crew(w.crew, w.bucket)?];
        let plan = &self.plans[run.plan];
        let s = &plan.stages[run.stage];
        matches!(s.kind, Kind::PrepCar { .. } | Kind::PrepItem { .. } | Kind::Hack { .. } | Kind::Hit)
            .then(|| (format!("{}: {}", plan.name, s.says()), s.at))
    }

    /// The payout stage starts when the getaway is done (from `settle`).
    pub(super) fn plan_payout(&mut self, j: usize, now: u64, who: &[Who]) {
        let Some(r) = self.runs.iter().position(|r| Some(r.id) == self.jobs[j].run) else { return };
        let last = self.plans[self.runs[r].plan].stages.len() - 1;
        if self.runs[r].stage < last {
            self.runs[r].stage = last;
            self.runs[r].stage_at = now;
            self.stage_started(r, who);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const PLANS: &str = "
# The bank, in four steps.
plan Bank job
crew 2
stage prep_car model=0x1234 at=100,0,0 radius=10 time=600
stage hit at=0,0,0 time=300
stage getaway at=1000,0,0 radius=20 hold=10
stage payout bonus=5000
end
plan Corner
stage prep_item item=drill
stage hit at=0,0,0
stage getaway at=500,0,0
end
plan Bad order
stage hit at=0,0,0
stage prep_car
stage getaway at=1,1,1
end
plan Broken
stage fly to=moon
end
";

    #[test]
    fn plans_read_from_data_and_bad_ones_are_said() {
        let (plans, bad) = Plan::parse_all(PLANS);
        assert_eq!(plans.iter().map(|p| p.name.as_str()).collect::<Vec<_>>(), ["Bank job", "Corner"]);
        assert_eq!(bad.len(), 3, "{bad:?}");
        let bank = &plans[0];
        assert_eq!(bank.crew_min, 2);
        assert_eq!(bank.stages[0], Stage { kind: Kind::PrepCar { model: Some(0x1234) }, at: Some([100.0, 0.0, 0.0]), radius: 10.0, time_ms: 600_000 });
        assert_eq!(bank.stages[2].kind, Kind::Getaway { hold_ms: 10_000 });
        assert_eq!(bank.bonus(), 5000);
        assert!(plans[1].needs_items());
    }

    #[test]
    fn event_arguments_are_msgpack() {
        let b = Mp::M(vec![("a", Mp::Int(1)), ("s", Mp::S("hi".into())), ("l", Mp::A(vec![Mp::B(true), Mp::Nil]))]).args();
        assert_eq!(b, [0x91, 0x83, 0xa1, b'a', 0xd3, 0, 0, 0, 0, 0, 0, 0, 1, 0xa1, b's', 0xa2, b'h', b'i', 0xa1, b'l', 0x92, 0xc3, 0xc0]);
    }

    #[test]
    fn a_dispatch_hears_of_each_stage() {
        let mut rt = crate::script::Runtime::new(Default::default());
        rt.start(&crate::resources::Resource {
            name: "mdt".into(),
            dir: Default::default(),
            manifest: crate::resources::parse_manifest("fx_version 'cerulean'"),
        })
        .unwrap();
        rt.test_lua("mdt")
            .unwrap()
            .load("AddEventHandler('heistStageStarted', function(s) print(('%s %s %d/%d %s %.0f %s %d'):format(s.plan, s.kind, s.stage, s.stages, s.crew, s.x, tostring(s.police), #s.members)) end)")
            .exec()
            .unwrap();
        let (plans, _) = Plan::parse_all("plan Job\nstage hit at=12,0,0\nstage getaway at=900,0,0\nend");
        let mut h = Heist { plans, ..Heist::default() };
        let who = Who { id: 4, name: "Ana".into(), account: "a".into(), pose: None, dead: false, bucket: 0, crew: Some(3), car: None };
        h.plan_start(&who, "job", 3, "Dons", 1, 0).unwrap();
        h.step(50, std::slice::from_ref(&who));
        for (name, args) in std::mem::take(&mut h.events) {
            rt.server_event(&name, &args);
        }
        let said: Vec<String> = rt.take_out().into_iter().filter_map(|o| match o {
            crate::script::Out::Print(s) => Some(s),
            _ => None,
        }).collect();
        assert_eq!(said, ["[mdt] Job hit 1/2 Dons 12 true 1"]);
    }

    #[test]
    fn hack_stage_timer_resets_when_leaving_and_testdata_plans_parse() {
        let text = include_str!("../../../testdata/heist/plans.txt");
        let (plans, bad) = Plan::parse_all(text);
        assert!(bad.is_empty(), "bad lines in testdata/heist/plans.txt: {bad:#?}");
        let names: Vec<&str> = plans.iter().map(|p| p.name.as_str()).collect();
        assert!(names.contains(&"Vice Bank"), "{names:?}");
        assert!(names.contains(&"Jewellery Store"), "{names:?}");

        let (hack_plans, hack_bad) = Plan::parse_all(
            "plan Vault\nstage hack at=10,20,3 radius=4 hold=10 time=60\nstage hit at=10,20,3\nstage getaway at=500,0,0\nend",
        );
        assert!(hack_bad.is_empty(), "{hack_bad:?}");
        let mut h = Heist { plans: hack_plans, ..Heist::default() };
        let at = |x: f32| Who {
            id: 1,
            name: "Ana".into(),
            account: "ana".into(),
            pose: Some(vimp_proto::Pose { pos: [x, 20.0, 3.0], ..Default::default() }),
            dead: false,
            bucket: 0,
            crew: Some(5),
            car: None,
        };
        let near = at(11.0);
        let far = at(50.0);
        h.plan_start(&near, "Vault", 5, "Dons", 1, 0).unwrap();
        h.step(0, std::slice::from_ref(&near));
        assert_eq!(h.runs[0].stage, 0);
        // Hold 6 s near terminal, then step away -> progress resets.
        h.step(6_000, std::slice::from_ref(&near));
        assert_eq!(h.runs[0].stage, 0);
        assert_eq!(h.runs[0].hack_ms, 6_000);
        h.step(7_000, std::slice::from_ref(&far));
        assert_eq!(h.runs[0].hack_ms, 0);
        // Return and hold full 10 s -> advances to Hit stage.
        h.step(8_000, std::slice::from_ref(&near));
        h.step(14_000, std::slice::from_ref(&near));
        assert_eq!(h.runs[0].stage, 0);
        h.step(18_000, std::slice::from_ref(&near));
        assert_eq!(h.runs[0].stage, 1);
    }
}
