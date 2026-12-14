//! Crews that last: a name, a leader, officers and members, kept in the database (`kv`, script `vimp:crews`, one row
//! per crew). Players make one with `/crew create`, talk in it with `/c`, see each other on the map (MSG_CREW), and
//! start the staged heists of `heist::plan` together (`/heist`). Scripts read them: exports.vimp:GetCrew,
//! GetCrewMembers, IsInCrew. The rules in words: docs/HEIST.md.
//!
//! Members are kept by account (the install's license, else `name:<name>`), as money is.

use std::collections::{BTreeMap, BTreeSet};
use std::sync::{Arc, Mutex};

use crate::Core;

/// The `kv` script the crews are kept under.
pub const KV_SCRIPT: &str = "vimp:crews";
pub const MAX_MEMBERS: usize = vimp_proto::heist::MAX_CREW_POS + 1;
const NAME_MIN: usize = 3;
const NAME_MAX: usize = 24;
/// An invitation stands this long.
pub const INVITE_MS: u64 = 120_000;
/// Crew mates on the map: sent at most this often, and only when someone moved this much.
const MAP_MS: u64 = 1_000;
const MAP_MOVED_M: f32 = 3.0;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Rank {
    Member,
    Officer,
    Leader,
}

impl Rank {
    pub fn word(self) -> &'static str {
        match self {
            Rank::Member => "member",
            Rank::Officer => "officer",
            Rank::Leader => "leader",
        }
    }
    fn parse(s: &str) -> Option<Rank> {
        [Rank::Member, Rank::Officer, Rank::Leader].into_iter().find(|r| r.word() == s)
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Member {
    pub name: String,
    pub rank: Rank,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Crew {
    pub id: u32,
    pub name: String,
    /// By account.
    pub members: BTreeMap<String, Member>,
}

impl Crew {
    pub fn leader(&self) -> Option<&str> {
        self.members.iter().find(|(_, m)| m.rank == Rank::Leader).map(|(a, _)| a.as_str())
    }

    /// One line per member, tab separated: what is kept.
    pub fn encode(&self) -> Vec<u8> {
        let flat = |t: &str| t.replace(['\t', '\n', '\r'], " ");
        let mut s = format!("name\t{}\n", flat(&self.name));
        for (account, m) in &self.members {
            s += &format!("member\t{}\t{}\t{}\n", m.rank.word(), flat(account), flat(&m.name));
        }
        s.into_bytes()
    }

    pub fn decode(id: u32, b: &[u8]) -> Option<Crew> {
        let text = std::str::from_utf8(b).ok()?;
        let mut crew = Crew { id, name: String::new(), members: BTreeMap::new() };
        for line in text.lines().filter(|l| !l.is_empty()) {
            let f: Vec<&str> = line.split('\t').collect();
            match f.as_slice() {
                ["name", name] => crew.name = name.to_string(),
                ["member", rank, account, name] => {
                    crew.members.insert(account.to_string(), Member { name: name.to_string(), rank: Rank::parse(rank)? });
                }
                _ => return None,
            }
        }
        let leaders = crew.members.values().filter(|m| m.rank == Rank::Leader).count();
        (!crew.name.is_empty() && leaders == 1).then_some(crew)
    }
}

/// What a script sees of a crew member.
#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub account: String,
    pub name: String,
    pub rank: Rank,
    /// Their server id, when online.
    pub id: Option<u16>,
}

pub type Shared = Arc<Mutex<Crews>>;

#[derive(Default)]
pub struct Crews {
    crews: BTreeMap<u32, Crew>,
    /// Account -> crew.
    of: BTreeMap<String, u32>,
    /// Online: id -> (account, name).
    online: BTreeMap<u16, (String, String)>,
    /// Account -> (crew, until).
    invites: BTreeMap<String, (u32, u64)>,
    /// Crews to write (or to wipe, once gone), when kept in the database.
    dirty: BTreeSet<u32>,
    persistent: bool,
    /// Per player: the crew mates last put on their map.
    map_sent: BTreeMap<u16, Vec<(u16, [f32; 3])>>,
    map_at: u64,
}

fn clean_name(s: &str) -> String {
    s.trim().chars().filter(|c| !c.is_control() && *c != '\t').collect::<String>().split_whitespace().collect::<Vec<_>>().join(" ")
}

impl Crews {
    /// The crews read from the database (key: the crew id). A row that cannot be read, or an empty one (a crew that is
    /// gone), is left out.
    pub fn load(&mut self, rows: BTreeMap<String, Vec<u8>>) -> Vec<String> {
        let mut bad = Vec::new();
        for (key, value) in rows {
            if value.is_empty() {
                continue;
            }
            match key.parse::<u32>().ok().and_then(|id| Crew::decode(id, &value)) {
                Some(c) if c.members.keys().all(|a| !self.of.contains_key(a)) => {
                    for a in c.members.keys() {
                        self.of.insert(a.clone(), c.id);
                    }
                    self.crews.insert(c.id, c);
                }
                _ => bad.push(format!("crews: row {key} not understood, left out")),
            }
        }
        self.persistent = true;
        bad
    }

    /// What to write: (key, value), an empty value for a crew that is gone.
    pub fn drain(&mut self) -> Vec<(String, Vec<u8>)> {
        let dirty = std::mem::take(&mut self.dirty);
        if !self.persistent {
            return Vec::new();
        }
        dirty.into_iter().map(|id| (id.to_string(), self.crews.get(&id).map_or(Vec::new(), Crew::encode))).collect()
    }

    pub fn join(&mut self, id: u16, account: &str, name: &str) {
        self.online.insert(id, (account.to_string(), name.to_string()));
        if let Some(&c) = self.of.get(account) {
            let m = self.crews.get_mut(&c).and_then(|c| c.members.get_mut(account));
            if let Some(m) = m.filter(|m| m.name != name) {
                m.name = name.to_string();
                self.dirty.insert(c);
            }
        }
    }

    pub fn leave(&mut self, id: u16) {
        self.online.remove(&id);
        self.map_sent.remove(&id);
    }

    fn account(&self, id: u16) -> Result<&str, String> {
        self.online.get(&id).map(|(a, _)| a.as_str()).ok_or_else(|| "You are not known here yet.".to_string())
    }

    pub fn crew_id_of(&self, id: u16) -> Option<u32> {
        self.online.get(&id).and_then(|(a, _)| self.of.get(a)).copied()
    }

    pub fn crew_of(&self, id: u16) -> Option<&Crew> {
        self.crews.get(&self.crew_id_of(id)?)
    }

    pub fn crew(&self, crew: u32) -> Option<&Crew> {
        self.crews.get(&crew)
    }

    pub fn rank_of(&self, id: u16) -> Option<Rank> {
        let (a, _) = self.online.get(&id)?;
        Some(self.crew_of(id)?.members.get(a)?.rank)
    }

    /// The online players of `crew`.
    pub fn online_of(&self, crew: u32) -> Vec<u16> {
        self.online.iter().filter(|(_, (a, _))| self.of.get(a) == Some(&crew)).map(|(&id, _)| id).collect()
    }

    pub fn rows(&self, crew: u32) -> Vec<Row> {
        let Some(c) = self.crews.get(&crew) else { return Vec::new() };
        let online = |a: &str| self.online.iter().find(|(_, (acc, _))| acc == a).map(|(&id, _)| id);
        let mut rows: Vec<Row> =
            c.members.iter().map(|(a, m)| Row { account: a.clone(), name: m.name.clone(), rank: m.rank, id: online(a) }).collect();
        rows.sort_by(|a, b| b.rank.cmp(&a.rank).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
        rows
    }

    /// The member of `crew` meant by `who`: the exact name (any case), else the one name that starts so.
    fn member(&self, crew: u32, who: &str) -> Result<String, String> {
        let c = &self.crews[&crew];
        let low = who.trim().to_lowercase();
        if low.is_empty() {
            return Err("Say whom.".into());
        }
        let exact: Vec<&String> = c.members.iter().filter(|(_, m)| m.name.to_lowercase() == low).map(|(a, _)| a).collect();
        let start: Vec<&String> = c.members.iter().filter(|(_, m)| m.name.to_lowercase().starts_with(&low)).map(|(a, _)| a).collect();
        match (exact.as_slice(), start.as_slice()) {
            ([a], _) | ([], [a]) => Ok(a.to_string()),
            ([], []) => Err(format!("No one called \"{}\" in your crew.", who.trim())),
            _ => Err(format!("More than one in your crew is called \"{}\".", who.trim())),
        }
    }

    /// `id`'s crew and rank, if at least `need`.
    fn mine(&self, id: u16, need: Rank) -> Result<(u32, String, Rank), String> {
        let a = self.account(id)?.to_string();
        let c = *self.of.get(&a).ok_or("You are in no crew. /crew create <name> makes one.")?;
        let rank = self.crews[&c].members[&a].rank;
        if rank < need {
            return Err(format!("Only a crew {} or above can do that.", need.word()));
        }
        Ok((c, a, rank))
    }

    pub fn create(&mut self, id: u16, name: &str) -> Result<String, String> {
        let a = self.account(id)?.to_string();
        if self.of.contains_key(&a) {
            return Err("You are in a crew already: /crew leave first.".into());
        }
        let name = clean_name(name);
        if !(NAME_MIN..=NAME_MAX).contains(&name.chars().count()) {
            return Err(format!("A crew's name is {NAME_MIN} to {NAME_MAX} letters."));
        }
        if self.crews.values().any(|c| c.name.to_lowercase() == name.to_lowercase()) {
            return Err(format!("There is a crew called {name} already."));
        }
        let cid = self.crews.keys().next_back().map_or(1, |k| k + 1);
        let me = self.online[&id].1.clone();
        let members = BTreeMap::from([(a.clone(), Member { name: me, rank: Rank::Leader })]);
        self.crews.insert(cid, Crew { id: cid, name: name.clone(), members });
        self.of.insert(a.clone(), cid);
        self.invites.remove(&a);
        self.dirty.insert(cid);
        Ok(format!("You lead {name} now. /crew invite <name> brings others in."))
    }

    /// `id` invites player `to`. The crew's name.
    pub fn invite(&mut self, id: u16, to: u16, now: u64) -> Result<String, String> {
        let (c, _, _) = self.mine(id, Rank::Officer)?;
        let (ta, tname) = self.online.get(&to).cloned().ok_or("No such player.")?;
        if self.of.contains_key(&ta) {
            return Err(format!("{tname} is in a crew already."));
        }
        if self.crews[&c].members.len() >= MAX_MEMBERS {
            return Err(format!("A crew has {MAX_MEMBERS} members at most."));
        }
        self.invites.insert(ta, (c, now + INVITE_MS));
        Ok(self.crews[&c].name.clone())
    }

    /// The crew `id` joined.
    pub fn accept(&mut self, id: u16, now: u64) -> Result<u32, String> {
        let (a, name) = self.online.get(&id).cloned().ok_or("You are not known here yet.")?;
        let (c, until) = self.invites.remove(&a).ok_or("No one asked you into a crew.")?;
        if until < now || !self.crews.contains_key(&c) {
            return Err("That invitation is over.".into());
        }
        if self.of.contains_key(&a) {
            return Err("You are in a crew already.".into());
        }
        let crew = self.crews.get_mut(&c).unwrap();
        if crew.members.len() >= MAX_MEMBERS {
            return Err("That crew is full.".into());
        }
        crew.members.insert(a.clone(), Member { name, rank: Rank::Member });
        self.of.insert(a, c);
        self.dirty.insert(c);
        Ok(c)
    }

    pub fn decline(&mut self, id: u16) -> Result<u32, String> {
        let a = self.account(id)?.to_string();
        self.invites.remove(&a).map(|(c, _)| c).ok_or("No one asked you into a crew.".into())
    }

    /// `id` puts `who` out of the crew: an officer only members, the leader anyone. Their name, and id if online.
    pub fn kick(&mut self, id: u16, who: &str) -> Result<(String, Option<u16>), String> {
        let (c, me, rank) = self.mine(id, Rank::Officer)?;
        let them = self.member(c, who)?;
        if them == me {
            return Err("/crew leave, to go yourself.".into());
        }
        let m = self.crews[&c].members[&them].clone();
        if m.rank >= rank {
            return Err(format!("You cannot put a {} out.", m.rank.word()));
        }
        self.crews.get_mut(&c).unwrap().members.remove(&them);
        self.of.remove(&them);
        self.dirty.insert(c);
        Ok((m.name, self.online.iter().find(|(_, (a, _))| *a == them).map(|(&i, _)| i)))
    }

    /// The leader sets `who`'s rank. Their name. Making one leader makes the old leader an officer.
    pub fn set_rank(&mut self, id: u16, who: &str, rank: Rank) -> Result<String, String> {
        let (c, me, _) = self.mine(id, Rank::Leader)?;
        let them = self.member(c, who)?;
        if them == me {
            return Err("You lead it: make another the leader instead.".into());
        }
        let crew = self.crews.get_mut(&c).unwrap();
        let m = crew.members.get_mut(&them).unwrap();
        if m.rank == rank {
            return Err(format!("{} is {} already.", m.name, rank.word()));
        }
        m.rank = rank;
        let name = m.name.clone();
        if rank == Rank::Leader {
            crew.members.get_mut(&me).unwrap().rank = Rank::Officer;
        }
        self.dirty.insert(c);
        Ok(name)
    }

    /// `id` goes. A leader's crew goes to an officer, else a member; with no one left it is over. (crew, its name, the new
    /// leader's name if any).
    pub fn quit(&mut self, id: u16) -> Result<(u32, String, Option<String>), String> {
        let (c, me, rank) = self.mine(id, Rank::Member)?;
        let crew = self.crews.get_mut(&c).unwrap();
        crew.members.remove(&me);
        self.of.remove(&me);
        self.dirty.insert(c);
        let name = crew.name.clone();
        if crew.members.is_empty() {
            self.crews.remove(&c);
            self.invites.retain(|_, (ic, _)| *ic != c);
            return Ok((c, name, None));
        }
        let mut heir = None;
        if rank == Rank::Leader {
            let next = crew.members.iter_mut().max_by(|a, b| a.1.rank.cmp(&b.1.rank).then_with(|| b.1.name.cmp(&a.1.name))).unwrap();
            next.1.rank = Rank::Leader;
            heir = Some(next.1.name.clone());
        }
        Ok((c, name, heir))
    }

    /// The leader ends the crew. Its id and name, and who was in it (online).
    pub fn disband(&mut self, id: u16) -> Result<(u32, String, Vec<u16>), String> {
        let (c, _, _) = self.mine(id, Rank::Leader)?;
        let online = self.online_of(c);
        let crew = self.crews.remove(&c).unwrap();
        for a in crew.members.keys() {
            self.of.remove(a);
        }
        self.invites.retain(|_, (ic, _)| *ic != c);
        self.dirty.insert(c);
        Ok((c, crew.name, online))
    }
}

// ---- the game: chat commands, the map ----------------------------------------------------------------------------

const HELP: &str = "/crew create <name> | invite <player> | accept | decline | kick <name> | promote <name> | demote <name> \
| leader <name> | leave | disband. /c <text>: to your crew. /heist: staged heists.";

impl Core {
    pub(crate) fn crew_join(&mut self, id: u16) {
        if let Some(w) = self.who(id) {
            self.crews.lock().unwrap().join(id, &w.account, &w.name);
        }
    }

    pub(crate) fn crew_leave(&mut self, id: u16) {
        self.crews.lock().unwrap().leave(id);
    }

    fn crew_say(&mut self, crew: u32, but: Option<u16>, line: &str) {
        let to = self.crews.lock().unwrap().online_of(crew);
        for i in to.into_iter().filter(|i| Some(*i) != but) {
            self.chat_to(i, 0, "", line);
        }
    }

    /// The chat's /crew, /c and /heist. Whether `line` was one.
    pub(crate) fn crew_command(&mut self, id: u16, line: &str) -> bool {
        if let Some(text) = command_of(line, &["/c"]) {
            self.crew_chat(id, text);
        } else if let Some(rest) = command_of(line, &["/crew"]) {
            let (verb, arg) = rest.split_once(' ').map_or((rest, ""), |(v, a)| (v, a.trim()));
            let said = self.crew_verb(id, &verb.to_lowercase(), arg);
            match said {
                Ok(Some(s)) | Err(s) => self.chat_to(id, 0, "", &s),
                Ok(None) => {}
            }
        } else if let Some(rest) = command_of(line, &["/heist"]) {
            self.plan_command(id, rest);
        } else {
            return false;
        }
        true
    }

    fn crew_chat(&mut self, id: u16, text: &str) {
        let crews = self.crews.lock().unwrap();
        let Some(crew) = crews.crew_of(id) else {
            drop(crews);
            self.chat_to(id, 0, "", "You are in no crew.");
            return;
        };
        let (cid, cname) = (crew.id, crew.name.clone());
        let to = crews.online_of(cid);
        drop(crews);
        if text.is_empty() {
            self.chat_to(id, 0, "", "/c <text>: to your crew.");
            return;
        }
        let name = self.players.get(&id).map(|p| p.name.clone()).unwrap_or_default();
        self.log.push(format!("crew chat: [{cname}] {name}: {text}"));
        let body = vimp_proto::blob::chat(id, &format!("[{cname}] {name}"), text);
        for i in to {
            if self.players.get(&i).is_some_and(|p| p.chat) {
                self.blob_to(i, vimp_proto::blob::KIND_CHAT, &body);
            }
        }
    }

    fn crew_verb(&mut self, id: u16, verb: &str, arg: &str) -> Result<Option<String>, String> {
        let now = self.now;
        let me = self.players.get(&id).map(|p| p.name.clone()).unwrap_or_default();
        match verb {
            "" | "info" => {
                let crews = self.crews.lock().unwrap();
                let Some(c) = crews.crew_of(id) else { return Ok(Some(HELP.into())) };
                let list: Vec<String> = crews
                    .rows(c.id)
                    .iter()
                    .map(|r| format!("{} ({}{})", r.name, r.rank.word(), if r.id.is_some() { ", here" } else { "" }))
                    .collect();
                Ok(Some(format!("{}: {}", c.name, list.join(", "))))
            }
            "help" => Ok(Some(HELP.into())),
            "create" => {
                let said = self.crews.lock().unwrap().create(id, arg)?;
                self.log.push(format!("crew: {me} (id {id}) made \"{}\"", arg.trim()));
                Ok(Some(said))
            }
            "invite" => {
                let Some((to, tname)) = self.other(id, arg, "/crew invite <name>") else { return Ok(None) };
                let crew = self.crews.lock().unwrap().invite(id, to, now)?;
                self.chat_to(to, 0, "", &format!("{me} asks you into the crew {crew}: /crew accept, or /crew decline."));
                Ok(Some(format!("You asked {tname} into {crew}.")))
            }
            "accept" | "join" => {
                let c = self.crews.lock().unwrap().accept(id, now)?;
                let name = self.crews.lock().unwrap().crew(c).map(|c| c.name.clone()).unwrap_or_default();
                self.crew_say(c, Some(id), &format!("{me} is in the crew now."));
                self.log.push(format!("crew: {me} (id {id}) joined \"{name}\""));
                Ok(Some(format!("You are in {name} now. /c <text> talks to them.")))
            }
            "decline" => {
                let c = self.crews.lock().unwrap().decline(id)?;
                self.crew_say(c, None, &format!("{me} said no to the crew."));
                Ok(Some("Declined.".into()))
            }
            "kick" | "remove" => {
                let (them, gone) = self.crews.lock().unwrap().kick(id, arg)?;
                let c = self.crews.lock().unwrap().crew_id_of(id).unwrap();
                self.crew_say(c, None, &format!("{me} put {them} out of the crew."));
                if let Some(g) = gone {
                    self.chat_to(g, 0, "", &format!("{me} put you out of the crew."));
                }
                Ok(None)
            }
            "promote" | "demote" | "leader" => {
                let want = match verb {
                    "promote" => Rank::Officer,
                    "demote" => Rank::Member,
                    _ => Rank::Leader,
                };
                let them = self.crews.lock().unwrap().set_rank(id, arg, want)?;
                let c = self.crews.lock().unwrap().crew_id_of(id).unwrap();
                self.crew_say(c, None, &format!("{them} is the crew's {} now.", want.word()));
                Ok(None)
            }
            "leave" | "quit" => {
                let (c, name, heir) = self.crews.lock().unwrap().quit(id)?;
                let after = heir.map_or(String::new(), |h| format!(" {h} leads it now."));
                self.crew_say(c, None, &format!("{me} left the crew.{after}"));
                Ok(Some(format!("You left {name}.")))
            }
            "disband" => {
                let (_, name, online) = self.crews.lock().unwrap().disband(id)?;
                for i in online {
                    self.chat_to(i, 0, "", &format!("{me} ended the crew {name}."));
                }
                self.log.push(format!("crew: {me} (id {id}) ended \"{name}\""));
                Ok(None)
            }
            _ => Ok(Some(HELP.into())),
        }
    }

    /// The crew of `id` as the robbery rules need it.
    pub(crate) fn crew_id(&self, id: u16) -> Option<u32> {
        self.crews.lock().unwrap().crew_id_of(id)
    }

    /// /heist: the staged heists (`heist::plan`).
    fn plan_command(&mut self, id: u16, rest: &str) {
        let (verb, arg) = rest.split_once(' ').map_or((rest, ""), |(v, a)| (v, a.trim()));
        let Some(w) = self.who(id) else { return };
        let now = self.now;
        let said = match verb.to_lowercase().as_str() {
            "" | "status" => self.heist.plan_status(&w),
            "list" => self.heist.plan_list(),
            "start" => {
                let crews = self.crews.lock().unwrap();
                let rank = crews.rank_of(id);
                let crew = crews.crew_of(id).map(|c| (c.id, c.name.clone()));
                let mates = crew.as_ref().map_or(Vec::new(), |c| crews.online_of(c.0));
                drop(crews);
                let here = mates.into_iter().filter(|&i| self.bucket_of(i) == w.bucket).count();
                match (rank, crew) {
                    (Some(r), Some((cid, cname))) if r >= Rank::Officer => self.heist.plan_start(&w, arg, cid, &cname, here, now),
                    (Some(_), Some(_)) => Err("Only a crew officer or the leader starts a heist.".into()),
                    _ => Err("You are in no crew: a staged heist is a crew's.".into()),
                }
            }
            "stop" | "abort" | "quit" => {
                let officer = self.crews.lock().unwrap().rank_of(id).is_some_and(|r| r >= Rank::Officer);
                if officer {
                    self.heist.plan_abort(&w)
                } else {
                    Err("Only a crew officer or the leader calls a heist off.".into())
                }
            }
            _ => Ok("/heist list | start <name> | status | stop".into()),
        };
        match said {
            Ok(s) | Err(s) => self.chat_to(id, 0, "", &s),
        }
    }

    /// The crew mates of each player, on their map (MSG_CREW): those online in the same bucket, about once a second.
    pub(crate) fn crews_step(&mut self) {
        let shared = self.crews.clone();
        let mut crews = shared.lock().unwrap();
        if self.now.saturating_sub(crews.map_at) < MAP_MS {
            return;
        }
        crews.map_at = self.now;
        let ids: Vec<u16> = crews.online.keys().copied().collect();
        for id in ids {
            let mates: Vec<(u16, [f32; 3])> = match crews.crew_id_of(id) {
                Some(c) => crews
                    .online_of(c)
                    .into_iter()
                    .filter(|&m| m != id && self.same_bucket(m, id))
                    .filter_map(|m| Some((m, self.player_pos(m)?)))
                    .collect(),
                None => Vec::new(),
            };
            let last = crews.map_sent.get(&id);
            let same = last.is_some_and(|l| {
                l.len() == mates.len()
                    && l.iter().zip(&mates).all(|(a, b)| a.0 == b.0 && (0..3).all(|i| (a.1[i] - b.1[i]).abs() < MAP_MOVED_M))
            });
            if same || (last.is_none() && mates.is_empty()) {
                continue;
            }
            if self.players.get(&id).is_some_and(|p| p.chat) {
                self.blob_to(id, vimp_proto::blob::KIND_HEIST, &vimp_proto::heist::crew_pos(&mates));
            }
            crews.map_sent.insert(id, mates);
        }
    }
}

fn command_of<'a>(line: &'a str, names: &[&str]) -> Option<&'a str> {
    let (head, rest) = line.split_once(' ').unwrap_or((line, ""));
    names.iter().any(|n| head.eq_ignore_ascii_case(n)).then(|| rest.trim())
}

// ---- scripts ------------------------------------------------------------------------------------------------------

/// exports.vimp:GetCrew(source), GetCrewMembers(crewId), IsInCrew(source[, crewId]), as `host.crews`.
pub(crate) fn install(lua: &mlua::Lua, host: &mlua::Table, crews: Shared) -> mlua::Result<()> {
    let t = lua.create_table()?;
    let c = crews.clone();
    t.set(
        "GetCrew",
        lua.create_function(move |lua, id: u16| {
            let crews = c.lock().unwrap();
            let Some(crew) = crews.crew_of(id) else { return Ok(None) };
            let row = lua.create_table()?;
            row.set("id", crew.id)?;
            row.set("name", crew.name.as_str())?;
            row.set("rank", crews.rank_of(id).map(Rank::word))?;
            row.set("members", crew.members.len())?;
            row.set("online", crews.online_of(crew.id).len())?;
            Ok(Some(row))
        })?,
    )?;
    let c = crews.clone();
    t.set(
        "GetCrewMembers",
        lua.create_function(move |lua, crew: u32| {
            let crews = c.lock().unwrap();
            if crews.crew(crew).is_none() {
                return Ok(None);
            }
            let out = lua.create_table()?;
            for r in crews.rows(crew) {
                let row = lua.create_table()?;
                row.set("identifier", r.account)?;
                row.set("name", r.name)?;
                row.set("rank", r.rank.word())?;
                row.set("source", r.id)?;
                row.set("online", r.id.is_some())?;
                out.push(row)?;
            }
            Ok(Some(out))
        })?,
    )?;
    t.set(
        "IsInCrew",
        lua.create_function(move |_, (id, crew): (u16, Option<u32>)| {
            let mine = crews.lock().unwrap().crew_id_of(id);
            Ok(match crew {
                Some(c) => mine == Some(c),
                None => mine.is_some(),
            })
        })?,
    )?;
    host.set("crews", t)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn crews(n: u16) -> Crews {
        let mut c = Crews::default();
        for i in 1..=n {
            c.join(i, &format!("acct{i}"), &format!("Name{i}"));
        }
        c
    }

    #[test]
    fn ranks_decide_who_may_do_what() {
        let mut c = crews(5);
        assert!(c.create(1, "  The   Dons ").unwrap().contains("The Dons"));
        assert!(c.create(2, "the dons").unwrap_err().contains("already"));
        assert!(c.create(2, "ab").is_err());
        assert_eq!(c.invite(1, 2, 0).unwrap(), "The Dons");
        assert_eq!(c.invite(1, 3, 0).unwrap(), "The Dons");
        assert!(c.accept(2, INVITE_MS + 1).is_err(), "too late");
        c.invite(1, 2, 1000).unwrap();
        let crew = c.accept(2, 1000).unwrap();
        c.invite(1, 3, 1000).unwrap();
        c.accept(3, 1000).unwrap();
        // A member may not invite or kick.
        assert!(c.invite(2, 4, 1000).unwrap_err().contains("officer"));
        assert!(c.kick(2, "Name3").is_err());
        // Only the leader sets ranks.
        assert_eq!(c.set_rank(1, "name2", Rank::Officer).unwrap(), "Name2");
        assert!(c.set_rank(2, "Name3", Rank::Officer).is_err());
        assert_eq!(c.invite(2, 4, 1000).unwrap(), "The Dons");
        c.accept(4, 1000).unwrap();
        // An officer kicks members, not officers or the leader.
        assert_eq!(c.kick(2, "Name4").unwrap(), ("Name4".to_string(), Some(4)));
        assert!(c.kick(2, "Name1").is_err());
        assert_eq!(c.crew_id_of(4), None);
        assert_eq!(c.rank_of(3), Some(Rank::Member));
        // A new leader: the old one is an officer.
        c.set_rank(1, "Name3", Rank::Leader).unwrap();
        assert_eq!((c.rank_of(1), c.rank_of(3)), (Some(Rank::Officer), Some(Rank::Leader)));
        assert!(c.disband(1).is_err());
        // The leader goes: an officer leads.
        let (_, _, heir) = c.quit(3).unwrap();
        assert!(matches!(heir.as_deref(), Some("Name1") | Some("Name2")));
        assert_eq!(c.crew(crew).unwrap().members.values().filter(|m| m.rank == Rank::Leader).count(), 1);
        assert!(c.crew(crew).unwrap().leader().is_some());
        assert_eq!(c.online_of(crew), vec![1, 2]);
        let leader = if c.rank_of(1) == Some(Rank::Leader) { 1 } else { 2 };
        let (_, name, online) = c.disband(leader).unwrap();
        assert_eq!((name.as_str(), online), ("The Dons", vec![1, 2]));
        assert_eq!(c.crew_id_of(1), None);
    }

    #[test]
    fn what_is_kept_reads_back_and_gone_crews_are_wiped() {
        let mut c = crews(3);
        c.create(1, "Alpha").unwrap();
        c.create(2, "Bravo").unwrap();
        c.invite(1, 3, 0).unwrap();
        c.accept(3, 0).unwrap();
        c.set_rank(1, "Name3", Rank::Officer).unwrap();
        let rows: BTreeMap<String, Vec<u8>> = c.drain().into_iter().collect();
        assert!(rows.is_empty(), "nothing is written without a database");
        c.persistent = true;
        c.dirty.extend([1, 2]);
        let rows: BTreeMap<String, Vec<u8>> = c.drain().into_iter().collect();
        assert_eq!(rows.len(), 2);
        let mut back = crews(3);
        assert!(back.load(rows.clone()).is_empty());
        assert_eq!(back.crew(1), c.crew(1));
        assert_eq!(back.rank_of(3), Some(Rank::Officer));
        // A name changes on joining, and is written.
        back.join(3, "acct3", "Renamed");
        assert_eq!(back.drain(), vec![("1".to_string(), back.crew(1).unwrap().encode())]);
        // Bravo goes: an empty row, which reads back as nothing.
        back.quit(2).unwrap();
        let wipe = back.drain();
        assert_eq!(wipe, vec![("2".to_string(), Vec::new())]);
        let mut again = Crews::default();
        let mut rows = rows;
        rows.extend(wipe);
        rows.insert("9".into(), b"junk".to_vec());
        assert_eq!(again.load(rows).len(), 1, "the junk row is said");
        assert!(again.crew(2).is_none() && again.crew(1).is_some());
    }

    // ---- over the server ----

    fn core(n: u16) -> Core {
        let mut c = Core::new(Default::default());
        for i in 1..=n {
            c.join(([127, 0, 0, 1], i).into(), format!("Name{i}"), Some(format!("key{i}")), 0);
            c.players.get_mut(&i).unwrap().chat = true;
            c.entities.get_mut(&i).unwrap().pose = Some((0, vimp_proto::Pose { pos: [i as f32 * 10.0, 0.0, 0.0], ..Default::default() }));
        }
        c
    }

    /// The blobs `id` was sent: (kind, body).
    fn got(c: &mut Core, id: u16) -> Vec<(u8, Vec<u8>)> {
        use vimp_proto::{Item, Msg};
        let mut asm = vimp_proto::blob::Asm::default();
        std::mem::take(&mut c.players.get_mut(&id).unwrap().tx)
            .due(100, 1000)
            .into_iter()
            .filter_map(|m| match m {
                Msg::Rel { item: Item::Blob { kind, more, data }, .. } => asm.push(kind, more, &data),
                _ => None,
            })
            .collect()
    }

    fn lines(c: &mut Core, id: u16) -> Vec<String> {
        got(c, id)
            .into_iter()
            .filter(|(k, _)| *k == vimp_proto::blob::KIND_CHAT)
            .filter_map(|(_, b)| vimp_proto::blob::read_chat(&b))
            .map(|(_, n, l)| if n.is_empty() { l } else { format!("{n}: {l}") })
            .collect()
    }

    fn say(c: &mut Core, id: u16, line: &str) {
        c.now += 2_000;
        c.on_chat(id, line.as_bytes());
    }

    #[test]
    fn chat_commands_crew_chat_and_the_map() {
        let mut c = core(4);
        say(&mut c, 1, "/crew create Dons");
        say(&mut c, 1, "/crew invite Name2");
        assert!(lines(&mut c, 2).iter().any(|l| l.contains("/crew accept")));
        say(&mut c, 2, "/crew accept");
        say(&mut c, 1, "/crew invite name3");
        say(&mut c, 3, "/crew accept");
        say(&mut c, 1, "/crew promote Name2");
        for i in 1..=4 {
            lines(&mut c, i);
        }
        say(&mut c, 2, "/c meet at the docks");
        for (i, hears) in [(1, true), (2, true), (3, true), (4, false)] {
            assert_eq!(lines(&mut c, i).contains(&"[Dons] Name2: meet at the docks".to_string()), hears, "player {i}");
        }
        say(&mut c, 1, "/crew");
        assert_eq!(lines(&mut c, 1), ["Dons: Name1 (leader, here), Name2 (officer, here), Name3 (member, here)"]);
        // The map: crew mates of the bucket, not Name4, nor Name3 once in another bucket.
        c.set_player_bucket(3, 9);
        for i in 1..=4 {
            got(&mut c, i);
        }
        c.crews_step();
        let map = |c: &mut Core, i| {
            got(c, i).into_iter().filter(|(k, _)| *k == vimp_proto::blob::KIND_HEIST).filter_map(|(_, b)| vimp_proto::heist::read_crew_pos(&b)).last()
        };
        assert_eq!(map(&mut c, 1), Some(vec![(2, [20.0, 0.0, 0.0])]));
        assert_eq!(map(&mut c, 3), None, "alone in its bucket: nothing to say");
        assert_eq!(map(&mut c, 4), None);
        // Nothing moved: nothing again. Kicked: off the map.
        c.now += 2_000;
        c.crews_step();
        assert_eq!(map(&mut c, 1), None);
        say(&mut c, 1, "/crew kick Name2");
        assert!(lines(&mut c, 2).iter().any(|l| l.contains("put you out")));
        c.now += 2_000;
        c.crews_step();
        assert_eq!(map(&mut c, 1), Some(vec![]));
        assert_eq!(c.who(2).unwrap().crew, None);
        assert_eq!(c.who(1).unwrap().crew, Some(1));
    }

    #[test]
    fn staged_heists_start_from_the_chat_and_their_stages_reach_the_scripts() {
        let mut c = core(2);
        c.heist.plans = crate::heist::plan::Plan::parse_all("plan Job\ncrew 2\nstage hit at=0,0,0\nstage getaway at=900,0,0\nend").0;
        say(&mut c, 1, "/heist start job");
        assert!(lines(&mut c, 1).iter().any(|l| l.contains("no crew")));
        say(&mut c, 1, "/crew create Dons");
        say(&mut c, 1, "/heist start job");
        assert!(lines(&mut c, 1).iter().any(|l| l.contains("crew of 2")));
        say(&mut c, 1, "/crew invite Name2");
        say(&mut c, 2, "/crew accept");
        say(&mut c, 2, "/heist start job");
        assert!(lines(&mut c, 2).iter().any(|l| l.contains("officer")), "a member may not");
        say(&mut c, 1, "/heist start job");
        c.step(c.now);
        let events: Vec<String> = c
            .take_script_in()
            .into_iter()
            .filter_map(|i| if let crate::ScriptIn::Server { name, .. } = i { Some(name) } else { None })
            .collect();
        assert_eq!(events, ["heistStageStarted"]);
        say(&mut c, 2, "/tp Name1");
        assert!(lines(&mut c, 2).iter().any(|l| l.contains("No /tp")), "on a heist");
        say(&mut c, 2, "/heist stop");
        assert!(lines(&mut c, 2).iter().any(|l| l.contains("officer")));
        say(&mut c, 1, "/heist stop");
        c.step(c.now);
        let ended = c.take_script_in().into_iter().any(|i| matches!(i, crate::ScriptIn::Server { name, .. } if name == "heistEnded"));
        assert!(ended);
        say(&mut c, 2, "/tp Name1");
        assert!(lines(&mut c, 2).iter().any(|l| l.contains("Taking you to Name1")));
    }

    #[test]
    fn crews_survive_a_restart_in_the_database() {
        let path = std::env::temp_dir().join(format!("vimp-crews-{}.db", std::process::id()));
        let _ = std::fs::remove_file(&path);
        for round in 0..2 {
            let mut c = Core::new(Default::default());
            let mut service = crate::economy::Economy::start(crate::db::Db::open(path.clone(), 16).unwrap(), &mut c).unwrap();
            for i in 1..=2 {
                c.join(([127, 0, 0, 1], i).into(), format!("Name{i}"), Some(format!("key{i}")), 0);
            }
            if round == 0 {
                let mut crews = c.crews.lock().unwrap();
                crews.create(1, "Dons").unwrap();
                crews.create(2, "Gone soon").unwrap();
                crews.quit(2).unwrap();
                crews.create(2, "Others").unwrap();
                drop(crews);
                service.tick(&mut c, None);
            }
            let crews = c.crews.lock().unwrap();
            assert_eq!(crews.crew_of(1).map(|c| c.name.as_str()), Some("Dons"), "round {round}");
            assert_eq!(crews.rank_of(1), Some(Rank::Leader));
            assert_eq!(crews.crew_of(2).map(|c| c.name.as_str()), Some("Others"));
            assert_eq!(crews.crews.len(), 2);
            drop(crews);
            service.shutdown();
        }
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn a_prep_item_stage_asks_the_inventory() {
        use crate::db::{Op, Request};
        use crate::inventory::Work;
        let mut c = core(1);
        let mut db = crate::db::Db::open(":memory:".into(), 16).unwrap();
        let account = c.who(1).unwrap().account;
        for (id, w) in [
            ("r", Work::new("register", "Drill".into(), "true".into(), "drill".into(), 1000)),
            ("a", Work::new("add", String::new(), format!("player:{account}"), "drill".into(), 1)),
        ] {
            db.startup(Request { id: id.into(), op: Op::Inventory(w) }).unwrap();
        }
        let mut service = crate::economy::Economy::start(db, &mut c).unwrap();
        c.heist.plans = crate::heist::plan::Plan::parse_all("plan Job\nstage prep_item item=drill\nstage hit at=0,0,0\nstage getaway at=900,0,0\nend").0;
        say(&mut c, 1, "/crew create Dons");
        say(&mut c, 1, "/heist start job");
        let deadline = std::time::Instant::now() + std::time::Duration::from_secs(5);
        loop {
            c.now += 500;
            c.step(c.now);
            service.tick(&mut c, None);
            std::thread::sleep(std::time::Duration::from_millis(5));
            let w = c.who(1).unwrap();
            if c.heist.plan_status(&w).unwrap().contains("stage 2") {
                break;
            }
            assert!(std::time::Instant::now() < deadline, "{:?}", c.heist.plan_status(&w));
        }
        service.shutdown();
    }

    #[test]
    fn script_exports() {
        let c = core(3);
        {
            let mut crews = c.crews.lock().unwrap();
            crews.create(1, "Dons").unwrap();
            crews.invite(1, 2, 0).unwrap();
            crews.accept(2, 0).unwrap();
        }
        let mut rt = crate::script::Runtime::new(Default::default());
        rt.attach_crews(&c);
        rt.start(&crate::resources::Resource {
            name: "crewtest".into(),
            dir: Default::default(),
            manifest: crate::resources::parse_manifest("fx_version 'cerulean'"),
        })
        .unwrap();
        rt.test_lua("crewtest")
            .unwrap()
            .load(
                r#"
 local crew = exports.vimp:GetCrew(2)
 assert(crew.name == 'Dons' and crew.rank == 'member' and crew.members == 2 and crew.id == 1)
 assert(exports.vimp:GetCrew(3) == nil)
 local m = exports.vimp:GetCrewMembers(crew.id)
 assert(#m == 2 and m[1].name == 'Name1' and m[1].rank == 'leader' and m[2].online)
 assert(exports.vimp:GetCrewMembers(99) == nil)
 assert(exports.vimp:IsInCrew(1) and exports.vimp:IsInCrew(2, 1))
 assert(not exports.vimp:IsInCrew(2, 5) and not exports.vimp:IsInCrew(3))
 "#,
            )
            .exec()
            .unwrap();
    }
}
