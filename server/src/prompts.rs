//! Interaction points for scripts (`docs/PROMPTS.md`). The server owns assignments and validates hold completion.

use std::collections::{HashMap, HashSet};
use std::sync::{Arc, Mutex};

use mlua::{Lua, Table, Value};
use vimp_proto::blob::{self, PromptRecord, PROMPT_FLAG_BLIP, PROMPT_FLAG_MARKER, PROMPT_FLAG_SERVER};

use crate::script::{Host, Out};

pub type Shared = Arc<Mutex<Prompts>>;

#[derive(Debug, Clone)]
pub struct Def {
    pub pos: [f32; 3],
    pub radius: f32,
    pub bucket: u32,
    pub hold_ms: u16,
    pub marker: bool,
    pub blip: bool,
    pub label: String,
    pub event: String,
}

#[derive(Default)]
pub struct Prompts {
    next_id: u32,
    defs: HashMap<u32, Def>,
    for_player: HashMap<u16, HashSet<u32>>,
    global: HashSet<u32>,
}

impl Prompts {
    fn alloc_id(&mut self) -> u32 {
        let id = self.next_id.max(1);
        self.next_id = id.saturating_add(1);
        id
    }

    pub fn add(&mut self, def: Def) -> u32 {
        let id = self.alloc_id();
        self.defs.insert(id, def);
        id
    }

    pub fn remove(&mut self, id: u32) -> bool {
        self.for_player.values_mut().for_each(|s| {
            s.remove(&id);
        });
        self.global.remove(&id);
        self.defs.remove(&id).is_some()
    }

    pub fn assign(&mut self, player: u16, id: u32) -> bool {
        if !self.defs.contains_key(&id) {
            return false;
        }
        self.for_player.entry(player).or_default().insert(id);
        true
    }

    pub fn assign_all(&mut self, id: u32) -> bool {
        if !self.defs.contains_key(&id) {
            return false;
        }
        self.global.insert(id);
        true
    }

    fn ids_for(&self, player: u16) -> Vec<u32> {
        let mut set = self.global.clone();
        if let Some(p) = self.for_player.get(&player) {
            set.extend(p);
        }
        let mut ids: Vec<_> = set.into_iter().collect();
        ids.sort_unstable();
        ids
    }

    pub fn sync_body(&self, player: u16, player_bucket: u32) -> Vec<u8> {
        self.encode_scope(player, player_bucket, |_| true)
    }

    pub(crate) fn scoped_body(&self, player: u16, player_bucket: u32, here: Option<[f32; 3]>) -> Vec<u8> {
        // Keep world-map blips before the first pose and beyond marker range.
        self.encode_scope(player, player_bucket, |d| {
            d.blip || here.is_some_and(|pos| {
                let dist2 = d.pos.iter().zip(pos).map(|(x, y)| (x - y).powi(2)).sum::<f32>();
                dist2 <= (d.radius.max(60.) + 60.).powi(2)
            })
        })
    }

    fn encode_scope(&self, player: u16, player_bucket: u32, include: impl Fn(&Def) -> bool) -> Vec<u8> {
        let rows: Vec<PromptRecord> = self
            .ids_for(player)
            .into_iter()
            .filter_map(|id| {
                let d = self.defs.get(&id)?;
                if d.bucket != player_bucket || !include(d) {
                    return None;
                }
                let mut flags = PROMPT_FLAG_SERVER;
                if d.marker {
                    flags |= PROMPT_FLAG_MARKER;
                }
                if d.blip {
                    flags |= PROMPT_FLAG_BLIP;
                }
                Some(PromptRecord {
                    id,
                    pos: d.pos,
                    radius: d.radius,
                    bucket: d.bucket,
                    hold_ms: d.hold_ms,
                    flags,
                    label: d.label.clone(),
                    event: d.event.clone(),
                })
            })
            .collect();
        blob::prompt_sync(player_bucket, &rows)
    }

    pub fn def(&self, id: u32) -> Option<&Def> {
        self.defs.get(&id)
    }
}

fn lua_def(_lua: &Lua, t: Table) -> mlua::Result<Def> {
    let pos = if let Ok(pos) = t.get::<Table>("coords").or_else(|_| t.get::<Table>("position")) {
        [
            pos.get::<f32>(1).or_else(|_| pos.get("x"))?,
            pos.get::<f32>(2).or_else(|_| pos.get("y"))?,
            pos.get::<f32>(3).or_else(|_| pos.get("z"))?,
        ]
    } else {
        [
            t.get::<f32>("x")?,
            t.get::<f32>("y")?,
            t.get::<f32>("z")?,
        ]
    };
    let radius = t.get::<f32>("radius").unwrap_or(1.5);
    let bucket = t.get::<u32>("bucket").unwrap_or(0);
    let hold_secs = t.get::<f32>("hold").or_else(|_| t.get::<f32>("holdTime")).unwrap_or(0.6);
    let hold_ms = (hold_secs * 1000.0) as u16;
    let label = t.get::<String>("label").unwrap_or_else(|_| "Interact".into());
    let event = t.get::<String>("event").or_else(|_| t.get::<String>("serverEvent")).unwrap_or_default();
    let marker = t.get::<bool>("marker").unwrap_or(true);
    let blip = t.get::<bool>("blip").unwrap_or(false);
    Ok(Def {
        pos,
        radius,
        bucket,
        hold_ms,
        marker,
        blip,
        label,
        event,
    })
}

fn sync_target(target: &Value) -> mlua::Result<i32> {
    match target {
        Value::Integer(i) => Ok(*i as i32),
        Value::Number(n) => Ok(*n as i32),
        Value::String(st) if st.to_str()? == "all" => Ok(-1),
        _ => Err(mlua::Error::runtime("target must be a player id, -1, or \"all\"")),
    }
}

/// `host.prompts` for the prompts resource.
pub(crate) fn install(lua: &Lua, host: &mlua::Table, state: Arc<Mutex<Host>>) -> mlua::Result<()> {
    let t = lua.create_table()?;
    let st = state.clone();
    t.set(
        "add",
        lua.create_function(move |lua, spec: Table| {
            let def = lua_def(lua, spec)?;
            let mut h = st.lock().unwrap();
            let Some(prompts) = h.prompts.as_ref() else { return Ok(0) };
            let id = prompts.lock().unwrap().add(def);
            h.out.push(Out::PromptSync { target: -1 });
            Ok(id)
        })?,
    )?;
    let st = state.clone();
    t.set(
        "remove",
        lua.create_function(move |_, id: u32| {
            let mut h = st.lock().unwrap();
            let Some(prompts) = h.prompts.as_ref() else { return Ok(false) };
            let ok = prompts.lock().unwrap().remove(id);
            if ok {
                h.out.push(Out::PromptSync { target: -1 });
            }
            Ok(ok)
        })?,
    )?;
    let st = state.clone();
    t.set(
        "add_for",
        lua.create_function(move |lua, (target, spec): (Value, Table)| {
            let tgt = sync_target(&target)?;
            let def = lua_def(lua, spec)?;
            let mut h = st.lock().unwrap();
            let Some(prompts) = h.prompts.as_ref() else { return Ok(0) };
            let mut p = prompts.lock().unwrap();
            let id = p.add(def);
            match tgt {
                -1 => {
                    p.assign_all(id);
                }
                n if n > 0 => {
                    p.assign(n as u16, id);
                }
                _ => return Err(mlua::Error::runtime("add_for: invalid player id")),
            }
            drop(p);
            h.out.push(Out::PromptSync { target: tgt });
            Ok(id)
        })?,
    )?;
    host.set("prompts", t)
}

#[cfg(test)]
mod tests {
    use super::*;
    use vimp_proto::blob::read_prompt_sync;

    #[test]
    fn assign_and_sync_body() {
        let mut prompts = Prompts::default();
        let id = prompts.add(Def {
            pos: [1.0, 2.0, 3.0],
            radius: 2.5,
            bucket: 0,
            hold_ms: 600,
            marker: true,
            blip: true,
            label: "Enter".into(),
            event: "x:y".into(),
        });
        prompts.assign(2, id);
        let body = prompts.sync_body(2, 0);
        let (bucket, rows) = read_prompt_sync(&body).unwrap();
        assert_eq!(bucket, 0);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].id, id);
        assert!(rows[0].flags & vimp_proto::blob::PROMPT_FLAG_BLIP != 0);
    }
}